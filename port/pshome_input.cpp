/* pshome_input.cpp -- keyboard, mouse and settings.
 *
 * The renderer's window hands every message to wnd() first (g_vk_wnd_hook), on
 * the window's thread; the game's thread takes what came in once a frame with
 * in_read(). The mouse is read raw: what the hand does, without the pointer's
 * acceleration and without stopping at the edge of the screen.
 *
 * The settings live in data\instellingen.txt, one "naam=waarde" a line. Those
 * the program reads at its start from the environment (START-PSHome.bat) are put
 * there by cfg_boot(), so what was chosen in the game goes before the bat file. */
#include "pshome_input.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include "ppu_recomp.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static std::mutex g_mu; static InState g_s; static std::vector<InEvent> g_ev; static bool g_want_cap, g_seen = true, g_init;
static void ev(int key, bool down, bool again) { if (key <= 0 || key >= K_COUNT) return; if (!down && !g_s.down[key]) return; g_s.down[key] = down; if (g_ev.size() < 256) g_ev.push_back({ key, down, again, 0 }); }
static void all_up() { for (int k = 1; k < K_COUNT; k++) if (g_s.down[k]) ev(k, false, false); g_s.dx = g_s.dy = 0; }

#ifdef _WIN32
extern "C" int (*g_vk_wnd_hook)(void* hwnd, unsigned msg, uintptr_t wp, intptr_t lp, intptr_t* res);
static HWND g_wnd; static LONG g_ax, g_ay; static bool g_abs;
enum { MSG_CAP = WM_APP + 0x71 };
static void apply_cap(HWND h)               /* the window's thread */
{
    const bool on = g_want_cap && g_s.focus;
    if (on) { RECT r; GetClientRect(h, &r); MapWindowPoints(h, nullptr, (POINT*)&r, 2); ClipCursor(&r); SetCursorPos((r.left + r.right) / 2, (r.top + r.bottom) / 2); } else ClipCursor(nullptr);
    SetCursor(on || !g_seen ? nullptr : LoadCursor(nullptr, IDC_ARROW)); g_s.captured = on;
}
static int wnd(void* hw, unsigned msg, uintptr_t wp, intptr_t lp, intptr_t* res)
{
    HWND h = (HWND)hw; std::lock_guard<std::mutex> l(g_mu); *res = 0;
    if (!g_init) { g_init = true; g_wnd = h; RAWINPUTDEVICE d = { 1, 2, 0, h }; if (!RegisterRawInputDevices(&d, 1, sizeof d)) fprintf(stderr, "[input] no raw mouse (%lu)\n", GetLastError()); g_s.here = true; g_s.focus = GetForegroundWindow() == h; RECT r; if (GetClientRect(h, &r)) { g_s.cw = r.right; g_s.ch = r.bottom; } }
    switch (msg) {
    case WM_CLOSE: g_want_cap = false; apply_cap(h); cfg_flush(); return 0;
    case WM_SETFOCUS: g_s.focus = true; apply_cap(h); return 0;
    case WM_KILLFOCUS: g_s.focus = false; all_up(); apply_cap(h); return 0;
    case WM_SIZE: g_s.cw = LOWORD(lp); g_s.ch = HIWORD(lp); return 0;
    case WM_MOVE: case WM_EXITSIZEMOVE: if (g_s.captured) apply_cap(h); return 0;
    case MSG_CAP: apply_cap(h); return 1;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT && (g_s.captured || !g_seen)) { SetCursor(nullptr); *res = TRUE; return 1; } return 0;
    case WM_INPUT: {
        RAWINPUT r; UINT n = sizeof r; if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &r, &n, sizeof(RAWINPUTHEADER)) == (UINT)-1 || r.header.dwType != RIM_TYPEMOUSE) return 0;
        const RAWMOUSE& m = r.data.mouse; if (!g_s.focus) return 0;
        if (m.usFlags & MOUSE_MOVE_ABSOLUTE) { const LONG x = MulDiv(m.lLastX, GetSystemMetrics(SM_CXSCREEN), 65535), y = MulDiv(m.lLastY, GetSystemMetrics(SM_CYSCREEN), 65535); if (g_abs) { g_s.dx += x - g_ax; g_s.dy += y - g_ay; } g_abs = true; g_ax = x; g_ay = y; }
        else { g_s.dx += m.lLastX; g_s.dy += m.lLastY; }
        return 0; }
    case WM_MOUSEMOVE: g_s.mx = (short)LOWORD(lp); g_s.my = (short)HIWORD(lp); return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN: case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: case WM_XBUTTONUP: case WM_LBUTTONDBLCLK: {
        g_s.mx = (short)LOWORD(lp); g_s.my = (short)HIWORD(lp);
        const int k = msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK ? K_LMB : msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP ? K_RMB : msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP ? K_MMB : HIWORD(wp) == XBUTTON1 ? K_MB4 : K_MB5;
        const bool dn = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN || msg == WM_LBUTTONDBLCLK; ev(k, dn, false); if (dn) SetCapture(h); else ReleaseCapture(); return 0; }
    case WM_MOUSEWHEEL: { static int acc; acc += (short)HIWORD(wp); while (acc >= 120) { acc -= 120; ev(K_WUP, true, false); ev(K_WUP, false, false); } while (acc <= -120) { acc += 120; ev(K_WDOWN, true, false); ev(K_WDOWN, false, false); } return 1; }
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP: {
        const int k = (int)(lp >> 16 & 0x7F) | (lp & (1 << 24) ? 0x80 : 0); const bool dn = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        if (wp == VK_PROCESSKEY) return 0;
        ev(k, dn, dn && (lp & (1 << 30)));
        if (msg == WM_KEYDOWN && wp == VK_ESCAPE) return 1;                           /* the menu's: it no longer closes the game */
        if ((msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) && (wp == VK_MENU || wp == VK_F10)) return 1;     /* no window menu */
        return 0; }
    case WM_CHAR: if (wp >= 32 && wp != 127) { static wchar_t hi; uint32_t c = (uint32_t)wp; (void)hi; if (!IsWindowUnicode(h) && c >= 128) { char b = (char)c; wchar_t w = 0; if (MultiByteToWideChar(CP_ACP, 0, &b, 1, &w, 1) == 1) c = w; } if (g_ev.size() < 256) g_ev.push_back({ 0, true, false, c }); } return 1;
    case WM_SYSCHAR: return 1;
    }
    return 0;
}
static void hook() { static bool done; if (!done) { done = true; g_vk_wnd_hook = wnd; } }
static void poke() { if (g_wnd) PostMessageA(g_wnd, MSG_CAP, 0, 0); }
std::string in_key_name(int k)
{
    static const char* const m[] = { "Linkermuisknop", "Rechtermuisknop", "Middelste muisknop", "Muisknop 4", "Muisknop 5", "Muiswiel omhoog", "Muiswiel omlaag" };
    if (k <= 0) return "-"; if (k >= 256) return m[k - 256]; if (k == K_UP) return "Pijl omhoog"; if (k == K_DOWN) return "Pijl omlaag"; if (k == K_LEFT) return "Pijl links"; if (k == K_RIGHT) return "Pijl rechts"; if (k == K_SPACE) return "Spatie"; if (k == K_ENTER) return "Enter"; if (k == K_ESC) return "Esc";
    wchar_t w[64]; char b[200]; const int n = GetKeyNameTextW((LONG)((k & 0x7F) << 16 | (k & 0x80 ? 1 << 24 : 0)), w, 64); if (n <= 0) return "Toets " + std::to_string(k);
    const int z = WideCharToMultiByte(CP_UTF8, 0, w, n, b, sizeof b, nullptr, nullptr); return std::string(b, z > 0 ? z : 0);
}
void in_quit() { if (g_wnd) PostMessageA(g_wnd, WM_CLOSE, 0, 0); }
#else
/* Linux: a test door. PSHOME_IN_FILE: lines "key N 0|1", "tap N", "move dx dy", "at x y", "text abc", "size w h"; read and emptied. */
static void hook() {}
static void poke() { g_s.captured = g_want_cap && g_s.focus; }
static void test_file()
{
    static const char* p = getenv("PSHOME_IN_FILE"); if (!p) return; g_s.here = true; g_s.focus = true; if (!g_s.cw) { g_s.cw = 1280; g_s.ch = 720; }
    FILE* f = fopen(p, "r"); if (!f) return; char b[256]; std::vector<std::string> l; while (fgets(b, sizeof b, f)) l.push_back(b); fclose(f); if (l.empty()) return; f = fopen(p, "w"); if (f) fclose(f);
    for (auto& s : l) { int a = 0, c = 0; char t[200];
        if (sscanf(s.c_str(), "key %i %d", &a, &c) == 2) ev(a, c != 0, false); else if (sscanf(s.c_str(), "tap %i", &a) == 1) { ev(a, true, false); g_ev.push_back({ -a, false, false, 0 }); }
        else if (sscanf(s.c_str(), "move %d %d", &a, &c) == 2) { g_s.dx += a; g_s.dy += c; } else if (sscanf(s.c_str(), "at %d %d", &a, &c) == 2) { g_s.mx = a; g_s.my = c; } else if (sscanf(s.c_str(), "size %d %d", &a, &c) == 2) { g_s.cw = a; g_s.ch = c; }
        else if (sscanf(s.c_str(), "text %199[^\n]", t) == 1) for (char* q = t; *q; q++) g_ev.push_back({ 0, true, false, (uint8_t)*q }); }
}
std::string in_key_name(int k)
{
    static const std::map<int, const char*> n = { { 1, "Esc" }, { 0x0E, "Backspace" }, { 0x0F, "Tab" }, { 0x10, "A" }, { 0x11, "Z" }, { 0x12, "E" }, { 0x13, "R" }, { 0x14, "T" }, { 0x1C, "Enter" }, { 0x1D, "Ctrl" }, { 0x1E, "Q" }, { 0x1F, "S" }, { 0x20, "D" }, { 0x21, "F" }, { 0x22, "G" }, { 0x2A, "Shift" }, { 0x2D, "X" }, { 0x2E, "C" }, { 0x2F, "V" }, { 0x39, "Spatie" }, { 0x3B, "F1" }, { 0x3D, "F3" }, { 0xC8, "Pijl omhoog" }, { 0xCB, "Pijl links" }, { 0xCD, "Pijl rechts" }, { 0xD0, "Pijl omlaag" }, { 256, "Linkermuisknop" }, { 257, "Rechtermuisknop" }, { 261, "Muiswiel omhoog" }, { 262, "Muiswiel omlaag" } };
    if (k <= 0) return "-"; auto i = n.find(k); return i == n.end() ? "Toets " + std::to_string(k) : i->second;
}
void in_quit() { raise(15); }
#endif

void in_read(InState* s, std::vector<InEvent>* e)
{
    hook(); std::lock_guard<std::mutex> l(g_mu);
#ifndef _WIN32
    static std::vector<int> up; for (int k : up) ev(k, false, false); up.clear(); test_file(); for (size_t i = 0; i < g_ev.size();) if (g_ev[i].key < 0) { up.push_back(-g_ev[i].key); g_ev.erase(g_ev.begin() + i); } else i++;
#endif
    *s = g_s; e->swap(g_ev); g_ev.clear(); g_s.dx = g_s.dy = 0;
}
void in_capture(bool on) { { std::lock_guard<std::mutex> l(g_mu); if (g_want_cap == on) return; g_want_cap = on; } poke(); }
void in_pointer(bool seen) { { std::lock_guard<std::mutex> l(g_mu); if (g_seen == seen) return; g_seen = seen; } poke(); }

/* ---- the game's own keyboard ------------------------------------------------------------
 * Home reads raw codes and asks cellKbCnvRawCode what each one means on the
 * keyboard's layout. Windows knows that better: the character that was typed is
 * remembered with the code it goes under, whatever the layout. */
struct Kb { bool up = false; uint32_t mode = 0, code = 0; std::vector<uint16_t> q; uint16_t as[256] = { 0 }; uint32_t mkey = 0; int at = 0; } B;
static std::mutex g_kmu;
static void kb_push(uint16_t raw) { if (B.q.size() < 120) B.q.push_back(raw); }
void kb_char(uint32_t ch)
{
    if (ch > 0xFFFF) return; std::lock_guard<std::mutex> l(g_kmu); int r = -1;
    if (ch >= 'a' && ch <= 'z') r = 4 + ch - 'a'; else if (ch >= 'A' && ch <= 'Z') r = 4 + ch - 'A'; else if (ch >= '1' && ch <= '9') r = 0x1E + ch - '1'; else if (ch == '0') r = 0x27; else if (ch == ' ') r = 0x2C;
    else r = 0x2D + (B.at++ % 11);                     /* - = [ ] \ ; ' ` , . / : eleven places that take turns */
    if (ch >= 'A' && ch <= 'Z') B.mkey |= 2; else B.mkey &= ~2u;
    B.as[r] = (uint16_t)ch; kb_push((uint16_t)r);
}
void kb_key(int k, bool shift, bool ctrl)
{
    static const std::map<int, int> m = { { K_ENTER, 0x28 }, { K_ESC, 0x29 }, { K_BACK, 0x2A }, { K_TAB, 0x2B }, { K_HOME, 0x4A }, { K_PGUP, 0x4B }, { K_DEL, 0x4C }, { K_END, 0x4D }, { K_PGDN, 0x4E }, { K_RIGHT, 0x4F }, { K_LEFT, 0x50 }, { K_DOWN, 0x51 }, { K_UP, 0x52 } };
    auto i = m.find(k); if (i == m.end()) return; std::lock_guard<std::mutex> l(g_kmu); B.mkey = (shift ? 2u : 0u) | (ctrl ? 1u : 0u); B.as[i->second] = k == K_ENTER ? '\n' : k == K_BACK ? '\b' : k == K_TAB ? '\t' : 0; kb_push((uint16_t)i->second);
}
static uint16_t kb_mean(uint16_t raw) { const uint16_t a = raw < 256 ? B.as[raw] : 0; return a ? a : (uint16_t)(raw | 0x8000); }
static const uint32_t KB_UNINIT = 0x80121004u, KB_PARAM = 0x80121002u, KB_NODEV = 0x80121007u;
#define R(n) ((uint32_t)c->gpr[n])
#define RET(v) do { c->gpr[3] = (uint64_t)(int64_t)(int32_t)(v); return; } while (0)
static bool kb_log() { static const bool on = getenv("PSHOME_LUA_LOG") != nullptr; return on; }
static void h_Init(ppu_context* c) { std::lock_guard<std::mutex> l(g_kmu); B.up = true; B.mode = B.code = 0; fprintf(stderr, "[kb] Init %u\n", R(3)); RET(0); }
static void h_End(ppu_context* c) { std::lock_guard<std::mutex> l(g_kmu); B.up = false; RET(0); }
static void h_Mode(ppu_context* c) { if (R(3)) RET(KB_NODEV); B.mode = R(4); if (kb_log()) fprintf(stderr, "[kb] leeswijze %u\n", R(4)); RET(0); }
static void h_Code(ppu_context* c) { if (R(3)) RET(KB_NODEV); B.code = R(4); if (kb_log()) fprintf(stderr, "[kb] codes %u\n", R(4)); RET(0); }
static void h_Clear(ppu_context* c) { std::lock_guard<std::mutex> l(g_kmu); if (R(3)) RET(KB_NODEV); B.q.clear(); RET(0); }
static void h_Info(ppu_context* c) { const uint32_t p = R(3); if (!B.up) RET(KB_UNINIT); if (!p) RET(KB_PARAM); memset(vm_base + p, 0, 12 + 127); vm_write32(p, 127); vm_write32(p + 4, 1); vm_write8(p + 12, 1); RET(0); }
static void h_Conf(ppu_context* c) { const uint32_t p = R(4); if (R(3)) RET(KB_NODEV); if (p) { vm_write32(p, 0); vm_write32(p + 4, B.mode); vm_write32(p + 8, B.code); } RET(0); }
static void h_Cnv(ppu_context* c) { const uint16_t raw = (uint16_t)R(6); std::lock_guard<std::mutex> l(g_kmu); c->gpr[3] = raw & 0x8000 ? raw : kb_mean(raw); if (kb_log()) fprintf(stderr, "[kb] %X is %X\n", raw, (unsigned)c->gpr[3]); }
static void h_Read(ppu_context* c)
{
    const uint32_t p = R(4); std::lock_guard<std::mutex> l(g_kmu); if (!B.up) RET(KB_UNINIT); if (!p) RET(KB_PARAM); if (R(3)) RET(KB_NODEV);
    static int release; vm_write32(p, 0); vm_write32(p + 4, B.mkey); uint32_t n = 0;
    if (!B.q.empty() && !release) { const uint16_t r = B.q.front(); B.q.erase(B.q.begin()); vm_write16(p + 12, B.code ? kb_mean(r) : r); n = 1; release = 1; if (kb_log()) fprintf(stderr, "[kb] gelezen %X\n", r); }
    else if (release) { release = 0; vm_write16(p + 12, 0); n = 1; }          /* and let go of: Home holds on to a key until a report without it */
    vm_write32(p + 8, n); RET(0);
}
/* cellKey2CharGetChar(handle, {led, mkey, keycode}, &chars, &count, &done): where Home gets what it writes in the chat */
static void h_Char(ppu_context* c)
{
    const uint32_t h = R(3), d = R(4); const uint16_t raw = vm_read16(d + 8); std::lock_guard<std::mutex> l(g_kmu); if (!raw) RET(0x80121301u);
    const uint16_t a = raw < 256 ? B.as[raw] : 0, ch = a >= 32 ? a : 0, at = 0x10; vm_write16(h + at, ch); vm_write16(h + at + 2, 0);
    vm_write32(R(5), h + at); vm_write32(R(6), ch ? 1 : 0); vm_write8(R(7), ch ? 1 : 0); if (kb_log()) fprintf(stderr, "[kb] teken %X -> %X\n", raw, ch); RET(0);
}
extern "C" void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));
void pshome_kb_register()
{
    ps3_hle_register_ctx(0x56776C0Du, "cellKey2CharGetChar", h_Char);
    ps3_hle_register_ctx(0x433F6EC0u, "cellKbInit", h_Init); ps3_hle_register_ctx(0xBFCE3285u, "cellKbEnd", h_End); ps3_hle_register_ctx(0xFF0A21B7u, "cellKbRead", h_Read); ps3_hle_register_ctx(0xDEEFDFA7u, "cellKbSetReadMode", h_Mode);
    ps3_hle_register_ctx(0xA5F85E4Du, "cellKbSetCodeType", h_Code); ps3_hle_register_ctx(0x2073B7F6u, "cellKbClearBuf", h_Clear); ps3_hle_register_ctx(0x2F1774D5u, "cellKbGetInfo", h_Info); ps3_hle_register_ctx(0x1F71ECBEu, "cellKbGetConfiguration", h_Conf); ps3_hle_register_ctx(0x4AB1FA77u, "cellKbCnvRawCode", h_Cnv);
}

/* ---- settings ------------------------------------------------------------------------------ */
Cfg g_cfg; static bool g_known;
const char* const ACT_NAME[A_COUNT] = { "Vooruit", "Achteruit", "Naar links", "Naar rechts", "Wandelen (ingedrukt houden)", "Kruisje: kiezen, gebruiken", "Rondje: terug", "Vierkantje", "Driehoekje", "L1", "R1", "L2", "R2", "L3: chatvenster", "R3", "START: het menu van Home", "SELECT", "Pijl omhoog", "Pijl omlaag", "Pijl links", "Pijl rechts", "Chatten", "Instellingen", "Mod menu", "Vrije camera", "Rennen (ingedrukt houden)" };
static const char* const ACT_KEY[A_COUNT] = { "vooruit", "achteruit", "links", "rechts", "wandelen", "kruisje", "rondje", "vierkant", "driehoek", "l1", "r1", "l2", "r2", "l3", "r3", "start", "select", "pijl_op", "pijl_neer", "pijl_links", "pijl_rechts", "chat", "instellingen", "modmenu", "freecam", "rennen" };
static int key_m()                             /* M stands somewhere else on an AZERTY keyboard */
{
#ifdef _WIN32
    const int k = (int)MapVirtualKeyA('M', MAPVK_VK_TO_VSC); return k > 0 && k < 128 ? k : 0x32;
#else
    return 0x32;
#endif
}
void cfg_default_keys(Cfg& c)
{
    static const int d[A_COUNT][3] = { { 0x11 }, { 0x1F }, { 0x1E }, { 0x20 }, { K_ALT }, { K_LMB, K_SPACE, K_ENTER }, { K_RMB, K_BACK }, { 0x21 }, { 0x13 }, { 0x10 }, { 0x12 }, { K_CTRL }, { 0x2D }, { 0x2E }, { 0x2F }, { K_TAB, 0 }, { 0x22 }, { K_UP, K_WUP }, { K_DOWN, K_WDOWN }, { K_LEFT }, { K_RIGHT }, { 0x14 }, { K_ESC }, { K_F1 }, { K_F3 }, { K_SHIFT } };
    memcpy(c.keys, d, sizeof d); c.keys[A_START][1] = key_m();
}
static std::string cfg_path() { if (const char* e = getenv("PSHOME_SETTINGS")) return e; const char* h = getenv("PS3_HDD0_ROOT"); return std::string(h ? h : ".") + "/../instellingen.txt"; }
struct Field { const char* n; int* i; float* f; };
static std::vector<Field> fields()
{
    Cfg& c = g_cfg; std::vector<Field> v = { { "volledig_scherm", &c.fullscreen, 0 }, { "resolutie", &c.res, 0 }, { "automatisch", &c.autoq, 0 }, { "extra_scherp", &c.extra, 0 }, { "max_fps", &c.fps, 0 }, { "gladde_randen", &c.aa, 0 }, { "frame_generation", &c.fg, 0 }, { "scherpte", &c.sharpen, 0 }, { "vloeren", &c.aniso, 0 }, { "fps_tonen", &c.showfps, 0 }, { "beeldhoek", 0, &c.fov },
        { "shaders", &c.fx, 0 }, { "helderheid", 0, &c.bright }, { "contrast", 0, &c.contrast }, { "kleur", 0, &c.sat }, { "volume", &c.volume, 0 }, { "stil_op_achtergrond", &c.mute_back, 0 }, { "muis", &c.mouse, 0 }, { "muis_omkeren", &c.invy, 0 }, { "controller_omkeren", &c.pad_invy, 0 }, { "altijd_rennen", &c.run, 0 }, { "muis_gevoeligheid", 0, &c.sens }, { "downloaden", &c.download, 0 }, { "taal", &c.lang, 0 } };
    static const char* const p[8] = { "licht_schaduw", "licht_weerkaatst", "licht_gloed", "licht_stralen", "licht_kleur", "licht_detail", "licht_glans", "licht_figuren" }; for (int k = 0; k < 8; k++) v.push_back({ p[k], 0, &c.fxp[k] });
    return v;
}
static void put(const char* n, const std::string& v)
{
#ifdef _WIN32
    _putenv_s(n, v.c_str()); SetEnvironmentVariableA(n, v.c_str());
#else
    setenv(n, v.c_str(), 1);
#endif
}
static std::string fl(float x) { char b[32]; snprintf(b, sizeof b, "%.3f", x); for (char* p = b; *p; p++) if (*p == ',') *p = '.'; return b; }
static float rd(const std::string& s) { std::istringstream i(s); i.imbue(std::locale::classic()); float f = 0; i >> f; return f; }
static int ei(const char* n, int d) { const char* e = getenv(n); return e && *e ? atoi(e) : d; }
bool cfg_known() { return g_known; }
void cfg_boot()
{
    static bool done; if (done) return; done = true; hook();
    Cfg& c = g_cfg; cfg_default_keys(c);
    /* as the bat file has it */
    { const char* e = getenv("PS3RECOMP_VK_SCALE"); const float k = e ? rd(e) : 1; c.res = k <= 0 ? 0 : (int)(k * 720 + 0.5f); } c.autoq = ei("PS3RECOMP_VK_SCALE_AUTO", 0); { const char* e = getenv("PS3RECOMP_VK_SUPER"); c.extra = e && rd(e) > 1; } { const char* e = getenv("PS3RECOMP_VK_FPS_CAP"); c.fps = e && !strcmp(e, "auto") ? -1 : e ? atoi(e) : 0; }
    { const char* e = getenv("PS3RECOMP_VK_FSR"); c.aa = e && *e && *e != '0' ? 2 : ei("PS3RECOMP_VK_SMAA", 1) ? 1 : 0; } { const char* e = getenv("PS3RECOMP_VK_FG"); c.fg = !e || !*e || !strcmp(e, "auto") ? -1 : atoi(e) != 0; }
    c.sharpen = ei("PS3RECOMP_VK_SHARPEN", 35); c.aniso = ei("PS3RECOMP_VK_ANISO", 16); c.fullscreen = ei("PS3RECOMP_FULLSCREEN", 0); c.fx = ei("PS3RECOMP_VK_FX", 1); c.download = ei("PSHOME_DOWNLOAD", 1); if (const char* e = getenv("PSHOME_NAME")) c.name = e;
    std::ifstream f(cfg_path()); std::string l; auto fs = fields(); bool old = false, lang = false, sprint = false;
    while (std::getline(f, l)) {
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back(); const size_t q = l.find('='); if (l.empty() || l[0] == '#' || q == std::string::npos) continue; const std::string k = l.substr(0, q), v = l.substr(q + 1); g_known = true;
        for (auto& x : fs) if (k == x.n) { if (x.i) *x.i = atoi(v.c_str()); else *x.f = rd(v); }
        if (k == "taal") lang = true; if (k.compare(0, 6, "toets_") == 0) old = true; if (k == "toets_rennen") sprint = true;
        if (k == "naam" && !v.empty()) c.name = v;
        if (k.compare(0, 6, "toets_") == 0) for (int a = 0; a < A_COUNT; a++) if (k.compare(6, std::string::npos, ACT_KEY[a]) == 0) { int z[3] = { 0, 0, 0 }; sscanf(v.c_str(), "%d,%d,%d", &z[0], &z[1], &z[2]); for (int i = 0; i < 3; i++) c.keys[a][i] = z[i] > 0 && z[i] < K_COUNT ? z[i] : 0; }
    }
    if (old && !sprint) {                      /* up to 0.1.0 Shift was for walking slowly; everywhere else it is for running */
        for (int& q : c.keys[A_SPRINT]) q = 0; if (c.keys[A_WALK][0] == K_SHIFT) { c.keys[A_WALK][0] = K_ALT; c.keys[A_SPRINT][0] = K_SHIFT; } else { bool used = false; for (auto& a : c.keys) for (int q : a) used |= q == K_SHIFT; if (!used) c.keys[A_SPRINT][0] = K_SHIFT; }
        bool used = c.keys[A_CHAT][0] != 0; for (auto& a : c.keys) for (int q : a) used |= q == 0x14; if (!used) c.keys[A_CHAT][0] = 0x14; }
    if (old && !lang) {                        /* a file of version 25 or older: Dutch, and M did not open Home's menu yet */
        c.lang = 1; bool used = false; for (auto& a : c.keys) for (int q : a) used |= q == key_m(); if (!used && c.keys[A_START][0] && !c.keys[A_START][1]) c.keys[A_START][1] = key_m(); }
    auto lim = [](auto& v, auto a, auto b) { if (!(v >= a)) v = a; if (v > b) v = b; };
    lim(c.res, 0, 2160); lim(c.sharpen, 0, 100); lim(c.fx, 0, 2); lim(c.aa, 0, 2); lim(c.fg, -1, 1); lim(c.fps, -1, 360); if (c.fps > 0 && c.fps < 30) c.fps = 30; lim(c.volume, 0, 100); lim(c.lang, 0, 2); lim(c.fov, 0.7f, 1.6f); lim(c.bright, 0.5f, 1.5f); lim(c.contrast, 0.5f, 1.5f); lim(c.sat, 0.0f, 2.0f); lim(c.sens, 0.1f, 5.0f); for (float& x : c.fxp) lim(x, 0.0f, 2.0f);
    if (!c.keys[A_MENU][0]) c.keys[A_MENU][0] = K_ESC;
    if (!g_known) return;
    put("PS3RECOMP_VK_SCALE", c.res ? fl(c.res / 720.0f) : "0"); put("PS3RECOMP_VK_SCALE_AUTO", c.autoq ? "1" : "0"); put("PS3RECOMP_VK_SUPER", c.extra ? "1.33" : "1"); put("PS3RECOMP_VK_FPS_CAP", c.fps < 0 ? "auto" : std::to_string(c.fps));
    { const char* e = getenv("PS3RECOMP_VK_FSR"); if (!(e && !strcmp(e, "taa") && c.aa == 2)) put("PS3RECOMP_VK_FSR", c.aa == 2 ? "1" : "0"); } put("PS3RECOMP_VK_SMAA", c.aa ? "1" : "0"); put("PS3RECOMP_VK_FG", c.fg < 0 ? "auto" : std::to_string(c.fg));
    put("PS3RECOMP_VK_SHARPEN", std::to_string(c.sharpen)); put("PS3RECOMP_VK_ANISO", std::to_string(c.aniso)); put("PS3RECOMP_FULLSCREEN", c.fullscreen ? "1" : "0"); put("PS3RECOMP_VK_FX", std::to_string(c.fx)); put("PSHOME_DOWNLOAD", c.download ? "1" : "0"); if (!c.name.empty()) put("PSHOME_NAME", c.name);
}
void cfg_save()
{
    const std::string p = cfg_path(), t = p + ".nieuw"; { std::ofstream f(t); if (!f) return; f << "# PlayStation Home: Unbound. Het instellingenmenu in het spel (Esc) schrijft dit bestand. Weggooien = alles weer standaard.\n";
        for (auto& x : fields()) { f << x.n << '='; if (x.i) f << *x.i; else f << fl(*x.f); f << '\n'; } f << "naam=" << g_cfg.name << '\n'; for (int a = 0; a < A_COUNT; a++) f << "toets_" << ACT_KEY[a] << '=' << g_cfg.keys[a][0] << ',' << g_cfg.keys[a][1] << ',' << g_cfg.keys[a][2] << '\n'; if (!f.flush()) return; }
#ifdef _WIN32
    MoveFileExA(t.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING);
#else
    rename(t.c_str(), p.c_str());
#endif
    g_known = true;
}
