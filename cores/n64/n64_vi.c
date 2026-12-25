/*
 * n64_vi.c — the video interface: makes the picture from the framebuffer
 * the game is showing.
 *
 * The chip smooths the picture on its way out. How much of a pixel its
 * triangle covered is kept in memory beside the color; a pixel that isn't
 * fully covered is mixed with its full neighbors (anti-aliasing), the
 * dither pattern of 16-bit pictures is averaged away, and single stray
 * dots along edges are dropped ("divot").
 */
#include "n64.h"
#include <wasm_simd128.h>

#define ROW 1024                                    /* the widest picture handled */
#define PAD 8

u32 n64_picture[N64_W * N64_H_MAX];
u32 n64_height = 240, n64_interlaced;

/* A row of the framebuffer: its number, whether every pixel is fully covered,
 * and the colors and covers, with room on both sides. */
typedef struct {
    s32 y;
    u32 full;
    u32 c[ROW + 2 * PAD];
    u8 cvg[ROW + 2 * PAD];
} Row;
static Row raw[4], done[2];
/* What the registers ask for, worked out once a picture by vi_draw(). */
static u32 src_type, src_width, src_step, src_origin, smooth, dedither, divot;
static u32 work[ROW + 2 * PAD], line[N64_W + 4];

/* Eight halfwords of RDRAM, which lie in it with each pair swapped. */
static inline v128_t eight(u32 a) {
    const v128_t v = wasm_v128_load(g.ram + (a & ~3u));
    if (!(a & 2)) return wasm_i16x8_shuffle(v, v, 1, 0, 3, 2, 5, 4, 7, 6);
    return wasm_i16x8_shuffle(v, wasm_v128_load64_zero(g.ram + a + 14), 0, 3, 2, 5, 4, 7, 6, 9);
}

/* A row as it is in memory. The last four are kept. */
static const Row *raw_row(s32 y) {
    Row *r = &raw[(u32)y & 3];
    const u32 n = src_width + 8, from = PAD - 4;        /* four more on each side */
    u32 i = 0, full = 1;
    if (r->y == y) return r;
    r->y = y;
    if (src_type == 2) {
        const u32 a = src_origin + (u32)(y * (s32)src_step) * 2 - 8;
        if (a < N64_RAM - (n + 16) * 2) {
            const v128_t seven = wasm_i16x8_const_splat(7);
            for (; i < n; i += 8) {
                const v128_t c = eight((a & ~1u) + i * 2);
                const v128_t rg = wasm_v128_or(
                    wasm_v128_and(wasm_u16x8_shr(c, 8), wasm_i16x8_const_splat(0xF8)),
                    wasm_v128_and(wasm_i16x8_shl(c, 5), wasm_i16x8_const_splat((s16)0xF800)));
                const v128_t b = wasm_v128_and(wasm_i16x8_shl(c, 2), wasm_i16x8_const_splat(0xF8));
                v128_t v = seven;
                wasm_v128_store(
                    r->c + from + i, wasm_i16x8_shuffle(rg, b, 0, 8, 1, 9, 2, 10, 3, 11));
                wasm_v128_store(
                    r->c + from + i + 4, wasm_i16x8_shuffle(rg, b, 4, 12, 5, 13, 6, 14, 7, 15));
                if (smooth)
                    v = wasm_v128_and(
                        wasm_v128_or(wasm_i16x8_shl(wasm_v128_and(c, wasm_i16x8_const_splat(1)), 2),
                            wasm_v128_and(wasm_u16x8_load8x8(n64_ninth + (a >> 1) + i),
                                wasm_i16x8_const_splat(3))),
                        seven);
                wasm_v128_store64_lane(r->cvg + from + i, wasm_u8x16_narrow_i16x8(v, v), 0);
            }
        } else for (; i < n; i++) {                     /* around the end of memory */
            const u32 q = (a + i * 2) & (N64_RAM - 2), c = RAM16(q);
            r->c[from + i] = (c >> 8 & 0xF8) | (c & 0x7C0) << 5 | (c & 0x3E) << 18;
            r->cvg[from + i] = (u8)(smooth ? (c & 1) << 2 | (n64_ninth[q >> 1] & 3) : 7);
        }
    } else {
        const u32 a = src_origin + (u32)(y * (s32)src_step) * 4 - 16;
        for (; i < n; i++) {
            const u32 c = RAM32((a + i * 4) & (N64_RAM - 4));
            r->c[from + i] = BSWAP32(c) & 0xFFFFFF;
            r->cvg[from + i] = (u8)(smooth ? (c >> 5) & 7 : 7);
        }
    }
    if (smooth) for (i = 0; i < n; i++) full &= r->cvg[from + i] == 7;
    r->full = full;
    return r;
}

/* An edge pixel: moved toward the middle of its fully covered neighbors'
 * range, more so the less of it is covered. */
static u32 edge(const Row *up, const Row *at, const Row *down, u32 x) {
    const u32 c = at->c[x], w = 7 - at->cvg[x];
    u32 n[7], count = 0, out = 0, i, s;
    n[count++] = c;
#define NEAR(row, i) if (row->cvg[i] == 7) n[count++] = row->c[i]
    NEAR(up, x - 1);
    NEAR(up, x + 1);
    NEAR(at, x - 2);
    NEAR(at, x + 2);
    NEAR(down, x - 1);
    NEAR(down, x + 1);
#undef NEAR
    if (count == 1) return c;
    for (s = 0; s < 24; s += 8) {
        /* The second largest and second smallest; a neighbor that isn't
         * full counts as the pixel itself. */
        s32 me = (s32)((c >> s) & 0xFF), hi = me, hi2 = me, lo = me, lo2 = me, v;
        if (count == 7) hi2 = -1, lo2 = 256;
        for (i = 1; i < count; i++) {
            v = (s32)((n[i] >> s) & 0xFF);
            if (v > hi) { hi2 = hi; hi = v; } else if (v > hi2) hi2 = v;
            if (v < lo) { lo2 = lo; lo = v; } else if (v < lo2) lo2 = v;
        }
        v = me + (((hi2 + lo2 - 2 * me) * (s32)w + 4) >> 3);
        out |= (u32)(v & 0xFF) << s;
    }
    return out;
}

/* For each color, the middle one of three. */
static u32 median(u32 a, u32 b, u32 c) {
    u32 s, out = 0;
    for (s = 0; s < 24; s += 8) {
        u32 x = (a >> s) & 0xFF, y = (b >> s) & 0xFF, z = (c >> s) & 0xFF;
        u32 lo = x < y ? x : y, hi = x < y ? y : x;
        out |= (z < lo ? lo : z > hi ? hi : z) << s;
    }
    return out;
}

/* A row after the filters. The last two are kept. */
static const u32 *row(s32 y) {
    Row *r = &done[(u32)y & 1];
    const Row *at;
    u32 x;
    if (r->y == y) return r->c + PAD;
    r->y = y;
    at = raw_row(y);
    if (at->full && !dedither) memcpy(r->c, at->c, sizeof r->c);
    else {
        const Row *up = raw_row(y - 1), *down = raw_row(y + 1);
        if (dedither) for (x = PAD - 2; x < src_width + PAD + 2; x += 4) {
            /* Each brighter neighbor adds one 1/256 step, each darker one
             * takes one away. */
            const v128_t c = wasm_v128_load(at->c + x);
            v128_t sum = wasm_i8x16_const_splat(0), n;
#define STEP(p) \
    n = wasm_v128_load(p); \
    sum = wasm_i8x16_add(sum, wasm_i8x16_sub(wasm_u8x16_lt(n, c), wasm_u8x16_gt(n, c)))
            STEP(up->c + x - 1);
            STEP(up->c + x);
            STEP(up->c + x + 1);
            STEP(at->c + x - 1);
            STEP(at->c + x + 1);
            STEP(down->c + x - 1); STEP(down->c + x); STEP(down->c + x + 1);
#undef STEP
            wasm_v128_store(r->c + x, wasm_i8x16_add(c, sum));
        } else memcpy(r->c, at->c, sizeof r->c);
        if (!at->full) {
            for (x = PAD - 1; x < src_width + PAD + 1; x++)
                if (at->cvg[x] != 7) r->c[x] = edge(up, at, down, x);
            if (divot) {
                memcpy(work, r->c, sizeof work);
                for (x = PAD; x < src_width + PAD; x++)
                    if ((at->cvg[x - 1] & at->cvg[x] & at->cvg[x + 1]) != 7)
                        r->c[x] = median(work[x - 1], work[x], work[x + 1]);
            }
        }
    }
    if (src_type == 2)
        for (x = PAD - 1; x < src_width + PAD + 2; x++) r->c[x] |= (r->c[x] >> 5) & 0x070707;
    return r->c + PAD;
}

/* Four pixels between a and b, f of 32 of the way. */
static inline v128_t mix(v128_t a, v128_t b, v128_t f) {
    const v128_t even = wasm_i32x4_const_splat(0xFF00FF), half = wasm_i16x8_const_splat(16),
                 rest = wasm_i16x8_sub(wasm_i16x8_const_splat(32), f);
#define PART(p, q) wasm_u16x8_shr(wasm_i16x8_add( \
    wasm_i16x8_add(wasm_i16x8_mul(p, rest), wasm_i16x8_mul(q, f)), half), 5)
    return wasm_v128_or(PART(wasm_v128_and(a, even), wasm_v128_and(b, even)),
                        wasm_i16x8_shl(PART(wasm_u16x8_shr(a, 8), wasm_u16x8_shr(b, 8)), 8));
#undef PART
}

/* The chip's optional brightening: the square root of the level. */
static void brighten(u32 *p, u32 n) {
    static u8 level[256];
    u32 i;
    if (!level[255])
        for (i = 0; i < 256; i++) {
            u32 s = 0;
            while ((s + 1) * (s + 1) <= i * 255) s++;
            level[i] = (u8)s;
        }
    for (i = 0; i < n; i++)
        p[i] = (u32)level[p[i] & 0xFF] | (u32)level[(p[i] >> 8) & 0xFF] << 8
            | (u32)level[(p[i] >> 16) & 0xFF] << 16 | 0xFF000000u;
}

/* Makes the picture: works out where on the screen it goes and which rows and
 * pixels of the framebuffer it takes, then scales it line by line. */
void vi_draw(void) {
    u32 pal = g.vi[6] > 550, mode = (g.vi[0] >> 8) & 3, i;
    u32 xs = g.vi[12] & 0xFFF, x_off = (g.vi[12] >> 16) & 0xFFF, ys = g.vi[13] & 0xFFF,
        y_off = (g.vi[13] >> 16) & 0xFFF;
    s32 h0 = (s32)((g.vi[9] >> 16) & 0x3FF) - (pal ? 128 : 108),
        h1 = (s32)(g.vi[9] & 0x3FF) - (pal ? 128 : 108);
    s32 v0 = (s32)((g.vi[10] >> 16) & 0x3FF) - (pal ? 44 : 34),
        v1 = (s32)(g.vi[10] & 0x3FF) - (pal ? 44 : 34);
    s32 lines = pal ? 288 : 240, y, x,
        first = h0<0 ? 0 : h0, last = h1>(s32) N64_W ? (s32)N64_W : h1, sy = (s32)y_off;
    src_type = g.vi[0] & 3;
    src_step = g.vi[2];
    src_width = ((N64_W * xs + x_off) >> 10) + 2;       /* what can be seen of a row */
    if (src_width > ROW) src_width = ROW;
    src_origin = g.vi[1];
    smooth = mode < 2;
    dedither = (g.vi[0] >> 16 & 1) && src_type == 2;
    divot = (g.vi[0] >> 4) & 1;
    /* Interlaced: both fields' lines are taken from the framebuffer shown
     * now. The first field starts one line further down in it. */
    n64_interlaced = (g.vi[0] >> 6 & 1) && ys >= 0x600;
    if ((g.vi[0] >> 6 & 1) && !n64_interlaced && src_step >= N64_W * 2 && src_width <= N64_W + 2) {
        /* The same, asked for as rows twice as long. */
        n64_interlaced = 1;
        src_step /= 2;
        ys *= 2;
        y_off *= 2;
        sy *= 2;
    }
    if (n64_interlaced) {
        lines *= 2;
        if (!(g.vi_field & 1)) {
            v0 -= 2;
            v1 -= 2;
            sy -= (s32)(ys / 2);
        }
        ys /= 2;
    } else { v0 >>= 1; v1 >>= 1; }
    n64_height = (u32)lines;
    if (src_type < 2 || !src_step || !xs || h1 <= h0) {
        for (i = 0; i < N64_W * N64_H_MAX; i++) n64_picture[i] = 0xFF000000u;
        return;
    }
    for (i = 0; i < 4; i++) raw[i].y = 0x7FFFFFFF;
    done[0].y = done[1].y = 0x7FFFFFFF;
    if (v0 < 0) sy -= v0 * (s32)ys;
    /* The chip keeps the first 8 and last 7 dots of a line black, unless the
     * line starts or ends outside the picture. Games leave scraps there. */
    if (h0 >= 0) first += 8;
    if (h1 <= (s32)N64_W) last -= 7;
    if (first > (s32)N64_W) first = N64_W;
    for (y = 0; y < lines; y++) {
        u32 *out = n64_picture + (u32)y * N64_W, p, down;
        const u32 *a, *b;
        if (y < v0 || y >= v1) {
            for (x = 0; x < (s32)N64_W; x++) out[x] = 0xFF000000u;
            continue;
        }
        a = row(sy >> 10);
        down = mode < 3 ? ((u32)sy >> 5) & 31 : 0;
        b = down ? row((sy >> 10) + 1) : a;
        sy += (s32)ys;
        for (x = 0; x < first; x++) out[x] = 0xFF000000u;
        p = (u32)(first - h0) * xs + x_off;
        if (down) {
            const v128_t f = wasm_i16x8_splat((s16)down);
            u32 i4;
            for (i4 = 0; i4 < src_width + 2; i4 += 4)
                wasm_v128_store(work + i4, mix(wasm_v128_load(a + i4), wasm_v128_load(b + i4), f));
            a = work;
        }
        for (; x < last; x += 4, p += xs * 4) {
            u32 at[4], k;
            v128_t l, r, f, c;
            for (k = 0; k < 4; k++) {
                at[k] = (p + xs * k) >> 10;
                if (at[k] > src_width) at[k] = src_width;
            }
            l = wasm_v128_load64_lane(a + at[1], wasm_v128_load64_zero(a + at[0]), 1);
            r = wasm_v128_load64_lane(a + at[3], wasm_v128_load64_zero(a + at[2]), 1);
            c = wasm_i32x4_shuffle(l, r, 0, 2, 4, 6);
            if (mode < 3) {
                f = wasm_i32x4_add(wasm_i32x4_splat((s32)p),
                    wasm_i32x4_mul(wasm_i32x4_splat((s32)xs), wasm_i32x4_const(0, 1, 2, 3)));
                f = wasm_v128_and(wasm_u32x4_shr(f, 5), wasm_i32x4_const_splat(31));
                c = mix(c, wasm_i32x4_shuffle(l, r, 1, 3, 5, 7),
                    wasm_v128_or(f, wasm_i32x4_shl(f, 16)));
            }
            wasm_v128_store(line + x, wasm_v128_or(c, wasm_i32x4_const_splat((s32)0xFF000000)));
        }
        if (last > first) { memcpy(out + first, line + first, (u32)(last - first) * 4); x = last; }
        for (; x < (s32)N64_W; x++) out[x] = 0xFF000000u;
        if (g.vi[0] & 8) brighten(out, N64_W);
    }
}
