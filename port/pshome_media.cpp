/*
 * pshome_media.cpp -- fonts and PNG streaming for PlayStation Home.
 *
 * Home never asks the PS3 to draw letters. It asks cellFont for the vector
 * OUTLINE of each glyph and rasterizes it itself, so what is needed here is a
 * TrueType reader that hands out FreeType-style outlines in guest memory.
 */
#include "ppu_recomp.h"
#include <map>
#include <mutex>
#include <memory>
#include <string>
#include <vector>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb/stb_truetype.h"
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb/stb_image.h"

extern "C" uint8_t* vm_base;
extern "C" const char* ppu_vfs_root;
extern "C" void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));
extern "C" uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

static inline uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return __builtin_bswap32(v); }
static inline void wr16(uint32_t a, uint16_t v) { v = __builtin_bswap16(v); memcpy(vm_base + a, &v, 2); }
static inline void wr32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + a, &v, 4); }
static inline void wr64(uint32_t a, uint64_t v) { v = __builtin_bswap64(v); memcpy(vm_base + a, &v, 8); }
static inline void wrf(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); wr32(a, v); }
static inline uint32_t arg(ppu_context* c, int i) { return (uint32_t)c->gpr[3 + i]; }
static inline void ret(ppu_context* c, uint32_t v) { c->gpr[3] = (uint64_t)(int64_t)(int32_t)v; }

/* ---------------------------------------------------------------------------
 * Small guest-memory pool, above everything the runtime's allocators reach.
 * -------------------------------------------------------------------------*/
static const uint32_t POOL_BASE = 0xBE000000u, POOL_SLOT = 0x8000u, POOL_N = 512;
static std::mutex g_pool_mx;
static uint8_t g_pool_used[POOL_N];
static uint32_t pool_get()
{
    std::lock_guard<std::mutex> l(g_pool_mx);
    static uint32_t next = 0;
    for (uint32_t i = 0; i < POOL_N; i++) {
        uint32_t k = (next + i) % POOL_N;
        if (!g_pool_used[k]) { g_pool_used[k] = 1; next = k + 1; return POOL_BASE + k * POOL_SLOT; }
    }
    return 0;
}
static void pool_put(uint32_t a)
{
    std::lock_guard<std::mutex> l(g_pool_mx);
    if (a >= POOL_BASE && a < POOL_BASE + POOL_N * POOL_SLOT) g_pool_used[(a - POOL_BASE) / POOL_SLOT] = 0;
}

/* ---------------------------------------------------------------------------
 * Fonts
 * -------------------------------------------------------------------------*/
#define FONT_ERR_PARAM   0x80540002u
#define FONT_ERR_OPEN    0x80540007u
#define FONT_ERR_NOCODE  0x80540023u

struct Face { std::vector<uint8_t> data; stbtt_fontinfo info; std::string name; };
struct Font { std::shared_ptr<Face> face; float w = 16, h = 16; float slant = 0; uint32_t id = 0; };
static std::mutex g_font_mx;
static std::map<uint32_t, Font> g_fonts;              /* by guest CellFont address */
static std::map<std::string, std::shared_ptr<Face>> g_faces;

static std::shared_ptr<Face> face_from(std::vector<uint8_t>&& bytes, const std::string& name)
{
    auto f = std::make_shared<Face>();
    f->data = std::move(bytes); f->name = name;
    int off = f->data.size() > 12 ? stbtt_GetFontOffsetForIndex(f->data.data(), 0) : -1;
    if (off < 0 || !stbtt_InitFont(&f->info, f->data.data(), off)) return nullptr;
    return f;
}
static std::shared_ptr<Face> face_file(const std::string& path)
{
    auto it = g_faces.find(path);
    if (it != g_faces.end()) return it->second;
    std::shared_ptr<Face> f;
    if (FILE* fp = fopen(path.c_str(), "rb")) {
        fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
        std::vector<uint8_t> b(n > 0 ? n : 0);
        if (n > 0 && fread(b.data(), 1, n, fp) == (size_t)n) f = face_from(std::move(b), path);
        fclose(fp);
    }
    g_faces[path] = f;
    return f;
}
/* A PS3 system font set -> the first usable file: the user's own PS3 firmware
 * fonts, then the operating system's. Nothing is shipped with the port. */
static std::shared_ptr<Face> face_system(uint32_t type)
{
    const bool wide = type >= 0x100 || (type & 0xFF) >= 0x08;   /* sets with Japanese coverage */
    std::vector<std::string> c;
    if (const char* fl = getenv("PS3_DEV_FLASH")) {
        std::string d = std::string(fl) + "/data/font/";
        if (wide) c.push_back(d + "SCE-PS3-NR-R-JPN.TTF");
        c.push_back(d + "SCE-PS3-RD-R-LATIN2.TTF"); c.push_back(d + "SCE-PS3-RD-R-LATIN.TTF");
    }
    std::string win = getenv("WINDIR") ? std::string(getenv("WINDIR")) + "/Fonts/" : "C:/Windows/Fonts/";
    if (wide) { c.push_back(win + "meiryo.ttc"); c.push_back(win + "YuGothM.ttc"); c.push_back(win + "msgothic.ttc");
                c.push_back("/usr/share/fonts/truetype/fonts-japanese-gothic.ttf"); }
    c.push_back(win + "segoeui.ttf"); c.push_back(win + "arial.ttf");
    c.push_back("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf");
    c.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    for (auto& p : c) if (auto f = face_file(p)) return f;
    return nullptr;
}
static void font_clear(uint32_t a) { memset(vm_base + a, 0, 0x100); wr32(a, 0x464F4E54u); }
static bool font_get(uint32_t a, Font& out)
{
    std::lock_guard<std::mutex> l(g_font_mx);
    auto it = g_fonts.find(a); if (it == g_fonts.end() || !it->second.face) return false;
    out = it->second; return true;
}

static void h_OpenFontset(ppu_context* c)             /* (lib, CellFontType*, CellFont*) */
{
    const uint32_t type = rd32(arg(c, 1)), fa = arg(c, 2);
    std::lock_guard<std::mutex> l(g_font_mx);
    Font f; f.face = face_system(type); f.id = type;
    if (!f.face) { fprintf(stderr, "[pshome] no system font found for set 0x%X\n", type); ret(c, FONT_ERR_OPEN); return; }
    static std::map<uint32_t, bool> said;
    if (!said[type]) { said[type] = true; fprintf(stderr, "[pshome] font set 0x%X -> %s\n", type, f.face->name.c_str()); }
    font_clear(fa); g_fonts[fa] = f; ret(c, 0);
}
static void h_OpenFontMemory(ppu_context* c)          /* (lib, addr, size, sub, uniqueId, CellFont*) */
{
    const uint32_t a = arg(c, 1), n = arg(c, 2), id = arg(c, 4), fa = arg(c, 5);
    auto face = face_from(std::vector<uint8_t>(vm_base + a, vm_base + a + n), "game font");
    fprintf(stderr, "[pshome] game font %u bytes -> %s\n", n, face ? "ok" : "FAILED");
    if (!face) { ret(c, FONT_ERR_OPEN); return; }
    std::lock_guard<std::mutex> l(g_font_mx);
    Font f; f.face = face; f.id = id; font_clear(fa); g_fonts[fa] = f; ret(c, 0);
}
static void h_CloseFont(ppu_context* c) { std::lock_guard<std::mutex> l(g_font_mx); g_fonts.erase(arg(c, 0)); ret(c, 0); }
static void h_SetScalePixel(ppu_context* c)
{
    std::lock_guard<std::mutex> l(g_font_mx);
    auto it = g_fonts.find(arg(c, 0));
    if (it != g_fonts.end()) { it->second.w = (float)c->fpr[1]; it->second.h = (float)c->fpr[2]; }
    ret(c, it == g_fonts.end() ? FONT_ERR_PARAM : 0);
}
static void h_SetSlant(ppu_context* c)
{
    std::lock_guard<std::mutex> l(g_font_mx);
    auto it = g_fonts.find(arg(c, 0)); if (it != g_fonts.end()) it->second.slant = (float)c->fpr[1];
    ret(c, 0);
}
static void h_HorizontalLayout(ppu_context* c)        /* {baseLineY, lineHeight, effectHeight} */
{
    Font f; const uint32_t o = arg(c, 1);
    if (!font_get(arg(c, 0), f)) { ret(c, FONT_ERR_PARAM); return; }
    int as, de, gap; stbtt_GetFontVMetrics(&f.face->info, &as, &de, &gap);
    const float s = stbtt_ScaleForMappingEmToPixels(&f.face->info, f.h);
    wrf(o, as * s); wrf(o + 4, (as - de + gap) * s); wrf(o + 8, 0); ret(c, 0);
}
static bool metrics(const Font& f, uint32_t code, uint32_t o)
{
    const stbtt_fontinfo* in = &f.face->info;
    const int g = stbtt_FindGlyphIndex(in, (int)code);
    if (!g) return false;
    const float sx = stbtt_ScaleForMappingEmToPixels(in, f.w), sy = stbtt_ScaleForMappingEmToPixels(in, f.h);
    int adv = 0, lsb = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphHMetrics(in, g, &adv, &lsb); stbtt_GetGlyphBox(in, g, &x0, &y0, &x1, &y1);
    wrf(o, (x1 - x0) * sx); wrf(o + 4, (y1 - y0) * sy);
    wrf(o + 8, x0 * sx); wrf(o + 12, y1 * sy); wrf(o + 16, adv * sx);
    wrf(o + 20, -(x1 - x0) * sx * 0.5f); wrf(o + 24, 0); wrf(o + 28, f.h);
    return true;
}
static void h_CharMetrics(ppu_context* c)
{
    Font f; if (!font_get(arg(c, 0), f)) { ret(c, FONT_ERR_PARAM); return; }
    ret(c, metrics(f, arg(c, 1), arg(c, 2)) ? 0 : FONT_ERR_NOCODE);
}
static void h_FontIdCode(ppu_context* c)              /* (font, code, u32* id, u32* fontCode) */
{
    Font f; if (!font_get(arg(c, 0), f)) { ret(c, FONT_ERR_PARAM); return; }
    const int g = stbtt_FindGlyphIndex(&f.face->info, (int)arg(c, 1));
    if (arg(c, 2)) wr32(arg(c, 2), g ? f.id : 0);
    if (arg(c, 3)) wr32(arg(c, 3), g ? arg(c, 1) : 0);
    ret(c, g ? 0 : FONT_ERR_NOCODE);
}
/* CellFontGlyph: +00 u32 +04 u32 +08 metrics[8] +28 s16 contours +2A s16 points
 *                +2C f32 xy* +30 u8 tags* +34 u16 contourEnd* +38 flags */
static void h_GenerateGlyph(ppu_context* c)           /* (font, code, CellFontGlyph**) */
{
    Font f; if (!font_get(arg(c, 0), f)) { ret(c, FONT_ERR_PARAM); return; }
    const uint32_t code = arg(c, 1), out = arg(c, 2);
    const stbtt_fontinfo* in = &f.face->info;
    const int g = stbtt_FindGlyphIndex(in, (int)code);
    if (!g) { ret(c, FONT_ERR_NOCODE); return; }
    const uint32_t a = pool_get();
    if (!a) { fprintf(stderr, "[pshome] glyph pool exhausted\n"); ret(c, 0x80540005u); return; }
    memset(vm_base + a, 0, 0x80);
    metrics(f, code, a + 8);
    struct P { float x, y; uint8_t on; };
    std::vector<P> pts; std::vector<uint16_t> ends;
    stbtt_vertex* v = nullptr; const int n = stbtt_GetGlyphShape(in, g, &v);
    size_t start = 0;
    auto close = [&]() {
        if (pts.size() > start + 1 && pts.back().on && pts.back().x == pts[start].x && pts.back().y == pts[start].y) pts.pop_back();
        if (pts.size() > start) ends.push_back((uint16_t)(pts.size() - 1));
        start = pts.size();
    };
    for (int i = 0; i < n; i++) {
        if (v[i].type == STBTT_vmove) { close(); pts.push_back({(float)v[i].x, (float)v[i].y, 1}); }
        else if (v[i].type == STBTT_vline) pts.push_back({(float)v[i].x, (float)v[i].y, 1});
        else if (v[i].type == STBTT_vcurve) { pts.push_back({(float)v[i].cx, (float)v[i].cy, 0}); pts.push_back({(float)v[i].x, (float)v[i].y, 1}); }
        else { /* cubic (CFF fonts): two quadratics are close enough at UI sizes */
            const P p0 = pts.empty() ? P{0, 0, 1} : pts.back();
            const float x1 = v[i].cx, y1 = v[i].cy, x2 = v[i].cx1, y2 = v[i].cy1, x3 = v[i].x, y3 = v[i].y;
            const float mx = (p0.x + 3 * x1 + 3 * x2 + x3) / 8, my = (p0.y + 3 * y1 + 3 * y2 + y3) / 8;
            pts.push_back({(p0.x + 3 * x1) / 4, (p0.y + 3 * y1) / 4, 0}); pts.push_back({mx, my, 1});
            pts.push_back({(3 * x2 + x3) / 4, (3 * y2 + y3) / 4, 0}); pts.push_back({x3, y3, 1});
        }
    }
    close();
    if (v) stbtt_FreeShape(in, v);
    if (0x80 + pts.size() * 9 + ends.size() * 2 + 32 > POOL_SLOT) { pts.clear(); ends.clear(); }
    const float sx = stbtt_ScaleForMappingEmToPixels(in, f.w), sy = stbtt_ScaleForMappingEmToPixels(in, f.h);
    const uint32_t pa = a + 0x80, ta = pa + (uint32_t)pts.size() * 8, ca = (ta + (uint32_t)pts.size() + 3) & ~3u;
    for (size_t i = 0; i < pts.size(); i++) {
        wrf(pa + 8 * (uint32_t)i, pts[i].x * sx + f.slant * pts[i].y * sy); wrf(pa + 8 * (uint32_t)i + 4, pts[i].y * sy);
        vm_base[ta + i] = pts[i].on;
    }
    for (size_t i = 0; i < ends.size(); i++) wr16(ca + 2 * (uint32_t)i, ends[i]);
    wr16(a + 0x28, (uint16_t)ends.size()); wr16(a + 0x2A, (uint16_t)pts.size());
    wr32(a + 0x2C, pa); wr32(a + 0x30, ta); wr32(a + 0x34, ca);
    wr32(out, a); ret(c, 0);
}
static void h_DeleteGlyph(ppu_context* c) { pool_put(arg(c, 1)); ret(c, 0); }
static void h_FontLib(ppu_context* c)                 /* InitLibraryFreeType(rev, config, lib**) */
{ if (arg(c, 2)) wr32(arg(c, 2), 0x464C4942u); ret(c, 0); }
static void h_ok(ppu_context* c) { ret(c, 0); }

/* ---------------------------------------------------------------------------
 * cellPngDecExt*: Home streams PNGs in through a callback and takes the pixels
 * back one row at a time through another.
 * -------------------------------------------------------------------------*/
struct Png { std::vector<uint8_t> src; uint32_t strmFn = 0, strmArg = 0; int w = 0, h = 0, comp = 0, pal = 0; uint32_t space = 0, alpha = 255; };
static std::mutex g_png_mx;
static std::map<uint32_t, std::shared_ptr<Png>> g_png;
static uint32_t g_png_next = 0x50470001u;
static std::shared_ptr<Png> png_get(uint32_t h) { std::lock_guard<std::mutex> l(g_png_mx); auto i = g_png.find(h); return i == g_png.end() ? nullptr : i->second; }

static bool png_complete(const std::vector<uint8_t>& s)
{
    size_t p = 8;
    while (p + 12 <= s.size()) {
        const uint32_t n = (uint32_t)s[p] << 24 | s[p + 1] << 16 | s[p + 2] << 8 | s[p + 3];
        if (!memcmp(&s[p + 4], "IEND", 4)) return true;
        p += 12 + (size_t)n;
    }
    return false;
}
static void png_pull(Png& g, bool all)                /* read on through the title's stream callback */
{
    const uint32_t t = pool_get(); if (!t) return;
    for (int k = 0; g.strmFn && k < 100000 && (all ? !png_complete(g.src) : g.src.size() < 4096); k++) {
        wr32(t, (uint32_t)g.src.size()); wr32(t + 0x10, 0); wr32(t + 0x14, 0);
        ppu_guest_call(g.strmFn, t, t + 0x10, g.strmArg, 0, 0, 0, 0, 0);
        const uint32_t p = rd32(t + 0x10), n = rd32(t + 0x14);
        if (!p || !n) break;
        g.src.insert(g.src.end(), vm_base + p, vm_base + p + n);
    }
    pool_put(t);
}
static void h_PngOpen(ppu_context* c)                 /* (main, sub*, src, openInfo, cbCtrlStrm, opnParam) */
{
    const uint32_t s = arg(c, 2), cb = arg(c, 4);
    auto g = std::make_shared<Png>();
    const uint32_t p = rd32(s + 0x14), n = rd32(s + 0x18);
    if (rd32(s) == 1 && p && n) g->src.assign(vm_base + p, vm_base + p + n);
    if (cb) { g->strmFn = rd32(cb); g->strmArg = rd32(cb + 4); }
    uint32_t h; { std::lock_guard<std::mutex> l(g_png_mx); h = g_png_next++; g_png[h] = g; }
    wr32(arg(c, 1), h); if (arg(c, 3)) wr32(arg(c, 3), 0);
    ret(c, 0);
}
static void h_PngHeader(ppu_context* c)               /* (main, sub, info, extInfo) */
{
    auto g = png_get(arg(c, 1)); const uint32_t o = arg(c, 2);
    if (!g) { ret(c, 0x80611202u); return; }
    if (g->src.size() < 64) png_pull(*g, false);
    const auto& s = g->src;
    if (s.size() < 33 || memcmp(s.data(), "\x89PNG", 4)) { ret(c, 0x80611201u); return; }
    g->w = s[16] << 24 | s[17] << 16 | s[18] << 8 | s[19]; g->h = s[20] << 24 | s[21] << 16 | s[22] << 8 | s[23];
    static const uint8_t comps[7] = {1, 0, 3, 1, 2, 0, 4}, spaces[7] = {1, 0, 2, 4, 9, 0, 10};
    const int ct = s[25] < 7 ? s[25] : 6;
    wr32(o, g->w); wr32(o + 4, g->h); wr32(o + 8, comps[ct]); wr32(o + 12, spaces[ct]);
    wr32(o + 16, s[24]); wr32(o + 20, 0); wr32(o + 24, 0);
    ret(c, 0);
}
static void h_PngSet(ppu_context* c)                  /* (main, sub, in, out, extIn, extOut) */
{
    auto g = png_get(arg(c, 1)); const uint32_t in = arg(c, 2), o = arg(c, 3), eo = arg(c, 5);
    if (!g) { ret(c, 0x80611202u); return; }
    g->space = rd32(in + 8); g->alpha = rd32(in + 0x18);
    const uint32_t comp = g->space == 2 ? 3 : g->space == 1 ? 1 : 4;
    g->comp = comp;
    wr64(o, (uint64_t)g->w * comp); wr32(o + 8, g->w); wr32(o + 12, g->h); wr32(o + 16, comp);
    wr32(o + 20, 8); wr32(o + 24, rd32(in + 4)); wr32(o + 28, g->space); wr32(o + 32, 0);
    if (eo) { wr64(eo, (uint64_t)g->w * comp); wr32(eo + 8, 1); }
    ret(c, 0);
}
static void h_PngDecode(ppu_context* c)               /* (main, sub, data, ctrl, outInfo, cbDisp, dispParam) */
{
    auto g = png_get(arg(c, 1)); const uint32_t data = arg(c, 2), ctrl = arg(c, 3), oi = arg(c, 4), cb = arg(c, 5), dp = arg(c, 6);
    if (!g) { ret(c, 0x80611202u); return; }
    if (g->strmFn && !png_complete(g->src)) png_pull(*g, true);
    int w, h, n; const int comp = g->comp ? g->comp : 4;
    uint8_t* px = stbi_load_from_memory(g->src.data(), (int)g->src.size(), &w, &h, &n, comp == 4 ? 4 : comp);
    if (!px || w != g->w || h != g->h) {
        fprintf(stderr, "[pshome] PNG decode failed (%zu bytes): %s\n", g->src.size(), px ? "size changed" : stbi_failure_reason());
        if (px) stbi_image_free(px); ret(c, 0x80611201u); return;
    }
    if (comp == 4) for (size_t i = 0, e = (size_t)w * h; i < e; i++) {
        uint8_t* q = px + 4 * i; if (n != 4 && n != 2) q[3] = (uint8_t)g->alpha;
        if (g->space == 20) { const uint8_t a = q[3]; q[3] = q[2]; q[2] = q[1]; q[1] = q[0]; q[0] = a; }
    }
    if (cb && dp) {
        const uint32_t t = pool_get(), fn = rd32(cb), ca = rd32(cb + 4);
        uint32_t row = rd32(dp);
        for (int y = 0; t && y < h; y++) {
            if (row) memcpy(vm_base + row, px + (size_t)y * w * comp, (size_t)w * comp);
            memset(vm_base + t, 0, 0x60);
            wr64(t, (uint64_t)w * comp); wr32(t + 8, h); wr64(t + 0x10, 0); wr32(t + 0x18, y);
            wr64(t + 0x20, (uint64_t)w * comp); wr32(t + 0x28, 8); wr32(t + 0x2C, comp); wr32(t + 0x3C, row);
            wr32(t + 0x50, row);
            ppu_guest_call(fn, t, t + 0x50, ca, 0, 0, 0, 0, 0);
            row = rd32(t + 0x50);
        }
        if (t) pool_put(t);
    } else if (data) {
        uint64_t pitch = ctrl ? ((uint64_t)rd32(ctrl) << 32 | rd32(ctrl + 4)) : 0; if (!pitch) pitch = (uint64_t)w * comp;
        for (int y = 0; y < h; y++) memcpy(vm_base + data + y * pitch, px + (size_t)y * w * comp, (size_t)w * comp);
    }
    stbi_image_free(px);
    if (oi) { wr32(oi, 0); wr32(oi + 4, 0); wr32(oi + 8, 0); wr32(oi + 12, 0); }
    static int k = 0; if (k++ < 5) fprintf(stderr, "[pshome] PNG %dx%d ok\n", w, h);
    ret(c, 0);
}
static void h_PngClose(ppu_context* c) { std::lock_guard<std::mutex> l(g_png_mx); g_png.erase(arg(c, 1)); ret(c, 0); }

/* ---------------------------------------------------------------------------
 * cellJpgDecExt*: the same streaming in and rows out for JPEGs (posters, the
 * avatar's portrait). func_0007D1F4 asks for ARGB, scaled down by 1, 2, 4 or 8.
 * -------------------------------------------------------------------------*/
static bool jpg_complete(const std::vector<uint8_t>& s)
{
    size_t n = s.size();
    while (n && !s[n - 1]) n--;
    return n > 4 && s[n - 2] == 0xFF && s[n - 1] == 0xD9;
}
static void jpg_pull(Png& g)
{
    const uint32_t t = pool_get(); if (!t) return;
    while (g.strmFn && !jpg_complete(g.src) && g.src.size() < 0x2000000) {
        wr32(t, (uint32_t)g.src.size()); wr32(t + 0x10, 0); wr32(t + 0x14, 0);
        ppu_guest_call(g.strmFn, t, t + 0x10, g.strmArg, 0, 0, 0, 0, 0);
        const uint32_t p = rd32(t + 0x10), n = rd32(t + 0x14);
        if (!p || !n) break;
        g.src.insert(g.src.end(), vm_base + p, vm_base + p + n);
    }
    pool_put(t);
}
static void h_JpgHeader(ppu_context* c)               /* (main, sub, info, extInfo) */
{
    auto g = png_get(arg(c, 1)); const uint32_t o = arg(c, 2), eo = arg(c, 3);
    if (!g) { ret(c, 0x80611103u); return; }
    jpg_pull(*g);
    int n = 0;
    if (!stbi_info_from_memory(g->src.data(), (int)g->src.size(), &g->w, &g->h, &n)) {
        fprintf(stderr, "[pshome] JPG header not read (%zu bytes): %s\n", g->src.size(), stbi_failure_reason());
        ret(c, 0x80611101u); return;
    }
    wr32(o, g->w); wr32(o + 4, g->h); wr32(o + 8, n); wr32(o + 12, n == 1 ? 1 : 3);   /* grey or YCbCr */
    if (eo) { wr64(eo, 0); wr32(eo + 8, 16); }
    ret(c, 0);
}
static void h_JpgSet(ppu_context* c)                  /* (main, sub, in, out, extIn, extOut) */
{
    auto g = png_get(arg(c, 1)); const uint32_t in = arg(c, 2), o = arg(c, 3), eo = arg(c, 5);
    if (!g || !g->w) { ret(c, 0x80611103u); return; }
    uint32_t ds = rd32(in + 4); if (ds != 2 && ds != 4 && ds != 8) ds = 1;
    g->pal = (int)ds; g->space = rd32(in + 0x10); g->alpha = vm_base[in + 0x14];
    g->comp = g->space == 1 ? 1 : g->space == 2 ? 3 : 4;
    const uint32_t w = (g->w + ds - 1) / ds, h = (g->h + ds - 1) / ds;
    wr64(o, (uint64_t)w * g->comp); wr32(o + 8, w); wr32(o + 12, h); wr32(o + 16, g->comp);
    wr32(o + 20, rd32(in + 8)); wr32(o + 24, g->space); wr32(o + 28, ds); wr32(o + 32, 0);
    if (eo) { wr64(eo, (uint64_t)w * g->comp); wr32(eo + 8, 1); }
    ret(c, 0);
}
static void h_JpgDecode(ppu_context* c)               /* (main, sub, data, ctrl, outInfo, cbDisp, dispParam) */
{
    auto g = png_get(arg(c, 1)); const uint32_t data = arg(c, 2), ctrl = arg(c, 3), oi = arg(c, 4), cb = arg(c, 5), dp = arg(c, 6);
    if (!g || !g->comp) { ret(c, 0x80611103u); return; }
    int fw, fh, n; const int comp = g->comp, src = comp == 1 ? 1 : 3, ds = g->pal;
    uint8_t* px = stbi_load_from_memory(g->src.data(), (int)g->src.size(), &fw, &fh, &n, src);
    if (!px || fw != g->w || fh != g->h) {
        fprintf(stderr, "[pshome] JPG decode failed (%zu bytes): %s\n", g->src.size(), px ? "size changed" : stbi_failure_reason());
        if (px) stbi_image_free(px); ret(c, 0x80611102u); return;
    }
    const int w = (fw + ds - 1) / ds, h = (fh + ds - 1) / ds, a = g->space == 20 ? 1 : 0;
    std::vector<uint8_t> line((size_t)w * comp);
    const uint32_t t = cb && dp ? pool_get() : 0, fn = t ? rd32(cb) : 0, ca = t ? rd32(cb + 4) : 0;
    uint32_t row = t ? rd32(dp) : 0;
    uint64_t pitch = ctrl ? ((uint64_t)rd32(ctrl) << 32 | rd32(ctrl + 4)) : 0; if (!pitch) pitch = line.size();
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint32_t sum[3] = {}, k = 0;
            for (int yy = y * ds; yy < (y + 1) * ds && yy < fh; yy++)
                for (int xx = x * ds; xx < (x + 1) * ds && xx < fw; xx++, k++)
                    for (int i = 0; i < src; i++) sum[i] += px[((size_t)yy * fw + xx) * src + i];
            uint8_t* q = &line[(size_t)x * comp];
            for (int i = 0; i < src; i++) q[a + i] = (uint8_t)((sum[i] + k / 2) / k);
            if (comp == 4) q[a ? 0 : 3] = (uint8_t)g->alpha;
        }
        if (t) {
            if (row) memcpy(vm_base + row, line.data(), line.size());
            memset(vm_base + t, 0, 0x60);
            wr64(t, line.size()); wr32(t + 8, h); wr64(t + 0x10, 0); wr32(t + 0x18, y);
            wr64(t + 0x20, line.size()); wr32(t + 0x28, 1); wr32(t + 0x2C, comp); wr32(t + 0x30, row);
            wr32(t + 0x50, row);
            ppu_guest_call(fn, t, t + 0x50, ca, 0, 0, 0, 0, 0);
            row = rd32(t + 0x50);
        } else if (data) memcpy(vm_base + data + y * pitch, line.data(), line.size());
    }
    if (t) pool_put(t);
    stbi_image_free(px);
    if (oi) { wr32(oi, 0); wr32(oi + 4, h); }
    static int k = 0; if (k++ < 5) fprintf(stderr, "[pshome] JPG %dx%d ok, shown as %dx%d\n", fw, fh, w, h);
    ret(c, 0);
}

/* The one cellAdec call the toolkit's import table does not know (Home opens every film's sound with it). */
extern "C" int32_t cellAdecOpenEx(const void*, const void*, const void*, void*);
static void h_AdecOpenEx(ppu_context* c)
{
    auto p = [&](int i) { return (void*)(uintptr_t)arg(c, i); };
    ret(c, (uint32_t)cellAdecOpenEx(p(0), p(1), p(2), p(3)));
}

extern "C" void pshome_media_register(void)
{
    static const struct { uint32_t nid; const char* n; void (*f)(ppu_context*); } t[] = {
        {0x7A0A83C4u, "cellFontInitLibraryFreeTypeWithRevision", h_FontLib},
        {0x40D40544u, "cellFontEndLibrary", h_ok},
        {0xA885CC9Bu, "cellFontOpenFontset", h_OpenFontset},
        {0x9E19072Bu, "cellFontOpenFontMemory", h_OpenFontMemory},
        {0xB276F1F6u, "cellFontCloseFont", h_CloseFont},
        {0x297F0E93u, "cellFontSetScalePixel", h_SetScalePixel},
        {0x25253FE4u, "cellFontSetEffectWeight", h_ok},
        {0x8657C8F5u, "cellFontSetEffectSlant", h_SetSlant},
        {0x1387C45Cu, "cellFontGetHorizontalLayout", h_HorizontalLayout},
        {0xD8EAEE9Fu, "cellFontGetCharGlyphMetrics", h_CharMetrics},
        {0x98AC5524u, "cellFontGetFontIdCode", h_FontIdCode},
        {0xC17259DEu, "cellFontGenerateCharGlyph", h_GenerateGlyph},
        {0xD62F5D76u, "cellFontDeleteGlyph", h_DeleteGlyph},
        {0x0C515302u, "cellPngDecExtOpen", h_PngOpen},
        {0x8B33F863u, "cellPngDecExtReadHeader", h_PngHeader},
        {0x9E9D7D42u, "cellPngDecExtSetParameter", h_PngSet},
        {0x726FC1D0u, "cellPngDecExtDecodeData", h_PngDecode},
        {0x5B3D1FF1u, "cellPngDecClose", h_PngClose},
        {0xA9F703E3u, "cellJpgDecExtOpen", h_PngOpen},
        {0xB91EB3D2u, "cellJpgDecExtReadHeader", h_JpgHeader},
        {0x65CBBB16u, "cellJpgDecExtSetParameter", h_JpgSet},
        {0x716F8792u, "cellJpgDecExtDecodeData", h_JpgDecode},
        {0x8B5551A4u, "cellAdecOpenEx", h_AdecOpenEx},
        {0x9338A07Au, "cellJpgDecClose", h_PngClose},
    };
    for (auto& e : t) ps3_hle_register_ctx(e.nid, e.n, e.f);
}
