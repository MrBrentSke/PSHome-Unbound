/* pshome_splash.cpp -- the logo while Home starts.
 *
 * From the first moment the window is there: the whole picture is ours, the
 * letters come in from the left and the button lights up. Once Home shows
 * something itself and the logo has had its time, it makes way; a small one
 * stays at the bottom until the first menu. It is the renderer's panel
 * (rsx_mod.h), drawn here on a thread of its own. PSHOME_SPLASH=0: none. */
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#include "ppu_recomp.h"
#include "../ps3recomp/libs/video/rsx_mod.h"
#include "stb/stb_image.h"
#include "logo.h"          /* art/logo.py: k_logo_word, k_logo_btn; both 1920 x 520, the same place */

extern "C" unsigned ppu_boot_frames_presented(void);
int g_pshome_splash, g_pshome_menu_up;                               /* the logo has the panel; a menu of ours has it */
namespace {
struct Pic { int w = 0, h = 0; std::vector<uint32_t> px; };          /* RGBA, colour already times alpha */
float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
float ease(float x) { x = clamp01(x); return x * x * (3 - 2 * x); }

Pic load(const unsigned char* d, unsigned n)
{
    Pic p; int c; uint8_t* b = stbi_load_from_memory(d, (int)n, &p.w, &p.h, &c, 4); if (!b) { p.w = p.h = 0; return p; }
    p.px.resize((size_t)p.w * p.h); uint8_t* o = (uint8_t*)p.px.data();
    for (size_t i = 0; i < p.px.size(); i++) { const uint32_t a = b[i * 4 + 3]; for (int k = 0; k < 3; k++) o[i * 4 + k] = (uint8_t)((b[i * 4 + k] * a + 127) / 255); o[i * 4 + 3] = (uint8_t)a; }
    stbi_image_free(b); return p;
}
/* Any size: every new pixel is the average of what it covers. */
Pic sized(const Pic& s, int w, int h)
{
    if (w == s.w && h == s.h) return s;
    auto axis = [](int from, int to) { struct T { int at; std::vector<float> k; }; std::vector<T> v(to); const float r = (float)from / to, half = std::max(1.0f, r);
        for (int i = 0; i < to; i++) { const float c = (i + 0.5f) * r - 0.5f; const int a = std::max(0, (int)std::ceil(c - half)), b = std::min(from - 1, (int)std::floor(c + half)); float t = 0; v[i].at = a;
            for (int x = a; x <= b; x++) { const float q = std::max(0.0001f, 1 - std::fabs(x - c) / half); v[i].k.push_back(q); t += q; } for (float& q : v[i].k) q /= t; }
        return v; };
    const auto X = axis(s.w, w), Y = axis(s.h, h); std::vector<float> m((size_t)w * s.h * 4); const uint8_t* q = (const uint8_t*)s.px.data();
    for (int y = 0; y < s.h; y++) for (int x = 0; x < w; x++) { float* o = &m[((size_t)y * w + x) * 4]; int a = X[x].at; for (float k : X[x].k) { const uint8_t* p = q + ((size_t)y * s.w + a++) * 4; for (int c = 0; c < 4; c++) o[c] += p[c] * k; } }
    Pic d; d.w = w; d.h = h; d.px.resize((size_t)w * h); uint8_t* e = (uint8_t*)d.px.data();
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { float t[4] = {}; int a = Y[y].at; for (float k : Y[y].k) { const float* p = &m[((size_t)(a++) * w + x) * 4]; for (int c = 0; c < 4; c++) t[c] += p[c] * k; } for (int c = 0; c < 4; c++) *e++ = (uint8_t)std::min(255.0f, t[c] + 0.5f); }
    return d;
}
/* The night blue behind it, a little uneven so that no rings show. */
Pic backdrop(int w, int h)
{
    static const float at[] = { 0, 0.45f, 1 }, col[][3] = { { 23, 54, 127 }, { 11, 26, 69 }, { 5, 10, 28 } };
    Pic p; p.w = w; p.h = h; p.px.resize((size_t)w * h); uint32_t seed = 7; uint8_t* o = (uint8_t*)p.px.data();
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++, o += 4) {
        const float dx = ((x + 0.5f) / w - 0.5f) / 0.60f, dy = ((y + 0.5f) / h - 0.48f) / 0.70f, r = std::min(1.0f, std::sqrt(dx * dx + dy * dy)); const int k = r > at[1]; const float f = (r - at[k]) / (at[k + 1] - at[k]);
        seed = seed * 1664525u + 1013904223u; const float n = (float)(seed >> 24) / 255.0f;
        for (int c = 0; c < 3; c++) o[c] = (uint8_t)(col[k][c] + (col[k + 1][c] - col[k][c]) * f + n); o[3] = 255; }
    return p;
}
/* `s` over `d` with its corner at x, y; lit(column) 0..256 per column; gain > 256 brightens. */
template <class F> void over(Pic& d, const Pic& s, int x0, int y0, F lit, int gain = 256)
{
    for (int x = std::max(0, -x0); x < s.w && x + x0 < d.w; x++) {
        const int k = lit(x); if (k <= 0) continue;
        for (int y = std::max(0, -y0); y < s.h && y + y0 < d.h; y++) {
            const uint32_t v = s.px[(size_t)y * s.w + x]; if (!v) continue;
            const uint8_t* a = (const uint8_t*)&v; uint8_t* b = (uint8_t*)&d.px[(size_t)(y + y0) * d.w + x + x0]; const int al = a[3] * k >> 8;
            for (int c = 0; c < 3; c++) b[c] = (uint8_t)std::min(255, ((a[c] * k >> 8) * gain >> 8) + (b[c] * (255 - al) + 127) / 255);
            b[3] = (uint8_t)std::max<int>(b[3], al + (b[3] * (255 - al) + 127) / 255); }
    }
}
uint32_t be32(uint32_t a) { return a >= 0x10000u && a < 0xC0000000u ? __builtin_bswap32(*(uint32_t*)(vm_base + a)) : 0; }
uint32_t stage() { const uint32_t p = be32(0x104FAC60u); return p ? be32(p) : 0; }      /* which screen the start-up is at; 20: the first menu */

void splash()
{
    using clk = std::chrono::steady_clock; const auto nap = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
    const Pic word = load(k_logo_word, sizeof k_logo_word), btn = load(k_logo_btn, sizeof k_logo_btn); if (!word.w || !btn.w) { g_pshome_splash = 0; return; }
    Pic bg, w1, b1, f; uint32_t W = 0, H = 0; bool begun = false; clk::time_point t0, out; bool leaving = false;
    const auto since = [](clk::time_point a) { return std::chrono::duration<float>(clk::now() - a).count(); };
    for (;; nap(12)) {                               /* the whole picture */
        uint32_t w, h; rsx_mod_screen(&w, &h); if (w < 64 || h < 64) { nap(20); continue; }
        if (w != W || h != H) { W = w; H = h; bg = backdrop(w, h); const int lw = std::min<int>(w, h * 16 / 9), lh = lw * word.h / word.w; w1 = sized(word, lw, lh); b1 = sized(btn, lw, lh); }
        if (!begun && rsx_mod_panel_seen()) { begun = true; t0 = clk::now(); fprintf(stderr, "[logo] op het scherm\n"); }
        const float t = begun ? since(t0) : 0; f = bg; const int lx = ((int)W - w1.w) / 2, ly = (int)H / 2 - w1.h * 56 / 100 + w1.h * 4 / 100;
        const float edge = (t - 0.35f) / 1.1f * 1.35f; const float iw = 1.0f / w1.w;
        over(f, w1, lx, ly, [&](int x) { return (int)(256 * ease((edge - x * iw) / 0.30f)); });
        const float on = ease((t - 0.55f) / 0.5f), flash = t > 1.5f ? std::exp(-(t - 1.5f) * 2.6f) * 0.9f : 0, dark = 0.35f + 0.65f * ease((t - 1.35f) / 0.15f), beat = t > 2.4f ? 0.10f * std::sin((t - 2.4f) * 3.0f) : 0;
        over(f, b1, lx, ly, [&](int) { return (int)(256 * on); }, (int)(256 * (dark + flash + beat)));
        const bool ready = ppu_boot_frames_presented() > 2 && stage() >= 4;
        if (!leaving && ((t > 4.2f && ready) || t > 30)) { leaving = true; out = clk::now(); fprintf(stderr, "[logo] na %.1f s maakt het plaats\n", t); }
        float a = 1; if (leaving) a = 1 - ease(since(out) / 0.8f);
        const float in = begun ? ease(t / 0.4f) : 0;
        if (in < 1) for (uint32_t& v : f.px) { uint8_t* p = (uint8_t*)&v; for (int c = 0; c < 3; c++) p[c] = (uint8_t)(p[c] * in); }
        if (a < 1) { const uint8_t q = (uint8_t)(255 * a); for (uint32_t& v : f.px) ((uint8_t*)&v)[3] = q; }
        if (a <= 0) break;
        if (!g_pshome_menu_up) rsx_mod_panel(f.px.data(), W, H, 0, 0);
    }
    bg = Pic(); w1 = Pic(); b1 = Pic(); W = H = 0; t0 = clk::now(); leaving = false;
    for (;; nap(40)) {                               /* the small one, below */
        uint32_t w, h; rsx_mod_screen(&w, &h);
        if (w != W || h != H) { W = w; H = h; const int lw = (int)(std::min<uint32_t>(w, h * 16 / 9) * 0.32f); w1 = sized(word, lw, lw * word.h / word.w); b1 = sized(btn, lw, lw * word.h / word.w); }
        const float t = since(t0); if (!leaving && (stage() >= 20 || t > 900)) { leaving = true; out = clk::now(); }
        const float a = ease(t / 0.8f) * (leaving ? 1 - ease(since(out) / 0.6f) : 1); if (leaving && since(out) > 0.6f) break;
        Pic s; s.w = w1.w; s.h = w1.h; s.px.assign(w1.px.size(), 0);
        over(s, w1, 0, 0, [&](int) { return 256; }); over(s, b1, 0, 0, [&](int) { return 256; }, (int)(256 * (1 + 0.18f * std::sin(t * 3.0f))));
        for (uint32_t& v : s.px) { uint8_t* p = (uint8_t*)&v; if (!p[3]) continue; for (int c = 0; c < 3; c++) p[c] = (uint8_t)std::min(255, p[c] * 255 / p[3]); p[3] = (uint8_t)(p[3] * a); }   /* the renderer wants plain colour */
        if (!g_pshome_menu_up) rsx_mod_panel(s.px.data(), (uint32_t)s.w, (uint32_t)s.h, (int)(W - s.w) / 2, (int)(H * 0.944f) - s.h * 56 / 100);
    }
    if (!g_pshome_menu_up) rsx_mod_panel(nullptr, 0, 0, 0, 0);
    g_pshome_splash = 0;
}
}
extern "C" void pshome_splash_start(void) { const char* e = getenv("PSHOME_SPLASH"); if (!e || strcmp(e, "0")) { g_pshome_splash = 1; std::thread(splash).detach(); } }
