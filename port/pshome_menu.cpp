/* pshome_menu.cpp -- the MrBrentSke mod menu.
 *
 * Opens like an old PlayStation cheat: hold L2 and R2 together and press up,
 * down, left, right. While it is open the buttons belong to the menu. What it
 * does goes two ways: through the game's own script commands (pshome_lua.cpp:
 * the player, dances, the camera, sounds) and through the renderer (rsx_mod.h:
 * objects, filters, lines, textures). Everything here runs on the game's main
 * thread: input in the pad hook, scripts in pshome_menu_tick(). */
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "ppu_recomp.h"
#include "pshome_lua.h"
#include "pshome_input.h"
#include "../ps3recomp/libs/video/rsx_mod.h"
#include "stb/stb_truetype.h"

extern "C" void (*g_cellpad_filter)(uint16_t* button);
#ifdef _WIN32
static double now_s() { static const auto t0 = std::chrono::steady_clock::now(); return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); }
#else
extern "C" uint64_t host_monotonic_ns(void);
static double now_s() { static const uint64_t t0 = host_monotonic_ns(); return (host_monotonic_ns() - t0) * 1e-9; }      /* the game's clock: also while filming (pshome_film.cpp) */
#endif

/* ---- drawing the panel ------------------------------------------------------------- */
struct Font { std::vector<uint8_t> data; stbtt_fontinfo info; bool ok = false; };
struct Glyph { int w, h, x, y; float adv; std::vector<uint8_t> a; };
static Font g_font[2];
static void fonts()
{
    static bool done; if (done) return; done = true;
    const std::string win = std::string(getenv("WINDIR") ? getenv("WINDIR") : "C:/Windows") + "/Fonts/";
    const std::vector<std::string> c[2] = { { win + "segoeui.ttf", win + "arial.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf" },
                                            { win + "segoeuib.ttf", win + "arialbd.ttf", win + "segoeui.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf" } };
    for (int i = 0; i < 2; i++) for (auto& p : c[i]) {
        FILE* f = fopen(p.c_str(), "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET); g_font[i].data.resize(n > 0 ? n : 0);
        const bool rd = n > 0 && fread(g_font[i].data.data(), 1, n, f) == (size_t)n; fclose(f);
        if (rd && stbtt_InitFont(&g_font[i].info, g_font[i].data.data(), stbtt_GetFontOffsetForIndex(g_font[i].data.data(), 0))) { g_font[i].ok = true; break; }
    }
}
static const Glyph& glyph(int bold, int px, int cp)
{
    static std::map<uint64_t, Glyph> cache; const uint64_t k = (uint64_t)bold << 60 | (uint64_t)px << 32 | (uint32_t)cp;
    auto it = cache.find(k); if (it != cache.end()) return it->second;
    Glyph g{}; const Font& f = g_font[bold];
    if (f.ok) { const float s = stbtt_ScaleForMappingEmToPixels(&f.info, (float)px); int adv, lsb; stbtt_GetCodepointHMetrics(&f.info, cp, &adv, &lsb); g.adv = adv * s;
        uint8_t* b = stbtt_GetCodepointBitmap(&f.info, s, s, cp, &g.w, &g.h, &g.x, &g.y); if (b) { g.a.assign(b, b + (size_t)g.w * g.h); stbtt_FreeBitmap(b, nullptr); } }
    return cache[k] = std::move(g);
}
static int utf8(const char*& p) { const uint8_t c = (uint8_t)*p++; if (c < 0x80) return c; int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1, v = c & (0x3F >> n); while (n-- && *p) v = v << 6 | ((uint8_t)*p++ & 0x3F); return v; }
struct Canvas {
    int w = 0, h = 0; std::vector<uint32_t> px;
    void reset(int W, int H) { w = W; h = H; px.assign((size_t)W * H, 0); }
    void put(int x, int y, uint32_t rgb, float a)           /* rgb = 0xRRGGBB, over what is there (straight alpha) */
    {
        if (x < 0 || y < 0 || x >= w || y >= h || a <= 0) return; if (a > 1) a = 1;
        uint32_t& d = px[(size_t)y * w + x]; const float da = (d >> 24) / 255.0f, oa = a + da * (1 - a); if (oa <= 0) return;
        auto mix = [&](int sc, int dc) { return (uint32_t)((sc * a + dc * da * (1 - a)) / oa + 0.5f); };
        d = mix(rgb >> 16 & 255, d & 255) | mix(rgb >> 8 & 255, d >> 8 & 255) << 8 | mix(rgb & 255, d >> 16 & 255) << 16 | (uint32_t)(oa * 255 + 0.5f) << 24;
    }
    void box(float x, float y, float W, float H, float r, uint32_t c0, uint32_t c1, float a, bool across = false)     /* rounded, c0 to c1 */
    {
        for (int j = (int)y; j < y + H; j++) for (int i = (int)x; i < x + W; i++) {
            const float cx = std::max(x + r - (i + 0.5f), (i + 0.5f) - (x + W - r)), cy = std::max(y + r - (j + 0.5f), (j + 0.5f) - (y + H - r));
            float k = 1; if (cx > 0 && cy > 0) k = std::min(1.0f, std::max(0.0f, r - std::sqrt(cx * cx + cy * cy) + 0.5f));
            const float t = across ? (i - x) / W : (j - y) / H; uint32_t c = 0;
            for (int s = 0; s < 24; s += 8) c |= (uint32_t)((c0 >> s & 255) + ((int)(c1 >> s & 255) - (int)(c0 >> s & 255)) * t) << s;
            put(i, j, c, a * k);
        }
    }
    void ring(float x, float y, float r, float th, uint32_t c) { for (int j = (int)(y - r - 2); j <= y + r + 2; j++) for (int i = (int)(x - r - 2); i <= x + r + 2; i++) { const float d = std::fabs(std::hypot(i + 0.5f - x, j + 0.5f - y) - r); put(i, j, c, std::min(1.0f, std::max(0.0f, th * 0.5f - d + 0.5f))); } }
    void line(float x0, float y0, float x1, float y1, float th, uint32_t c)
    { const float L = std::hypot(x1 - x0, y1 - y0); for (int j = (int)(std::min(y0, y1) - th - 1); j <= std::max(y0, y1) + th + 1; j++) for (int i = (int)(std::min(x0, x1) - th - 1); i <= std::max(x0, x1) + th + 1; i++) {
        float t = L > 0 ? ((i + 0.5f - x0) * (x1 - x0) + (j + 0.5f - y0) * (y1 - y0)) / (L * L) : 0; t = std::min(1.0f, std::max(0.0f, t)); const float d = std::hypot(i + 0.5f - x0 - t * (x1 - x0), j + 0.5f - y0 - t * (y1 - y0)); put(i, j, c, std::min(1.0f, std::max(0.0f, th * 0.5f - d + 0.5f))); } }
    float width(const std::string& s0, int px, int bold) { const std::string s = tr(s0); float x = 0; for (const char* p = s.c_str(); *p;) x += glyph(bold, px, utf8(p)).adv; return x; }
    float text(float x, float base, const std::string& s0, int px, int bold, uint32_t c, float a = 1, float room = 1e9f)
    {
        const std::string s = tr(s0);
        const float x0 = x;
        for (const char* p = s.c_str(); *p;) { const int cp = utf8(p); const Glyph& g = glyph(bold, px, cp);
            if (x + g.adv - x0 > room) { const Glyph& d = glyph(bold, px, '.'); for (int k = 0; k < 2; k++) { for (int j = 0; j < d.h; j++) for (int i = 0; i < d.w; i++) put((int)(x + 0.5f) + d.x + i, (int)base + d.y + j, c, a * d.a[(size_t)j * d.w + i] / 255.0f); x += d.adv; } break; }
            for (int j = 0; j < g.h; j++) for (int i = 0; i < g.w; i++) put((int)(x + 0.5f) + g.x + i, (int)base + g.y + j, c, a * g.a[(size_t)j * g.w + i] / 255.0f);
            x += g.adv; }
        return x;
    }
};

/* ---- the game's camera -------------------------------------------------------------------
 * The one camera every world is drawn with stands at *0x10357CC0. Just before its
 * matrices are made (func_00062280) it passes through here, whatever the world and
 * its scripts do. A script's own camera only worked in worlds whose scripts may have
 * one: in Winter Wonderland the free camera did nothing. */
struct GameCam { bool ok = false; double t = -10; float pos[3] = { 0, 0, 0 }, fwd[3] = { 0, 0, 1 }, fovy = 0.87f; } C;     /* as the game wants it */
struct CamWish { bool on = false; double pos[3] = { 0, 0, 0 }; float yaw = 0, pitch = 0, fov = 0; } W;     /* as we want it; fov in degrees up and down, 0 = the game's */
float g_pshome_fov = 1;       /* the player's own wish: times wider */
static float rf(uint32_t a) { const uint32_t v = vm_read32(a); float f; memcpy(&f, &v, 4); return f; }
static void wf(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); vm_write32(a, v); }
const float* pshome_film_camera(); bool pshome_film_side();
extern "C" void pshome_camera_set(uint32_t xf)
{
    const uint32_t mgr = vm_read32(0x10357CC0u); if (mgr < 0x10000u || xf != mgr + 0x50u) return;
    static float mine, was; float f = rf(mgr + 0x18); if (mine != 0 && f == mine) f = was;                  /* the game leaves it as it was */
    for (int i = 0; i < 3; i++) { C.pos[i] = rf(xf + 0x30 + i * 4); C.fwd[i] = -rf(xf + 0x20 + i * 4); } C.fovy = f; C.ok = true; C.t = now_s();
    if (const float* v = pshome_film_camera()) { for (int i = 0; i < 3; i++) W.pos[i] = v[i]; W.yaw = v[3]; W.pitch = v[4]; W.fov = v[5]; W.on = true; }
    if (W.on) {
        const float cp = std::cos(W.pitch), F[3] = { std::sin(W.yaw) * cp, std::sin(W.pitch), std::cos(W.yaw) * cp }, R[3] = { -std::cos(W.yaw), 0, std::sin(W.yaw) }, U[3] = { R[1] * F[2] - R[2] * F[1], R[2] * F[0] - R[0] * F[2], R[0] * F[1] - R[1] * F[0] };
        const bool side = pshome_film_side();
        for (int i = 0; i < 3; i++) { wf(xf + i * 4, side ? -U[i] : R[i]); wf(xf + 0x10 + i * 4, side ? R[i] : U[i]); wf(xf + 0x20 + i * 4, -F[i]); wf(xf + 0x30 + i * 4, (float)W.pos[i]); }
    }
    float g = f; if (W.on && W.fov > 0) g = W.fov * 0.0174533f; else if (g_pshome_fov != 1 && f > 0.1f) g = 2 * std::atan(std::tan(f * 0.5f) * g_pshome_fov);
    if (g != f || mine != 0) { mine = g != f ? g : 0; was = f; wf(mgr + 0x18, g); const float c = 1 / std::tan(g * 0.5f), a = rf(mgr + 0x1C); if (a > 0.1f) { wf(mgr + 0xD0, c / a); wf(mgr + 0xE4, c); } }
}

/* ---- what is on ------------------------------------------------------------------------ */
struct State {
    float size = 1, walk = 1; bool noclip = false, invisible = false; float flyspeed = 5;
    bool freecam = false; float camspeed = 5, fov = 0; bool shot = false;
    float sat = 1, con = 0; int spin = 0, party = 0;
    double np[3] = { 0, 0, 0 }; float nyaw = 0; bool np_ok = false;              /* where no clip puts the player */
    double cp[3] = { 0, 0, 0 }; float yaw = 0, pitch = 0; bool cp_ok = false;    /* the free camera */
    std::string dance; float fat = 0;
} S;
struct Seen { bool ok = false; float pos[3] = { 0, 0, 0 }; std::string world, err; double t = -10; bool ground = true; } P;       /* what the game last said */
static std::vector<std::string> g_todo;                       /* script lines for the game, in order */
static void lua(const std::string& s) { g_todo.push_back(s); }
static std::string num(double v) { char b[48]; snprintf(b, sizeof b, "%.5f", v); for (char* p = b; *p; p++) if (*p == ',') *p = '.'; return b; }

/* ---- the menu ---------------------------------------------------------------------------- */
enum Mode { CLOSED, MENU, PLACE, MODELS, TEXTURES, SETTINGS };
struct Item {
    std::string name; std::function<std::string()> value; std::function<void(int)> change; std::function<void()> go; bool page = false, head = false;
    std::function<void()> hover;
    std::string help; std::function<bool()> sw; std::function<float()> frac; std::function<void(float)> setfrac;      /* the settings menu: a line of help, a switch, a slider */
};
typedef std::function<std::vector<Item>()> Build;
struct Page { std::string title; Build build; int at = 0, top = 0; bool live = false; };
static Mode g_mode = CLOSED; static std::vector<Page> g_pages; static std::vector<Item> g_items; static bool g_dirty = true, g_rebuild = true; static std::string g_note; static double g_note_t = -10;
static uint32_t g_sel, g_place_id; static bool g_place_new; static rsx_mod_xf g_place_old; static std::vector<rsx_mod_obj> g_objs; static float g_rep;
static Canvas g_cv;

static void note(const std::string& s) { g_note = s; g_note_t = now_s(); g_dirty = true; }
static void open_page(const std::string& t, Build b, bool live = false) { g_pages.push_back({ t, b, 0, 0, live }); g_rebuild = g_dirty = true; }
static std::string f1(double v, const char* unit = "") { char b[32]; snprintf(b, sizeof b, std::fabs(v) < 9.95 ? "%.2f" : "%.1f", v); std::string s = b; for (char& c : s) if (c == '.') c = ','; while (s.find(',') != std::string::npos && (s.back() == '0')) s.pop_back(); if (s.back() == ',') s.pop_back(); return s + unit; }
static const char* yes(bool b) { return b ? "aan" : "uit"; }

static Item sub(const std::string& n, const std::string& title, Build b, bool live = false) { Item i; i.name = n; i.page = true; i.go = [=] { open_page(title, b, live); }; return i; }
static Item act(const std::string& n, std::function<void()> f) { Item i; i.name = n; i.go = f; return i; }
static Item flag(const std::string& n, std::function<bool()> get, std::function<void(bool)> set) { Item i; i.name = n; i.value = [=] { return std::string(yes(get())); }; i.go = [=] { set(!get()); }; i.change = [=](int d) { set(d > 0); }; return i; }
static Item num_item(const std::string& n, float* v, float lo, float hi, bool ratio, float step, std::function<void()> after, const char* unit = "", float normal = 1)
{
    Item i; i.name = n; i.value = [=] { return f1(*v, unit); };
    i.change = [=](int d) { const float k = g_rep > 1.2f ? 2.0f : 1.0f; float x = ratio ? *v * std::pow(1.0f + step, d * k) : *v + d * step * k; if (ratio && std::fabs(x - normal) < normal * step * 0.45f) x = normal; if (!ratio && std::fabs(x) < step * 0.3f) x = 0; *v = std::min(hi, std::max(lo, x)); if (after) after(); };
    i.go = [=] { *v = normal; if (after) after(); }; return i;
}
static Item title(const std::string& n) { Item i; i.name = n; i.head = true; return i; }

/* -- the player */
static void set_size() { lua("M.size(" + num(S.size) + ")"); }
static void set_walk() { lua(S.walk == 1 ? "M.speed(false)" : "M.speed(" + num(S.walk) + ")"); }
static void set_noclip(bool on) { S.noclip = on; S.np_ok = false; lua(on ? "M.noclip(true)" : "M.noclip(false)"); note(on ? "No clip: linker stick vliegt, L2 en R2 omlaag en omhoog" : "No clip uit"); }
static void set_body() { rsx_mod_ctl& c = g_rsx_mod; c.player_on = c.head != 1 || c.stretch[0] != 1 || c.stretch[1] != 1 || c.stretch[2] != 1 || c.turn[0] || c.turn[1] || c.turn[2] || S.spin || g_mode == PLACE || g_mode == MENU; }
static float g_spot[3]; static bool g_spot_ok; static std::string g_spot_world;
static std::vector<Item> page_player()
{
    return { num_item("Grootte", &S.size, 0.1f, 12, true, 0.1f, set_size, "×"), num_item("Wandelsnelheid", &S.walk, 0.25f, 12, true, 0.25f, set_walk, "×"),
        flag("No clip (vliegen, door muren)", [] { return S.noclip; }, set_noclip), num_item("Vliegsnelheid", &S.flyspeed, 1, 60, true, 0.25f, nullptr, " m/s", 5),
        flag("Onzichtbaar", [] { return S.invisible; }, [](bool b) { S.invisible = b; lua(b ? "M.visible(false)" : "M.visible(true)"); }),
        act("Plek onthouden", [] { if (!P.ok) { note("Dat gaat pas in een wereld"); return; } memcpy(g_spot, P.pos, 12); g_spot_ok = true; g_spot_world = P.world; note("Plek onthouden"); }),
        act("Naar de onthouden plek", [] { if (!g_spot_ok || g_spot_world != P.world) { note(g_spot_ok ? "Die plek ligt in een andere wereld" : "Er is nog geen plek onthouden"); return; } lua("M.goto_(" + num(g_spot[0]) + "," + num(g_spot[1]) + "," + num(g_spot[2]) + ")"); for (int i = 0; i < 3; i++) S.np[i] = g_spot[i]; }),
        act("Weer gewoon", [] { S.size = S.walk = 1; set_size(); set_walk(); if (S.noclip) set_noclip(false); if (S.invisible) { S.invisible = false; lua("M.visible(true)"); } note("Speler is weer gewoon"); }) };
}
/* -- silly things */
static void body(float head, float x, float y, float z, float roll) { rsx_mod_ctl& c = g_rsx_mod; c.head = head; c.stretch[0] = x; c.stretch[1] = y; c.stretch[2] = z; c.turn[2] = roll; c.turn[0] = c.turn[1] = 0; S.spin = 0; set_body(); }
static void do_dance(const std::string& n) { S.dance = n; lua(n.empty() ? "M.dance(false)" : "M.dance('" + n + "')"); }
static std::vector<Item> page_fun()
{
    rsx_mod_ctl& c = g_rsx_mod;
    return { act("Big head mode", [] { body(2.6f, 1, 1, 1, 0); note("Big head mode!"); }), act("Klein hoofdje", [] { body(0.45f, 1, 1, 1, 0); }), act("Papieren mannetje", [] { body(1, 1, 1, 0.04f, 0); }), act("Lange lat", [] { body(1, 0.7f, 1.9f, 0.7f, 0); }), act("Pannenkoek", [] { body(1, 2.2f, 0.28f, 2.2f, 0); }), act("Ondersteboven", [] { body(1, 1, 1, 1, 180); }),
        flag("Tollen", [] { return S.spin != 0; }, [](bool b) { S.spin = b; if (!b) g_rsx_mod.turn[1] = 0; set_body(); }),
        flag("Discofeest", [] { return S.party != 0; }, [](bool b) { S.party = b; g_rsx_mod.filter = b ? 14 : 0; g_rsx_mod.strength = b ? 0.55f : 1; do_dance(b ? "danceDisco" : ""); }),
        flag("Ook bij andere mensen", [] { return g_rsx_mod.everyone != 0; }, [](bool b) { g_rsx_mod.everyone = b; }),
        title("Zelf instellen"), num_item("Hoofd", &c.head, 0.1f, 6, true, 0.1f, set_body, "×"), num_item("Breedte", &c.stretch[0], 0.05f, 6, true, 0.1f, set_body, "×"), num_item("Hoogte", &c.stretch[1], 0.05f, 6, true, 0.1f, set_body, "×"), num_item("Dikte", &c.stretch[2], 0.03f, 6, true, 0.1f, set_body, "×"),
        act("Weer gewoon", [] { body(1, 1, 1, 1, 0); g_rsx_mod.everyone = 0; if (S.party) { S.party = 0; g_rsx_mod.filter = 0; g_rsx_mod.strength = 1; do_dance(""); } note("Alles weer gewoon"); }) };
}
/* -- dances and moves */
static const char* const DANCE[][2] = { { "Disco", "danceDisco" }, { "Robot", "danceRobot" }, { "Salsa", "danceSalsa" }, { "Rave", "danceRave" }, { "Rock-'n-roll", "danceRocknRoll" }, { "Rock", "danceRock" }, { "Ska", "danceSka" }, { "Running man", "danceRunning" }, { "Cabbage patch", "danceCabbage" }, { "Body popping", "danceBodyPop" }, { "Rustig", "danceCasual" } };
static const char* const POSE[][2] = { { "Stoere kerel", "toughGuy" }, { "Held", "hero" }, { "Gangster", "gangsta" }, { "Bodybuilder", "bodyBuild" }, { "Sterke man", "strongMan" }, { "Vechthouding", "fight" }, { "In de houding", "attention" }, { "Nonchalant", "casual" }, { "Op de grond zitten", "sitOnFloorCross" }, { "Hurken", "sitOnFloorSquat" }, { "Knielen", "sitOnFloorKnee" } };
static const char* const MOVE[][2] = { { "Zwaaien", "wave" }, { "Buigen", "bow" }, { "Salueren", "salute" }, { "Kushandje", "blowKiss" }, { "Applaus", "applaud" }, { "Juichen", "cheer" }, { "Lachen", "laugh" }, { "Giechelen", "giggle" }, { "Verlegen", "shy" }, { "Draaien", "spin" }, { "Poseren", "pose" }, { "Vingerpistolen", "guns" }, { "Duim omlaag", "thumbsDown" }, { "Boos", "shakeFists" }, { "Boe roepen", "boo" }, { "Schouders ophalen", "shrug" }, { "Geeuwen", "yawn" }, { "Ja", "agree" }, { "Nee", "disagree" }, { "Wijzen", "point" }, { "Kom hier", "beckon" }, { "Munt opgooien", "CoinToss" } };
static std::vector<Item> page_dance()
{
    std::vector<Item> r; r.push_back(act("Stoppen", [] { do_dance(""); })); r.push_back(title("Dansen"));
    for (auto& d : DANCE) { const std::string n = d[1]; Item i = act(d[0], [=] { do_dance(n); }); i.value = [=] { return std::string(S.dance == n ? "●" : ""); }; r.push_back(i); }
    r.push_back(title("Houdingen")); for (auto& d : POSE) { const std::string n = d[1]; Item i = act(d[0], [=] { do_dance(n); }); i.value = [=] { return std::string(S.dance == n ? "●" : ""); }; r.push_back(i); }
    r.push_back(title("Bewegingen")); for (auto& d : MOVE) { const std::string n = d[1]; r.push_back(act(d[0], [=] { if (!S.dance.empty()) do_dance(""); lua("M.act('" + n + "')"); })); }
    return r;
}
/* -- camera */
static bool cam_here() { return C.ok && now_s() - C.t < 1.5; }
static void set_freecam(bool on)
{
    S.freecam = on; S.cp_ok = false;
    if (on) { if (!cam_here()) { S.freecam = false; note("Dat gaat pas in een wereld"); return; }
              for (int i = 0; i < 3; i++) S.cp[i] = C.pos[i]; S.yaw = std::atan2(C.fwd[0], C.fwd[2]); S.pitch = std::asin(std::min(1.0f, std::max(-1.0f, C.fwd[1]))); S.cp_ok = true; note("Vrije camera: doe het menu toe en vlieg rond"); }
    else note("Vrije camera uit");
}
static std::vector<Item> page_camera()
{
    return { flag("Vrije camera", [] { return S.freecam; }, set_freecam), num_item("Snelheid", &S.camspeed, 0.5f, 80, true, 0.25f, nullptr, " m/s", 5),
        num_item("Beeldhoek", &S.fov, 0, 140, false, 5, nullptr, "°", 0),
        act("Camera naar de speler", [] { if (!S.freecam || !P.ok) { note("Zet eerst de vrije camera aan"); return; } S.cp[0] = P.pos[0] - std::sin(S.yaw) * 3; S.cp[1] = P.pos[1] + 1.6; S.cp[2] = P.pos[2] - std::cos(S.yaw) * 3; S.pitch = -0.1f; }),
        act("Speler naar de camera", [] { if (!S.freecam) { note("Zet eerst de vrije camera aan"); return; } lua("M.goto_(" + num(S.cp[0] + std::sin(S.yaw) * 2) + "," + num(S.cp[1] - 1.5) + "," + num(S.cp[2] + std::cos(S.yaw) * 2) + ")"); for (int i = 0; i < 3; i++) S.np[i] = S.cp[i] - (i == 1 ? 1.5 : 0); }) };
}
/* -- the picture */
static const char* const FILTER[] = { "geen", "Zwart-wit", "Oude foto", "Zomer", "Winter", "Neon", "Nachtkijker", "Warmtecamera", "Stripverhaal", "Groen schermpje", "Grote pixels", "Oude televisie", "Negatief", "Videoband", "Regenboog", "Onder water", "Droom", "Film noir", "Lichtlijnen", "Potlood", "Rood alarm", "Zonsondergang", "Draaikolk", "Spiegel", "Popart" };
static const int NFILTER = (int)(sizeof FILTER / sizeof FILTER[0]);
static std::vector<Item> page_filters()
{
    std::vector<Item> r; for (int k = 0; k < NFILTER; k++) { Item i = act(k ? FILTER[k] : "Geen filter", [=] { g_rsx_mod.filter = k; S.party = 0; }); i.value = [=] { return std::string(g_rsx_mod.filter == k ? "●" : ""); }; i.hover = [=] { g_rsx_mod.filter = k; }; r.push_back(i); }
    return r;
}
static const char* const FXN[] = { "uit", "mooi", "extra" };
static std::vector<Item> page_light()
{
    Item m = act("Moderne shaders", [] { rsx_fx_preset((g_rsx_fx.on + 1) % 3); if (g_rsx_fx.on && !rsx_fx_works()) note("Dit werkt alleen met FSR 3.1 (F8)"); });
    m.value = [] { return std::string(FXN[g_rsx_fx.on % 3]); }; m.change = [](int d) { rsx_fx_preset((g_rsx_fx.on + d + 3) % 3); };
    const auto part = [](const char* n, float* v) { return num_item(n, v, 0, 2, false, 0.1f, [] { if (!g_rsx_fx.on) g_rsx_fx.on = 1; }, "", 0); };
    return { m, flag("Vergelijken (links = zonder)", [] { return g_rsx_fx.compare != 0; }, [](bool b) { g_rsx_fx.compare = b; }),
        part("Schaduw in hoeken", &g_rsx_fx.shade), part("Weerkaatst licht", &g_rsx_fx.bounce), part("Gloed rond lampen", &g_rsx_fx.glow), part("Lichtstralen", &g_rsx_fx.rays),
        part("Rijkere kleuren", &g_rsx_fx.colour), part("Diepte en detail", &g_rsx_fx.clarity), part("Glanzende vloer (binnen)", &g_rsx_fx.shine), part("Licht op figuren", &g_rsx_fx.figure) };
}
static std::vector<Item> page_picture()
{
    Item lt = sub("Moderne shaders", "Moderne shaders", page_light); lt.value = [] { return std::string(FXN[g_rsx_fx.on % 3]); };
    Item f = sub("Filter kiezen", "Filters", page_filters); f.value = [] { return std::string(FILTER[g_rsx_mod.filter % NFILTER]); };
    f.change = [](int d) { g_rsx_mod.filter = (g_rsx_mod.filter + d + NFILTER) % NFILTER; };
    return { lt, f, num_item("Sterkte van de filter", &g_rsx_mod.strength, 0, 1, false, 0.1f, nullptr, "", 1), flag("Wireframe (draadmodel)", [] { return g_rsx_mod.wire != 0; }, [](bool b) { g_rsx_mod.wire = b; }), flag("Zonder texturen", [] { return g_rsx_mod.plain != 0; }, [](bool b) { g_rsx_mod.plain = b; }),
        num_item("Kleurkracht", &S.sat, 0, 4, false, 0.1f, [] { lua("M.param('Saturation'," + num(S.sat) + ")"); }, "×"), num_item("Contrast", &S.con, -1, 2, false, 0.1f, [] { lua("M.param('Contrast'," + num(S.con) + ")"); }, "", 0),
        act("Weer gewoon", [] { g_rsx_mod.filter = g_rsx_mod.wire = g_rsx_mod.plain = 0; g_rsx_mod.strength = 1; S.sat = 1; S.con = 0; S.party = 0; lua("M.param('Saturation',1)"); lua("M.param('Contrast',0)"); note("Beeld is weer gewoon"); }) };
}
/* -- objects */
static const rsx_mod_obj* obj(uint32_t id) { for (auto& o : g_objs) if (o.id == id) return &o; return nullptr; }
static void refresh_objs() { static std::vector<rsx_mod_obj> t(2304); const uint32_t n = rsx_mod_objects(t.data(), (uint32_t)t.size()); g_objs.assign(t.begin(), t.begin() + n); /* the player, then things, then pieces of the scenery itself; the nearest first */
    std::sort(g_objs.begin(), g_objs.end(), [](const rsx_mod_obj& a, const rsx_mod_obj& b) { auto r = [](const rsx_mod_obj& o) { return o.flags & RSX_MOD_F_PLAYER ? 0 : o.flags & RSX_MOD_F_COPY ? 1 : o.flags & RSX_MOD_F_LEVEL ? 3 : 2; }; const int x = r(a), y = r(b); return x != y ? x < y : a.dist < b.dist; }); }
static uint32_t still(uint32_t id, bool me) { if (me) for (auto& o : g_objs) if (o.flags & RSX_MOD_F_PLAYER) return o.id; return id; }      /* the player may have a new number since the list was made */
static std::string obj_name(const rsx_mod_obj& o) { const char* k = o.flags & RSX_MOD_F_PLAYER ? "Jij" : o.flags & RSX_MOD_F_COPY ? "Kopie" : o.flags & RSX_MOD_F_LEVEL ? "Decor" : o.flags & RSX_MOD_F_MOVES ? "Beweegt" : "Voorwerp"; return o.flags & RSX_MOD_F_PLAYER ? k : std::string(k) + " " + std::to_string(o.id); }
static std::string obj_info(const rsx_mod_obj& o) { return f1(std::max(o.size[0], o.size[2])) + " bij " + f1(o.size[1]) + " m, " + f1(o.dist) + " m ver"; }
static void place(uint32_t id, bool fresh) { g_place_id = id; g_place_new = fresh; rsx_mod_placed(id, &g_place_old); g_mode = PLACE; g_dirty = true; set_body(); }
static void copy_and_place(uint32_t id, bool to_player = false)
{
    const uint32_t c = rsx_mod_take(id, 1); if (!c) { note("Er staan al genoeg kopieën"); return; }
    rsx_mod_xf x; rsx_mod_placed(c, &x); const rsx_mod_obj* o = obj(id);
    if (o && to_player && P.ok) { float p[3], r[3], u[3], f[3], v; if (rsx_mod_camera(p, r, u, f, &v)) { const float d = 1.5f + std::max(o->size[0], o->size[2]) * 0.6f; const float a = 0.5f + o->size[0] * 0.5f; x.move[0] += P.pos[0] + f[0] * d + r[0] * a - o->pos[0]; x.move[1] += P.pos[1] - (o->pos[1] - o->size[1] * 0.5f); x.move[2] += P.pos[2] + f[2] * d + r[2] * a - o->pos[2]; } }
    else x.move[0] += o ? std::min(3.0f, o->size[0] * 0.6f + 0.3f) : 0.5f;
    if (getenv("PSHOME_LUA_LOG")) { float p[3], r[3], u[3], f[3], v; rsx_mod_camera(p, r, u, f, &v); fprintf(stderr, "[menu] kopie %u van %u op %.2f %.2f %.2f (%.2f groot, %d driehoeken), speler %.2f %.2f %.2f, camera %.2f %.2f %.2f kijkt %.2f %.2f %.2f, schuif %.2f %.2f %.2f\n", c, id, o ? o->pos[0] : 0, o ? o->pos[1] : 0, o ? o->pos[2] : 0, o ? o->size[0] : 0, o ? (int)o->tris : 0, P.pos[0], P.pos[1], P.pos[2], p[0], p[1], p[2], f[0], f[1], f[2], x.move[0], x.move[1], x.move[2]); }
    rsx_mod_place(c, &x); g_sel = c; place(c, true);
}
static std::vector<Item> page_object()
{
    const uint32_t id = g_sel; const rsx_mod_obj* o = obj(id); std::vector<Item> r;
    static float sc, yw, hg; rsx_mod_xf x; const int there = rsx_mod_placed(id, &x); if (!there) { memset(&x, 0, sizeof x); x.scale[0] = x.scale[1] = x.scale[2] = 1; }
    sc = x.scale[0]; yw = x.turn[1]; hg = x.move[1];
    auto put = [=] { rsx_mod_take(id, 0); rsx_mod_xf y; if (!rsx_mod_placed(id, &y)) return; y.scale[0] = y.scale[1] = y.scale[2] = sc; y.turn[1] = yw; y.move[1] = hg; rsx_mod_place(id, &y); };
    if (o) r.push_back(title(obj_info(*o) + ", " + std::to_string(o->tris) + " driehoeken"));
    r.push_back(act("Verplaatsen (decoreren)", [=] { if (!rsx_mod_take(id, 0)) { note("Er staan al genoeg voorwerpen klaar"); return; } place(id, false); }));
    r.push_back(act("Kopie maken en neerzetten", [=] { copy_and_place(id); }));
    r.push_back(num_item("Grootte", &sc, 0.02f, 40, true, 0.1f, put, "×")); r.push_back(num_item("Draaien", &yw, -360, 360, false, 15, put, "°", 0)); r.push_back(num_item("Hoogte", &hg, -50, 50, false, 0.1f, put, " m", 0));
    r.push_back(flag("Verbergen", [=] { rsx_mod_xf y; return rsx_mod_placed(id, &y) && y.hidden; }, [=](bool b) { rsx_mod_take(id, 0); rsx_mod_xf y; if (rsx_mod_placed(id, &y)) { y.hidden = b; rsx_mod_place(id, &y); } }));
    r.push_back(act(o && (o->flags & RSX_MOD_F_COPY) ? "Kopie weggooien" : "Terugzetten zoals het was", [=] { rsx_mod_drop(id); note("Gedaan"); if (g_pages.size() > 1) g_pages.pop_back(); g_rebuild = true; }));
    return r;
}
static std::vector<Item> object_list(bool only_mine)
{
    refresh_objs(); std::vector<Item> r; int n = 0;
    for (auto& o : g_objs) {
        if (only_mine ? !(o.flags & RSX_MOD_F_EDITED) : (o.flags & RSX_MOD_F_BEHIND)) continue;
        if (!only_mine && std::max(o.size[0], std::max(o.size[1], o.size[2])) > 25) continue;
        const uint32_t id = o.id; Item i; i.name = obj_name(o); const std::string inf = obj_info(o); i.value = [=] { return inf; }; i.page = true;
        i.hover = [=] { g_sel = id; }; const bool me = (o.flags & RSX_MOD_F_PLAYER) != 0; const std::string nm = i.name; i.go = [=] { g_sel = still(id, me); open_page(nm, page_object); }; r.push_back(i); if (++n >= 250) break;
    }
    if (r.empty()) r.push_back(title(only_mine ? "Je hebt nog niets neergezet of veranderd" : "Niets gevonden. Dit werkt pas in een wereld"));
    return r;
}
static uint32_t aimed()                       /* what is in the middle of the screen */
{
    refresh_objs(); uint32_t best = 0; float bs = 1e9f;
    for (auto& o : g_objs) { if ((o.flags & (RSX_MOD_F_BEHIND | RSX_MOD_F_PLAYER)) || std::max(o.size[0], std::max(o.size[1], o.size[2])) > 8) continue; const float w = o.box[2] - o.box[0], h = o.box[3] - o.box[1]; if (w <= 0 || h <= 0 || o.box[0] > 0.60f || o.box[2] < 0.40f || o.box[1] > 0.65f || o.box[3] < 0.35f || w * h > 0.9f) continue;
        const float cx = (o.box[0] + o.box[2]) * 0.5f - 0.5f, cy = (o.box[1] + o.box[3]) * 0.5f - 0.5f, off = (o.box[0] > 0.52f || o.box[2] < 0.48f || o.box[1] > 0.53f || o.box[3] < 0.47f) ? 1.0f : 0.0f, s = off + w * h * 2 + std::sqrt(cx * cx + cy * cy) * 2 + o.dist * 0.05f;      if (s < bs) { bs = s; best = o.id; } }
    return best;
}
static std::vector<Item> page_spawn()
{
    refresh_objs(); std::vector<Item> r; r.push_back(title("Kies iets uit deze wereld; het komt voor je te staan")); std::vector<uint64_t> had; int n = 0;
    for (auto& o : g_objs) { if (o.flags & (RSX_MOD_F_COPY)) continue; const float m = std::max(o.size[0], std::max(o.size[1], o.size[2])); if (m > 12 || m < 0.08f) continue; const uint64_t k = (uint64_t)o.tris << 20 | o.parts; if (std::find(had.begin(), had.end(), k) != had.end()) continue; had.push_back(k);
        const uint32_t id = o.id; Item i; i.name = o.flags & RSX_MOD_F_PLAYER ? "Standbeeld van jezelf" : obj_name(o); const std::string inf = f1(std::max(o.size[0], o.size[2])) + " bij " + f1(o.size[1]) + " m"; i.value = [=] { return inf; }; i.hover = [=] { g_sel = id; }; const bool me = (o.flags & RSX_MOD_F_PLAYER) != 0; i.go = [=] { copy_and_place(still(id, me), true); }; r.push_back(i); if (++n >= 200) break; }
    return r;
}
static std::vector<Item> page_objects()
{
    return { act("Aanwijzen wat in het midden staat", [] { const uint32_t id = aimed(); if (!id) { note("Er staat niets in het midden van het scherm"); return; } g_sel = id; open_page(obj(id) ? obj_name(*obj(id)) : "Voorwerp", page_object); }),
        sub("Lijst van alles in beeld", "Voorwerpen in beeld", [] { return object_list(false); }), sub("Iets nieuws neerzetten (spawner)", "Neerzetten", page_spawn), sub("Wat ik veranderd heb", "Mijn voorwerpen", [] { return object_list(true); }),
        act("Alles terugzetten", [] { rsx_mod_drop(0); note("Alle voorwerpen staan weer zoals ze stonden"); }) };
}
/* -- viewers */
static std::vector<rsx_mod_tex> g_tex; static int g_tex_at; static float g_tex_zoom = 1; static bool g_tex_solid; static float g_mv_yaw, g_mv_pitch, g_mv_dist; static double g_mv_c[3]; static std::vector<uint32_t> g_mv; static int g_mv_at; static bool g_mv_was_cam;
static void model_show(int k)
{
    if (g_mv.empty()) return; g_mv_at = (k % (int)g_mv.size() + (int)g_mv.size()) % (int)g_mv.size(); const rsx_mod_obj* o = obj(g_mv[g_mv_at]); if (!o) return;
    g_rsx_mod.only = o->id; for (int i = 0; i < 3; i++) g_mv_c[i] = o->pos[i]; g_mv_dist = std::max(0.35f, std::sqrt(o->size[0] * o->size[0] + o->size[1] * o->size[1] + o->size[2] * o->size[2]) * 1.15f); g_dirty = true;
}
static void models_open(uint32_t first)
{
    refresh_objs(); g_mv.clear(); std::vector<uint64_t> had; int at = 0;
    for (auto& o : g_objs) { const uint64_t k = (uint64_t)o.tris << 20 | o.parts; if (o.id != first && std::find(had.begin(), had.end(), k) != had.end()) continue; had.push_back(k); if (o.id == first) at = (int)g_mv.size(); g_mv.push_back(o.id); }
    if (g_mv.empty()) { note("Dat gaat pas in een wereld"); return; }
    g_mv_was_cam = S.freecam; g_mode = MODELS; g_mv_yaw = 0.6f; g_mv_pitch = -0.2f; model_show(at);
}
static void tex_open() { g_tex.resize(6000); g_tex.resize(rsx_mod_textures(g_tex.data(), (uint32_t)g_tex.size())); std::sort(g_tex.begin(), g_tex.end(), [](const rsx_mod_tex& a, const rsx_mod_tex& b) { const uint64_t x = (uint64_t)a.w * a.hgt, y = (uint64_t)b.w * b.hgt; return x != y ? x > y : a.h < b.h; }); if (g_tex.empty()) { note("Geen texturen gevonden"); return; } g_tex_at = std::min(g_tex_at, (int)g_tex.size() - 1); g_tex_zoom = 1; g_mode = TEXTURES; g_dirty = true; }
static std::vector<Item> page_bank(uint32_t b)
{
    std::vector<Item> r; for (auto& s : pshome_snd_list(b)) { const int k = s.index; r.push_back(act(s.name, [=] { if (!pshome_snd_play(b, k)) note("Dat geluid is er niet meer"); })); }
    if (r.empty()) r.push_back(title("Hier zitten geen geluiden in")); return r;
}
static std::vector<Item> page_sounds()
{
    std::vector<Item> r; int n = 0; for (auto& b : pshome_snd_banks()) { const uint32_t a = b.addr; const std::string t = "Pakket " + std::to_string(++n); Item i = sub(t + (b.hint.empty() ? "" : ": " + b.hint), t, [=] { return page_bank(a); }); const int c = b.count; i.value = [=] { return std::to_string(c) + " geluiden"; }; r.push_back(i); }
    if (r.empty()) r.push_back(title("Er zijn nog geen geluiden geladen")); return r;
}
static std::vector<Item> page_view()
{
    return { act("Modellen bekijken", [] { models_open(0); }), act("Texturen bekijken", tex_open), sub("Geluiden afspelen", "Geluiden", page_sounds) };
}
static void all_normal()
{
    body(1, 1, 1, 1, 0); rsx_mod_ctl& c = g_rsx_mod; c.everyone = c.filter = c.wire = c.plain = 0; c.strength = 1; c.only = 0; c.tex = 0; rsx_mod_drop(0);
    if (S.freecam) set_freecam(false); if (S.noclip) set_noclip(false); do_dance(""); S = State(); lua("M.reset()"); note("Alles is weer gewoon");
}
static void set_open();
static std::vector<Item> page_main()
{
    return { sub("Speler", "Speler", page_player), sub("Grappige dingen", "Grappige dingen", page_fun), sub("Dansen en bewegen", "Dansen en bewegen", page_dance), sub("Camera", "Camera", page_camera), sub("Beeld en filters", "Beeld en filters", page_picture),
        sub("Voorwerpen en decoreren", "Voorwerpen", page_objects), sub("Modellen, texturen, geluiden", "Bekijken en beluisteren", page_view), act("Instellingen", [] { set_open(); }), act("Alles weer gewoon", all_normal) };
}

/* ---- painting it ---------------------------------------------------------------------------- */
static double g_fps; static int g_frames; static double g_fps_t;
static void button_mark(Canvas& c, float x, float y, float r, char k)          /* x o s t */
{
    const float th = std::max(1.5f, r * 0.24f);
    if (k == 'o') c.ring(x, y, r * 0.78f, th, 0xFF6B6B); else if (k == 'x') { const float d = r * 0.62f; c.line(x - d, y - d, x + d, y + d, th, 0x8FB8FF); c.line(x - d, y + d, x + d, y - d, th, 0x8FB8FF); }
    else if (k == 's') { const float d = r * 0.68f; c.line(x - d, y - d, x + d, y - d, th, 0xF39AD8); c.line(x + d, y - d, x + d, y + d, th, 0xF39AD8); c.line(x + d, y + d, x - d, y + d, th, 0xF39AD8); c.line(x - d, y + d, x - d, y - d, th, 0xF39AD8); }
    else { const float d = r * 0.85f; c.line(x, y - d, x + d, y + d * 0.7f, th, 0x6FE3B4); c.line(x + d, y + d * 0.7f, x - d, y + d * 0.7f, th, 0x6FE3B4); c.line(x - d, y + d * 0.7f, x, y - d, th, 0x6FE3B4); }
}
static float hint(Canvas& c, float x, float y, float s, const std::string& t0)   /* "x kiezen|o terug" ; other first letters are written */
{
    const std::string t = tr(t0);
    size_t a = 0; while (a < t.size()) { size_t b = t.find('|', a); if (b == std::string::npos) b = t.size(); const std::string p = t.substr(a, b - a); a = b + 1; size_t q = 0;
        if (p.size() > 2 && p[1] == ' ' && strchr("xost", p[0])) { button_mark(c, x + 10 * s, y - 6 * s, 9 * s, p[0]); x += 25 * s; q = 2; }
        else if (const size_t e = p.find(' '); e != std::string::npos) { x = c.text(x, y, p.substr(0, e), (int)(17 * s), 1, 0xF2D35B) + 5 * s; q = e + 1; }
        x = c.text(x, y, p.substr(q), (int)(17 * s), 0, 0xC6CDE8) + 18 * s; }
    return x;
}
static void paint_bar(const std::string& head, const std::string& text, const std::string& keys)      /* one bar at the bottom */
{
    fonts(); uint32_t sw, sh; rsx_mod_screen(&sw, &sh); const float s = sh / 1080.0f; Canvas& c = g_cv; const int w = (int)std::min((float)sw - 60 * s, 1180 * s), h = (int)(104 * s); c.reset(w, h);
    c.box(0, 0, (float)w, (float)h, 16 * s, 0x10142B, 0x0A0D1E, 0.86f); c.box(0, 14 * s, 5 * s, h - 28 * s, 2 * s, 0x35A7FF, 0xB06CFF, 1);
    float x = c.text(24 * s, 42 * s, head, (int)(25 * s), 1, 0xFFFFFF) + 18 * s; c.text(x, 42 * s, now_s() - g_note_t < 5 ? g_note : text, (int)(20 * s), 0, 0xAEB8DC, 1, w - x - 20 * s); hint(c, 24 * s, 82 * s, s, keys);
    rsx_mod_panel(c.px.data(), (uint32_t)w, (uint32_t)h, (int)((sw - w) / 2), (int)(sh - h - 36 * s));
}
struct Hit; static void hit_clear(); static void hit_row(float x, float y, float w, float h, int i, bool arrows, float mid);
static void paint_settings(); static void paint_fps(); static bool kbm_bar();
static void paint()
{
    hit_clear();
    fonts(); uint32_t sw, sh; rsx_mod_screen(&sw, &sh); const float s = sh / 1080.0f; Canvas& c = g_cv; Page& pg = g_pages.back();
    const float W = 600 * s, row = 40 * s, top = 118 * s, foot = 62 * s; const int room = 17, n = (int)g_items.size(), shown = std::min(n, room);
    const int H = (int)(top + shown * row + foot + 12 * s); c.reset((int)W, H);
    c.box(0, 0, W, (float)H, 18 * s, 0x141935, 0x090C1C, 0.90f); c.box(0, 0, W, 70 * s, 18 * s, 0x1767D8, 0x8A3FE0, 0.96f, true); c.box(0, 40 * s, W, 30 * s, 0, 0x1767D8, 0x8A3FE0, 0.96f, true);
    c.text(22 * s, 47 * s, "MrBrentSke mod menu", (int)(30 * s), 1, 0xFFFFFF); { char b[32]; snprintf(b, sizeof b, "%.0f fps", g_fps); c.text(W - 22 * s - c.width(b, (int)(19 * s), 1), 45 * s, b, (int)(19 * s), 1, 0xE7E2FF); }
    c.text(22 * s, 102 * s, pg.title, (int)(22 * s), 1, 0x9FC4FF); if (!P.world.empty()) c.text(W - 22 * s - c.width(P.world, (int)(18 * s), 0), 102 * s, P.world, (int)(18 * s), 0, 0x7F8AB5);
    if (pg.at < pg.top) pg.top = pg.at; if (pg.at >= pg.top + room) pg.top = pg.at - room + 1; pg.top = std::max(0, std::min(pg.top, n - shown));
    for (int k = 0; k < shown; k++) {
        const int i = pg.top + k; const Item& it = g_items[i]; const float y = top + k * row; const bool on = i == pg.at && !it.head; if (!it.head) hit_row(42 * s + 10 * s, 54 * s + y, W - 20 * s, row, i, it.change && !it.page && it.value && it.value() != "aan" && it.value() != "uit", 42 * s + W - 150 * s);
        if (on) { c.box(10 * s, y + 1 * s, W - 20 * s, row - 2 * s, 9 * s, 0x2B63D9, 0x6B3FD0, 0.95f, true); }
        if (it.head) { c.text(22 * s, y + 27 * s, it.name, (int)(17 * s), 1, 0x7F9BE0, 1, W - 44 * s); continue; }
        float right = W - 24 * s;
        if (it.page && !it.value) { c.line(right - 9 * s, y + 13 * s, right - 2 * s, y + 20 * s, 2.4f * s, on ? 0xFFFFFF : 0x7F8AB5); c.line(right - 2 * s, y + 20 * s, right - 9 * s, y + 27 * s, 2.4f * s, on ? 0xFFFFFF : 0x7F8AB5); right -= 22 * s; }
        if (it.value) { const std::string v = it.value(); const int px = (int)(20 * s); const bool ar = on && it.change; const float vw = c.width(v, px, 1), a = ar ? 20 * s : 0; const bool lit = v == "aan" || v == "●";
            if (ar) { c.line(right - 9 * s, y + 13 * s, right - 2 * s, y + 20 * s, 2.4f * s, 0xFFFFFF); c.line(right - 2 * s, y + 20 * s, right - 9 * s, y + 27 * s, 2.4f * s, 0xFFFFFF); const float l = right - a - vw - 14 * s; c.line(l, y + 13 * s, l - 7 * s, y + 20 * s, 2.4f * s, 0xFFFFFF); c.line(l - 7 * s, y + 20 * s, l, y + 27 * s, 2.4f * s, 0xFFFFFF); }
            c.text(right - a - vw, y + 27 * s, v, px, 1, lit ? 0x6FF0A8 : on ? 0xFFFFFF : 0xAEB8DC); right -= vw + a * 2 + 16 * s; }
        c.text(24 * s, y + 27 * s, it.name, (int)(21 * s), on, on ? 0xFFFFFF : 0xE3E8FA, 1, right - 24 * s);
    }
    if (n > room) { const float bh = shown * row, k = bh * room / n; c.box(W - 7 * s, top + (bh - k) * pg.top / std::max(1, n - room), 4 * s, k, 2 * s, 0x5B78D8, 0x8A5FE0, 0.9f); }
    const float fy = H - 26 * s; if (now_s() - g_note_t < 6) c.text(22 * s, fy, g_note, (int)(18 * s), 1, 0xF2D35B, 1, W - 44 * s); else hint(c, 22 * s, fy, s * 0.95f, g_pages.size() > 1 ? "x kiezen|o terug|◄► veranderen" : "x kiezen|o sluiten|◄► veranderen");
    rsx_mod_panel(c.px.data(), (uint32_t)c.w, (uint32_t)c.h, (int)(42 * s), (int)(54 * s));
}
static void rebuild()
{
    g_rebuild = false; Page& pg = g_pages.back(); g_items = pg.build(); const int n = (int)g_items.size(); if (pg.at >= n) pg.at = n - 1; if (pg.at < 0) pg.at = 0;
    for (int k = 0; k < n && g_items[pg.at].head; k++) pg.at = (pg.at + 1) % n;
    if (!g_items[pg.at].head && g_items[pg.at].hover) g_items[pg.at].hover();
}
extern int g_pshome_splash, g_pshome_menu_up;
static void show()
{
    g_pshome_menu_up = g_mode != CLOSED; if (g_mode == CLOSED && g_pshome_splash) return;      /* while Home loads the logo lies there: two who both want the panel make it flicker */
    if (g_mode == CLOSED) { if (kbm_bar()) return; if (S.freecam && !S.shot) paint_bar("Vrije camera", "Snelheid " + f1(S.camspeed, " m/s"), "Sticks vliegen en kijken|L2 omlaag|R2 omhoog|◄► snelheid|s balk weg|o stoppen"); else if (g_cfg.showfps) paint_fps(); else rsx_mod_panel(nullptr, 0, 0, 0, 0); }
    else if (g_mode == SETTINGS) paint_settings();
    else if (g_mode == MENU) { if (g_rebuild) rebuild(); paint(); }
    else if (g_mode == PLACE) { rsx_mod_xf x; const int r = rsx_mod_placed(g_place_id, &x); paint_bar("Decoreren", r == 1 ? "Even wachten tot het in beeld is..." : "Grootte " + f1(x.scale[0], "×") + ", gedraaid " + f1(x.turn[1], "°"), "L-stick schuiven|L2 omlaag|R2 omhoog|◄► draaien|▲▼ grootte|x klaar|s nog een|t kantelen|o annuleren"); }
    else if (g_mode == MODELS) { const rsx_mod_obj* o = g_mv.empty() ? nullptr : obj(g_mv[g_mv_at]); paint_bar("Model " + std::to_string(g_mv_at + 1) + " van " + std::to_string(g_mv.size()), o ? obj_name(*o) + ", " + std::to_string(o->parts) + " delen, " + std::to_string(o->tris) + " driehoeken" : "", "◄► volgende|Sticks draaien en zoomen|s draadmodel|x neerzetten|o terug"); }
    else if (g_mode == TEXTURES) { const rsx_mod_tex& t = g_tex[g_tex_at]; paint_bar("Textuur " + std::to_string(g_tex_at + 1) + " van " + std::to_string(g_tex.size()), std::to_string(t.w) + " bij " + std::to_string(t.hgt) + " punten", "◄► volgende|L1/R1 tien verder|▲▼ zoomen|s doorzichtig aan of uit|o terug");
        uint32_t sw, sh; rsx_mod_screen(&sw, &sh); const float k = std::min(sw * 0.8f / t.w, sh * 0.76f / t.hgt) * g_tex_zoom; const int w = (int)(t.w * k), h = (int)(t.hgt * k); g_rsx_mod.tex_rect[0] = ((int)sw - w) / 2; g_rsx_mod.tex_rect[1] = (int)(sh * 0.44f) - h / 2; g_rsx_mod.tex_rect[2] = w; g_rsx_mod.tex_rect[3] = h; g_rsx_mod.tex = t.h; }
}

/* Where the picture is taken from: every frame, for pshome_camera_set. */
static void aim()
{
    W.on = false;
    if (g_mode == MODELS) { const float cp = std::cos(g_mv_pitch), F[3] = { std::sin(g_mv_yaw) * cp, std::sin(g_mv_pitch), std::cos(g_mv_yaw) * cp }; for (int i = 0; i < 3; i++) W.pos[i] = g_mv_c[i] - F[i] * g_mv_dist; W.yaw = g_mv_yaw; W.pitch = g_mv_pitch; W.fov = 0; W.on = true; return; }
    if (!S.freecam) return;
    static std::string world; if (P.ok && P.world != world) { const bool first = world.empty(); world = P.world; if (!first && cam_here()) { S.cp_ok = false; } }       /* another world: start again behind the player */
    static double t0; if (!S.cp_ok) { if (!t0) t0 = now_s(); if (now_s() - t0 > 1.5) { t0 = 0; set_freecam(true); } return; } t0 = 0;
    for (int i = 0; i < 3; i++) W.pos[i] = S.cp[i]; W.yaw = S.yaw; W.pitch = S.pitch; W.fov = S.fov; W.on = true;
}

/* ---- the controller --------------------------------------------------------------------------- */
enum { B_SELECT = 1, B_START = 8, B_UP = 0x10, B_RIGHT = 0x20, B_DOWN = 0x40, B_LEFT = 0x80, B_L2 = 0x100, B_R2 = 0x200, B_L1 = 0x400, B_R1 = 0x800, B_TRI = 0x1000, B_O = 0x2000, B_X = 0x4000, B_SQ = 0x8000 };
extern "C" volatile unsigned g_pshome_looks;
static uint16_t g_down; static float g_st[4]; static float g_l2, g_r2; static double g_last_in;
static double g_closed_t = -10;
static double g_home_t = -10;                  /* when a button of ours opens Home's own menu: START is pressed for it */
static void close_menu() { g_mode = CLOSED; g_closed_t = now_s(); g_rsx_mod.sel_on = 0; g_rsx_mod.list = 0; g_rsx_mod.only = 0; g_rsx_mod.tex = 0; set_body(); g_dirty = true; }
static void open_menu() { fonts(); if (g_pages.empty()) g_pages.push_back({ "Hoofdmenu", page_main, 0, 0, false }); g_mode = MENU; g_rsx_mod.list = 1; set_body(); g_rebuild = g_dirty = true; }
static void leave_models() { g_rsx_mod.only = 0; g_mode = MENU; g_rebuild = g_dirty = true; }
static void press(uint16_t b, bool again)
{
    g_dirty = true; const int dir = b & B_RIGHT ? 1 : b & B_LEFT ? -1 : 0, ver = b & B_DOWN ? 1 : b & B_UP ? -1 : 0;
    if (g_mode == MENU) {
        Page& pg = g_pages.back(); const int n = (int)g_items.size(); if (!n) return; Item it = g_items[std::min(pg.at, n - 1)];
        if (ver || (b & (B_L1 | B_R1))) { int step = ver ? ver : b & B_R1 ? 8 : -8, at = pg.at; if (ver) { for (int k = 0; k < n; k++) { at = (at + step + n) % n; if (!g_items[at].head) break; } if (again && ((ver > 0 && at < pg.at) || (ver < 0 && at > pg.at))) return; } else { at = std::max(0, std::min(n - 1, at + step)); while (at < n - 1 && g_items[at].head) at++; while (at > 0 && g_items[at].head) at--; } pg.at = at; if (g_items[at].hover) g_items[at].hover(); }
        else if (dir && it.change) { it.change(dir); }
        else if (again) return;
        else if ((b & B_X) && it.go) { it.go(); if (g_mode == MENU && g_pages.size() && !g_pages.back().live) g_rebuild = g_rebuild || !it.change; }
        else if (b & B_O) { if (g_pages.size() > 1) { g_pages.pop_back(); g_rsx_mod.sel_on = 0; g_sel = 0; g_rebuild = true; } else close_menu(); }
        return;
    }
    if (g_mode == TEXTURES) { const int n = (int)g_tex.size(); if (dir || (b & (B_L1 | B_R1))) g_tex_at = ((g_tex_at + (dir ? dir : b & B_R1 ? 10 : -10)) % n + n) % n; if (ver) g_tex_zoom = std::min(8.0f, std::max(0.2f, g_tex_zoom * (ver < 0 ? 1.15f : 0.87f))); if ((b & B_O) && !again) { g_rsx_mod.tex = 0; g_mode = MENU; g_rebuild = true; } return; }
    if (g_mode == MODELS) { if (dir) model_show(g_mv_at + dir); if (again) return; if (b & B_SQ) g_rsx_mod.wire ^= 1; if (b & B_X) { const uint32_t id = g_mv[g_mv_at]; leave_models(); copy_and_place(id, true); } if (b & B_O) leave_models(); return; }
    if (g_mode == PLACE) {
        rsx_mod_xf x; if (!rsx_mod_placed(g_place_id, &x)) { g_mode = MENU; g_rebuild = true; return; }
        if (dir) x.turn[1] += dir * (again ? 3.0f : 5.0f); if (ver) for (float& v : x.scale) v = std::min(60.0f, std::max(0.02f, v * (ver < 0 ? 1.05f : 1 / 1.05f)));
        if (!again && (b & B_TRI)) x.turn[0] = std::fmod(x.turn[0] + 90, 360.0f);
        rsx_mod_place(g_place_id, &x); if (again) return;
        if (b & B_X) { note("Staat er"); g_mode = MENU; g_rebuild = true; }
        if (b & B_SQ) { const uint32_t c = rsx_mod_take(g_place_id, 1); if (c) { x.move[0] += 0.5f; rsx_mod_place(c, &x); place(c, true); note("Nog een"); } }
        if (b & B_O) { if (g_place_new) rsx_mod_drop(g_place_id); else rsx_mod_place(g_place_id, &g_place_old); g_mode = MENU; g_rebuild = true; note("Geannuleerd"); if (g_place_new && g_pages.size() > 1 && g_pages.back().title != "Neerzetten") g_pages.resize(1 + (g_pages.size() > 1)); }
        return;
    }
    if (S.freecam) { if (dir) S.camspeed = std::min(80.0f, std::max(0.5f, S.camspeed * (dir > 0 ? 1.15f : 0.87f))); if (!again && (b & B_SQ)) S.shot = !S.shot; if (!again && (b & B_O) && now_s() - g_closed_t > 0.8) set_freecam(false); }
}
extern int g_pshome_splash;
#include "pshome_settings.inc"
static void hit_clear() { g_hit.clear(); }
static void hit_row(float x, float y, float w, float h, int i, bool arrows, float mid) { g_hit.push_back({ x, y, w, h, H_ROW, i }); if (arrows) { g_hit.push_back({ mid, y, (x + w - mid) / 2, h, H_LESS, i }); g_hit.push_back({ mid + (x + w - mid) / 2, y, (x + w - mid) / 2, h, H_MORE, i }); } }
static bool kbm_bar()
{
    if (g_typing) { std::string w = g_say; if (w.size() > 70) { size_t k = w.size() - 70; while (k < w.size() && (w[k] & 0xC0) == 0x80) k++; w = w.substr(k); } paint_bar("Chatten", w.empty() ? "Typ je bericht" : w + "_", "Enter versturen|Esc stoppen"); return true; }
    if (now_s() < g_in_home && !S.freecam) { paint_bar("Menu van Home", "Werelden, kleren en je appartement", "Pijltjes kiezen|Spatie openen|Rechtermuisknop terug"); return true; }
    if (S.freecam && !S.shot && g_kbm) { paint_bar("Vrije camera", "Snelheid " + f1(S.camspeed, " m/s"), "Muis kijken|" + in_key_name(g_cfg.keys[A_FWD][0]) + in_key_name(g_cfg.keys[A_LEFT][0]) + in_key_name(g_cfg.keys[A_BACK][0]) + in_key_name(g_cfg.keys[A_RIGHT][0]) + " vliegen|Spatie omhoog|Ctrl omlaag|Muiswiel snelheid|" + in_key_name(g_cfg.keys[A_FREECAM][0]) + " stoppen"); return true; }
    if (g_tip_t >= 0 && now_s() - g_tip_t < 14 && !S.freecam) { auto k = [](int a) { return in_key_name(g_cfg.keys[a][0]); }; paint_bar("Toetsenbord en muis", "", k(A_FWD) + k(A_LEFT) + k(A_BACK) + k(A_RIGHT) + " lopen|Spatie kiezen|" + k(A_START) + " menu van Home|" + k(A_CHAT) + " chatten|" + k(A_MENU) + " instellingen|" + k(A_MOD) + " mod menu"); return true; }
    return false;
}
static void fly(float dt)                     /* the sticks, while they are ours */
{
    float p[3], r[3], u[3], f[3], v; const bool cam = rsx_mod_camera(p, r, u, f, &v) != 0; const float up = g_r2 - g_l2;
    if (g_mode == PLACE) {
        rsx_mod_xf x; if (!cam || !rsx_mod_placed(g_place_id, &x)) return; const float l = std::hypot(f[0], f[2]); if (l < 1e-3f || (!g_st[0] && !g_st[1] && !up)) return;
        const rsx_mod_obj* o = obj(g_place_id); const float sp = std::min(12.0f, std::max(0.4f, (o ? o->dist : 4) * 0.45f)) * dt;
        x.move[0] += (r[0] * g_st[0] - f[0] / l * g_st[1]) * sp; x.move[2] += (r[2] * g_st[0] - f[2] / l * g_st[1]) * sp; x.move[1] += up * sp * 0.6f; rsx_mod_place(g_place_id, &x); return;
    }
    if (g_mode == MODELS) { g_mv_yaw += (g_st[0] + g_st[2]) * 2.2f * dt; g_mv_pitch = std::min(1.45f, std::max(-1.45f, g_mv_pitch - g_st[3] * 1.6f * dt)); g_mv_dist = std::max(0.1f, g_mv_dist * (1 + (g_st[1] + g_l2 - g_r2) * 1.2f * dt)); return; }
    if (S.freecam && S.cp_ok && g_mode == CLOSED) {
        S.yaw -= g_st[2] * 1.9f * dt; S.pitch = std::min(1.5f, std::max(-1.5f, S.pitch - g_st[3] * 1.5f * dt)); const float cp = std::cos(S.pitch), F[3] = { std::sin(S.yaw) * cp, std::sin(S.pitch), std::cos(S.yaw) * cp }, R[3] = { -std::cos(S.yaw), 0, std::sin(S.yaw) }, sp = S.camspeed * dt;
        for (int i = 0; i < 3; i++) S.cp[i] += (R[i] * g_st[0] - F[i] * g_st[1] + (i == 1 ? up : 0)) * sp; return;
    }
    if (S.noclip && S.np_ok && cam && g_mode == CLOSED) {
        const float l = std::hypot(f[0], f[2]); if (l < 1e-3f) return; const float mx = r[0] * g_st[0] - f[0] / l * g_st[1], mz = r[2] * g_st[0] - f[2] / l * g_st[1], sp = S.flyspeed * dt;
        S.np[0] += mx * sp; S.np[2] += mz * sp; S.np[1] += up * sp * 0.7f; if (std::hypot(mx, mz) > 0.1f) S.nyaw = std::atan2(mx, mz);
    }
}
static void pad_hook(uint16_t* bt)             /* button[2], [3]: the digital ones; [4..7]: right x, y, left x, y; [18], [19]: L2, R2 */
{
    { uint32_t w, h; rsx_mod_screen(&w, &h); if (!w || !h) return; }      /* the old renderer cannot show it */
    const double t = now_s(); static double tp; float dt = (float)std::min(0.1, t - tp); tp = t;
    if (g_cfg.pad_invy) bt[5] = (uint16_t)(255 - std::min<int>(255, bt[5]));
    settings_frame(t); kbm(bt, t, dt); sprint();
    const uint16_t d = (uint16_t)((bt[2] & 0xFF) | (bt[3] & 0xFF) << 8), hit = d & ~g_down; g_down = d;
    auto ax = [](int v) { const float x = (v - 127.5f) / 127.5f, a = std::fabs(x); return a < 0.18f ? 0.0f : (x < 0 ? -1.0f : 1.0f) * std::min(1.0f, (a - 0.18f) / 0.8f); };
    g_st[0] = ax(bt[6]); g_st[1] = ax(bt[7]); g_st[2] = ax(bt[4]); g_st[3] = ax(bt[5]); g_l2 = d & B_L2 ? 1.0f : 0.0f; g_r2 = d & B_R2 ? 1.0f : 0.0f;
    const bool both = (d & (B_L2 | B_R2)) == (B_L2 | B_R2); const uint16_t cross = B_UP | B_DOWN | B_LEFT | B_RIGHT; uint16_t take = 0; bool sticks_l = false, sticks_r = false;
    if (g_typing && (hit & (B_O | B_START))) { g_typing = false; g_dirty = true; take |= B_O | B_START; }
    /* the code */
    static int step; static const uint16_t code[4] = { B_UP, B_DOWN, B_LEFT, B_RIGHT }; bool opened = false;
    if (!both) step = 0;
    else { take |= cross | B_L2 | B_R2; if (hit & cross) { if ((hit & cross) == code[step]) step++; else step = (hit & cross) == code[0] ? 1 : 0; if (step == 4) { step = 0; opened = true; if (g_mode == SETTINGS) set_close(); else if (g_mode == CLOSED) open_menu(); else { if (g_mode == MODELS) leave_models(); close_menu(); } } } }
    if (t > g_home_t + 0.25 && t < g_home_t + 0.40 && g_mode == CLOSED) { bt[2] |= B_START; }
    static uint16_t swallow; swallow &= d;                  /* held since the menu took them: not for the game until let go */
    if (!opened && (d & (B_SELECT | B_START)) == (B_SELECT | B_START) && (hit & (B_SELECT | B_START)) && (g_mode == CLOSED || g_mode == MENU)) { opened = true; take |= B_SELECT | B_START; set_open(); }
    const bool ours = g_mode != CLOSED, cam = S.freecam && g_mode == CLOSED;
    if (!opened && !both && (ours || cam)) {
        static double t0, tr; if (hit) { t0 = t; g_rep = 0; (g_mode == SETTINGS ? set_press : press)(hit, false); } else if (const uint16_t h = d & (cross | B_L1 | B_R1)) { g_rep = (float)(t - t0); if (g_rep > 0.38f && t - tr > (g_rep > 1.6f ? 0.025 : 0.065)) { tr = t; (g_mode == SETTINGS ? set_press : press)(h, true); } }
    }
    fly(dt); aim();
    if (g_mode != CLOSED || (S.freecam && g_mode == CLOSED)) { take = 0xFFFF; sticks_l = sticks_r = true; }
    if (g_mode == MENU && !S.freecam) sticks_r = false;     /* look around while choosing */
    if (g_mode == PLACE) sticks_r = false;
    if (S.noclip && g_mode == CLOSED && !S.freecam) { take |= B_L2 | B_R2; sticks_l = true; }
    if (take == 0xFFFF) swallow |= d; take |= swallow;
    if (opened) swallow |= d;
    bt[2] = (uint16_t)(bt[2] & ~(take & 0xFF)); bt[3] = (uint16_t)(bt[3] & ~(take >> 8));
    static const uint16_t pb[12] = { B_RIGHT, B_LEFT, B_UP, B_DOWN, B_TRI, B_O, B_X, B_SQ, B_L1, B_R1, B_L2, B_R2 }; for (int i = 0; i < 12; i++) if (take & pb[i]) bt[8 + i] = 0;
    if (sticks_l) bt[6] = bt[7] = 128; if (sticks_r) bt[4] = bt[5] = 128;
    /* a press stays in until the game has looked, however short it was */
    { static uint16_t was, keep; static unsigned at[16]; const uint16_t o = (uint16_t)((bt[2] & 0xFF) | (bt[3] & 0xFF) << 8), fresh = o & ~was; for (int i = 0; i < 16; i++) { if (fresh >> i & 1) at[i] = g_pshome_looks; if (o >> i & 1) keep |= (uint16_t)(1u << i); else if (g_pshome_looks != at[i]) keep &= (uint16_t)~(1u << i); } was = o; if (ours || cam) keep = o;
      if (const uint16_t more = keep & ~o) { bt[2] |= more & 0xFF; bt[3] |= more >> 8; for (int i = 0; i < 12; i++) if (more & pb[i]) bt[8 + i] = 255; } }
    /* now and then, and after every key, a new picture of it */
    static double tl, tp2; const bool menu = g_mode != CLOSED;
    if (menu && g_mode != SETTINGS && t - tl > 0.4) { tl = t; refresh_objs(); if (g_mode == MENU && g_items.size() == 1 && g_items[0].head) g_rebuild = true; }
    if (S.party && !S.dance.empty()) { static double ts; if (t - ts > 9) { ts = t; do_dance(DANCE[(int)(t * 7) % 11][1]); } }
    if (S.spin) g_rsx_mod.turn[1] = std::fmod((float)t * 360, 360.0f);
    { const rsx_mod_obj* o = menu && g_mode != MODELS && g_mode != TEXTURES && g_mode != SETTINGS ? obj(g_mode == PLACE ? g_place_id : g_sel) : nullptr; const bool on = o && !(o->flags & RSX_MOD_F_BEHIND) && g_sel; if (on) { static std::vector<rsx_mod_obj> q(2304); (void)q; memcpy(g_rsx_mod.sel, o->box, 16); } g_rsx_mod.sel_on = on; }
    static int seen; static uint32_t lw, lh; uint32_t w, h; rsx_mod_screen(&w, &h); const bool moved = w != lw || h != lh; lw = w; lh = h;
    static bool had; const bool any = menu || S.freecam || g_cfg.showfps || g_typing || (g_tip_t >= 0 && t - g_tip_t < 14.5) || t < g_in_home + 0.5; const int sig = (int)g_mode | (S.shot ? 16 : 0) | (S.freecam ? 32 : 0); if (sig != seen) g_dirty = true; seen = sig;
    if (g_dirty || moved || (any && t - tp2 > 0.5) || any != had) { g_dirty = false; tp2 = t; had = any; show(); }
}

/* ---- the game's side: scripts, on its main thread ------------------------------------------------- */
static const char* const LIB = R"LUA(
local N={...}
local L={} for i=1,#N do L[N[i]]=rawget(_G,N[i]) rawset(_G,N[i],nil) end
local E=setmetatable({},{__index=function(t,k) local v=L[k] if v==nil then v=rawget(_G,k) end return v end})
local M={} rawset(_G,'__mm',M)
local f=function(M)
  local had,cam={},nil
  local function pl() return LocalPlayer.GetPerson() end
  -- scripts from before 1.45 hold a person whole or not at all, and may not name a part
  local function holds(p,n) local ok,v=pcall(p.HasLock,p,PersonLockType[n]) if ok then return v,false end return p:HasLock(),true end
  local function lock(p,n) local v,old=holds(p,n)
    if v then if old and next(had) then had[n]=true end return true end
    if old then v=p:Lock() else v=p:Lock(PersonLockType[n]) end if not v then return false end had[n]=true return true end
  local function unlock(p,n) if not had[n] then return end had[n]=nil local v,old=holds(p,n) if not v then return end
    if not old then p:Unlock(PersonLockType[n]) elseif not next(had) then p:Unlock() end end
  local size,vis,fly=1,true,false
  function M.size(s) size=s pl():SetShrinkSize(s) end
  function M.speed(k) if k then LocalPlayer.OverrideWalkSpeed(1.7*k) LocalPlayer.OverrideRunSpeed(3.5*k) else LocalPlayer.OverrideWalkSpeed(false) LocalPlayer.OverrideRunSpeed(false) end end
  function M.visible(v) local p=pl() if v then if vis==false then p:SetVisible(true) unlock(p,'Visibility') end else lock(p,'Visibility') p:SetVisible(false) end vis=v end
  function M.noclip(v) local p=pl() fly=v if v then lock(p,'Transform') lock(p,'Collision') p:EnableCollision(false) else if had.Collision and holds(p,'Collision') then p:EnableCollision(true) end unlock(p,'Collision') unlock(p,'Transform') end end
  function M.held() local p=pl() return fly and holds(p,'Transform') and holds(p,'Collision') end
  function M.drop() local p=pl() if fly then M.noclip(false) end if vis==false then M.visible(true) end if had.Animation then M.dance(false) end local l={} for n in pairs(had) do l[#l+1]=n end for i=1,#l do pcall(unlock,p,l[i]) end if cam then M.cam(false) end end
  function M.goto_(x,y,z) local p=pl() local h=fly if not lock(p,'Transform') then return false end p:SetPosition(Vector4.Create(x,y,z,1)) if not h then unlock(p,'Transform') end end
  function M.at(x,y,z,r) local p=pl() if not lock(p,'Transform') then return end p:SetPosition(Vector4.Create(x,y,z,1)) if r then p:SetRotationY(r) end end
  function M.dance(n) local p=pl() if n then if lock(p,'Animation') then return p:SetBehavior(n) end else if had.Animation then pcall(p.SetBehavior,p,'standing') end unlock(p,'Animation') end end
  function M.act(n) local p=pl() local h=holds(p,'Animation') if not h then lock(p,'Animation') end p:DoAction(n) if not h then unlock(p,'Animation') end end
  function M.cam(x,y,z,a,b,c,v)
    if not x then if cam then cam:Deactivate() cam=nil M.sync=40 end return end
    if not cam then cam=Camera.Create() pcall(function() Camera.EnableAvatarCameraSync(false) end) cam:Activate() M.fov0=cam:GetViewPortFOV() end
    cam:SetPosition(Vector4.Create(x,y,z,1)) cam:SetLookAtPosition(Vector4.Create(a,b,c,1)) if v and v>0 then cam:SetViewPortFOV(v) elseif M.fov0 then cam:SetViewPortFOV(M.fov0) end end
  function M.param(n,v) Scene.SetGraphicsEngineParam(GraphicsEngine[n],v) end
  function M.reset() local bad for _,q in ipairs{{'cam',false},{'noclip',false},{'visible',true},{'dance',false},{'size',1},{'speed',false},{'param','Saturation',1},{'param','Contrast',0}} do local ok,e=pcall(M[q[1]],q[2],q[3]) if not ok then bad=(bad and bad..'; ' or '')..q[1]..': '..tostring(e) end end if bad then error(bad,0) end end
  function M.who() if M.sync and not cam then M.sync=M.sync-1 if M.sync<=0 then M.sync=nil pcall(function() Camera.EnableAvatarCameraSync(true) end) end end local x,y,z=pl():GetPosition():GetXyzw() local ok,n=pcall(SceneInfo.GetSceneName) return string.format('%.4f %.4f %.4f ',x,y,z)..tostring(ok and n or '') end
end
setfenv(f,E) f(M) setmetatable(M,{__index=E})
return 'ok'
)LUA";
static uint32_t g_host; static double g_host_t = -10; static std::string g_host_name;
static bool host_ready(ppu_context* c, uint32_t env)
{
    std::string o; if (pshome_lua_run(c, env, "local m=rawget(_G,'__mm') return m and 'ja' or type(rawget(_G,'LocalPlayer'))..type(rawget(_G,'Vector4'))", &o) && o == "ja") return true;
    std::string got; pshome_lua_libs(c, env, nullptr, &got);
    std::string call = std::string("return (function(...) ") + LIB + " end)(" + got + ")";
    const bool ok = pshome_lua_run(c, env, call.c_str(), &o);
    fprintf(stderr, "[menu] scripts in %X: %s\n", env, o.c_str());
    return ok && o == "ok";
}
static bool run(ppu_context* c, const std::string& s, std::string* out)
{
    const std::string t = "local M=rawget(_G,'__mm') local ok,r=pcall(function() " + s + " end) if ok then return r or '' end return '!'..tostring(r)"; std::string o; const bool ok = pshome_lua_run(c, g_host, t.c_str(), &o);
    if (!ok || (!o.empty() && o[0] == '!')) { static int n; if (n++ < 200) fprintf(stderr, "[menu] %s -> %s\n", s.c_str(), o.c_str()); if (out) out->clear(); return false; }
    if (out) *out = o; return true;
}
/* Every moment the game runs one of its scripts. */
void pshome_menu_tick(ppu_context* c, uint32_t env, const char* what)
{
    static bool init; if (!init) { init = true; g_cellpad_filter = pad_hook; }
    if (!what || (strcmp(what, "Update") && strcmp(what, "OnUpdate"))) return;
    const double t = now_s(); static uint32_t bad[16]; static int nbad;
    if (pshome_chat_asked(c)) { fprintf(stderr, "[menu] the chat was asked for\n"); if (g_mode == CLOSED && !S.freecam) chat_open(); }
    { std::string w; { std::lock_guard<std::mutex> l(g_say_mu); w.swap(g_say_out); } if (!w.empty()) pshome_chat_say(c, w.c_str()); }
    { static double tf; static uint32_t he; if (env == g_host || !g_host) { if (he != env) { he = env; g_frames = 0; g_fps_t = t; } g_frames++; if (t - g_fps_t > 1) { g_fps = g_frames / (t - g_fps_t); g_frames = 0; g_fps_t = t; } } (void)tf; }
    const bool need = g_mode != CLOSED || S.freecam || S.noclip || !g_todo.empty() || g_rsx_mod.player_on || t > P.t + 0.5;
    /* One script of the world does the work. What holds the player (no clip,
     * a dance) is held by that one: another cannot let go of it. So another
     * only takes over when it has run many times without this one, and if this
     * one turns out to be there still, it lets go first. */
    static uint32_t old, cand; static int ncand, redo; static double cand_t, redo_t;
    if (env == g_host) { g_host_t = t; cand = 0; ncand = 0; }
    if (old && env == old && env != g_host) { const uint32_t h = g_host; g_host = old; old = 0; { const bool k = host_ready(c, env) && run(c, "return M.drop()", nullptr); fprintf(stderr, "[menu] the script before let go: %d\n", (int)k); } g_host = h; redo = 1; redo_t = t; }
    if (!need) return;
    if (env != g_host) {
        if (g_host) {
            if (env == cand) { ncand++; cand_t = t; } else if (!cand || t - cand_t > 1.0) { cand = env; ncand = 1; cand_t = t; }
            if (env != cand || ncand < 20 || t - g_host_t < 1.0) return;
        }
        if (t < P.t + 0.2) return;
        for (int i = 0; i < nbad; i++) if (bad[i] == env) return;
        const bool was = g_host != 0; old = g_host; g_host = env; cand = 0; ncand = 0; if (!host_ready(c, env)) { bad[nbad++ % 16] = env; if (nbad > 16) nbad = 16; g_host = 0; P.t = t; return; }
        g_host_t = t; nbad = 0;
        if (was) { S.np_ok = false; redo = 5; redo_t = t + 1; }      /* another world: what was on goes on again */
        if (S.size != 1) set_size(); if (S.walk != 1) set_walk(); if (S.noclip) lua("M.noclip(true)"); if (S.invisible) lua("M.visible(false)"); if (S.sat != 1) lua("M.param('Saturation'," + num(S.sat) + ")"); if (S.con) lua("M.param('Contrast'," + num(S.con) + ")");
        S.dance.clear();
    } else { static double tc; if (t - tc > 1.0) { tc = t; if (!host_ready(c, env)) { g_host = 0; return; } } }
    std::string o;
    if (run(c, "return M.who()", &o)) { char w[128] = ""; float a[3]; if (sscanf(o.c_str(), "%f %f %f %127[^\n]", &a[0], &a[1], &a[2], w) >= 3) { memcpy(P.pos, a, 12); P.world = w; P.ok = true; P.t = t; memcpy(g_rsx_mod.player, a, 12); } } else P.ok = false;
    if (redo && t > redo_t) { redo--; redo_t = t + 1.5; if (S.noclip) run(c, "if not M.held() then M.noclip(true) end", nullptr); if (S.invisible) run(c, "M.visible(false)", nullptr); }
    std::vector<std::string> q; q.swap(g_todo); for (auto& s : q) if (!run(c, s, nullptr)) note("Dat lukt hier niet");
    if (!P.ok) return;
    if (!S.dance.empty() && !S.party && g_mode == CLOSED && !S.freecam && (g_st[0] || g_st[1])) do_dance("");           /* walking on ends the dance */
    if (S.noclip) { if (!S.np_ok) { for (int i = 0; i < 3; i++) S.np[i] = P.pos[i]; S.np_ok = true; } run(c, "M.at(" + num(S.np[0]) + "," + num(S.np[1]) + "," + num(S.np[2]) + "," + num(S.nyaw) + ")", nullptr); }
}
