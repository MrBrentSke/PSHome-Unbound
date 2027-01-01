/* pshome_lzma.h -- compact LZMA1 decoder (own implementation of the published format).
 * Home's object catalogue uses Sony Edge LZMA: 13-byte header (props, dictionary size,
 * 64-bit output size), then the raw stream, in 64 KB blocks. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <vector>

struct PshLzma {
    const uint8_t *p, *e; uint32_t range = 0xFFFFFFFFu, code = 0; bool bad = false;
    uint8_t byte() { if (p < e) return *p++; bad = true; return 0; }
    void norm() { if (range < (1u << 24)) { range <<= 8; code = code << 8 | byte(); } }
    int bit(uint16_t& m) {
        norm(); const uint32_t b = (range >> 11) * m;
        if (code < b) { range = b; m += (2048 - m) >> 5; return 0; }
        range -= b; code -= b; m -= m >> 5; return 1;
    }
    uint32_t direct(int n) { uint32_t r = 0; while (n--) { norm(); range >>= 1; const uint32_t t = code >= range; if (t) code -= range; r = r << 1 | t; } return r; }
    uint32_t tree(uint16_t* t, int n) { uint32_t m = 1; for (int i = 0; i < n; i++) m = m << 1 | bit(t[m]); return m - (1u << n); }
    uint32_t rtree(uint16_t* t, int n) { uint32_t m = 1, r = 0; for (int i = 0; i < n; i++) { const uint32_t b = bit(t[m]); m = m << 1 | b; r |= b << i; } return r; }
    struct Len { uint16_t c1 = 1024, c2 = 1024, lo[16][8], mid[16][8], hi[256]; Len() { for (auto& a : lo) for (auto& x : a) x = 1024; for (auto& a : mid) for (auto& x : a) x = 1024; for (auto& x : hi) x = 1024; } };
    uint32_t len(Len& l, uint32_t ps) { if (!bit(l.c1)) return tree(l.lo[ps], 3); if (!bit(l.c2)) return 8 + tree(l.mid[ps], 3); return 16 + tree(l.hi, 8); }
};

/* Decodes exactly `total` bytes; returns the number produced. */
static size_t pshome_lzma(uint8_t* out, size_t total, const uint8_t* in, size_t n, uint8_t props)
{
    if (props >= 225 || n < 5) return 0;
    const int lc = props % 9, lp = props / 9 % 5, pb = props / 45;
    PshLzma d; d.p = in; d.e = in + n; d.byte(); for (int i = 0; i < 4; i++) d.code = d.code << 8 | d.byte();
    std::vector<uint16_t> lit((size_t)0x300 << (lc + lp), 1024);
    uint16_t isMatch[12][16], isRep[12], rep0[12], rep1[12], rep2[12], rep0long[12][16], slot[4][64], spec[128], align[16];
    auto init = [](uint16_t* a, size_t k) { while (k--) *a++ = 1024; };
    init(&isMatch[0][0], 192); init(isRep, 12); init(rep0, 12); init(rep1, 12); init(rep2, 12); init(&rep0long[0][0], 192); init(&slot[0][0], 256); init(spec, 128); init(align, 16);
    PshLzma::Len ml, rl; uint32_t r0 = 0, r1 = 0, r2 = 0, r3 = 0; int st = 0; size_t o = 0;
    while (o < total && !d.bad) {
        const uint32_t ps = (uint32_t)o & ((1u << pb) - 1);
        if (!d.bit(isMatch[st][ps])) {
            const uint32_t prev = o ? out[o - 1] : 0;
            uint16_t* t = &lit[(size_t)0x300 * ((((uint32_t)o & ((1u << lp) - 1)) << lc) + (prev >> (8 - lc)))];
            uint32_t s = 1;
            if (st >= 7) {
                if (r0 >= o) return o;
                uint32_t mb = out[o - r0 - 1];
                do { const uint32_t b = mb >> 7 & 1; mb <<= 1; const uint32_t x = d.bit(t[((1 + b) << 8) + s]); s = s << 1 | x; if (x != b) break; } while (s < 0x100);
            }
            while (s < 0x100) s = s << 1 | d.bit(t[s]);
            out[o++] = (uint8_t)s; st = st < 4 ? 0 : st < 10 ? st - 3 : st - 6; continue;
        }
        uint32_t l;
        if (d.bit(isRep[st])) {
            if (!d.bit(rep0[st])) {
                if (!d.bit(rep0long[st][ps])) { if (r0 >= o) return o; out[o] = out[o - r0 - 1]; o++; st = st < 7 ? 9 : 11; continue; }
            } else {
                uint32_t x;
                if (!d.bit(rep1[st])) x = r1; else { if (!d.bit(rep2[st])) x = r2; else { x = r3; r3 = r2; } r2 = r1; }
                r1 = r0; r0 = x;
            }
            l = d.len(rl, ps); st = st < 7 ? 8 : 11;
        } else {
            r3 = r2; r2 = r1; r1 = r0; l = d.len(ml, ps); st = st < 7 ? 7 : 10;
            const uint32_t sl = d.tree(slot[l < 4 ? l : 3], 6);
            if (sl < 4) r0 = sl;
            else {
                const int nb = (int)(sl >> 1) - 1; r0 = (2 | (sl & 1)) << nb;
                if (sl < 14) r0 += d.rtree(spec + r0 - sl, nb);
                else { r0 += d.direct(nb - 4) << 4; r0 += d.rtree(align, 4); if (r0 == 0xFFFFFFFFu) return o; }
            }
        }
        if (r0 >= o) return o;
        for (l += 2; l && o < total; l--, o++) out[o] = out[o - r0 - 1];
    }
    return d.bad ? 0 : o;
}
