/*
 * pshome_lobby.cpp -- the login and lobby servers Home expects, for one player,
 * inside the program. Listens on 127.0.0.1 only; nothing outside this PC can
 * reach it and it never connects anywhere itself.
 *
 * Own implementation of the documented Medius/SCERT exchange (message layouts
 * checked against the open-source MultiServer project). Ports: 10071 universe
 * information, 10075 sign-in, 10078 lobby, 10073 the room itself (plus one UDP
 * port that Windows picks). PSHOME_LOBBY_LOG=1 prints everything.
 */
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <algorithm>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define sock_close closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define INVALID_SOCKET (-1)
#define sock_close close
#endif
#include "pshome_hello.h"      /* server hello blobs */

typedef std::string B;
static bool g_log;
static const uint8_t* key() { static uint8_t k[64]; static bool i = [] { for (int n = 0; n < 64; n++) k[n] = (uint8_t)(n + 1); return true; }(); (void)i; return k; }

/* ---- little-endian packing ------------------------------------------------ */
static B I(uint32_t v) { char b[4] = {(char)v, (char)(v >> 8), (char)(v >> 16), (char)(v >> 24)}; return B(b, 4); }
static B H(uint16_t v) { char b[2] = {(char)v, (char)(v >> 8)}; return B(b, 2); }
static B S(const B& s, size_t n) { B r = s.substr(0, n - 1); r.resize(n, '\0'); return r; }
static B Z(size_t n) { return B(n, '\0'); }
static uint32_t rI(const B& b, size_t o) { return o + 4 <= b.size() ? (uint8_t)b[o] | (uint8_t)b[o + 1] << 8 | (uint8_t)b[o + 2] << 16 | (uint32_t)(uint8_t)b[o + 3] << 24 : 0; }
static B rS(const B& b, size_t o, size_t n) { return o < b.size() ? B(b.substr(o, n).c_str()) : B(); }

/* ---- the PS3 client's session cipher (decrypt only; replies are plain) ----- */
static void rc(std::vector<uint8_t>& d, uint32_t v[4], bool out, bool dec)
{
    const size_t n = d.size(); d.resize((n + 3) & ~(size_t)3);
    uint32_t a = v[0], b = v[1], c = v[2], e = v[3];
    for (size_t i = 0; i < d.size(); i += 4) {
        uint32_t w; memcpy(&w, &d[i], 4);
        e ^= 0x5B3AA654u; c += a + e; c = c << 7 | c >> 25; b += e + c; c ^= 0x75970A4Du;
        b = b << 11 | b >> 21; a += c + b; a = a >> 15 | a << 17;
        uint32_t t = a & b; b = ~b; t |= c & b; e += t; a = ~a;
        if (dec) w ^= e;
        e ^= w;
        if (out) { const uint32_t r = dec ? w : e; memcpy(&d[i], &r, 4); }
    }
    v[0] = a; v[1] = b; v[2] = c; v[3] = e; d.resize(n);
}
static B decrypt(const uint8_t h[4], const B& in)
{
    if (!h[0] && !h[1] && !h[2] && !(h[3] & 0x1F)) return in;
    uint32_t v[4]; memcpy(v, key(), 16);
    std::vector<uint8_t> x(h, h + 4); rc(x, v, false, false);
    x.resize(16); memcpy(x.data(), v, 16); rc(x, v, true, false);
    x.assign(in.begin(), in.end()); rc(x, v, true, true);
    return B(x.begin(), x.end());
}

/* ---- the world: channels this player made ---------------------------------- */
struct Channel { uint32_t id; B name; uint32_t max, f[4], level; };
static std::mutex g_mx;
static std::vector<Channel> g_ch;
static uint32_t g_filter[6];
static const uint32_t OK = 0, NO_RESULT = 1;
static const char* const LOCAL = "127.0.0.1";
static B st(uint32_t s) { return Z(3) + I(s); }
static B conninfo(uint32_t port, uint32_t world, uint32_t type = 1)
{
    return I(type) + I(1) + S(LOCAL, 16) + I(port) + I(3) + S(LOCAL, 16) + I(10070) + I(world) + Z(64) + S("1", 17) + S("1", 17) + Z(2);
}

/* ---- the rooms themselves: every scene the player walks into is one --------- */
struct Room { uint32_t id, app, minp, maxp, level, skill, rules, f[8], host, status; B name, stats; };
static std::vector<Room> g_rooms;
static uint32_t g_next = 2;                              /* channels and rooms share one number range */
static const uint16_t ROOM_PORT = 10073;
static uint16_t g_udp_port;
static uint32_t ms_now() { static const auto t0 = std::chrono::steady_clock::now(); return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(); }
static Room* room(uint32_t id) { for (auto& x : g_rooms) if (x.id == id) return &x; return nullptr; }
static B frame(uint8_t t, const B& b) { B o; o += (char)t; return o + H((uint16_t)b.size()) + b; }
static const uint32_t SCERT_ID = 0x10EC;

static void udp_loop(sock_t u)
{
    for (;;) {
        char in[2048]; sockaddr_in from{}; socklen_t fl = sizeof from;
        const int n = (int)recvfrom(u, in, sizeof in, 0, (sockaddr*)&from, &fl);
        if (n < 0) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
        B out; const B d(in, n);
        for (size_t o = 0; o + 3 <= d.size();) {
            const uint8_t t = d[o]; const size_t len = (uint8_t)d[o + 1] | (uint8_t)d[o + 2] << 8; const bool enc = (t & 0x80) && len;
            const size_t at = o + 3 + (enc ? 4 : 0); if (at + len > d.size()) break;
            B b = d.substr(at, len); if (enc) b = decrypt((const uint8_t*)d.data() + o + 3, b);
            o = at + len;
            if (g_log) { static int c; if (c++ < 200) { fprintf(stderr, "[lobby] udp <- rt %02X%s len=%zu ", t & 0x7F, enc ? " (sealed)" : "", len); for (size_t i = 0; i < b.size() && i < 80; i++) fprintf(stderr, "%02x", (uint8_t)b[i]); fprintf(stderr, "\n"); } }
            if ((t & 0x7F) == 0x16)
                out += frame(0x19, H(0) + I(SCERT_ID) + H(1) + S(LOCAL, 16) + H(ntohs(from.sin_port)));
            else if ((t & 0x7F) == 0x05) out += frame(0x05, b);
        }
        if (!out.empty()) sendto(u, out.data(), (int)out.size(), 0, (sockaddr*)&from, fl);
    }
}

struct Conn {
    sock_t s; const char* name; uint32_t world = 0, app = 0; std::vector<uint16_t> tokens;
    bool is_room() const { return !strcmp(name, "room"); }
    bool rd(void* p, size_t n) { char* c = (char*)p; while (n) { const int r = (int)recv(s, c, (int)n, 0); if (r <= 0) return false; c += r; n -= r; } return true; }
    void wr(uint8_t t, const B& b) { B o; o += (char)t; o += H((uint16_t)b.size()); o += b; size_t at = 0; while (at < o.size()) { const int r = (int)send(s, o.data() + at, (int)(o.size() - at), 0); if (r <= 0) return; at += r; } }
    void msg(uint8_t c, uint8_t t, const B& id, const B& b) { if (g_log) fprintf(stderr, "[lobby] %s  -> %u:%02X %zu\n", name, c, t, b.size()); B o; o += (char)c; o += (char)t; wr(0x0A, o + id + b); }

    void medius(const B& m)
    {
        if (m.size() < 2) return;
        const uint8_t c = m[0], t = m[1]; const B id = S(m.size() >= 23 ? m.substr(2, 21) : B(), 22).substr(0, 21), b = m.size() > 23 ? m.substr(23) : B();
        { static std::mutex q; std::lock_guard<std::mutex> l(q); fprintf(stderr, "[lobby] %s <- %u:%02X len=%zu", name, c, t, b.size());
          for (size_t i = 0; i < b.size() && i < 96; i++) fprintf(stderr, "%s%02x", i ? "" : " ", (uint8_t)b[i]);
          fprintf(stderr, "\n"); }
        const auto is = [&](int cc, int tt) { return c == cc && t == tt; };
        if (is(4, 0x30)) {                                              /* the title keeps its room's description up to date */
            std::lock_guard<std::mutex> l(g_mx);
            if (Room* q = room(rI(m, 2))) {
                const size_t p = 2 + 8 + 64 + 256; q->name = rS(m, 10, 64); q->stats = m.substr(74, 256);
                q->minp = rI(m, p); q->maxp = rI(m, p + 4); q->level = rI(m, p + 8); q->skill = rI(m, p + 12); q->rules = rI(m, p + 16);
                for (int i = 0; i < 8; i++) q->f[i] = rI(m, p + 20 + 4 * i);
                q->status = rI(m, p + 52);
            }
            return;
        }
        const B end = B("\1\0\0\0", 4);
        std::lock_guard<std::mutex> l(g_mx);
        if (is(1, 0xC8)) {                                              /* universe information */
            const uint32_t f = rI(b, 3);
            const B url = "http://127.0.0.1:10060/HUBPS3_SVML/unity/start.jsp ", ext = "* http://127.0.0.1/01.86/";
            if (f & 1) msg(1, 0xCA, id, st(OK) + S("Local", 128) + S(LOCAL, 128) + I(10075) + S("01", 256) + I(1) + I(1) + I(256) + end);
            else {
                if (f & 0x200) { B u; u += (char)(url.size() + 1); msg(4, 0x1E, id, u + url); }
                B o = I(OK) + I(f);
                if (f & 4) o += I(1);
                if (f & 8) o += S("Local", 128);
                if (f & 16) o += S(LOCAL, 128) + I(10075);
                if (f & 32) o += S("01", 256);
                if (f & 64) o += I(1) + I(1) + I(256);
                if (f & 128) o += S("SCEA", 8) + S("Local", 128);
                if (f & 256) o += S(ext, 128);
                if (f & 512) o += S(url, 128);
                msg(4, 0x11, id, o + "\1");
            }
            if (f & 2) msg(1, 0xC9, id, st(OK) + S("Local", 256) + end);
        }
        else if (is(1, 0x03) || is(4, 0x27) || is(4, 0x8B)) msg(1, 0x04, id, st(OK) + S("1", 17) + Z(3));   /* session begin */
        else if (is(1, 0x05)) msg(1, 0x06, id, st(OK));
        else if (is(4, 0x0A) || is(1, 0x49) || is(1, 0x9A) || is(4, 0x30) || is(1, 0x00) || is(1, 0x01) || is(1, 0x02) || is(4, 0x16) || is(4, 0x5B) || is(4, 0x23) || is(4, 0x73)) {}
        else if (is(4, 0x58)) msg(4, 0x59, id, st(OK) + I(0) + id + I(OK) + I(1) + I(1) + I(1) + conninfo(10078, 1));  /* sign-in */
        else if (is(1, 0x15)) msg(1, 0x16, id, st(OK));
        else if (is(4, 0x7B) || is(1, 0xA3) || is(4, 0x5A)) msg(1, 0xA4, id, st(OK));
        else if (is(4, 0x2A)) msg(4, 0x2B, id, st(OK) + I((uint32_t)time(nullptr)) + I(0));
        else if (is(1, 0x47)) msg(1, 0x48, id, st(OK) + S("Local session.", 256) + end);
        else if (is(1, 0x4B) || is(1, 0x4C)) msg(1, 0x4D, id, st(NO_RESULT) + I(0) + Z(1000) + end);
        else if (is(1, 0x86)) msg(1, 0x87, id, S("PSHome-PC local", 56));
        else if (is(1, 0x1B)) msg(1, 0x1C, id, S(LOCAL, 20) + st(OK));
        /* channels */
        else if (is(4, 0x12) || is(4, 0x86)) { for (int i = 0; i < 6; i++) g_filter[i] = rI(b, 3 + 4 * i); msg(4, 0x13, id, st(OK) + (b.size() >= 27 ? b.substr(3, 24) : Z(24))); }
        else if (is(4, 0x14) || is(4, 0x00) || is(1, 0x21)) {
            Channel n{}; n.id = g_next++; n.max = rI(b, 23); n.name = rS(b, 27, 64);
            for (int i = 0; i < 4; i++) n.f[i] = rI(b, 27 + 64 + 32 + 4 * i);
            n.level = rI(b, 27 + 64 + 32 + 16); g_ch.push_back(n);
            fprintf(stderr, "[lobby] room %u '%s' created (%08X %08X %08X %08X)\n", n.id, n.name.c_str(), n.f[0], n.f[1], n.f[2], n.f[3]);
            msg(1, 0x22, id, st(OK) + I(n.id));
        }
        else if (is(4, 0x1F) || is(4, 0x15) || is(1, 0xEC)) {
            std::vector<const Channel*> v;
            for (auto& x : g_ch) if ((x.f[0] & g_filter[0]) == g_filter[0] && (x.f[1] & g_filter[1]) == g_filter[1] && (x.f[2] & g_filter[2]) == g_filter[2] && (x.f[3] & g_filter[3]) == g_filter[3]) v.push_back(&x);
            const auto row = [&](uint32_t s, const Channel& x, bool last) { return st(s) + I(x.id) + H(0) + H((uint16_t)x.max) + H(0) + Z(2) + I(0) + I(x.f[0]) + I(x.f[1]) + I(x.f[2]) + I(x.f[3]) + I(x.level) + S(x.name, 64) + (last ? end : Z(4)); };
            if (v.empty()) msg(1, 0xED, id, row(NO_RESULT, Channel{}, true));
            for (size_t i = 0; i < v.size(); i++) msg(1, 0xED, id, row(OK, *v[i], i + 1 == v.size()));
        }
        else if (is(1, 0x25)) msg(1, 0x26, id, st(OK) + conninfo(10078, rI(b, 19)));
        else if (is(1, 0x35)) { const uint32_t w = rI(b, 19); Channel n{}; n.name = "Local"; n.max = 256; for (auto& x : g_ch) if (x.id == w) n = x; msg(1, 0x36, id, st(OK) + S(n.name, 64) + I(1) + I(n.max)); }
        else if (is(1, 0x88)) msg(1, 0x89, id, st(OK) + (b.size() >= 27 ? b.substr(19, 8) : Z(8)) + I(0));
        else if (is(1, 0x2B)) {                                         /* the plain channel list */
            const size_t page = (uint8_t)b[17] | (uint8_t)b[18] << 8, size = (uint8_t)b[19] | (uint8_t)b[20] << 8;
            std::vector<const Channel*> v;
            for (auto& x : g_ch) if ((x.f[0] & g_filter[0]) == g_filter[0] && (x.f[1] & g_filter[1]) == g_filter[1] && (x.f[2] & g_filter[2]) == g_filter[2] && (x.f[3] & g_filter[3]) == g_filter[3]) v.push_back(&x);
            const size_t from = (page ? page - 1 : 0) * size, to = std::min(v.size(), from + size);
            if (from >= to) msg(1, 0x2C, id, st(NO_RESULT) + I(0) + Z(64) + I(0) + end);
            for (size_t i = from; i < to; i++) msg(1, 0x2C, id, st(OK) + I(v[i]->id) + S(v[i]->name, 64) + I(0) + (i + 1 == to ? end : Z(4)));
        }
        /* rooms */
        else if (is(4, 0x37)) msg(4, 0x38, id, st(NO_RESULT) + I(0) + Z(2 * 3 + 2 + 4 * 11 + 12 + 64 + 256) + end);   /* nobody else has one */
        else if (is(1, 0xEA)) msg(1, 0xEB, id, st(NO_RESULT) + I(0) + Z(2 * 3 + 2 + 4 * 6 + 12 + 64 + 256) + end);
        else if (is(1, 0x29)) msg(1, 0x2A, id, st(NO_RESULT) + I(0) + Z(64) + I(0) + I(0) + I(0) + end);
        else if (is(4, 0x2F) || is(1, 0xF4) || is(1, 0x1D)) {
            const bool ext = c == 4; const size_t p = is(1, 0x1D) ? 131 : 163;      /* the oldest form has one password field less */
            Room n{}; n.id = g_next++; n.app = rI(b, 19); n.minp = rI(b, 23); n.maxp = rI(b, 27); n.level = rI(b, 31); n.name = rS(b, 35, 64);
            n.skill = rI(b, p); n.rules = rI(b, p + 4); for (int i = 0; i < (ext ? 8 : 3); i++) n.f[i] = rI(b, p + 8 + 4 * i);
            n.host = rI(b, p + 8 + 4 * (ext ? 8 : 3)); n.status = 1; g_rooms.push_back(n);
            fprintf(stderr, "[lobby] scene room %u '%s' created (max %u, host type %u)\n", n.id, n.name.c_str(), n.maxp, n.host);
            msg(1, 0x1E, id, st(OK) + I(n.id));
        }
        else if (is(1, 0xF3) || is(1, 0x23)) {
            const uint32_t w = rI(b, 19), host = rI(b, is(1, 0xF3) ? 59 : 55); const Room* q = room(w);
            if (!q) msg(1, 0x24, id, st((uint32_t)-977) + I(host) + Z(176));
            else msg(1, 0x24, id, st(OK) + I(q->host) + conninfo(ROOM_PORT, w, q->host == 4 ? 3 : q->host == 5 ? 5 : 1));
        }
        else if (is(4, 0x35) || is(1, 0x33)) {
            const Room* q = room(rI(b, 19)); const Room none{}; const Room& x = q ? *q : none; const bool ext = c == 4;
            B o = st(q ? OK : (uint32_t)-977) + I(x.app) + I(x.minp) + I(x.maxp) + I(x.level) + I(x.skill) + I(1);
            B stats = x.stats; stats.resize(256, '\0'); o += stats + S(x.name, 64) + I(x.rules);
            for (int i = 0; i < (ext ? 8 : 3); i++) o += I(x.f[i]);
            msg(ext ? 4 : 1, ext ? 0x36 : 0x34, id, o + I(x.status) + I(x.host));
        }
        else if (is(1, 0x2F)) msg(1, 0x30, id, st(NO_RESULT) + I(0) + Z(32) + Z(256) + I(0) + end);
        else if (is(4, 0x33) || is(1, 0x4E)) msg(4, 0x34, id, st(OK) + I(1));
        else if (is(4, 0x31) || is(1, 0x50)) msg(1, 0x51, id, st(OK));
        /* lists that are empty for a single player */
        else if (is(1, 0x3D)) msg(1, 0x3E, id, st(NO_RESULT) + I(0) + Z(32) + I(0) + end);
        else if (is(1, 0xC0)) msg(1, 0xC1, id, st(NO_RESULT) + I(0) + Z(32) + I(0) + end);
        else if (is(1, 0x7C)) msg(1, 0x7D, id, st(NO_RESULT) + I(0) + I(0) + Z(32) + I(0) + Z(32) + Z(256) + I(0) + end);
        else if (is(1, 0x2D)) msg(1, 0x2E, id, st(NO_RESULT) + I(0) + I(0) + Z(32) + Z(256) + I(0) + end);
        else if (is(4, 0x54)) msg(4, 0x55, id, I(OK));
        else if (is(4, 0x56)) msg(4, 0x57, id, I(OK));
        else if (is(4, 0x6D)) msg(4, 0x6E, id, st(OK));
        else if (is(1, 0x11)) msg(1, 0x12, id, st(OK));
        else if (is(4, 0x18)) msg(4, 0x19, id, st(OK));
        else if (is(4, 0x2D)) msg(4, 0x2E, id, st(OK));
        else if (is(1, 0x96)) msg(1, 0x97, id, st(OK));
        else if (is(4, 0x25)) msg(4, 0x26, id, st(OK) + (b.size() >= 19 ? b.substr(3, 16) : Z(16)));
        else if (is(1, 0x9B)) msg(1, 0x9C, id, st(OK) + I(0));
        else if (is(1, 0x9D)) msg(1, 0x9E, id, Z(3) + I((uint32_t)g_ch.size()) + I(OK));
        else if (is(1, 0xA1)) msg(1, 0xA2, id, Z(3) + I(1) + I(0) + I(OK));
        else fprintf(stderr, "[lobby] %s    ^^ no answer for %u:%02X yet\n", name, c, t);
    }
    void on(uint8_t t, const B& b)
    {
        if (g_log && is_room()) { fprintf(stderr, "[lobby] room <- rt %02X len=%zu ", t, b.size()); for (size_t i = 0; i < b.size() && i < 64; i++) fprintf(stderr, "%02x", (uint8_t)b[i]); fprintf(stderr, "\n"); }
        switch (t) {
        case 0x24: wr(0x25, !strcmp(name, "lobby") ? B((const char*)k_hello_mls, sizeof k_hello_mls) : B((const char*)k_hello_mas, sizeof k_hello_mas)); break;
        case 0x12: wr(0x13, B((const char*)key(), 64)); break;
        case 0x15: case 0x00: world = rI(b, 0); app = rI(b, 4); fprintf(stderr, "[lobby] %s: joined world %u (app %u)\n", name, world, app); { B r("\0\x48\2\x48\2", 5); wr(0x22, r); } break;
        case 0x23: wr(0x07, H(0) + I(SCERT_ID) + H(1) + S(LOCAL, 16)); break;
        case 0x21:
            if (is_room()) { wr(0x26, B("\4", 1) + I(ms_now())); wr(0x18, S(LOCAL, 16) + H(g_udp_port)); }
            else wr(0x1A, H(1));
            break;
        case 0x17: wr(0x1A, H(1)); break;                               /* UDP half is up: the room is open */
        case 0x2D: wr(0x2E, I(rI(b, 0)) + I(ms_now())); break;          /* room clock */
        case 0x2F: {                                                    /* object ownership: always granted, nobody else is here */
            const uint8_t what = b.empty() ? 0 : b[0]; const B tok = b.size() >= 3 ? b.substr(1, 2) : Z(2);
            const uint16_t k = (uint8_t)tok[0] | (uint8_t)tok[1] << 8; bool have = false;
            for (auto x : tokens) have |= x == k;
            if (what == 2) { if (have) wr(0x30, "\x08" + tok); else { tokens.push_back(k); wr(0x30, "\x07" + tok + H(0)); } }
            else if (what == 3) { for (size_t i = 0; i < tokens.size(); i++) if (tokens[i] == k) { tokens.erase(tokens.begin() + i); break; } wr(0x30, "\x09" + tok); }
            else fprintf(stderr, "[lobby] room: token message %u\n", what);
            break; }
        case 0x02: case 0x03: case 0x04: case 0x0D: case 0x1F: break;   /* for other players; recv flags; echo reply */
        case 0x05: wr(0x05, b); break;
        case 0x0B:
            if (is_room()) {
                if (b.size() >= 2 && g_log) fprintf(stderr, "[lobby] room <- app %u:%02X len=%zu\n", (uint8_t)b[0], (uint8_t)b[1], b.size());
                break;
            }
            medius(b); break;
        case 0x3B: for (size_t o = 0; o + 3 <= b.size();) { const size_t n = (uint8_t)b[o + 1] | (uint8_t)b[o + 2] << 8; on((uint8_t)b[o], b.substr(o + 3, n)); o += 3 + n; } break;
        default: if (g_log || is_room()) fprintf(stderr, "[lobby] %s <- rt %02X len=%zu\n", name, t, b.size());
        }
    }
    void run()
    {
        uint8_t h[3], q[4];
        while (rd(h, 3)) {
            const size_t n = h[1] | h[2] << 8; const bool enc = (h[0] & 0x80) && n, sealed = (h[0] & 0x7F) == 0x12;
            if (enc && !rd(q, 4)) break;
            B b(n, '\0'); if (n && !rd(&b[0], n)) break;
            on(h[0] & 0x7F, enc && !sealed ? decrypt(q, b) : b);
        }
        sock_close(s);
    }
};

extern "C" int pshome_lobby_start(void)
{
    static const struct { uint16_t port; const char* name; } p[] = {{10071, "universe"}, {10075, "sign-in"}, {10078, "lobby"}, {ROOM_PORT, "room"}};
    g_log = getenv("PSHOME_LOBBY_LOG") != nullptr; int up = 0, tries = 0;
#ifdef _WIN32
    WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w)) return 0;
#endif
    for (auto& e : p) {
        /* A Home that is just closing still has them: wait for it. Windows would let two programs share a port, and the old one
         * would get the calls; so that is the last resort. */
        sock_t l = INVALID_SOCKET; sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(e.port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        for (;; tries++) {
            l = socket(AF_INET, SOCK_STREAM, 0); if (l == INVALID_SOCKET) break;
#ifdef _WIN32
            const bool share = tries >= 32;
#else
            const bool share = true;
#endif
            int one = 1; if (share) setsockopt(l, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
            if (!bind(l, (sockaddr*)&a, sizeof a) && !listen(l, 8)) break;
            sock_close(l); l = INVALID_SOCKET; if (tries >= 34) break; if (!tries) fprintf(stderr, "[lobby] port %u is still in use; waiting\n", e.port);
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        if (l == INVALID_SOCKET) { fprintf(stderr, "[lobby] port %u is in use by another program\n", e.port); continue; }
        up++;
        std::thread([l, name = e.name] {
            for (;;) {
                sock_t s = accept(l, nullptr, nullptr); if (s == INVALID_SOCKET) return;
                int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
                std::thread([s, name] { Conn c; c.s = s; c.name = name; c.run(); }).detach();
            }
        }).detach();
    }
    {
        sock_t u = socket(AF_INET, SOCK_DGRAM, 0); sockaddr_in a{}; socklen_t n = sizeof a;
        a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (u != INVALID_SOCKET && !bind(u, (sockaddr*)&a, sizeof a) && !getsockname(u, (sockaddr*)&a, &n)) { g_udp_port = ntohs(a.sin_port); std::thread(udp_loop, u).detach(); }
    }
    fprintf(stderr, "[lobby] built-in single-player server: %d of 4 ports open (127.0.0.1 only), room data on UDP %u\n", up, g_udp_port);
    return up == 4 && g_udp_port;
}
