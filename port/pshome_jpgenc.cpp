/*
 * pshome_jpgenc.cpp -- cellJpgEnc as PlayStation Home uses it.
 *
 * Leaving the wardrobe, Home takes a portrait of the avatar and packs it as a
 * JPEG (func_0007D0A0: picture -> memory buffer); the in-game camera packs to a
 * file (func_0007CF58). Unanswered, the calls "succeeded" without filling in the
 * stream info, Home took stack garbage for the picture's size and cleared its own
 * code with it.
 *
 * Field layouts as read back from the two callers.
 *   picture   +0 width  +4 height  +8 bytes per line  +C colour space  +10 pixels
 *   encoding  +0 use SPU (u8) +4 restart +8 DCT +C mode +10 quality
 *   output    +0 0=file 1=memory  +4 file name  +8 buffer  +C buffer size
 *   info      +0 state  +4..+10 the output fields  +14 bytes made  +18 lines done
 */
#include "ppu_recomp.h"
#include <mutex>
#include <string>
#include <vector>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ps3recomp/libs/codec/stb_image_write.h"

extern "C" uint8_t* vm_base;
extern "C" void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));
extern "C" int cellGcm_cpu_read_local(uint32_t ea, uint32_t pitch, uint32_t w, uint32_t h);
extern "C" int ps3_fs_host_path(const char* guest, char* host, unsigned cap);

static inline uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return __builtin_bswap32(v); }
static inline void wr32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + a, &v, 4); }
static inline uint32_t arg(ppu_context* c, int i) { return (uint32_t)c->gpr[3 + i]; }
static inline void ret(ppu_context* c, uint32_t v) { c->gpr[3] = (uint64_t)(int64_t)(int32_t)v; }

enum : uint32_t { ERR_ARG = 0x80611191u, ERR_EMPTY = 0x80611193u, ERR_FATAL = 0x80611194u };

struct Enc { bool open = false; std::vector<std::vector<uint32_t>> done; };   // finished pictures, as info words
static Enc g_enc[4];
static std::mutex g_mx;
static Enc* enc(uint32_t h) { return h >= 1 && h <= 4 && g_enc[h - 1].open ? &g_enc[h - 1] : nullptr; }

static void h_QueryAttr(ppu_context* c)
{
    if (!arg(c, 0) || !arg(c, 1)) return ret(c, ERR_ARG);
    const uint32_t a = arg(c, 1);
    wr32(a, 0x100000); wr32(a + 4, 0x04000000); wr32(a + 8, 0); wr32(a + 12, 0);   // work memory, queue depth 4 (u8)
    ret(c, 0);
}
static void h_Open(ppu_context* c)
{
    std::lock_guard<std::mutex> l(g_mx);
    if (!arg(c, 2)) return ret(c, ERR_ARG);
    for (int i = 0; i < 4; i++)
        if (!g_enc[i].open) {
            g_enc[i] = Enc(); g_enc[i].open = true;
            wr32(arg(c, 2), (uint32_t)i + 1);
            return ret(c, 0);
        }
    ret(c, ERR_FATAL);
}
static void h_Close(ppu_context* c)
{
    std::lock_guard<std::mutex> l(g_mx);
    Enc* e = enc(arg(c, 0));
    if (!e) return ret(c, ERR_ARG);
    *e = Enc();
    ret(c, 0);
}
static void h_WaitForInput(ppu_context* c)   // pictures are packed at once: always room
{
    std::lock_guard<std::mutex> l(g_mx);
    ret(c, enc(arg(c, 0)) ? 0 : ERR_ARG);
}
static void put(void* to, void* data, int n) { auto* v = (std::vector<uint8_t>*)to; v->insert(v->end(), (uint8_t*)data, (uint8_t*)data + n); }

static void h_EncodePicture(ppu_context* c)
{
    std::lock_guard<std::mutex> l(g_mx);
    Enc* e = enc(arg(c, 0));
    const uint32_t pic = arg(c, 1), par = arg(c, 2), out = arg(c, 3);
    if (!e || !pic || !par || !out) return ret(c, ERR_ARG);
    const uint32_t w = rd32(pic), h = rd32(pic + 4), pitch = rd32(pic + 8), cs = rd32(pic + 12), src = rd32(pic + 16);
    uint32_t q = rd32(par + 16);
    if (!w || !h || w > 4096 || h > 4096 || !src) return ret(c, ERR_ARG);
    if (q < 1 || q > 100) q = 80;
    // 1 grey, 2 RGB, 10 RGBA, 20 ARGB
    const int bpp = cs == 1 ? 1 : cs == 2 ? 3 : 4, off = cs == 20 ? 1 : 0, comp = cs == 1 ? 1 : 3;
    if (pitch < w * bpp || (cs != 1 && cs != 2 && cs != 10 && cs != 20)) return ret(c, ERR_ARG);
    if (bpp == 4) cellGcm_cpu_read_local(src, pitch, w, h);   // the portrait is a render target
    std::vector<uint8_t> px((size_t)w * h * comp), jpg;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* s = vm_base + src + y * pitch; uint8_t* d = &px[(size_t)y * w * comp];
        for (uint32_t x = 0; x < w; x++, s += bpp, d += comp) for (int k = 0; k < comp; k++) d[k] = s[off + k];
    }
    if (!stbi_write_jpg_to_func(put, &jpg, (int)w, (int)h, comp, px.data(), (int)q)) return ret(c, ERR_FATAL);
    const uint32_t where = rd32(out), name = rd32(out + 4), buf = rd32(out + 8), limit = rd32(out + 12);
    uint32_t state = 0;
    if (where == 0) {
        char host[1024]; FILE* f = nullptr;
        if (name && ps3_fs_host_path((const char*)vm_base + name, host, sizeof host)) f = fopen(host, "wb");
        if (!f || fwrite(jpg.data(), 1, jpg.size(), f) != jpg.size()) state = ERR_FATAL;
        if (f) fclose(f);
    } else {
        // A lower quality rather than a picture that does not fit.
        while (jpg.size() > limit && q > 20) { q -= 15; jpg.clear(); stbi_write_jpg_to_func(put, &jpg, (int)w, (int)h, comp, px.data(), (int)q); }
        if (!buf || jpg.size() > limit) state = ERR_FATAL;
        else memcpy(vm_base + buf, jpg.data(), jpg.size());
    }
    fprintf(stderr, "[jpgenc] %ux%u colour %u -> %s, %u bytes%s\n", w, h, cs, where ? "memory" : "file", (unsigned)jpg.size(), state ? " FAILED" : "");
    e->done.push_back({ state, where, name, buf, limit, state ? 0u : (uint32_t)jpg.size(), h });
    ret(c, 0);
}
static void h_WaitForOutput(ppu_context* c)
{
    std::lock_guard<std::mutex> l(g_mx);
    Enc* e = enc(arg(c, 0));
    if (!e) return ret(c, ERR_ARG);
    if (arg(c, 1)) wr32(arg(c, 1), (uint32_t)e->done.size());
    ret(c, e->done.empty() ? ERR_EMPTY : 0);
}
static void h_GetStreamInfo(ppu_context* c)
{
    std::lock_guard<std::mutex> l(g_mx);
    Enc* e = enc(arg(c, 0));
    if (!e || !arg(c, 1)) return ret(c, ERR_ARG);
    if (e->done.empty()) return ret(c, ERR_EMPTY);
    for (size_t i = 0; i < e->done[0].size(); i++) wr32(arg(c, 1) + (uint32_t)i * 4, e->done[0][i]);
    e->done.erase(e->done.begin());
    ret(c, 0);
}

extern "C" void pshome_jpgenc_register(void)
{
    ps3_hle_register_ctx(0x12D9B6C5u, "cellJpgEncQueryAttr", h_QueryAttr);
    ps3_hle_register_ctx(0x6F2D371Cu, "cellJpgEncOpen", h_Open);
    ps3_hle_register_ctx(0x969FC5F7u, "cellJpgEncClose", h_Close);
    ps3_hle_register_ctx(0x2AE79BE8u, "cellJpgEncWaitForInput", h_WaitForInput);
    ps3_hle_register_ctx(0x636DC89Eu, "cellJpgEncEncodePicture", h_EncodePicture);
    ps3_hle_register_ctx(0x9B4E3A74u, "cellJpgEncWaitForOutput", h_WaitForOutput);
    ps3_hle_register_ctx(0x4262E880u, "cellJpgEncGetStreamInfo", h_GetStreamInfo);
}
