/* pshome_lua.cpp -- talking to Home's own script engine (Lua 5.1, inside the game).
 *
 * Every world and every object in Home runs scripts, and those scripts have some three thousand commands: move this,
 * scale that, big head, walk speed, camera. The debug menu (pshome_menu.cpp) uses the same commands: it hands a piece
 * of script text to an environment the game has already made, on the game's own main thread, at a moment the game is
 * about to run a script itself. tools/patch_order.py puts the calls to pshome_lua_enter() in the lifted code. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <chrono>
#include "ppu_recomp.h"
#include "pshome_lua.h"

extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
extern "C" uint8_t* vm_base;

static const uint32_t BUF = 0x0FA00000u, BUFN = 0x40000u;     /* free guest memory, between the small structs and the main stack */

static uint64_t gcall(ppu_context* c, void (*fn)(ppu_context*), uint64_t a = 0, uint64_t b = 0, uint64_t d = 0, uint64_t e = 0, uint64_t f = 0)
{
    const ppu_context save = *c;
    const uint32_t sp = ((uint32_t)save.gpr[1] - 0x400u) & ~15u;
    vm_write64(sp, save.gpr[1]);
    c->gpr[1] = sp; c->gpr[3] = a; c->gpr[4] = b; c->gpr[5] = d; c->gpr[6] = e; c->gpr[7] = f;
    fn(c); while (g_trampoline_fn) { auto t = g_trampoline_fn; g_trampoline_fn = 0; t((void*)c); }
    const uint64_t r = c->gpr[3]; *c = save; return r;
}
static uint32_t gstr(uint32_t at, const char* s) { memcpy(vm_base + at, s, strlen(s) + 1); return at; }

static PPU_THREAD_LOCAL int s_ours;      /* a script of ours is running */
/* the env the game is about to use; valid only inside pshome_lua_enter */
bool pshome_lua_run(ppu_context* c, uint32_t env, const char* text, std::string* out)
{
    const size_t n = strlen(text); if (n + 1 > BUFN - 0x1000) return false;
    const uint32_t L = vm_read32(env + 0xC4); if (!L) return false;
    const uint32_t nm = gstr(BUF, "__mm"), tx = gstr(BUF + 0x1000, text);
    /* the debug functions ask for debug mode: one bit in the owner of the script; ours for the length of the call */
    const uint32_t own = vm_read32(env + 0x88), flags = own > 0x10000u ? vm_read32(own + 0xC0) : 0; if (own > 0x10000u) vm_write32(own + 0xC0, flags | 8u);
    const uint64_t top = gcall(c, func_009043F8, L);
    /* luaL_loadstring, pcall without the game's error function: an error of ours is ours */
    int bad = (int)gcall(c, func_0090965C, L, tx);
    if (!bad) { s_ours++; bad = (int)gcall(c, func_00907090, L, 0, 1, 0); s_ours--; }
    const uint32_t len = BUF + 0x40;
    const uint32_t p = (uint32_t)gcall(c, func_009067F8, L, (uint64_t)(int64_t)-1, len);
    if (out) { out->clear(); if (p) out->assign((const char*)vm_base + p, vm_read32(len)); }
    gcall(c, func_00904410, L, top); (void)nm;
    if (own > 0x10000u) vm_write32(own + 0xC0, flags);
    return !bad;
}

/* The command groups ("libraries") a script gets depend on what kind of script it is. Each group is one object of the
 * game at a fixed address; its third function hands the group to an environment. So: hand them all over. */
extern "C" void ps3_indirect_call(ppu_context* ctx);
static void gcall_opd(ppu_context* c, uint32_t opd, uint64_t a, uint64_t b)
{
    const ppu_context save = *c; const uint32_t sp = ((uint32_t)save.gpr[1] - 0x400u) & ~15u;
    vm_write64(sp, save.gpr[1]); c->gpr[1] = sp; c->gpr[3] = a; c->gpr[4] = b;
    c->ctr = vm_read32(opd); c->gpr[2] = vm_read32(opd + 4);
    ps3_indirect_call(c); while (g_trampoline_fn) { auto t = g_trampoline_fn; g_trampoline_fn = 0; t((void*)c); }
    *c = save;
}
int pshome_lua_libs(ppu_context* c, uint32_t env, const char* only, std::string* names)
{
    static const uint32_t lib[] = {   /* Entity, Scene, Person, Camera, LocalPlayer, Admin, Object, Sound, SoundBank, Model, Texture, Material, Vector4, Quaternion, Matrix44, Raycast, Resource, Environment, System, Light, Furniture, View, SceneInfo, Repertoire, Renderer, Pad, SoundStream, SceneTransition, Editor, Platform, Prop, Locomotion. Not Debug: some worlds stop when they find it */
        0x1069fc4c, 0x1069fd20, 0x1069fc94, 0x1069fc48, 0x1069fc9c, 0x1069fdc8, 0x1069fc90, 0x1069fd70, 0x1069fd68, 0x1069fd78, 0x1069f9f4, 0x1069fd7c, 0x1069fa04, 0x1069fd94, 0x1069fd60,
        0x1069fd64, 0x1069fc98, 0x1069fda0, 0x1069fd8c, 0x1069fc7c, 0x1069fcd8, 0x1069fd98, 0x1069fdb8, 0x1069fd04, 0x1069fcf8, 0x1069fa00, 0x1069fd6c, 0x1069fd10, 0x1069fdf8, 0x1069fd40, 0x1069fde8, 0x1069fc80 };
    int n = 0; std::string out;
    for (uint32_t g : lib) {
        const uint32_t o = vm_read32(g); if (o < 0x10000u) continue;
        const uint32_t vt = vm_read32(o), name = vm_read32(o + 0x14); if (vt < 0xa90000u || vt >= 0xb00000u) continue;
        if (only) { const std::string w = std::string(",") + only + ",", q = std::string(",") + (name > 0x10000u ? (const char*)(vm_base + name) : "Person") + ","; if (w.find(q) == std::string::npos) continue; }
        if (name > 0x10000u) { std::string t = std::string("return type(rawget(_G,'") + (const char*)(vm_base + name) + "'))"; if (pshome_lua_run(c, env, t.c_str(), &out) && out != "nil") continue; }
        gcall_opd(c, vm_read32(vt + 8), o, env); n++; if (names) { if (!names->empty()) *names += ","; *names += std::string("'") + (name > 0x10000u ? (const char*)(vm_base + name) : "Person") + "'"; }
    }
    return n;
}

/* Triangle asks for the console's own writing screen, which a PC does not have. Home then waits for it for good, and
 * until it comes the quick chat (L1) and the moves (R1) stay shut. So: take the question back the way Home does it
 * itself, and say so; ours is the bar to type in. */
bool pshome_chat_asked(ppu_context* c)
{
    static int n; const uint32_t m = vm_read32(0x106360D4u), q = vm_read32(0x104FFDA0u); if (m < 0x10000u || q < 0x10000u) return false;
    if (vm_read8(m + 0x11) != 1 || vm_read32(m) != 0xFFFFFFFFu || vm_read8(q + 1) != 1) { n = 0; return false; }
    if (++n < 4) return false; n = 0;
    vm_write8(q + 1, 0); gcall(c, func_0062C154, m); return true;
}

/* Say something in the chat: what the script command SendChatMessage does (0x34D60C), which worlds do not get. */
void pshome_chat_say(ppu_context* c, const char* text)
{
    const uint32_t a = BUF + 0x60, b = BUF + 0x70, tx = gstr(BUF + 0x800, text); vm_write32(a, 0); vm_write32(b, 0);
    gcall(c, func_0018B0E0, a, tx); gcall(c, func_0018B0E0, b, 0x10086670u);
    gcall(c, func_001D7E90, a, 0, b); gcall(c, func_0018B23C, b); gcall(c, func_0018B23C, a);
}

/* ---- test tool: PSHOME_LUA_FILE=path : "ENVMATCH\nscript" is run once whenever the file changes ---- */
#include <sys/stat.h>
void pshome_snd_flush(ppu_context* c);
void pshome_menu_tick(ppu_context* c, uint32_t env, const char* what);
static void test_file(ppu_context* c, uint32_t env, uint32_t kind)
{
    static const char* path = getenv("PSHOME_LUA_FILE"); if (!path) return;
    static long long seen = -1; static auto t0 = std::chrono::steady_clock::now();
    static std::string want, text, which; static bool pending = false, libs = false;
    const auto now = std::chrono::steady_clock::now();
    if (now - t0 > std::chrono::milliseconds(200)) {
        t0 = now; struct stat st;
        if (stat(path, &st)) return;
        const long long id = (long long)st.st_mtime * 1000003 + st.st_size + (long long)st.st_ino * 7919;
        if (id == seen) return; seen = id;
        FILE* f = fopen(path, "rb"); if (!f) return; std::string s; char b[4096]; size_t k; while ((k = fread(b, 1, sizeof b, f)) > 0) s.append(b, k); fclose(f);
        const size_t e = s.find('\n'); if (e == std::string::npos) return; want = s.substr(0, e); { const size_t q = want.find(" +"); libs = q != std::string::npos; which = libs ? want.substr(q + 2) : ""; if (libs) want.erase(q); } text = s.substr(e + 1); pending = true;
    }
    if (!pending) return;
    if (want != "*" && strtoul(want.c_str(), 0, 16) != env) return;
    pending = false; std::string out; if (libs) fprintf(stderr, "[lua] %d groepen erbij\n", pshome_lua_libs(c, env, which.empty() ? nullptr : which.c_str())); const bool ok = pshome_lua_run(c, env, text.c_str(), &out);
    fprintf(stderr, "[lua] env %X soort %u: %s: %s\n", env, kind, ok ? "goed" : "FOUT", out.c_str()); fflush(stderr);
}

extern "C" void pshome_lua_enter(void* vctx, uint32_t kind)
{
    ppu_context* c = (ppu_context*)vctx; static PPU_THREAD_LOCAL int depth; if (depth) return;
    const uint32_t env = (uint32_t)c->gpr[3]; if (env < 0x10000u) return;
    static const bool log = getenv("PSHOME_LUA_LOG") != nullptr;
    if (log) { static std::vector<uint64_t> had; const uint32_t nm = kind == 3 ? 0 : (uint32_t)c->gpr[4]; const uint64_t key = ((uint64_t)env << 32) | nm;
        bool h = false; for (uint64_t k : had) h |= k == key;
        if (!h && had.size() < 4000) { had.push_back(key); fprintf(stderr, "[lua] env %X L %X draad %llX soort %u naam %s\n", env, vm_read32(env + 0xC4), (unsigned long long)c->thread_id, kind, nm > 0x10000u ? (const char*)vm_base + nm : "?"); } }
    depth++; test_file(c, env, kind); pshome_snd_flush(c); if (kind == 1) { const uint32_t nm = (uint32_t)c->gpr[4]; pshome_menu_tick(c, env, nm > 0x10000u ? (const char*)vm_base + nm : nullptr); } depth--;
}

/* Person.SetBehavior asks "does this script's world know that move?"; 1 = yes. Our own scripts may use them all. */
extern "C" void pshome_lua_behave(void* vctx) { ppu_context* c = (ppu_context*)vctx; if (s_ours && !(c->gpr[3] & 0xD)) c->gpr[3] = 1; }

/* ---- the sound engine underneath (SCREAM): every loaded bank hangs in one list, every sound in it has a number ---- */
static const uint32_t SND_TOC = 0x00AFB668u, SND_ARGS = BUF - 0x200u;
static uint32_t snd_head(void) { return vm_read32(vm_read32(SND_TOC - 0x6F1Cu)); }
static bool snd_ok(uint32_t b) { return b > 0x10000u && b < 0xD0000000u && vm_read32(b) == 0x6B6C4253u; }
static bool snd_there(uint32_t bank) { int k = 0; for (uint32_t b = snd_head(); snd_ok(b) && k++ < 256; b = vm_read32(b + 0x30)) if (b == bank) return true; return false; }
std::vector<pshome_snd_name> pshome_snd_list(uint32_t bank)
{
    std::vector<pshome_snd_name> r; if (!snd_there(bank)) return r;
    const uint32_t n = vm_read32(bank + 0x14), t = vm_read32(bank + 0x38), tab = t > 0x10000u ? vm_read32(t + 8) : 0; if (n > 4096) return r;
    std::vector<char> named(n, 0);
    if (tab > 0x10000u) for (uint32_t i = 0; i < n; i++) {
        const char* s = (const char*)vm_base + tab + 0x14 + i * 0x28; const uint32_t ix = vm_read16(tab + 0x24 + i * 0x28); if (*s < 33 || *s > 126 || ix >= n) continue;
        named[ix] = 1; r.push_back({ std::string(s, strnlen(s, 16)), (int)ix });
    }
    for (uint32_t i = 0; i < n; i++) if (!named[i]) r.push_back({ "Geluid " + std::to_string(i + 1), (int)i });
    return r;
}
std::vector<pshome_snd_bank> pshome_snd_banks(void)
{
    std::vector<pshome_snd_bank> r; int k = 0;
    for (uint32_t b = snd_head(); snd_ok(b) && k++ < 256; b = vm_read32(b + 0x30)) { auto l = pshome_snd_list(b); r.push_back({ b, (int)vm_read32(b + 0x14), l.empty() || l[0].name.compare(0, 7, "Geluid ") == 0 ? "" : l[0].name }); }
    return r;
}
static std::vector<std::pair<uint32_t, int>> s_snd;
bool pshome_snd_play(uint32_t bank, int index) { if (!snd_there(bank)) return false; s_snd.push_back({ bank, index }); return true; }
void pshome_snd_flush(ppu_context* c)
{
    for (auto& s : s_snd) {
        if (!snd_there(s.first)) continue;
        memset(vm_base + SND_ARGS, 0, 0x100); vm_write32(SND_ARGS, 0x400u); vm_write32(SND_ARGS + 0x10, 0x6000001Fu); vm_write32(SND_ARGS + 0x4C, 0xC4u); vm_write32(SND_ARGS + 0xA4, s.first); vm_write16(SND_ARGS + 0xAC, (uint16_t)s.second);
        const uint64_t toc = c->gpr[2]; c->gpr[2] = SND_TOC; const uint64_t h = gcall(c, func_0046759C, SND_ARGS); c->gpr[2] = toc;
        if (getenv("PSHOME_LUA_LOG")) fprintf(stderr, "[snd] speel %X nummer %d -> %llX\n", s.first, s.second, (unsigned long long)h);
    }
    s_snd.clear();
}
