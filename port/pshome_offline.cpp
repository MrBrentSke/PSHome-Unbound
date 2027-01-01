/*
 * pshome_offline.cpp -- PlayStation Home without PSN and without a server.
 *
 * Everything here is local. The "signed in" player exists only inside this
 * program, and every HTTP request is answered from the title's own cache folder
 * (USRDIR/CACHE_*); no packet leaves the machine and no credential of a real
 * service is created or sent. PSHOME_OFFLINE_LOGIN=0 restores plain "offline".
 *
 * Cache files are named after the URL: h = h * 37 + lowercase(c), as
 * <h>_DAT.<ext>, in one of the cache's sub folders.
 */
#include "ppu_recomp.h"
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <filesystem>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
namespace fs = std::filesystem;

#include "pshome_fetch.h"
#include "miniz_tinfl.h"
#include "no_movie.h"
int pshome_ssfw(const std::string& root, const std::string& player, const std::string& method, const std::string& url,
                const uint8_t* in, size_t n, std::vector<uint8_t>& out);
extern "C" uint8_t* vm_base;
extern "C" int pshome_net_register(void);
extern "C" const char* ppu_vfs_root;
extern "C" void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));
extern "C" int cellSysutilQueueGuestCallbackArgs(uint32_t fn, const uint64_t args[8]);
extern "C" void cellSysutilQueueEvent(int slot, uint32_t status, uint32_t param);
extern "C" int32_t cellNetCtlGetInfo(int32_t code, void* info);

static inline uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return __builtin_bswap32(v); }
static inline void wr32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + a, &v, 4); }
static inline void wr64(uint32_t a, uint64_t v) { v = __builtin_bswap64(v); memcpy(vm_base + a, &v, 8); }
static inline uint32_t arg(ppu_context* c, int i) { return (uint32_t)c->gpr[3 + i]; }
static inline void ret(ppu_context* c, uint32_t v) { c->gpr[3] = (uint64_t)(int64_t)(int32_t)v; }
static std::string gstr(uint32_t a) { return a ? std::string((const char*)vm_base + a) : std::string(); }

static std::string player_name()
{
    const char* e = getenv("PSHOME_NAME"); std::string n;
    for (const char* p = e && *e ? e : "Player"; *p && n.size() < 16; p++)
        if (isalnum((unsigned char)*p) || *p == '-' || *p == '_') n += *p;
    return n.empty() ? "Player" : n;
}

/* ---- network state -------------------------------------------------------- */
static void h_NetState(ppu_context* c) { wr32(arg(c, 0), 3 /* IPObtained */); ret(c, 0); }
static void h_NetInfo(ppu_context* c)
{
    const int32_t r = cellNetCtlGetInfo((int32_t)arg(c, 0), (void*)(uintptr_t)arg(c, 1));
    if (arg(c, 0) == 4 && !r) wr32(arg(c, 1), 1);          /* LINK: connected */
    ret(c, r);
}
static void h_NetDialogUnload(ppu_context* c)
{
    if (arg(c, 0)) wr32(arg(c, 0) + 0, 0);
    for (int s = 0; s < 4; s++) cellSysutilQueueEvent(s, 0x803 /* NETSTART_UNLOADED */, 0);
    ret(c, 0);
}

/* ---- the local player ----------------------------------------------------- */
static uint32_t g_np_cb, g_np_arg;
static void np_event(int32_t ev, int32_t res)
{
    if (!g_np_cb) return;
    const uint64_t a[8] = {(uint64_t)(int64_t)ev, (uint64_t)(int64_t)res, g_np_arg, 0, 0, 0, 0, 0};
    cellSysutilQueueGuestCallbackArgs(g_np_cb, a);
}
static void h_NpRegister(ppu_context* c) { g_np_cb = arg(c, 0); g_np_arg = arg(c, 1); np_event(3, 0); ret(c, 0); }
static void h_NpStatus(ppu_context* c) { wr32(arg(c, 0), 3 /* ONLINE */); ret(c, 0); }
static void h_NpId(ppu_context* c)
{ const uint32_t p = arg(c, 0); memset(vm_base + p, 0, 36); strcpy((char*)vm_base + p, player_name().c_str()); ret(c, 0); }
static void h_NpOnlineId(ppu_context* c)
{ const uint32_t p = arg(c, 0); memset(vm_base + p, 0, 20); strcpy((char*)vm_base + p, player_name().c_str()); ret(c, 0); }
/* PSHOME_REGION=us (default) or gb: decides which Config/Navigator/catalogue files Home asks for. */
static bool region_gb() { static const bool g = [] { const char* e = getenv("PSHOME_REGION"); return e && (*e == 'g' || *e == 'G'); }(); return g; }
static void h_NpRegion(ppu_context* c) { memcpy(vm_base + arg(c, 0), region_gb() ? "gb\0\0" : "us\0\0", 4); wr32(arg(c, 1), region_gb() ? 18 : 1); ret(c, 0); }
static void h_NpTime(ppu_context* c) { wr64(arg(c, 0), (uint64_t)time(nullptr) * 1000000ull + 62135596800000000ull); ret(c, 0); }
/* A placeholder that says what it is. It is not, and cannot pass for, a PSN ticket. */
static const char k_local[] = "PSHOME-RECOMP LOCAL OFFLINE SESSION - NOT A PSN TICKET";
static void h_NpTicketReq(ppu_context* c) { static int n; if (n++ < (getenv("PSHOME_VERBOSE") ? 100000 : 20)) fprintf(stderr, "[offline] local session requested (service '%s', cookie %u)\n", gstr(arg(c, 2)).c_str(), arg(c, 6)); np_event(255, (int32_t)sizeof k_local); ret(c, 0); }
static void h_NpTicket(ppu_context* c)
{
    const uint32_t b = arg(c, 0), sz = arg(c, 1);
    { static int n; if (n++ < 20) fprintf(stderr, "[offline] ticket read buf=%08X have=%u lr=%08X\n", b, rd32(sz), (uint32_t)c->lr); }
    if (b && rd32(sz) >= sizeof k_local) memcpy(vm_base + b, k_local, sizeof k_local);
    wr32(sz, sizeof k_local); ret(c, 0);
}

/* sceNpManagerGetTicketParam(id, out): what the local ticket says about itself. */
static void h_NpTicketParam(ppu_context* c)
{
    const uint32_t id = arg(c, 0), p = arg(c, 1); if (!p) { ret(c, 0x8002aa03u); return; }
    static const uint64_t start_ms = (uint64_t)time(nullptr) * 1000;
    switch (id) {
    case 0: memset(vm_base + p, 0, 20); strcpy((char*)vm_base + p, "LOCAL"); break;      /* serial */
    case 1: wr32(p, 0x100); break;                                                       /* issuer */
    case 2: wr64(p, start_ms); break;                                                    /* issued, ms */
    case 3: wr64(p, ((uint64_t)time(nullptr) + 12 * 3600) * 1000); break;                /* expires, ms */
    case 4: { uint64_t h = 1469598103934665603ull; for (char ch : player_name()) h = (h ^ (uint8_t)ch) * 1099511628211ull; wr64(p, h >> 1); break; }
    case 5: memset(vm_base + p, 0, 32); strcpy((char*)vm_base + p, player_name().c_str()); break;
    case 6: memset(vm_base + p, 0, 4); memcpy(vm_base + p, region_gb() ? "gb" : "us", 2); break;
    default: wr64(p, 0); break;
    }
    { static int n; if (n++ < 12) fprintf(stderr, "[offline] ticket param %u\n", id); }
    ret(c, 0);
}

/* ---- HTTP from the cache -------------------------------------------------- */
struct Req { std::string method, url; std::vector<uint8_t> body; size_t pos = 0; int code = 404; std::string type; };
static std::mutex g_mx;
static std::map<uint32_t, std::shared_ptr<Req>> g_req;
static uint32_t g_next = 1;
static std::shared_ptr<Req> get(uint32_t id) { std::lock_guard<std::mutex> l(g_mx); auto i = g_req.find(id); return i == g_req.end() ? nullptr : i->second; }

static uint32_t url_hash(const std::string& s)
{ uint32_t h = 0; for (unsigned char ch : s) { if (ch >= 'A' && ch <= 'Z') ch += 32; h = h * 37 + ch; } return h; }

static bool read_file(const fs::path& p, std::vector<uint8_t>& out)
{
    FILE* f = fopen(p.string().c_str(), "rb"); if (!f) return false;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? n : 0); bool ok = n <= 0 || fread(out.data(), 1, n, f) == (size_t)n; fclose(f); return ok;
}
/* Home keeps what it was given in its own cache and does not ask again: web pages that
 * earlier versions gave it as pictures and movies go, so it asks once more. */
static void drop_web_pages()
{
    std::error_code ec; int n = 0; std::vector<fs::path> gone; std::vector<uint8_t> b;
    for (auto& d : fs::directory_iterator(ppu_vfs_root, ec)) {
        if (!d.is_directory() || d.path().filename().string().rfind("CACHE", 0) != 0) continue;
        for (auto& f : fs::recursive_directory_iterator(d.path(), ec)) {
            const std::string name = f.path().filename().string(); const size_t k = name.find("_DAT.");
            if (k == std::string::npos || f.is_directory() || f.file_size(ec) > 4096 || !read_file(f.path(), b) || !pshome_not_the_file(name, b)) continue;
            gone.push_back(f.path()); gone.push_back(f.path().parent_path() / (name.substr(0, k) + "_INF")); n++;
        }
    }
    for (auto& p : gone) fs::remove(p, ec);
    if (n) fprintf(stderr, "[offline] %d webpagina's uit de cache gehaald die voor plaatjes en filmpjes doorgingen\n", n);
}
/* A movie that is nowhere. A movie screen that gets "not found", or something it cannot
 * play, asks again at once, up to fifteen times a second for as long as one is near it (Indie
 * Park, whose two trailers of 2014 are gone). A movie it can play keeps it quiet. */
static bool stand_in(Req& r)
{
    const std::string p = r.url.substr(0, r.url.find('?')); if (r.method != "GET" || p.size() < 4) return false;
    std::string e = p.substr(p.size() - 4); for (char& ch : e) if (ch >= 'A' && ch <= 'Z') ch += 32;
    if (e != ".mp4") return false;
    r.body.resize(k_no_movie_size);
    if (tinfl_decompress_mem_to_mem(r.body.data(), r.body.size(), k_no_movie, sizeof k_no_movie, TINFL_FLAG_PARSE_ZLIB_HEADER) != k_no_movie_size) { r.body.clear(); return false; }
    fprintf(stderr, "[offline] dit filmpje bestaat niet meer; het vervangfilmpje in de plaats\n"); return true;
}
static bool serve(Req& r)
{
    static const bool once = (drop_web_pages(), true); (void)once;
    /* PSHOME_ALIAS=from=to (tests): one space's files in place of another's */
    if (const char* al = getenv("PSHOME_ALIAS")) if (const char* q = strchr(al, '=')) {
        const std::string from(al, q), to(q + 1); const size_t k = r.url.find(from);
        if (k != std::string::npos) r.url.replace(k, from.size(), to);
    }
    /* first OFFLINE/<host>/<path>: filled by the on-demand download (or by hand) */
    if (r.method == "GET" && pshome_fetch(ppu_vfs_root, r.url, r.body)) return true;
    /* then the title's own cache folder, by URL hash */
    std::error_code ec;
    const std::string want = std::to_string(url_hash(r.url)) + "_DAT";
    /* PSHOME_SPARE: the player's original USRDIR, read only -- Home clears entries from the working copy */
    const char* spare = getenv("PSHOME_SPARE");
    for (const char* root : {spare, ppu_vfs_root}) if (root && *root)
    for (auto& d : fs::directory_iterator(root, ec)) {
        if (!d.is_directory() || d.path().filename().string().rfind("CACHE", 0) != 0) continue;
        for (auto& sub : fs::directory_iterator(d.path(), ec)) {
            if (!sub.is_directory()) continue;
            for (auto& f : fs::directory_iterator(sub.path(), ec))
                if (f.path().filename().string().rfind(want, 0) == 0 && read_file(f.path(), r.body) && !pshome_not_the_file(r.url, r.body)) {
                    return true;
                }
        }
    }
    r.body.clear(); return stand_in(r);
}
static void h_Create(ppu_context* c)                  /* (transId*, client, method, uri*) */
{
    const uint32_t u = arg(c, 3); auto r = std::make_shared<Req>();
    r->method = gstr(arg(c, 2));
    const std::string scheme = gstr(rd32(u)), host = gstr(rd32(u + 4)), path = gstr(rd32(u + 16));
    const uint32_t port = rd32(u + 20);
    r->url = (scheme.empty() ? "http" : scheme) + "://" + host;
    if (port && port != 80 && port != 443) r->url += ":" + std::to_string(port);
    r->url += path.empty() ? "/" : path;
    uint32_t id; { std::lock_guard<std::mutex> l(g_mx); id = g_next++; g_req[id] = r; }
    wr32(arg(c, 0), id); ret(c, 0);
}
static void h_Destroy(ppu_context* c) { std::lock_guard<std::mutex> l(g_mx); g_req.erase(arg(c, 0)); ret(c, 0); }
static void h_Send(ppu_context* c)                    /* (trans, buf, size, sent*) */
{
    auto r = get(arg(c, 0)); if (!r) { ret(c, 0x80710001u); return; }
    if (arg(c, 3)) wr32(arg(c, 3), arg(c, 2));
    r->pos = 0; r->body.clear(); 
    const uint32_t bn = arg(c, 1) ? arg(c, 2) : 0;
    r->code = pshome_ssfw(ppu_vfs_root, player_name(), r->method, r->url, vm_base + arg(c, 1), bn, r->body);
    if (!r->code) r->code = serve(*r) ? 200 : 404;
    if (r->url.find("dataloaderweb") != std::string::npos && bn) fprintf(stderr, "[offline] foutrapport (blijft lokaal): %.*s\n", (int)std::min<uint32_t>(bn, 900), (const char*)vm_base + arg(c, 1));
    fprintf(stderr, "[offline] %s %s [%u] +%u -> %d (%zu bytes)\n", r->method.c_str(), r->url.c_str(), url_hash(r->url), bn, r->code, r->body.size());
    ret(c, 0);
}
static void h_Recv(ppu_context* c)                    /* (trans, buf, size, recvd*) */
{
    auto r = get(arg(c, 0)); if (!r) { ret(c, 0x80710001u); return; }
    const size_t n = std::min<size_t>(arg(c, 2), r->body.size() - r->pos);
    if (n && arg(c, 1)) memcpy(vm_base + arg(c, 1), r->body.data() + r->pos, n);
    r->pos += n; if (arg(c, 3)) wr32(arg(c, 3), (uint32_t)n); ret(c, 0);
}
static void h_Code(ppu_context* c) { auto r = get(arg(c, 0)); wr32(arg(c, 1), r ? r->code : 404); ret(c, r ? 0 : 0x80710001u); }
static void h_Length(ppu_context* c) { auto r = get(arg(c, 0)); wr64(arg(c, 1), r ? r->body.size() : 0); ret(c, r ? 0 : 0x80710001u); }
[[maybe_unused]] static void h_Headers(ppu_context* c)                 /* (trans, hdrs**, items*, pool, poolSize, required*) */
{
    auto r = get(arg(c, 0)); if (!r) { ret(c, 0x80710001u); return; }
    const std::string kv[] = {"Content-Length", std::to_string(r->body.size()), "Content-Type", "application/octet-stream"};
    uint32_t need = 16; for (auto& s : kv) need += (uint32_t)s.size() + 1;
    const uint32_t pool = arg(c, 3);
    if (arg(c, 5)) wr32(arg(c, 5), need);
    if (pool && arg(c, 4) >= need) {
        uint32_t at = pool + 16;
        for (int i = 0; i < 4; i++) { wr32(pool + 4 * i, at); strcpy((char*)vm_base + at, kv[i].c_str()); at += (uint32_t)kv[i].size() + 1; }
        if (arg(c, 1)) wr32(arg(c, 1), pool); if (arg(c, 2)) wr32(arg(c, 2), 2);
    } else if (arg(c, 2)) wr32(arg(c, 2), 0);
    ret(c, 0);
}
static void h_NoHeader(ppu_context* c)                /* cellHttpResponseGetHeader: not present */
{ if (arg(c, 5)) wr32(arg(c, 5), 0); ret(c, 0x80710016u /* CELL_HTTP_ERROR_NO_HEADER */); }
/* cellHttpUtilParseUri(uri*, str, pool, poolSize, required*): the seven-word CellHttpUri
 * points into `pool`. The toolkit's version assumes inline char arrays and runs past it. */
static void h_ParseUri(ppu_context* c)
{
    const uint32_t u = arg(c, 0), pool = arg(c, 2), size = arg(c, 3), req = arg(c, 4);
    std::string s = gstr(arg(c, 1)), part[5];           /* scheme, host, user, password, path */
    size_t p = s.find("://"); if (p == std::string::npos) { ret(c, 0x80711101u); return; }
    part[0] = s.substr(0, p); s.erase(0, p + 3);
    p = s.find_first_of("/?#"); part[4] = p == std::string::npos ? "/" : s.substr(p); s.resize(p == std::string::npos ? s.size() : p);
    if (part[4][0] != '/') part[4].insert(0, "/");
    if ((p = s.find('@')) != std::string::npos) {
        part[2] = s.substr(0, p); s.erase(0, p + 1);
        if ((p = part[2].find(':')) != std::string::npos) { part[3] = part[2].substr(p + 1); part[2].resize(p); }
    }
    uint32_t port = part[0] == "https" ? 443 : 80;
    if ((p = s.rfind(':')) != std::string::npos) { port = (uint32_t)atoi(s.c_str() + p + 1); s.resize(p); }
    part[1] = s;
    uint32_t need = 0; for (auto& x : part) need += (uint32_t)x.size() + 1;
    if (req) wr32(req, need);
    if (!pool || !u) { ret(c, 0); return; }              /* size query */
    if (size < need) { ret(c, 0x80711104u); return; }
    uint32_t at = pool;
    for (int i = 0; i < 5; i++) { memcpy(vm_base + at, part[i].c_str(), part[i].size() + 1); wr32(u + 4 * i, at); at += (uint32_t)part[i].size() + 1; }
    wr32(u + 20, port); wr32(u + 24, 0); ret(c, 0);
}
static void h_ok(ppu_context* c) { ret(c, 0); }
/* Raw sockets stay closed: every attempt fails at once instead of timing out. */
static void h_sockfail(ppu_context* c) { ret(c, 0xFFFFFFFFu); }

extern "C" void pshome_crash_install(void);
/* A new player starts as one of twenty presets, AVATARS/PRESET<n>.AVTR, but this release ships only the first. Without
 * the file Home falls back to the rig's bare components, and an avatar with no upper body. Any missing preset is
 * therefore answered with the shipped one, kept under OFFLINE/profile; its head object is replaced by the one every
 * install has (00010001), because 00010006 is a download. */
static int missing_file(const char* guest, char* host, size_t cap)
{
    const char* b = strstr(guest, "/AVATARS/PRESET"); int n = 0, used = 0;
    if (!b || sscanf(b + 15, "%d.AVTR%n", &n, &used) != 1 || !used || b[15 + used]) return 0;
    std::error_code ec;
    const fs::path dir = fs::path(ppu_vfs_root) / "OFFLINE" / "profile", out = dir / "avatar.avtr";
    std::vector<uint8_t> d;
    if (!read_file(fs::path(ppu_vfs_root) / "AVATARS" / "PRESET1.AVTR", d) || d.size() < 0x90) return 0;
    for (size_t o = 0x1C; o + 16 <= 0x8C; o += 16) {         /* the object ids, 16 bytes each */
        static const uint8_t head[16] = {0,0,0,0, 0,0,0,0, 0,0,0,0, 0,1,0,6};
        if (!memcmp(&d[o], head, 16)) d[o + 15] = 1;
    }
    fs::create_directories(dir, ec);
    if (FILE* f = fopen(out.string().c_str(), "wb")) { fwrite(d.data(), 1, d.size(), f); fclose(f); } else return 0;
    fprintf(stderr, "[offline] figuur PRESET%d ontbreekt; het meegeleverde figuur in de plaats\n", n);
    return snprintf(host, cap, "%s", out.string().c_str()) < (int)cap;
}
extern "C" int (*ps3_fs_open_missing)(const char* guest, char* host, size_t cap);

extern "C" void pshome_offline_register(void)
{
    ps3_fs_open_missing = missing_file;
    pshome_crash_install();
    const char* off = getenv("PSHOME_OFFLINE_LOGIN");
    if (off && *off == '0') return;
    const int net = pshome_net_register();
    static const struct { uint32_t nid; const char* n; void (*f)(ppu_context*); } t[] = {
        {0x052A80D9u, "cellHttpCreateTransaction", h_Create},
        {0x32F5CAE2u, "cellHttpDestroyTransaction", h_Destroy},
        {0xA755B005u, "cellHttpSendRequest", h_Send},
        {0x61C90691u, "cellHttpRecvResponse", h_Recv},
        {0x10D0D7FCu, "cellHttpResponseGetStatusCode", h_Code},
        {0x464FF889u, "cellHttpResponseGetContentLength", h_Length},
        {0x4F5D8D20u, "cellHttpResponseGetHeader", h_NoHeader},
        {0x32FAAF58u, "cellHttpUtilParseUri", h_ParseUri},
        {0x54F2A4DEu, "cellHttpRequestSetHeader", h_ok},
        {0xAF73A64Eu, "cellHttpRequestSetContentLength", h_ok},
        {0x2D52848Bu, "cellHttpTransactionAbortConnection", h_ok},
        {0x9C056962u, "socket", h_sockfail},
        {0x64F66D35u, "connect", h_sockfail},
        {0x1E585B5Du, "cellNetCtlGetInfo", h_NetInfo},
        {0x8B3EBA69u, "cellNetCtlGetState", h_NetState},
        {0x0F1F13D3u, "cellNetCtlNetStartDialogUnloadAsync", h_NetDialogUnload},
        {0xE7DCD3B4u, "sceNpManagerRegisterCallback", h_NpRegister},
        {0xA7BFF757u, "sceNpManagerGetStatus", h_NpStatus},
        {0xFE37A7F4u, "sceNpManagerGetNpId", h_NpId},
        {0xF42C0DF8u, "sceNpManagerGetOnlineName", h_NpOnlineId},
        {0xB1E0718Bu, "sceNpManagerGetAccountRegion", h_NpRegion},
        {0xBDC07FD5u, "sceNpManagerGetNetworkTime", h_NpTime},
        {0x8297F1ECu, "sceNpManagerRequestTicket2", h_NpTicketReq},
        {0x58FA4FCDu, "sceNpManagerGetTicketParam", h_NpTicketParam},
        {0x0968AA36u, "sceNpManagerGetTicket", h_NpTicket},
    };
    for (auto& e : t) {
        if (net && (e.f == h_sockfail)) continue;       /* real sockets to the local server */
        ps3_hle_register_ctx(e.nid, e.n, e.f);
    }
}
