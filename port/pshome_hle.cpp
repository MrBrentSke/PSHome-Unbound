/*
 * pshome_hle.cpp -- PlayStation Home specific system functions.
 *
 * Registered before the generic HLE table, so an entry here wins.
 */
#include "ppu_recomp.h"
#include <atomic>
#include <mutex>
#include <vector>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "miniz_tinfl.h"

extern "C" uint8_t* vm_base;
extern "C" void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));
extern "C" int32_t cellSpursEventFlagSet(void* eventFlag, uint16_t bits);

#include "pshome_lzma.h"
static inline uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return __builtin_bswap32(v); }
static inline uint16_t rd16(uint32_t a) { uint16_t v; memcpy(&v, vm_base + a, 2); return __builtin_bswap16(v); }
static inline void     wr32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + a, &v, 4); }
static inline void     ret(ppu_context* c, int32_t v) { c->gpr[3] = (uint64_t)(int64_t)v; }
static inline uint32_t arg(ppu_context* c, int i) { return (uint32_t)c->gpr[3 + i]; }

/* ---------------------------------------------------------------------------
 * _cellSpursLFQueuePushBody(queue, element, isBlocking)
 *
 * PS Home owns exactly one kind of LFQueue: the Sony Edge Zlib inflate queue
 * (32-byte elements, filled by func_00A0E7A4). Its consumer is an SPU task that
 * inflates (or copies) one block, decrements a work-to-do counter and sets an
 * event flag at zero. The host does that work here directly:
 *
 *   +00 eaIn  +04 eaOut  +08 inSize  +0C outSize  +10 eaCounter | op
 *   +14 eaEventFlag  +18 u16 flagBits  +1A u16 skipBegin  +1C u16 skipEnd
 *   op: 1 = raw deflate, 0 = stored
 * -------------------------------------------------------------------------*/
static void h_LFQueuePush(ppu_context* c)
{
    const uint32_t q = arg(c, 0), e = arg(c, 1);
    if (rd32(q + 0x10) != 32) {
        fprintf(stderr, "[pshome] LFQueuePush q=%08X: unexpected element size %u\n", q, rd32(q + 0x10));
        ret(c, 0); return;
    }
    const uint32_t in = rd32(e), out = rd32(e + 4), inSize = rd32(e + 8), outSize = rd32(e + 0xC);
    const uint32_t cop = rd32(e + 0x10), ef = rd32(e + 0x14), counter = cop & ~3u, op = cop & 3u;
    const uint16_t bits = rd16(e + 0x18), skipB = rd16(e + 0x1A), skipE = rd16(e + 0x1C);
    const size_t total = (size_t)skipB + outSize + skipE;
    size_t got = 0;
    if (op == 0) {
        got = total;
        if (inSize < (size_t)skipB + outSize) got = 0;
        else memmove(vm_base + out, vm_base + in + skipB, outSize);
    } else if (const uint8_t* z = vm_base + in - 13; in > 0x10000u && z[0] < 225 && z[9] == 0 && z[10] == 0 && z[11] == 0 && z[12] == 0 &&
               (z[5] | z[6] << 8 | z[7] << 16 | (uint32_t)z[8] << 24) == total && vm_base[in] == 0) {
        /* Edge LZMA block (the object catalogue): 13-byte header, then the raw stream */
        std::vector<uint8_t> tmp(total);
        got = pshome_lzma(tmp.data(), total, vm_base + in, inSize, z[0]);
        if (got == total) memcpy(vm_base + out, tmp.data() + skipB, outSize);
    } else if (!skipB && !skipE && ((uint64_t)in + inSize <= out || (uint64_t)out + total <= in)) {
        got = tinfl_decompress_mem_to_mem(vm_base + out, total, vm_base + in, inSize, 0);
    } else {
        /* skipped edges, or in-place inflate (the SPU reads its input first) */
        std::vector<uint8_t> tmp(total);
        got = tinfl_decompress_mem_to_mem(tmp.data(), total, vm_base + in, inSize, 0);
        if (got == total) memcpy(vm_base + out, tmp.data() + skipB, outSize);
    }
    static std::atomic<unsigned> n{0}, bad{0};
    const unsigned k = ++n;
    if (got != total && getenv("PSHOME_DUMP_INFLATE")) {
        static std::atomic<int> once{0};
        if (!once++) if (FILE* f = fopen(getenv("PSHOME_DUMP_INFLATE"), "wb")) { fwrite(vm_base + (in & ~0xFFFFu), 1, 0x100000, f); fclose(f); }
    }
    if (got != total && ++bad <= 20)
        fprintf(stderr, "[pshome] INFLATE FAILED #%u in=%08X/%X out=%08X/%X op=%u skip=%u/%u got=%lld\n",
                k, in, inSize, out, outSize, op, skipB, skipE, (long long)got);
    else if (k <= 3 || k % 500 == 0)
        fprintf(stderr, "[pshome] inflate #%u %u -> %u bytes ok\n", k, inSize, outSize);
    /* Work-to-do counter: big-endian atomic decrement; the last one signals. */
    bool last = true;
    if (counter) {
        uint32_t* p = (uint32_t*)(vm_base + counter);
        uint32_t cur = __atomic_load_n(p, __ATOMIC_SEQ_CST), nxt;
        do { nxt = __builtin_bswap32(__builtin_bswap32(cur) - 1); }
        while (!__atomic_compare_exchange_n(p, &cur, nxt, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
        last = nxt == 0;
    }
    if (last && ef) cellSpursEventFlagSet((void*)(uintptr_t)ef, bits);
    ret(c, 0);
}

/* ---- cellGameExec: launching other games from Home ------------------------ */
static void h_HomeDataExportPath(ppu_context* c)   /* (char* path) */
{
    if (arg(c, 0)) strcpy((char*)vm_base + arg(c, 0), "/dev_hdd0/game/NPIA00005/USRDIR");
    ret(c, 0);
}
static void h_ExitGameInfo(ppu_context* c)         /* (status, type, dir, errDlg, exec) */
{
    for (int i : {0, 1, 3, 4}) if (arg(c, i)) wr32(arg(c, i), 0);
    ret(c, 0);
}
static void h_ok(ppu_context* c) { ret(c, 0); }

extern "C" void pshome_media_register(void);
void cfg_boot(); void pshome_kb_register(); void pshome_film_init();
extern "C" void pshome_splash_start(void);
extern "C" int __llvm_profile_write_file(void);
extern "C" void pshome_jpgenc_register(void);
extern "C" void pshome_offline_register(void);
/* PSHOME_STATE=1: every few seconds, one line on where the start-up is (for log.txt). */
#include <thread>
#include <chrono>
static void state_watch()
{
    std::string last;
    for (int t = 0;; t += 2) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        char b[400]; const uint32_t L = 0x105C4A10u, Q = 0x105C9A78u, H = 0x1063CE18u, S = 0x1063CD24u;
        snprintf(b, sizeof b, "mode=%u run=%08X login=%u/%u ticketq=%u/%d/%X eula=%08X world=%08X start=%u/%u | stap=%u scherm=%u verbonden=%u err=%X:%X venster=%X/%u profiel=%u klus=%X fase=%u bezet=%u", rd32(0x1015E804u), rd32(H + 0x1E14u),
                 rd32(L + 0x1A4), rd32(L + 0x60) ? 1u : 0u, rd32(Q), (int)rd32(Q + 4), rd32(Q + 0x6C), rd32(S + 0xD8), rd32(0x104FA260u), rd32(0x60AAFC20u), rd32(0x60AAFC24u),
                 rd32(0x60AB0208u), rd32(rd32(0x104FAC60u) ? rd32(0x104FAC60u) : 0x10000u), vm_base[0x105C4BAEu], rd32(0x105C4A38u), rd32(0x105C4A3Cu), rd32(0x10310860u), rd32(0x10310DB4u), vm_base[0x104D615Du], rd32(0x10310804u), rd32(0x104B23E8u), vm_base[0x10310858u]);
        if (last != b) { last = b; fprintf(stderr, "[stand] %ds %s\n", t, b); }
    }
}

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <map>
#include <string>
/* PSHOME_STATE=1: every half minute, the threads that work hardest. */
static void thread_watch()
{
    std::map<DWORD, uint64_t> was; typedef HRESULT (WINAPI *desc_fn)(HANDLE, PWSTR*);
    desc_fn desc = (desc_fn)(void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription");
    for (;;) {
        const uint64_t t0 = GetTickCount64(); std::this_thread::sleep_for(std::chrono::seconds(30));
        std::map<DWORD, uint64_t> now; std::vector<std::pair<uint64_t, std::string>> l; uint64_t all = 0;
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); if (s == INVALID_HANDLE_VALUE) return; THREADENTRY32 e; e.dwSize = sizeof e;
        for (BOOL ok = Thread32First(s, &e); ok; ok = Thread32Next(s, &e)) {
            if (e.th32OwnerProcessID != GetCurrentProcessId()) continue;
            HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID); if (!h) continue;
            FILETIME a, b, k, u;
            if (GetThreadTimes(h, &a, &b, &k, &u)) {
                const uint64_t v = ((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime); now[e.th32ThreadID] = v;
                auto i = was.find(e.th32ThreadID); const uint64_t d = v - (i == was.end() ? 0 : i->second); all += d;
                char n[80] = ""; PWSTR w = nullptr; if (desc && SUCCEEDED(desc(h, &w)) && w) { snprintf(n, sizeof n, "%ls", w); LocalFree(w); }
                l.push_back({ d, std::to_string(e.th32ThreadID) + (*n ? std::string(" ") + n : "") });
            }
            CloseHandle(h);
        }
        CloseHandle(s); std::sort(l.rbegin(), l.rend()); const double T = (double)(GetTickCount64() - t0) * 100.0;      /* percent of one core */
        if (!was.empty()) { std::string o; char b[120]; for (size_t i = 0; i < l.size() && i < 7; i++) { snprintf(b, sizeof b, "%s%.0f%% [%s]", i ? ", " : "", l[i].first / T, l[i].second.c_str()); o += b; } fprintf(stderr, "[processor] samen %.0f%%: %s\n", all / T, o.c_str()); }
        was.swap(now);
    }
}
#endif

/* See tools/patch_order.py: a job may finish, and clear its number, before the title has written the number down. */
extern "C" void pshome_job_mark(uint32_t ea) { __atomic_store_n((uint64_t*)(vm_base + ea), __builtin_bswap64(1), __ATOMIC_SEQ_CST); }
extern "C" void pshome_job_store(uint32_t ea, uint64_t id)
{
    static const char* test = getenv("PSHOME_RACE_TEST");       /* ms the caller dawdles: 60 = the job always wins */
    if (test) std::this_thread::sleep_for(std::chrono::milliseconds(atoi(test)));
    uint64_t mark = __builtin_bswap64(1);
    if (__atomic_compare_exchange_n((uint64_t*)(vm_base + ea), &mark, __builtin_bswap64(id), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return;
    static int n; if (n++ < 20) fprintf(stderr, "[klusje] %X was al klaar voor het nummer genoteerd was\n", ea);
}
extern "C" void pshome_job_settle(void)
{
    static const char* e = getenv("PSHOME_JOB_SETTLE_MS"); static const int ms = e ? atoi(e) : 2;
    if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

extern "C" void pshome_register(void)
{
    /* While a scene loads, the title can leave its command list open for longer
     * than the runtime's 50 ms patience; skipping ahead then loses a GPU signal
     * that the geometry jobs wait for and the scene never appears. */
    // Home's library binds the chip's memory copy engine (NV0039) to subchannel 1; every uncompressed texture goes through it.
    if (!getenv("GCM_SUBCH1_M2MF")) {
#ifdef _WIN32
        _putenv_s("GCM_SUBCH1_M2MF", "1");
#else
        setenv("GCM_SUBCH1_M2MF", "1", 1);
#endif
    }
    // Home's sound engine writes the block two places ahead of the one being played, once for every step.
    static const char* const audio[][2] = { { "PS3_AUDIO_LEAD", "2" }, { "PS3_AUDIO_BUF_MS", "80" },
        { "PS3_USLEEP_WAIT_US", "400" },     // its sound loop polls every 500 us; do not keep a core busy for that
        // Geometry and animation jobs start the moment they are posted instead of at the next look, and
        // each job thread remembers its own transfer engine.
        { "PS3RECOMP_SPURS_STORE_WAKE", "1" }, { "PS3RECOMP_SPURS_WORKER_WAKE", "1" }, { "SPU_MFC_LOOKUP_CACHE", "1" },
        // Home's own "the picture is ready" routine waits for the main program. On a PS3 it has a thread to
        // itself; run inside whichever thread came by, it could hold the very lock the main program needed.
        { "GCM_HANDLER_THREAD", "1" } };
    for (const auto& d : audio)
        if (!getenv(d[0]))
#ifdef _WIN32
            _putenv_s(d[0], d[1]);
#else
            setenv(d[0], d[1], 1);
#endif
    if (!getenv("GCM_PARK_GRACE_MS")) {
#ifdef _WIN32
        _putenv_s("GCM_PARK_GRACE_MS", "20000");
#else
        setenv("GCM_PARK_GRACE_MS", "20000", 1);
#endif
    }
    if (getenv("PSHOME_STATE")) std::thread(state_watch).detach();
#ifdef _WIN32
    if (getenv("PSHOME_STATE")) std::thread(thread_watch).detach();
#endif
#ifdef PSHOME_PGO_GEN
    std::thread([] { for (;;) { std::this_thread::sleep_for(std::chrono::seconds(20)); __llvm_profile_write_file(); } }).detach();
#endif
    cfg_boot(); pshome_kb_register(); pshome_film_init();
    pshome_splash_start();
    pshome_media_register();
    pshome_jpgenc_register();
    pshome_offline_register();
    ps3_hle_register_ctx(0x8A85674Du, "_cellSpursLFQueuePushBody", h_LFQueuePush);
    ps3_hle_register_ctx(0x73E06F91u, "cellSpursLFQueueDetachLv2EventQueue", h_ok);
    ps3_hle_register_ctx(0x59B1EDE1u, "cellGameGetHomeDataExportPath", h_HomeDataExportPath);
    ps3_hle_register_ctx(0x7767C4E3u, "cellGameGetExitGameInfo", h_ExitGameInfo);
    ps3_hle_register_ctx(0xF8115D69u, "cellGameRegisterDiscChangeCallback", h_ok);
    ps3_hle_register_ctx(0x21FC0C71u, "cellGameUnregisterDiscChangeCallback", h_ok);
}

/* ---------------------------------------------------------------------------
 * Home's own developer log. Retail builds compile it to an empty function
 * (0x786350, 235 callers); tools/lift.sh routes that function here.
 * PSHOME_LOG=1 prints it. printf-style: r3 = format, r4.. = arguments.
 * -------------------------------------------------------------------------*/
extern "C" void pshome_log(void* vctx)
{
    static const bool on = getenv("PSHOME_LOG") != nullptr;
    if (!on) return;
    ppu_context* c = (ppu_context*)vctx;
    const uint32_t f = (uint32_t)c->gpr[3];
    if (f < 0x10000u || f >= 0x10700000u) return;       /* a shared empty function: not a text */
    const char* s = (const char*)vm_base + f;
    std::vector<char> out; int gi = 4, fi = 1;
    auto put = [&](const char* t) { while (*t && out.size() < 900) out.push_back(*t++); };
    for (; *s && out.size() < 900; s++) {
        if (*s != '%') { if ((unsigned char)*s < 9) return; out.push_back(*s); continue; }
        char spec[24]; int n = 0; spec[n++] = *s++;
        while (*s && strchr("-+ #0123456789.lh", *s) && n < 18) { if (*s != 'l' && *s != 'h') spec[n++] = *s; else if (*s == 'l' && s[1] == 'l') { spec[n++] = 'l'; spec[n++] = 'l'; s++; } s++; }
        if (!*s) break;
        const bool ll = n > 2 && spec[n - 1] == 'l';
        char b[256]; spec[n++] = *s; spec[n] = 0;
        const uint64_t a = gi <= 10 ? c->gpr[gi] : 0;
        if (*s == '%') { put("%"); continue; }
        if (strchr("feg", *s)) { snprintf(b, sizeof b, spec, fi <= 13 ? c->fpr[fi] : 0.0); fi++; gi++; }
        else if (*s == 's') { const uint32_t p = (uint32_t)a; snprintf(b, sizeof b, spec, p >= 0x10000u && p < 0xF0000000u ? (const char*)vm_base + p : "(null)"); gi++; }
        else if (strchr("diuxXc", *s)) { if (ll) snprintf(b, sizeof b, spec, (unsigned long long)a); else snprintf(b, sizeof b, spec, (unsigned)a); gi++; }
        else { snprintf(b, sizeof b, "0x%08X", (unsigned)a); gi++; }
        put(b);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    if (!out.empty()) fprintf(stderr, "[HOME] %.*s\n", (int)out.size(), out.data());
}

#include <map>
#include <memory>
#include "pshome_setjmp.h"
PshJmp* pshome_jmp_env(uint32_t b, int create)
{
    static thread_local std::map<uint32_t, std::unique_ptr<PshJmp>> envs;
    auto i = envs.find(b);
    if (i != envs.end()) return i->second.get();
    if (!create) { fprintf(stderr, "[pshome] longjmp to unknown buffer %08X\n", b); fflush(stderr); abort(); }
    auto& e = envs[b]; e.reset(new PshJmp()); return e.get();
}

/* ---- has the game looked at the buttons? (tools/patch_order.py, pad_hook in pshome_menu.cpp) ---- */
extern "C" { volatile unsigned g_pshome_looks = 1; void pshome_input_look(void) { g_pshome_looks = g_pshome_looks + 1; } }
