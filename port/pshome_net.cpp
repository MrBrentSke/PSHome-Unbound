/*
 * pshome_net.cpp -- sockets to a Home game server on this PC or home network.
 *
 * PSHOME_SERVER=builtin: the single-player server in pshome_lobby.cpp.
 * PSHOME_SERVER=<IPv4>: every host name the title looks up resolves to that
 * address, and connections to any other address are refused. Only loopback and
 * private addresses are accepted, so this build cannot join a public server.
 * Unset: no sockets at all (pshome_offline.cpp).
 */
#include "ppu_recomp.h"
#include <atomic>
#include <mutex>
#include <string>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" uint8_t* vm_base;
extern "C" int pshome_lobby_start(void);
extern "C" void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));
extern "C" void ps3_net_host_register(unsigned int (*alloc)(unsigned int, unsigned int));
extern "C" uint32_t sys_net_bnet_gethostbyname(const char* name);
extern "C" int32_t sys_net_bnet_connect(int32_t s, const void* addr, uint32_t len);
extern "C" int32_t sys_net_bnet_sendto(int32_t s, const void* buf, uint32_t len, int32_t flags, const void* addr, uint32_t alen);

static uint32_t g_ip;                                   /* host order */
static char g_ip_s[16];
static uint32_t galloc(uint32_t n, uint32_t al)
{
    static std::atomic<uint32_t> top{0xBF000000u};
    uint32_t a, b; do { a = top.load(); b = (a + al - 1) & ~(al - 1); } while (!top.compare_exchange_weak(a, b + n));
    return b;
}
static inline uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return __builtin_bswap32(v); }
static bool allowed(uint32_t sa) { return rd32(sa + 4) == g_ip; }        /* sockaddr_in: +2 port, +4 address */
static void say(const char* what, uint32_t sa)
{
    const uint32_t ip = rd32(sa + 4);
    fprintf(stderr, "[net] %s %u.%u.%u.%u:%u%s\n", what, ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255,
            vm_base[sa + 2] << 8 | vm_base[sa + 3], allowed(sa) ? "" : " -> refused (not the local server)");
}
static void h_host(ppu_context* c)
{
    static const uint32_t name = [] { uint32_t a = galloc(16, 16); strcpy((char*)vm_base + a, g_ip_s); return a; }();
    fprintf(stderr, "[net] lookup '%s' -> %s\n", (const char*)vm_base + (uint32_t)c->gpr[3], g_ip_s);
    c->gpr[3] = sys_net_bnet_gethostbyname((const char*)(uintptr_t)name);
}
static void h_connect(ppu_context* c)
{
    const uint32_t sa = (uint32_t)c->gpr[4];
    if (!allowed(sa)) {                                  /* a public server from the start config: keep it on this PC */
        fprintf(stderr, "[net] %u.%u.%u.%u -> %s instead\n", vm_base[sa + 4], vm_base[sa + 5], vm_base[sa + 6], vm_base[sa + 7], g_ip_s);
        const uint32_t be = __builtin_bswap32(g_ip); memcpy(vm_base + sa + 4, &be, 4);
    }
    say("connect", sa);
    c->gpr[3] = (uint64_t)(int64_t)(allowed(sa) ? sys_net_bnet_connect((int32_t)c->gpr[3], (void*)(uintptr_t)sa, (uint32_t)c->gpr[5]) : -1);
}
static void h_sendto(ppu_context* c)
{
    const uint32_t sa = (uint32_t)c->gpr[7];
    if (sa && !allowed(sa)) { static int n; if (n++ < 10) say("sendto", sa); c->gpr[3] = c->gpr[5]; return; }
    c->gpr[3] = (uint64_t)(int64_t)sys_net_bnet_sendto((int32_t)c->gpr[3], (void*)(uintptr_t)(uint32_t)c->gpr[4], (uint32_t)c->gpr[5],
                                                      (int32_t)c->gpr[6], (void*)(uintptr_t)sa, (uint32_t)c->gpr[8]);
}
extern "C" int pshome_net_register(void)
{
    const char* e = getenv("PSHOME_SERVER"); unsigned a, b, c, d; char x;
    if (!e || !*e) return 0;
    if (!strcmp(e, "builtin")) { e = "127.0.0.1"; pshome_lobby_start(); }
    if (sscanf(e, "%u.%u.%u.%u%c", &a, &b, &c, &d, &x) != 4 || (a | b | c | d) > 255 ||
        !(a == 127 || a == 10 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b < 32))) {
        fprintf(stderr, "[net] PSHOME_SERVER=%s is not a local address -- staying offline\n", e); return 0;
    }
    g_ip = a << 24 | b << 16 | c << 8 | d; snprintf(g_ip_s, sizeof g_ip_s, "%u.%u.%u.%u", a, b, c, d);
    ps3_hle_register_ctx(0x71F4C717u, "gethostbyname", h_host);
    ps3_hle_register_ctx(0x64F66D35u, "connect", h_connect);
    ps3_hle_register_ctx(0x9647570Bu, "sendto", h_sendto);
    ps3_net_host_register(galloc);
    fprintf(stderr, "[net] local Home server: %s\n", g_ip_s);
    return 1;
}
