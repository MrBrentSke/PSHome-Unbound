/*
 * pshome_fetch.cpp -- downloads a content file once, when Home asks for it, and
 * keeps it on disk so the next start needs no internet.
 *
 * On purpose this is not a mirroring tool: it never looks for more files than
 * the title requests, does one download at a time, never repeats a finished or
 * missing one, only talks to the content hosts below, and names itself.
 */
#include "pshome_fetch.h"
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define sock_close closesocket
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int sock_t;
#define INVALID_SOCKET (-1)
#define sock_close close
#endif
namespace fs = std::filesystem;

static const char* const k_hosts[] = {"homeheadquarters.net", "www.homeheadquarters.net", "64.20.35.146"};
/* The start config of the content server sends every old Sony name of Home to itself
 * (DNSOverride 0.0.0.0/0): same address, original Host header. Only Home's own names here. */
static bool old_home_host(const std::string& h)
{
    static const char* const t[] = {".homeps3.online.scee.com", "scee-home.playstation.net", "scea-home.playstation.net", "scej-home.playstation.net"};
    for (auto x : t) { const size_t n = strlen(x); if (h.size() >= n && h.compare(h.size() - n, n, x) == 0) return true; }
    return false;
}
static const size_t k_max = 512u * 1024 * 1024;

static bool on() { const char* e = getenv("PSHOME_DOWNLOAD"); return e && *e == '1'; }

static bool split(const std::string& url, std::string& host, std::string& path)
{
    if (url.rfind("http://", 0) != 0) return false;
    const size_t s = 7, e = url.find('/', s);
    host = url.substr(s, e == std::string::npos ? std::string::npos : e - s);
    path = e == std::string::npos ? "/" : url.substr(e);
    for (char& c : host) if (c >= 'A' && c <= 'Z') c += 32;
    return !host.empty() && host.find(':') == std::string::npos;
}
/* Where a URL lives on disk; empty when it cannot be a safe file name. */
static fs::path local_name(const std::string& root, const std::string& host, const std::string& path)
{
    std::string p = path.substr(0, path.find('?'));
    if (p.empty() || p.back() == '/' || p.find("..") != std::string::npos) return {};
    for (unsigned char c : p) if (c < 32 || strchr("\\:*\"<>|", c)) return {};
    return fs::path(root) / "OFFLINE" / host / p.substr(1);
}
static bool read_all(const fs::path& p, std::vector<uint8_t>& out)
{
    FILE* f = fopen(p.string().c_str(), "rb"); if (!f) return false;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? n : 0);
    const bool ok = n <= 0 || fread(out.data(), 1, n, f) == (size_t)n; fclose(f); return ok;
}
static std::string lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }

/* ---- SHA-1, to notice a kept file that the server has since replaced ------- */
static std::string sha1(const std::vector<uint8_t>& in)
{
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::vector<uint8_t> m(in); const uint64_t bits = (uint64_t)in.size() * 8;
    m.push_back(0x80); while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 7; i >= 0; i--) m.push_back((uint8_t)(bits >> (8 * i)));
    auto rol = [](uint32_t v, int n) { return v << n | v >> (32 - n); };
    for (size_t o = 0; o < m.size(); o += 64) {
        uint32_t w[80]; for (int i = 0; i < 16; i++) w[i] = (uint32_t)m[o + 4 * i] << 24 | m[o + 4 * i + 1] << 16 | m[o + 4 * i + 2] << 8 | m[o + 4 * i + 3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            const uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
            const uint32_t k = i < 20 ? 0x5A827999u : i < 40 ? 0x6ED9EBA1u : i < 60 ? 0x8F1BBCDCu : 0xCA62C1D6u;
            const uint32_t t = rol(a, 5) + f + e + k + w[i]; e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    char t[41]; snprintf(t, sizeof t, "%08x%08x%08x%08x%08x", h[0], h[1], h[2], h[3], h[4]); return t;
}
/* <SHA1 file="Config/x.sharc" digest="..."/> lines of the start config. */
static std::mutex g_dmx; static std::map<std::string, std::string> g_digest;
static void learn(const std::vector<uint8_t>& xml)
{
    const std::string s(xml.begin(), xml.end()); std::lock_guard<std::mutex> l(g_dmx);
    for (size_t p = 0; (p = s.find("<SHA1 ", p)) != std::string::npos; p++) {
        const size_t e = s.find('>', p); if (e == std::string::npos) break;
        const std::string t = s.substr(p, e - p); const size_t f = t.find("file=\""), d = t.find("digest=\"");
        if (f == std::string::npos || d == std::string::npos) continue;
        g_digest["/" + lower(t.substr(f + 6, t.find('"', f + 6) - f - 6))] = lower(t.substr(d + 8, t.find('"', d + 8) - d - 8));
    }
}
static std::string published(const std::string& url)
{
    std::string host, path; if (!split(url, host, path)) return {};
    path = lower(path); std::lock_guard<std::mutex> l(g_dmx);
    for (auto& e : g_digest)
        if (path.size() >= e.first.size() && path.compare(path.size() - e.first.size(), std::string::npos, e.first) == 0) return e.second;
    return {};
}
/* The digest of an encrypted file is that of its decrypted content, so it cannot be checked
 * here. What can: whether the server still publishes the digest this copy was saved under. */
static bool changed(const fs::path& file, const std::string& url, const std::vector<uint8_t>& kept)
{
    const std::string now = published(url); if (now.empty() || sha1(kept) == now) return false;
    std::vector<uint8_t> was; return !read_all(file.string() + ".sha1", was) || std::string(was.begin(), was.end()) != now;
}

/* Plain HTTP/1.0 GET. Returns the status code, or 0 when nothing came back whole. */
static int http_get(const std::string& host, const std::string& path, std::vector<uint8_t>& body)
{
    std::string ch = old_home_host(host) ? "homeheadquarters.net" : host, port = "80";
    if (const char* t = getenv("PSHOME_TEST_UPSTREAM")) { std::string s = t; const size_t c = s.find(':'); ch = s.substr(0, c); port = s.substr(c + 1); }
#ifdef _WIN32
    static bool up = [] { WSADATA w; return WSAStartup(MAKEWORD(2, 2), &w) == 0; }(); if (!up) return 0;
#endif
    addrinfo h{}, *a = nullptr; h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(ch.c_str(), port.c_str(), &h, &a) || !a) return 0;
    sock_t s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (s == INVALID_SOCKET) { freeaddrinfo(a); return 0; }
#ifdef _WIN32
    DWORD tv = 20000;
#else
    timeval tv{20, 0};
#endif
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof tv); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof tv);
    const int rc = connect(s, a->ai_addr, (int)a->ai_addrlen); freeaddrinfo(a);
    if (rc) { sock_close(s); return 0; }
    const std::string rq = "GET " + path + " HTTP/1.0\r\nHost: " + host + "\r\nUser-Agent: PSHome-PC-recomp/0.2 (preservation, on-demand)\r\nConnection: close\r\n\r\n";
    if (send(s, rq.data(), (int)rq.size(), 0) != (int)rq.size()) { sock_close(s); return 0; }
    std::vector<uint8_t> in; char buf[65536]; int n;
    while ((n = (int)recv(s, buf, sizeof buf, 0)) > 0) { in.insert(in.end(), buf, buf + n); if (in.size() > k_max) { n = -1; break; } }
    sock_close(s);
    if (n < 0) return 0;
    const std::string head((const char*)in.data(), std::min<size_t>(in.size(), 16384));
    const size_t e = head.find("\r\n\r\n");
    if (e == std::string::npos || head.rfind("HTTP/1.", 0) != 0) return 0;
    const int code = atoi(head.c_str() + 9);
    const std::string lh = lower(head.substr(0, e + 2));
    if (lh.find("\r\ntransfer-encoding:") != std::string::npos) return 0;     /* not allowed in a 1.0 reply */
    body.assign(in.begin() + e + 4, in.end());
    const size_t cl = lh.find("\r\ncontent-length:");
    if (cl != std::string::npos && strtoull(lh.c_str() + cl + 17, nullptr, 10) != body.size()) return 0;   /* cut off */
    return code;
}

bool pshome_not_the_file(const std::string& url, const std::vector<uint8_t>& b)
{
    std::string p = lower(url.substr(0, url.find('?'))); const size_t sl = p.rfind('/'), dot = p.rfind('.');
    if (dot == std::string::npos || (sl != std::string::npos && dot < sl) || p.compare(dot, 4, ".htm") == 0) return false;
    size_t i = 0; while (i < b.size() && i < 64 && (b[i] <= 32 || b[i] >= 0x80)) i++;
    const std::string t = lower(std::string((const char*)b.data() + i, std::min<size_t>(b.size() - i, 14)));
    return t == "<!doctype html" || t.compare(0, 5, "<html") == 0;
}

bool pshome_fetch(const std::string& root, const std::string& url, std::vector<uint8_t>& out)
{
    std::string host, path;
    if (!split(url, host, path)) return false;
    const fs::path file = local_name(root, host, path);
    if (file.empty()) return false;
    const bool start = path.rfind("/tss/", 0) == 0;     /* the start config: newest first, kept copy as spare */
    static std::mutex mx; static std::set<std::string> missing, asked;
    std::lock_guard<std::mutex> l(mx);
    std::vector<uint8_t> kept; bool have = read_all(file, kept);
    if (have && pshome_not_the_file(url, kept)) { std::error_code ec; fs::remove(file, ec); kept.clear(); have = false; }      /* kept by versions that did not look */
    bool known = old_home_host(host); for (auto h : k_hosts) known |= host == h;
    const bool ask = on() && known && !missing.count(url) && (!have || (start ? !asked.count(url) : changed(file, url, kept) && !asked.count(url)));
    if (ask) {
        asked.insert(url);
        int code = http_get(host, path, out);
        if (code == 200 && pshome_not_the_file(url, out)) {
            /* The content server has most of what stood on the old names, under its own. */
            code = old_home_host(host) ? http_get("homeheadquarters.net", path, out) : 404;
            fprintf(stderr, "[download] a web page instead of a file; asked the content server itself\n");
            if (code == 200 && pshome_not_the_file(url, out)) code = 404;
        }
        fprintf(stderr, "[download] %s -> %d (%zu bytes)\n", url.c_str(), code, out.size()); fflush(stderr);
        if (code == 200) {
            std::error_code ec; fs::create_directories(file.parent_path(), ec);
            const fs::path tmp = file.string() + ".part";
            FILE* f = fopen(tmp.string().c_str(), "wb");
            const bool ok = f && fwrite(out.data(), 1, out.size(), f) == out.size();
            if (f) fclose(f);
            if (ok) fs::rename(tmp, file, ec); else fs::remove(tmp, ec);
            if (!ok || ec) fprintf(stderr, "[download] could not save %s\n", file.string().c_str());
            const std::string dg = published(url);
            if (ok && !dg.empty()) if (FILE* d = fopen((file.string() + ".sha1").c_str(), "wb")) { fwrite(dg.data(), 1, dg.size(), d); fclose(d); }
            if (start) learn(out);
            return true;
        }
        if (code) missing.insert(url);
    }
    out.clear(); if (!have) return false;
    out.swap(kept); if (start) learn(out);
    return true;
}
