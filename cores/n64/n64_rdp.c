/*
 * n64_rdp.c — the RDP: draws triangles and rectangles into RDRAM.
 *
 * Original code from public descriptions of the hardware: edge walking on
 * quarter lines, coverage from eight sample points a pixel, the texture
 * memory with its tiles and filter, the color combiner, the blender and the
 * depth buffer, each at the chip's own precision where that is known.
 *
 * Colors are handled four lanes at a time (R, G, B, A as 32-bit integers).
 */
#include "n64.h"
#include <wasm_simd128.h>

typedef v128_t V;

/* Short names for the vector instructions used all over this file. */
#define SPLAT(x) wasm_i32x4_splat(x)
#define VADD(a, b) wasm_i32x4_add(a, b)
#define VSUB(a, b) wasm_i32x4_sub(a, b)
#define VMUL(a, b) wasm_i32x4_mul(a, b)
#define ALPHA_ALL(v) wasm_i32x4_shuffle(v, v, 3, 3, 3, 3)
#define WITH_ALPHA(rgb, a) wasm_i32x4_shuffle(rgb, a, 0, 1, 2, 7)
#define ALPHA(v) wasm_i32x4_extract_lane(v, 3)

/* ---- settings, unpacked from g ----
 * Everything below is worked out again from g by update_modes(), after a
 * mode command or a state load. */

/* Combiner inputs: where each value comes from. */
enum {
    IN_COMB, IN_T0, IN_T1, IN_PRIM, IN_SHADE, IN_ENV, IN_ONE, IN_ZERO, IN_NOISE,
    IN_KEYC, IN_KEYS, IN_K4, IN_K5, IN_LOD, IN_PLOD, IN_COUNT
};
#define SPLAT_A 16          /* the alpha of that input, in every lane */
/* One cycle of the color combiner: (a - b) * c + d, for color and for alpha. */
typedef struct { u8 a, b, c, d, aa, ab, ac, ad; } Cycle;

static struct {
    u32 dirty;
    u32 cycle;              /* 0 one-cycle, 1 two-cycle, 2 copy, 3 fill */
    Cycle cc[2];
    /* Which inputs are used at all, so that the others needn't be worked
     * out. */
    u32 use_t0, use_t1, use_next, use_shade, use_noise, use_lod;
    u32 persp, detail, sharpen, lod, tlut, tlut_ia, bilinear, mid;
    u32 convert, rgb_dither, alpha_dither;
    /* The blender: (p * a + m * b), each a choice, for each cycle. */
    u32 p[2], a[2], m[2], b[2];
    u32 force, alpha_cvg, cvg_x_alpha, zmode, cvg_dest, color_on_cvg, read, z_update, z_compare, aa,
        z_prim, alpha_noise, alpha_compare;
    V in[IN_COUNT];
    V blend, fog;
} m;

static u32 took;            /* time the current primitive takes */

/* A packed color as four lanes. */
static V rgba(u32 c) {
    return wasm_i32x4_make(
        (s32)(c >> 24), (s32)((c >> 16) & 255), (s32)((c >> 8) & 255), (s32)(c & 255));
}

/* The chip's 9-bit values: above 17F they are negative. */
static inline V extend(V r) {
    r = wasm_v128_and(r, SPLAT(0x1FF));
    return VSUB(r, wasm_v128_and(wasm_i32x4_ge(r, SPLAT(0x180)), SPLAT(0x200)));
}

/* Unpacks the mode, combiner and color registers into `m`. The tables turn each
 * field's number into an input. */
static void update_modes(void) {
    static const u8 rgb_a[16] = {IN_COMB, IN_T0, IN_T1, IN_PRIM, IN_SHADE, IN_ENV, IN_ONE, IN_NOISE,
        IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO};
    static const u8 rgb_b[16] = {IN_COMB, IN_T0, IN_T1, IN_PRIM, IN_SHADE, IN_ENV, IN_KEYC, IN_K4,
        IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO};
    static const u8 rgb_c[32] = {IN_COMB, IN_T0, IN_T1, IN_PRIM, IN_SHADE, IN_ENV, IN_KEYS,
        IN_COMB | SPLAT_A, IN_T0 | SPLAT_A, IN_T1 | SPLAT_A, IN_PRIM | SPLAT_A, IN_SHADE | SPLAT_A,
        IN_ENV | SPLAT_A, IN_LOD, IN_PLOD, IN_K5, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO,
        IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO, IN_ZERO,
        IN_ZERO};
    static const u8 rgb_d[8] = {IN_COMB, IN_T0, IN_T1, IN_PRIM, IN_SHADE, IN_ENV, IN_ONE, IN_ZERO};
    static const u8 alpha_c[8] = {
        IN_LOD, IN_T0, IN_T1, IN_PRIM, IN_SHADE, IN_ENV, IN_PLOD, IN_ZERO};
    u32 h = g.comb_hi, l = g.comb_lo, o = g.som_hi, i;
    u8 all[16];
    m.dirty = 0;
    m.cc[0] = (Cycle){rgb_a[(h >> 20) & 15], rgb_b[l >> 28], rgb_c[(h >> 15) & 31],
        rgb_d[(l >> 15) & 7], rgb_d[(h >> 12) & 7], rgb_d[(l >> 12) & 7], alpha_c[(h >> 9) & 7],
        rgb_d[(l >> 9) & 7]};
    m.cc[1] = (Cycle){rgb_a[(h >> 5) & 15], rgb_b[(l >> 24) & 15], rgb_c[h & 31],
        rgb_d[(l >> 6) & 7], rgb_d[(l >> 21) & 7], rgb_d[(l >> 3) & 7], alpha_c[(l >> 18) & 7],
        rgb_d[l & 7]};
    m.cycle = (o >> 20) & 3;
    memcpy(all, m.cc, 16);
    m.use_t0 = m.use_t1 = m.use_next = m.use_shade = m.use_noise = m.use_lod = 0;
    for (i = m.cycle == 1 ? 0 : 8; i < 16; i++) {
        u32 s = all[i] & 15;
        /* The textures move along a pipe: by the last cycle, "texture 1" is
         * the next pixel's texture 0, and in the second of two cycles
         * "texture 0" is what texture 1 was. */
        if (s == IN_T0) { if (i < 8 || m.cycle != 1) m.use_t0 = 1; else m.use_t1 = 1; }
        if (s == IN_T1) { if (i < 8) m.use_t1 = 1; else m.use_next = 1; }
        if (s == IN_SHADE) m.use_shade = 1;
        if (s == IN_NOISE) m.use_noise = 1;
        if (s == IN_LOD) m.use_lod = 1;
    }
    m.persp = (o >> 19) & 1;
    m.detail = (o >> 18) & 1;
    m.sharpen = (o >> 17) & 1;
    m.lod = (o >> 16) & 1;
    m.tlut = (o >> 15) & 1;
    m.tlut_ia = (o >> 14) & 1;
    m.bilinear = (o >> 13) & 1;
    m.mid = (o >> 12) & 1;
    m.convert = !((o >> 11) & 1);
    m.rgb_dither = (o >> 6) & 3; m.alpha_dither = (o >> 4) & 3;
    o = g.som_lo;
    m.p[0] = o >> 30;
    m.p[1] = (o >> 28) & 3;
    m.a[0] = (o >> 26) & 3;
    m.a[1] = (o >> 24) & 3;
    m.m[0] = (o >> 22) & 3;
    m.m[1] = (o >> 20) & 3;
    m.b[0] = (o >> 18) & 3;
    m.b[1] = (o >> 16) & 3;
    m.force = (o >> 14) & 1;
    m.alpha_cvg = (o >> 13) & 1;
    m.cvg_x_alpha = (o >> 12) & 1;
    m.zmode = (o >> 10) & 3;
    m.cvg_dest = (o >> 8) & 3;
    m.color_on_cvg = (o >> 7) & 1;
    m.read = (o >> 6) & 1;
    m.z_update = (o >> 5) & 1;
    m.z_compare = (o >> 4) & 1;
    m.aa = (o >> 3) & 1;
    m.z_prim = (o >> 2) & 1;
    m.alpha_noise = (o >> 1) & 1;
    m.alpha_compare = o & 1;
    /* The blender may use the shade's alpha. */
    if (m.a[0] == 2 || (m.a[1] == 2 && m.cycle == 1)) m.use_shade = 1;
    m.in[IN_PRIM] = rgba(g.col_prim);
    m.in[IN_ENV] = rgba(g.col_env);
    m.in[IN_ONE] = SPLAT(0x100);
    m.in[IN_ZERO] = m.in[IN_NOISE] = m.in[IN_COMB] = m.in[IN_T0] = m.in[IN_T1] = m.in[IN_SHADE] =
        SPLAT(0);
    m.in[IN_KEYC] = wasm_i32x4_make((s32)g.key_c[0], (s32)g.key_c[1], (s32)g.key_c[2], 0);
    m.in[IN_KEYS] = wasm_i32x4_make((s32)g.key_s[0], (s32)g.key_s[1], (s32)g.key_s[2], 0);
    m.in[IN_K4] = extend(SPLAT(g.k4)); m.in[IN_K5] = SPLAT(g.k5);
    m.in[IN_LOD] = SPLAT(0); m.in[IN_PLOD] = SPLAT((s32)g.prim_lodfrac);
    m.blend = rgba(g.col_blend); m.fog = rgba(g.col_fog);
}

/* ---- depth values ----
 * The buffer holds 18-bit depths as 14-bit floating point numbers. */

static inline u32 z_encode(u32 z) {
    u32 ones = (u32)__builtin_clz(~(z << 14) | 1), e = ones > 7 ? 7 : ones, sh = e >= 6 ? 0 : 6 - e;
    return e << 11 | ((z >> sh) & 0x7FF);
}
static inline u32 z_decode(u32 v) {
    static const u32 base[8] = { 0, 0x20000, 0x30000, 0x38000, 0x3C000, 0x3E000, 0x3F000, 0x3F800 };
    u32 e = (v >> 11) & 7, sh = e >= 6 ? 0 : 6 - e;
    return base[e] + ((v & 0x7FF) << sh);
}

/* ---- textures ---- */

/* How a tile's texels are to be read. */
enum {
    TF_RGBA16, TF_RGBA32, TF_YUV16, TF_IA4, TF_IA8, TF_IA16, TF_I4, TF_I8, TF_CI4, TF_CI8,
    TF_CI16, TF_CI32
};

/* A tile made ready for reading. */
typedef struct {
    const Tile *t;
    u32 kind;
    u32 base, line;         /* bytes */
    u32 pal;
    s32 max_s, max_t;       /* the last texel inside, when clamping */
    u32 clamp_s, clamp_t;
    u32 and_s, and_t;
} Sampler;

/* Makes a tile ready: its texture format, and its limits worked out once. */
static void sampler_set(Sampler *s, u32 n) {
    const Tile *t = &g.tile[n & 7];
    s->t = t;
    if (m.tlut)
        s->kind = t->size == 0 ? TF_CI4 : t->size == 1 ? TF_CI8 : t->size == 2 ? TF_CI16 : TF_CI32;
    else if (t->size == 3) s->kind = TF_RGBA32;
    else if (t->size == 2) s->kind = t->fmt == 0 ? TF_RGBA16 : t->fmt == 1 ? TF_YUV16 : TF_IA16;
    else if (t->fmt == 3) s->kind = t->size ? TF_IA8 : TF_IA4;
    else s->kind = t->size ? TF_I8 : TF_I4;
    s->base = t->tmem * 8;
    s->line = t->line * 8;
    s->pal = t->pal * 16;
    s->clamp_s = t->cs || !t->mask_s;
    s->clamp_t = t->ct || !t->mask_t;
    s->max_s = (s32)(((t->sh >> 2) - (t->sl >> 2)) & 0x3FF);
    s->max_t = (s32)(((t->th >> 2) - (t->tl >> 2)) & 0x3FF);
    s->and_s = t->mask_s ? (1u << (t->mask_s > 10 ? 10 : t->mask_s)) - 1 : 0xFFFFFFFFu;
    s->and_t = t->mask_t ? (1u << (t->mask_t > 10 ? 10 : t->mask_t)) - 1 : 0xFFFFFFFFu;
}

static inline u32 tm8(u32 a) { return (g.tmem[(a >> 1) & 0x7FF] >> ((a & 1) ? 0 : 8)) & 255; }

/* Texels as 32-bit R, G, B, A. */
static inline u32 expand16(u32 c) {
    u32 r = c >> 11, gr = (c >> 6) & 31, b = (c >> 1) & 31;
    return (r << 3 | r >> 2) << 24 | (gr << 3 | gr >> 2) << 16 | (b << 3 | b >> 2) << 8
        | ((c & 1) ? 255 : 0);
}
static inline u32 expand_ia(u32 c) { return (c >> 8) * 0x01010100u | (c & 255); }
static inline u32 lookup(u32 i) {
    u32 c = g.tmem[0x400 + (i & 255) * 4];
    return m.tlut_ia ? expand_ia(c) : expand16(c);
}

/* One texel. Odd lines have the two halves of each 64-bit word swapped. */
static u32 texel(const Sampler *s, u32 x, u32 y) {
    u32 row = s->base + y * s->line, flip = (y & 1) * 4, a, v;
    switch (s->kind) {
    case TF_RGBA16: return expand16(g.tmem[(((row + x * 2) ^ flip) >> 1) & 0x7FF]);
    case TF_IA16: return expand_ia(g.tmem[(((row + x * 2) ^ flip) >> 1) & 0x7FF]);
    case TF_RGBA32:
        a = (((row + x * 2) ^ flip) >> 1) & 0x3FF;
        return (u32)g.tmem[a] << 16 | g.tmem[a | 0x400];
    case TF_CI4:
        a = (row + (x >> 1)) ^ flip;
        v = (tm8(a & 0x7FF) >> ((x & 1) ? 0 : 4)) & 15;
        return lookup(s->pal | v);
    case TF_CI8: return lookup(tm8(((row + x) ^ flip) & 0x7FF));
    case TF_CI16: return lookup(g.tmem[(((row + x * 2) ^ flip) >> 1) & 0x3FF] >> 8);
    case TF_CI32: return lookup(g.tmem[(((row + x * 2) ^ flip) >> 1) & 0x3FF] >> 8);
    case TF_I4:
        v = (tm8((row + (x >> 1)) ^ flip) >> ((x & 1) ? 0 : 4)) & 15;
        return v * 0x11111111u;
    case TF_I8: return tm8((row + x) ^ flip) * 0x01010101u;
    case TF_IA4:
        v = (tm8((row + (x >> 1)) ^ flip) >> ((x & 1) ? 0 : 4)) & 15;
        a = v >> 1;
        a = a << 5 | a << 2 | a >> 1;
        return a * 0x01010100u | ((v & 1) ? 255 : 0);
    case TF_IA8:
        v = tm8((row + x) ^ flip);
        return (v >> 4) * 0x11111100u | (v & 15) * 17;
    case TF_YUV16: {
        u32 uv = g.tmem[(((row + (x & ~1u)) ^ flip) >> 1) & 0x3FF],
            yy = tm8((((row + x) ^ flip) & 0x7FF) | 0x800);
        return (uv >> 8) << 24 | (uv & 255) << 16 | yy << 8 | yy;
    }
    }
    return 0;
}

/* A packed color as four lanes, R first. */
static inline V spread(u32 c) {
    V v = wasm_i32x4_make((s32)c, 0, 0, 0);
    v = wasm_i8x16_shuffle(v, SPLAT(0), 3, 16, 16, 16, 2, 16, 16, 16, 1, 16, 16, 16, 0, 16, 16, 16);
    return v;
}

/* A tile's shift: up to 10 makes the coordinate smaller, above that larger. */
static inline s32 shift_coord(s32 v, u32 sh) {
    if (sh < 11) return (s32)(s16)v >> sh;
    return (s32)(s16)(v << (16 - sh));
}

/* One axis: the texel before and after, and the fraction (of 32) between. */
static inline void axis(s32 c, u32 lo, u32 hi, u32 clamp, s32 last, u32 mask_bits, u32 and_,
    u32 mirror, u32 *t0, u32 *t1, s32 *frac) {
    s32 i, over = (c >> 3) >= (s32)hi;
    c -= (s32)(lo << 3);
    *frac = c & 31;
    i = c >> 5;
    if (clamp) {
        if (over) { i = last; *frac = 0; }
        else if (i < 0) { i = 0; *frac = 0; }
    }
    if (mask_bits) {
        u32 a = (u32)i, b = (u32)i + 1;
        if (mirror) {
            if ((a >> mask_bits) & 1) a = ~a;
            if ((b >> mask_bits) & 1) b = ~b;
        }
        *t0 = a & and_;
        *t1 = b & and_;
    } else { *t0 = (u32)i; *t1 = (u32)i + 1; }
}

/* Video colors to RGB, with the game's factors. */
static V yuv_convert(V t) {
    s32 u = wasm_i32x4_extract_lane(t, 0) - 128, v = wasm_i32x4_extract_lane(t, 1) - 128,
        y = wasm_i32x4_extract_lane(t, 2);
    return wasm_i32x4_make(y + ((g.k0 * v + 128) >> 8), y + ((g.k1 * u + g.k2 * v + 128) >> 8),
                           y + ((g.k3 * u + 128) >> 8), y);
}

/* A tile's color at a point: one texel, or the chip's filter over the three
 * nearest. */
static V sample(const Sampler *s, s32 cs, s32 ct) {
    const Tile *t = s->t;
    u32 x0, x1, y0, y1;
    s32 fs, ft;
    V r;
    axis(shift_coord(cs, t->shift_s), t->sl, t->sh, s->clamp_s, s->max_s, t->mask_s, s->and_s,
        t->ms, &x0, &x1, &fs);
    axis(shift_coord(ct, t->shift_t), t->tl, t->th, s->clamp_t, s->max_t, t->mask_t, s->and_t,
        t->mt, &y0, &y1, &ft);
    if (!m.bilinear || !(fs | ft)) r = spread(texel(s, x0, y0));
    else {
        V a = spread(texel(s, x1, y0)), b = spread(texel(s, x0, y1)), half = SPLAT(16);
        if (m.mid && fs == 16 && ft == 16) {
            V c = spread(texel(s, x0, y0)), d = spread(texel(s, x1, y1));
            r = wasm_i32x4_shr(VADD(VADD(VADD(a, b), VADD(c, d)), SPLAT(2)), 2);
        } else if (fs + ft >= 32) {
            V c = spread(texel(s, x1, y1));
            r = VADD(VMUL(VSUB(b, c), SPLAT(32 - fs)), VMUL(VSUB(a, c), SPLAT(32 - ft)));
            r = VADD(c, wasm_i32x4_shr(VADD(r, half), 5));
        } else {
            V c = spread(texel(s, x0, y0));
            r = VADD(VMUL(VSUB(a, c), SPLAT(fs)), VMUL(VSUB(b, c), SPLAT(ft)));
            r = VADD(c, wasm_i32x4_shr(VADD(r, half), 5));
        }
    }
    if (m.convert && s->kind == TF_YUV16) r = yuv_convert(r);
    return r;
}

/* ---- primitives ---- */

/* The values that change across a primitive: color, texture, depth. */
enum { A_R, A_G, A_B, A_A, A_S, A_T, A_W, A_Z, A_COUNT };

/* A triangle or rectangle: its edges, and the values at its top with their
 * steps along a line (dx), along the long edge (de) and down (dy). */
typedef struct {
    u32 left_major;         /* the long edge is on the left */
    s32 yh, ym, yl;         /* quarter lines */
    s32 xh, xm, xl, dxh, dxm, dxl;      /* 16.16 */
    s32 v[A_COUNT], dx[A_COUNT], de[A_COUNT], dy[A_COUNT];
    u32 shade, tex, depth;
    u32 tile, levels;
    u32 rect;
} Prim;

static Prim pr;
static s32 at[A_COUNT];                 /* the attributes at this line's first pixel */
static s32 at_x;                        /* which pixel that is */
/* Covered sample points of each pixel, and whether its first one is. There is
 * room around them, for drawing four pixels at a time. */
static u8 cover_room[1024 + 16], center_room[1024 + 16];
#define cover (cover_room + 8)
#define center (center_room + 8)
static u32 dz_pix, dz_log;
static Sampler samp[8];
static u32 samp_ready;

/* A tile's sampler, made at its first use after a change. */
static inline Sampler *sampler(u32 n) {
    n &= 7;
    if (!(samp_ready & (1u << n))) { sampler_set(&samp[n], n); samp_ready |= 1u << n; }
    return &samp[n];
}

/* The chip's random numbers. These always start alike, so a game plays the same
 * each time. */
static u32 noise(void) {
    g.dp_noise = g.dp_noise * 1103515245u + 12345u;
    return (g.dp_noise >> 16) & 0xFFFF;
}

static inline s32 clamp9(s32 v) {       /* the chip's 9-bit color limit */
    v &= 0x1FF;
    return v < 0x180 ? (v > 255 ? 255 : v) : 0;
}

/* The same for four lanes. */
static inline V limit(V v) {
    v = wasm_v128_and(v, SPLAT(0x1FF));
    v = wasm_v128_andnot(v, wasm_i32x4_ge(v, SPLAT(0x180)));
    return wasm_i32x4_min(v, SPLAT(255));
}

/* A combiner input: its color, or its alpha in every lane, and the alpha. */
static inline V operand(const V *in, u32 rgb, u32 a) {
    V v = in[rgb & 15];
    if (rgb & SPLAT_A) v = ALPHA_ALL(v);
    return WITH_ALPHA(v, in[a]);
}

/* One cycle of the combiner. */
static inline V combine(const V *in, const Cycle *c) {
    V a = operand(in, c->a, c->aa), b = operand(in, c->b, c->ab), cc = operand(in, c->c, c->ac),
      d = operand(in, c->d, c->ad), r;
    /* The multiplier is a plain signed 9-bit number. */
    cc = wasm_i32x4_shr(wasm_i32x4_shl(cc, 23), 23);
    r = VADD(wasm_i32x4_shr(VADD(VMUL(VSUB(a, b), cc), SPLAT(0x80)), 8), d);
    return r;
}

/* ---- the framebuffer ---- */

/* A pixel of the framebuffer, with how much of it was covered. */
typedef struct {
    u32 addr;
    u32 cvg;
    V color;
} Dest;

/* The pixel already in the frame buffer. Its coverage is partly in the ninth
 * bits. */
static inline void dest_read(Dest *d, u32 need_color) {
    u32 a = d->addr;
    if (g.ci_size == 2) {
        u32 c = RAM16(a & (N64_RAM - 2)), h = n64_ninth[(a & (N64_RAM - 1)) >> 1];
        d->cvg = m.read ? (c & 1) << 2 | (h & 3) : 7;
        if (need_color)
            d->color = wasm_i32x4_make((s32)((c >> 8) & 0xF8), (s32)((c >> 3) & 0xF8),
                (s32)((c << 2) & 0xF8), (s32)(d->cvg << 5));
    } else if (g.ci_size == 3) {
        u32 c = RAM32(a & (N64_RAM - 4));
        d->cvg = m.read ? (c >> 5) & 7 : 7;
        if (need_color)
            d->color = wasm_i32x4_make(
                (s32)(c >> 24), (s32)((c >> 16) & 255), (s32)((c >> 8) & 255), (s32)(d->cvg << 5));
    } else {
        u32 c = RAM8(a & (N64_RAM - 1));
        d->cvg = 7;
        d->color = wasm_i32x4_make((s32)c, (s32)c, (s32)c, 0xE0);
    }
}

static inline void dest_write(u32 a, V v, u32 cvg) {
    u32 r = (u32)wasm_i32x4_extract_lane(v, 0), gr = (u32)wasm_i32x4_extract_lane(v, 1),
        b = (u32)wasm_i32x4_extract_lane(v, 2);
    if (g.ci_size == 2) {
        u32 c;
        if (g.ci_fmt == 0) c = (r >> 3) << 11 | (gr >> 3) << 6 | (b >> 3) << 1 | cvg >> 2;
        else c = r << 8 | cvg << 5;
        RAM16(a & (N64_RAM - 2)) = (u16)c;
        n64_ninth[(a & (N64_RAM - 1)) >> 1] = (u8)(cvg & 3);
    } else if (g.ci_size == 3) RAM32(a & (N64_RAM - 4)) = r << 24 | gr << 16 | b << 8 | cvg << 5;
    else RAM8(a & (N64_RAM - 1)) = (u8)((a & 1) ? gr : r);
}

/* The two dither patterns, 4 by 4: "magic square" and Bayer. */
static const u8 dither_magic[16] = { 0, 6, 1, 7, 4, 2, 5, 3, 3, 5, 2, 4, 7, 1, 6, 0 };
static const u8 dither_bayer[16] = { 0, 4, 1, 5, 4, 0, 5, 1, 3, 7, 2, 6, 7, 3, 6, 2 };

/* The level of detail at a point, from how far the coordinates move to the
 * next pixel and the next line: which two tiles, and the blend. */
static u32 level_of_detail(s32 s, s32 t, s32 sx, s32 tx, s32 sy, s32 ty, u32 *t0, u32 *t1) {
    s32 a = sx - s, b = tx - t, c = sy - s, d = ty - t, lod;
    u32 l, frac, magnify, distant, max = pr.levels;
    a = a < 0 ? ~a : a;
    b = b < 0 ? ~b : b;
    c = c < 0 ? ~c : c;
    d = d < 0 ? ~d : d;
    if (b > a) a = b;
    if (d > c) c = d;
    lod = a > c ? a : c;
    if (lod > 0x7FFF) lod = 0x7FFF;
    if (lod < (s32)g.prim_minlev) lod = (s32)g.prim_minlev;
    magnify = lod < 32;
    l = magnify ? 0 : 31 - (u32)__builtin_clz(((u32)lod >> 5) & 0xFF ? ((u32)lod >> 5) & 0xFF : 1);
    distant = (lod & 0x6000) || l >= max;
    frac = (((u32)lod << 3) >> l) & 0xFF;
    if (!m.sharpen && !m.detail) { if (distant) frac = 0xFF; else if (magnify) frac = 0; }
    if (distant) l = max;
    if (m.sharpen && magnify) frac |= 0xFFFFFF00u;
    if (m.lod) {
        if (!m.detail) {
            *t0 = pr.tile + l;
            *t1 = distant || (!m.sharpen && magnify) ? *t0 : *t0 + 1;
        } else {
            *t0 = pr.tile + l + (magnify ? 0 : 1);
            *t1 = pr.tile + l + (!distant && !magnify ? 2 : 1);
        }
    }
    return frac;
}

/* A texture coordinate over W, by way of 1/W, limited to 16 bits. */
static inline s32 divide(s32 v, float inv, s32 w) {
    s32 r;
    if (w <= 0) return v < 0 ? -0x8000 : 0x7FFF;
    r = (s32)((float)v * inv);
    return r > 0x7FFF ? 0x7FFF : r < -0x8000 ? -0x8000 : r;
}

/* A blender color: the pixel, the framebuffer, or one of two set colors. */
static inline V blend_pick(u32 which, V pixel, V mem) {
    return which == 0 ? pixel : which == 1 ? mem : which == 2 ? m.blend : m.fog;
}

/* One line of a one- or two-cycle primitive, pixels x0 to x1. */
static inline __attribute__((always_inline)) void draw_line(
    const u32 two, const u32 textured, s32 y, s32 x0, s32 x1) {
    const u32 bytes = g.ci_size == 3 ? 4 : g.ci_size == 2 ? 2 : 1;
    const u32 row = (u32)y * g.ci_width;
    const u32 want_lod = textured && (m.lod || m.use_lod);
    const u32 need_z = m.z_compare || m.z_update;
    const u32 last = two ? 1 : 0;
    const u32 mem_blend = m.p[last] == 1 || m.m[last] == 1 || m.b[last] == 1
        || (two && (m.p[0] == 1 || m.m[0] == 1));
    V in[IN_COUNT];
    s32 x;
    s32 r = at[A_R] + (x0 - at_x) * pr.dx[A_R], gr = at[A_G] + (x0 - at_x) * pr.dx[A_G],
        b = at[A_B] + (x0 - at_x) * pr.dx[A_B], al = at[A_A] + (x0 - at_x) * pr.dx[A_A];
    s32 s = at[A_S] + (s32)((u32)(x0 - at_x) * (u32)pr.dx[A_S]),
        t = at[A_T] + (s32)((u32)(x0 - at_x) * (u32)pr.dx[A_T]),
        w = at[A_W] + (s32)((u32)(x0 - at_x) * (u32)pr.dx[A_W]);
    s32 z = at[A_Z] + (s32)((u32)(x0 - at_x) * (u32)pr.dx[A_Z]);
    memcpy(in, m.in, sizeof in);
    for (x = x0; x <= x1; x++, r += pr.dx[A_R], gr += pr.dx[A_G], b += pr.dx[A_B], al += pr.dx[A_A],
        s = (s32)((u32)s + (u32)pr.dx[A_S]), t = (s32)((u32)t + (u32)pr.dx[A_T]),
        w = (s32)((u32)w + (u32)pr.dx[A_W]), z = (s32)((u32)z + (u32)pr.dx[A_Z])) {
        u32 cvg = cover[x], shade_a, zaddr = 0, sz = 0, blend_en, overflow, tile0 = pr.tile,
            tile1 = pr.tile + 1;
        s32 alpha, dith = 7, adith = 0;
        Dest d;
        V c, out, next = SPLAT(0);
        if (!cvg) continue;
        d.addr = g.ci_addr + (row + (u32)x) * bytes;

        /* ---- depth first: it needs nothing else, and often ends here ---- */
        if (m.z_prim) sz = (g.prim_z & 0x7FFF) << 3;
        else if (need_z) {
            s32 zz = z >> 13;
            if (cvg != 8) zz = (s32)((u32)z + (u32)(((pr.dx[A_Z] >> 2) + (pr.dy[A_Z] >> 2)))) >> 13;
            zz &= 0x7FFFF;
            sz = zz < 0x40000 ? (u32)zz : zz < 0x60000 ? 0x3FFFF : 0;
        }
        dest_read(&d, mem_blend);
        zaddr = (g.zi_addr + (row + (u32)x) * 2) & (N64_RAM - 2);
        if (m.z_compare) {
            u32 raw = RAM16(zaddr), oz = z_decode(raw >> 2), exp = raw >> 13;
            u32 dzm = 1u << ((raw & 3) << 2 | (n64_ninth[zaddr >> 1] & 3)), coplanar = 0, dzn,
                farther, nearer, front, far;
            if (exp < 3) {
                if (dzm != 0x8000) { dzm <<= 1; if (dzm < (16u >> exp)) dzm = 16u >> exp; }
                else { coplanar = 1; dzm = 0xFFFF; }
            }
            dzn = dz_pix | dzm;
            dzn = 1u << (31 - __builtin_clz(dzn | 1));
            dzn <<= 3;
            farther = coplanar || sz + dzn >= oz;
            overflow = ((d.cvg + cvg) & 8) != 0;
            blend_en = m.force || (!overflow && m.aa && farther);
            front = sz < oz;
            nearer = coplanar || (s32)(sz - dzn) <= (s32)oz;
            far = oz == 0x3FFFF;
            switch (m.zmode) {
            case 0: if (!(far || (overflow ? front : nearer))) continue; break;
            case 1:
                if (!front || !farther || !overflow) {
                    if (!(far || (overflow ? front : nearer))) continue;
                } else {
                    u32 e = (u32)__builtin_ctz(dzn >> 3), k = ((oz >> e) - (sz >> e)) & 15;
                    cvg = ((k * cvg) >> 3) & 15;
                    if (cvg > 8) cvg = 8;
                }
                break;
            case 2: if (!(front || far)) continue; break;
            default: if (!(farther && nearer && !far)) continue; break;
            }
        } else {
            overflow = ((d.cvg + cvg) & 8) != 0;
            blend_en = m.force || (!overflow && m.aa);
        }

        /* ---- texture ---- */
        if (textured) {
            s32 cs, ct, ww = w >> 16;
            float inv = m.persp && ww > 0 ? 32768.0f / (float)ww : 0.0f;
            if (m.persp) { cs = divide(s >> 16, inv, ww); ct = divide(t >> 16, inv, ww); }
            else { cs = s >> 16; ct = t >> 16; }
            if (want_lod || m.use_next) {
                s32 sx = s + pr.dx[A_S], tx = t + pr.dx[A_T], wx = (w + pr.dx[A_W]) >> 16;
                s32 sy = s + pr.dy[A_S], ty = t + pr.dy[A_T], wy = (w + pr.dy[A_W]) >> 16;
                if (m.persp) {
                    float ix = wx > 0 ? 32768.0f / (float)wx : 0.0f,
                          iy = wy > 0 ? 32768.0f / (float)wy : 0.0f;
                    sx = divide(sx >> 16, ix, wx); tx = divide(tx >> 16, ix, wx);
                    sy = divide(sy >> 16, iy, wy); ty = divide(ty >> 16, iy, wy);
                } else {
                    sx >>= 16;
                    tx >>= 16;
                    sy >>= 16;
                    ty >>= 16;
                }
                if (want_lod)
                    in[IN_LOD] = SPLAT(
                        (s32)level_of_detail(cs, ct, sx, tx, sy, ty, &tile0, &tile1));
                if (m.use_next) next = sample(sampler(tile0), sx, tx);
            }
            if (m.use_t0) in[IN_T0] = sample(sampler(tile0), cs, ct);
            if (two && m.use_t1) in[IN_T1] = sample(sampler(tile1), cs, ct);
        }

        /* ---- color ---- */
        shade_a = 0;
        if (m.use_shade) {
            s32 sr = r, sg = gr, sb = b, sa = al;
            if (cvg != 8) {                         /* taken nearer the covered part */
                sr += (pr.dx[A_R] >> 2) + (pr.dy[A_R] >> 2);
                sg += (pr.dx[A_G] >> 2) + (pr.dy[A_G] >> 2);
                sb += (pr.dx[A_B] >> 2) + (pr.dy[A_B] >> 2);
                sa += (pr.dx[A_A] >> 2) + (pr.dy[A_A] >> 2);
            }
            shade_a = (u32)clamp9(sa >> 16);
            in[IN_SHADE] = wasm_i32x4_make(
                clamp9(sr >> 16), clamp9(sg >> 16), clamp9(sb >> 16), (s32)shade_a);
        }
        if (m.use_noise) in[IN_NOISE] = SPLAT((s32)((noise() & 7) << 6 | 0x20));
        if (two) {
            in[IN_COMB] = extend(combine(in, &m.cc[0]));
            in[IN_T0] = in[IN_T1];
        }
        in[IN_T1] = next;
        c = limit(combine(in, &m.cc[1]));
        alpha = ALPHA(c);

        /* ---- dither, coverage and alpha ---- */
        if (m.rgb_dither != 3 || m.alpha_dither != 3) {
            u32 p = ((u32)y & 3) << 2 | ((u32)x & 3);
            dith = m.rgb_dither == 0 ? dither_magic[p]
                : m.rgb_dither == 1 ? dither_bayer[p]
                : m.rgb_dither == 2 ? (s32)(noise() & 7)
                : 7;
            adith = m.alpha_dither == 3 ? 0
                : m.alpha_dither == 2 ? (s32)(noise() & 7)
                : (m.rgb_dither & 1 ? dither_bayer[p] : dither_magic[p])
                    ^ (m.alpha_dither == 1 ? 7 : 0);
        }
        {
            u32 want = cvg;
            s32 ta = 0;
            if (m.cvg_x_alpha) {
                s32 a9 = alpha == 255 ? 256 : alpha;
                ta = (a9 * (s32)cvg + 4) >> 3;
                want = ((u32)ta >> 5) & 15;
            }
            if (m.alpha_cvg) { alpha = m.cvg_x_alpha ? ta : (s32)(cvg << 5); }
            else alpha += adith;
            if (alpha > 255) alpha = 255;
            if (m.alpha_compare) {
                s32 th = m.alpha_noise ? (s32)(noise() & 255) : (s32)(g.col_blend & 255);
                if (alpha < th) continue;
            }
            if (m.aa ? !want : !center[x]) continue;
            if (want != cvg) {
                cvg = want;
                overflow = ((d.cvg + cvg) & 8) != 0;
            }
        }

        /* ---- blend ---- */
        {
            u32 pass;
            V pixel = c;
            if (two) {
                V p = blend_pick(m.p[0], c, d.color), mm = blend_pick(m.m[0], c, d.color);
                s32 a = m.a[0] == 0 ? alpha
                    : m.a[0] == 1 ? (s32)(g.col_fog & 255)
                    : m.a[0] == 2 ? (s32)shade_a
                    : 0,
                    bb;
                bb = m.b[0] == 0 ? 255 - a
                    : m.b[0] == 1 ? (s32)(d.cvg << 5)
                    : m.b[0] == 2 ? 255
                    : 0;
                pixel = wasm_i32x4_shr(
                    VADD(VMUL(p, SPLAT(a >> 3)), VMUL(mm, SPLAT((bb >> 3) + 1))), 5);
                pixel = wasm_v128_and(pixel, SPLAT(255));
            }
            pass = !m.color_on_cvg || overflow;
            if (!pass) out = blend_pick(m.m[last], pixel, d.color);
            else {
                V p = blend_pick(m.p[last], pixel, d.color);
                s32 a = m.a[last] == 0 ? alpha
                    : m.a[last] == 1 ? (s32)(g.col_fog & 255)
                    : m.a[last] == 2 ? (s32)shade_a
                    : 0,
                    bb;
                bb = m.b[last] == 0 ? 255 - a
                    : m.b[last] == 1 ? (s32)(d.cvg << 5)
                    : m.b[last] == 2 ? 255
                    : 0;
                if (!blend_en || (m.b[last] == 0 && m.a[last] == 0 && a == 255)) out = p;
                else {
                    V mm = blend_pick(m.m[last], pixel, d.color), sum;
                    s32 a5 = a >> 3, b5 = bb >> 3;
                    /* coverage has only three bits */
                    if (m.b[last] == 1) { a5 &= 0x1C; b5 |= 3; }
                    sum = VADD(VMUL(p, SPLAT(a5)), VMUL(mm, SPLAT(b5 + 1)));
                    if (m.force) out = wasm_v128_and(wasm_i32x4_shr(sum, 5), SPLAT(255));
                    else {
                        float inv = 1.0f / (float)(a5 + b5 + 1);
                        out = wasm_i32x4_min(
                            wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_mul(
                                wasm_f32x4_convert_i32x4(sum), wasm_f32x4_splat(inv))),
                            SPLAT(255));
                    }
                }
            }
            if (dith != 7) {
                V low = wasm_v128_and(out, SPLAT(7)),
                  up = wasm_i32x4_min(VADD(wasm_v128_and(out, SPLAT(0xF8)), SPLAT(8)), SPLAT(255));
                out = wasm_v128_bitselect(up, out, wasm_i32x4_gt(low, SPLAT(dith)));
            }
        }

        /* ---- write ---- */
        {
            u32 fc;
            switch (m.cvg_dest) {
            case 0: fc = blend_en ? d.cvg + cvg : cvg - 1; if (fc > 7) fc = 7; break;
            case 1: fc = (d.cvg + cvg) & 7; break;
            case 2: fc = 7; break;
            default: fc = d.cvg; break;
            }
            dest_write(d.addr, out, fc);
            if (m.z_update) {
                RAM16(zaddr) = (u16)(z_encode(sz) << 2 | dz_log >> 2);
                n64_ninth[zaddr >> 1] = (u8)(dz_log & 3);
            }
        }
    }
}

/* draw_line() for one or two cycles, with and without texture. Written out four
 * times, the unused parts fall away. */
static __attribute__((noinline)) void line_1(s32 y, s32 x0, s32 x1) { draw_line(0, 0, y, x0, x1); }
static __attribute__((noinline)) void line_1t(s32 y, s32 x0, s32 x1) { draw_line(0, 1, y, x0, x1); }
static __attribute__((noinline)) void line_2(s32 y, s32 x0, s32 x1) { draw_line(1, 0, y, x0, x1); }
static __attribute__((noinline)) void line_2t(s32 y, s32 x0, s32 x1) { draw_line(1, 1, y, x0, x1); }

#include "n64_rdp_four.h"

u32 rdp_one_by_one, rdp_fours;           /* for tests: only draw_line(); lines drawn by fours */

/* A line by fours where that can be done, else a pixel at a time. */
static void line_1or4(s32 y, s32 x0, s32 x1) {
    const u32 two = m.cycle == 1, tex = pr.tex;
    if (x1 - x0 >= 3 && !rdp_one_by_one && four_can(two, tex, y, x0, x1))
        rdp_fours++, (two ? (tex ? four_2t : four_2) : (tex ? four_1t : four_1))(y, x0, x1);
    else (two ? (tex ? line_2t : line_2) : (tex ? line_1t : line_1))(y, x0, x1);
}

/* Fill mode: a line of one color, 32 bits wide. */
static void line_fill(s32 y, s32 x0, s32 x1) {
    u32 row = (u32)y * g.ci_width, c = g.col_fill;
    s32 x;
    if (g.ci_size == 2) {
        u32 a = g.ci_addr + (row + (u32)x0) * 2;
        for (x = x0; x <= x1; x++, a += 2) {
            u32 v = (a & 2) ? c & 0xFFFF : c >> 16;
            RAM16(a & (N64_RAM - 2)) = (u16)v;
            n64_ninth[(a & (N64_RAM - 1)) >> 1] = (v & 1) ? 3 : 0;
        }
    } else if (g.ci_size == 3) {
        for (x = x0; x <= x1; x++) RAM32((g.ci_addr + (row + (u32)x) * 4) & (N64_RAM - 4)) = c;
    } else {
        for (x = x0; x <= x1; x++) {
            u32 a = g.ci_addr + row + (u32)x;
            RAM8(a & (N64_RAM - 1)) = (u8)(c >> (8 * (3 - (a & 3))));
        }
    }
}

/* Copy mode: texels go to the framebuffer as they are. */
static void line_copy(s32 y, s32 x0, s32 x1) {
    u32 row = (u32)y * g.ci_width;
    const Sampler *sm = sampler(pr.tile);
    const Tile *t = sm->t;
    s32 s = at[A_S] + (x0 - at_x) * pr.dx[A_S], tt = at[A_T] + (x0 - at_x) * pr.dx[A_T], x, f;
    u32 px, py, no;
    if (g.ci_size == 1) {
        /* Eight pixels at a time: eight 8-bit texels, or the high bytes of
         * four colors from the palette, each used twice. */
        const u32 colors = m.tlut || t->size == 2;
        for (x = x0; x <= x1; x++) {
            s32 n = x - at_x, sg = (at[A_S] + (n >> 3) * pr.dx[A_S] * 4) >> 16;
            u32 c;
            axis(shift_coord(sg, t->shift_s) + ((colors ? (n & 7) >> 1 : n & 7) << 5), t->sl, t->sh,
                sm->clamp_s, sm->max_s, t->mask_s, sm->and_s, t->ms, &px, &no, &f);
            axis(shift_coord((at[A_T] + (n >> 3) * pr.dx[A_T] * 4) >> 16, t->shift_t), t->tl, t->th,
                sm->clamp_t, sm->max_t, t->mask_t, sm->and_t, t->mt, &py, &no, &f);
            c = texel(sm, px, py);
            if (colors) {
                c = (c >> 27) << 11 | ((c >> 19) & 31) << 6 | ((c >> 11) & 31) << 1
                    | ((c >> 7) & 1);
                c >>= 8;
            } else c >>= 24;
            if (m.alpha_compare && c < (g.col_blend & 255)) continue;
            RAM8((g.ci_addr + row + (u32)x) & (N64_RAM - 1)) = (u8)c;
        }
        return;
    }
    for (x = x0; x <= x1; x++, s += pr.dx[A_S], tt += pr.dx[A_T]) {
        u32 c, a;
        axis(shift_coord(s >> 16, t->shift_s), t->sl, t->sh, sm->clamp_s, sm->max_s, t->mask_s,
            sm->and_s, t->ms, &px, &no, &f);
        axis(shift_coord(tt >> 16, t->shift_t), t->tl, t->th, sm->clamp_t, sm->max_t, t->mask_t,
            sm->and_t, t->mt, &py, &no, &f);
        c = texel(sm, px, py);
        if (g.ci_size == 2) {
            if (m.alpha_compare && !(c & 0x80)) continue;
            a = (g.ci_addr + (row + (u32)x) * 2) & (N64_RAM - 2);
            RAM16(a) = (u16)((c >> 27) << 11 | ((c >> 19) & 31) << 6 | ((c >> 11) & 31) << 1
                | ((c >> 7) & 1));
            n64_ninth[a >> 1] = (c & 0x80) ? 3 : 0;
        } else RAM32((g.ci_addr + (row + (u32)x) * 4) & (N64_RAM - 4)) = c;
    }
}

/* Draws the primitive in `pr`. Goes down the edges a quarter line at a time,
 * keeps where each starts and ends (q0, q1, in quarter pixels), and at the end
 * of every line works out the cover of its pixels and draws them. */
static void raster(void) {
    s32 xa = pr.xh, xb = pr.xm, da = (pr.dxh >> 2) & ~1, db = (pr.dxm >> 2) & ~1, k, i;
    s32 top = pr.yh & ~3, end = pr.yl, ylim0 = (s32)g.sc_yh, ylim1 = (s32)g.sc_yl;
    s32 v[A_COUNT], adj[A_COUNT], q0[4], q1[4];
    u32 whole, sub_for_attr = (pr.dxh < 0) == (pr.left_major != 0) ? 3 : 0, pixels = 0;
    s32 clip0 = (s32)g.sc_xh, clip1 = (s32)g.sc_xl;
    void (*line)(s32, s32, s32);
    u32 first = pr.shade ? A_R : A_S, stop = pr.depth ? A_Z + 1 : A_Z, n;
    if (m.dirty) { update_modes(); samp_ready = 0; }
    if (m.cycle == 3) line = line_fill; else if (m.cycle == 2) line = line_copy;
    else line = line_1or4;
    whole = m.cycle >= 2;
    if (end > ylim1) end = ylim1;
    if (end > 4096) end = 4096;
    if (!pr.shade) for (n = A_R; n <= A_A; n++) at[n] = pr.dx[n] = pr.dy[n] = 0;
    if (!pr.tex) for (n = A_S; n <= A_W; n++) at[n] = pr.dx[n] = pr.dy[n] = 0;
    if (!pr.depth) at[A_Z] = pr.dx[A_Z] = pr.dy[A_Z] = 0;
    if (!pr.shade && !pr.tex) first = A_Z;
    for (n = first; n < stop; n++) {
        v[n] = pr.v[n];
        /* The colors are for the middle of a quarter line, not its top. */
        adj[n] = sub_for_attr == 3 && !pr.rect
            ? (pr.de[n] - (pr.de[n] >> 2)) - (pr.dy[n] - (pr.dy[n] >> 2))
            : 0;
    }
    /* Depth slope, as a power of two. */
    if (m.z_prim) dz_pix = g.prim_dz & 0xFFFF;
    else {
        s32 a = pr.dx[A_Z] >> 16, b = pr.dy[A_Z] >> 16;
        u32 sum = (u32)((a < 0 ? ~a : a) + (b < 0 ? ~b : b)) & 0xFFFF;
        dz_pix = sum & 0xC000 ? 0x8000
            : sum == 0 ? 1
            : sum == 1 ? 3
            : 2u << (31 - __builtin_clz(sum));
    }
    dz_log = dz_pix ? 31 - (u32)__builtin_clz(dz_pix) : 0;
    if (dz_log > 15) dz_log = 15;

    q0[0] = q0[1] = q0[2] = q0[3] = 1; q1[0] = q1[1] = q1[2] = q1[3] = 0;
    for (k = top; k < end; k++) {
        u32 sub = (u32)k & 3;
        if (k == pr.ym) { xb = pr.xl; db = (pr.dxl >> 2) & ~1; }
        if (sub == sub_for_attr) {
            s32 fr = (xa >> 8) & 0xFF;
            at_x = xa >> 16;
            for (n = first; n < stop; n++)
                at[n] = (s32)((u32)v[n] + (u32)adj[n] - (u32)((s64)pr.dx[n] * fr >> 8));
        }
        if (k >= pr.yh && k >= ylim0) {
            s32 l = pr.left_major ? xa : xb, r = pr.left_major ? xb : xa;
            if (whole) {
                q0[sub] = (l >> 16) << 2;
                q1[sub] = ((r >> 16) + 1) << 2;
                if (r < l) q1[sub] = q0[sub];
            } else {
                q0[sub] = (l + 0x3FFF) >> 14;
                q1[sub] = (r + 0x3FFF) >> 14;
            }
            if (q0[sub] < clip0) q0[sub] = clip0;
            if (q1[sub] > clip1) q1[sub] = clip1;
        } else { q0[sub] = 1; q1[sub] = 0; }
        xa += da; xb += db;
        if (sub == 3 || k == end - 1) {
            s32 lo = 0x7FFFFFFF, hi = -1, in0 = -1, in1 = 0x7FFFFFFF, y = k >> 2, x;
            for (i = 0; i < 4; i++) {
                if ((u32)i > sub) { q0[i] = 1; q1[i] = 0; }
                if (q0[i] < q1[i]) { if (q0[i] < lo) lo = q0[i]; if (q1[i] > hi) hi = q1[i]; }
                if (q0[i] > in0) in0 = q0[i];
                if (q1[i] < in1) in1 = q1[i];
            }
            /* the prim ends inside this line */
            if (sub != sub_for_attr && sub < 3 && sub_for_attr == 3) {
                s32 xe = xa + da * (s32)(2 - sub), fr = (xe >> 8) & 0xFF;
                at_x = xe >> 16;
                for (n = first; n < stop; n++)
                    at[n] = (s32)((u32)v[n] + (u32)adj[n] - (u32)((s64)pr.dx[n] * fr >> 8));
            }
            if (hi > lo && !(g.sc_field && ((u32)y & 1) != g.sc_odd)) {
                lo >>= 2; hi = (hi + 3) >> 2;           /* pixels lo to hi - 1 */
                if (hi > 1024) hi = 1024;
                if (!whole) {
                    /* fully covered from f0 to f1 - 1 */
                    s32 f0 = (in0 + 3) >> 2, f1 = in1 >> 2;
                    if (f1 < f0) f0 = f1 = hi;
                    for (x = lo; x < hi; x++) {
                        if (x == f0 && f1 > f0) {
                            memset(cover + x, 8, (u32)(f1 - f0));
                            memset(center + x, 1, (u32)(f1 - f0));
                            x = f1 - 1;
                            continue;
                        }
                        cover[x] = 0;
                        for (i = 0; i < 4; i++) {
                            s32 c0 = x * 4 + (i & 1), c1 = c0 + 2;
                            cover[x] = (u8)(cover[x] + (c0 >= q0[i] && c0 < q1[i])
                                + (c1 >= q0[i] && c1 < q1[i]));
                        }
                        center[x] = x * 4 >= q0[0] && x * 4 < q1[0];
                    }
                }
                if (hi > lo) { line(y, lo, hi - 1); pixels += (u32)(hi - lo); }
            }
            for (n = first; n < stop; n++) v[n] = (s32)((u32)v[n] + (u32)pr.de[n]);
            took += 8;
        }
    }
    /* About the time the chip takes, in CPU cycles. */
    took += 60 + (m.cycle == 3 ? pixels / 2 : m.cycle == 2 ? pixels
        : pixels * (m.cycle == 1 ? 3 : 2) + (m.z_compare ? pixels / 2 : 0));
}

/* ---- commands ---- */

/* A triangle command: three edges, then the color, texture and depth values
 * with their steps, as the letters in `op` say. */
static void triangle(const u32 *c, u32 op) {
    u32 i, at_word = 8;
    memset(&pr, 0, sizeof pr);
    pr.left_major = (c[0] >> 23) & 1;
    pr.levels = (c[0] >> 19) & 7;
    pr.tile = (c[0] >> 16) & 7;
    pr.yl = (s32)(c[0] << 18) >> 18;
    pr.ym = (s32)(c[1] << 2) >> 18;
    pr.yh = (s32)(c[1] << 18) >> 18;
    pr.xl = (s32)(c[2] << 4) >> 4; pr.dxl = (s32)(c[3] << 2) >> 2;
    pr.xh = (s32)(c[4] << 4) >> 4; pr.dxh = (s32)(c[5] << 2) >> 2;
    pr.xm = (s32)(c[6] << 4) >> 4; pr.dxm = (s32)(c[7] << 2) >> 2;
    pr.shade = (op >> 2) & 1; pr.tex = (op >> 1) & 1; pr.depth = op & 1;
    for (i = 0; i < 2; i++) {
        u32 base = i ? A_S : A_R, k;
        const u32 *p = c + at_word;
        if (!(i ? pr.tex : pr.shade)) continue;
        for (k = 0; k < (i ? 3u : 4u); k++) {
            u32 w = k >> 1, sh = (k & 1) ? 0 : 16;
#define PART(hi, lo) ((s32)(((p[(hi) + w] >> sh) & 0xFFFF) << 16 | ((p[(lo) + w] >> sh) & 0xFFFF)))
            pr.v[base + k] = PART(0, 4);
            pr.dx[base + k] = PART(2, 6);
            pr.de[base + k] = PART(8, 12);
            pr.dy[base + k] = PART(10, 14);
        }
        at_word += 16;
    }
    /* Copying takes four pixels at a time, and the step is for all four. */
    if (((g.som_hi >> 20) & 3) == 2) for (i = A_S; i <= A_W; i++) pr.dx[i] >>= 2;
    if (pr.depth) {
        const u32 *p = c + at_word;
        pr.v[A_Z] = (s32)p[0];
        pr.dx[A_Z] = (s32)p[1];
        pr.de[A_Z] = (s32)p[2];
        pr.dy[A_Z] = (s32)p[3];
    }
    raster();
}

/* A rectangle, as a primitive with upright edges. Flipped swaps S and T. */
static void rectangle(const u32 *c, u32 textured, u32 flip) {
    u32 x1 = (c[0] >> 12) & 0xFFF, y1 = c[0] & 0xFFF, x0 = (c[1] >> 12) & 0xFFF, y0 = c[1] & 0xFFF,
        cyc = (g.som_hi >> 20) & 3;
    memset(&pr, 0, sizeof pr);
    if (cyc >= 2) y1 |= 3;
    pr.rect = 1;
    pr.left_major = 1;
    pr.tile = (c[1] >> 24) & 7;
    pr.yh = (s32)y0; pr.yl = (s32)y1; pr.ym = (s32)y1;
    pr.xh = (s32)(x0 << 14); pr.xm = pr.xl = (s32)(x1 << 14);
    if (textured) {
        s32 s = (s16)(c[2] >> 16), t = (s16)c[2], ds = (s16)(c[3] >> 16), dt = (s16)c[3];
        pr.tex = 1;
        if (cyc == 2) ds >>= 2;                     /* given for four pixels */
        pr.v[A_S] = s << 16; pr.v[A_T] = t << 16; pr.v[A_W] = 0;
        if (flip) { pr.dx[A_T] = dt << 11; pr.de[A_S] = pr.dy[A_S] = ds << 11; }
        else { pr.dx[A_S] = ds << 11; pr.de[A_T] = pr.dy[A_T] = dt << 11; }
        if (flip && cyc == 2) {
            pr.dx[A_T] = (dt >> 2) << 11;
            pr.de[A_S] = pr.dy[A_S] = (s32)(s16)(c[3] >> 16) << 11;
        }
    }
    raster();
}

/* The corners of a tile, in quarter texels. */
static void tile_size(Tile *t, const u32 *c) {
    t->sl = (c[0] >> 12) & 0xFFF; t->tl = c[0] & 0xFFF;
    t->sh = (c[1] >> 12) & 0xFFF; t->th = c[1] & 0xFFF;
}

/* Loads texels as one long row. dxt says where new lines start, as every other
 * line is stored with its halves swapped. */
static void load_block(const u32 *c) {
    Tile *t = &g.tile[(c[1] >> 24) & 7];
    u32 sl = (c[0] >> 12) & 0xFFF, tl = c[0] & 0xFFF, sh = (c[1] >> 12) & 0xFFF, dxt = c[1] & 0xFFF,
        i, n, src, d, acc = 0;
    tile_size(t, c);
    if (sh < sl) return;
    /* 64-bit words (the size counts texels) */
    n = (((sh - sl + 1) << g.ti_size) + 15) >> 4;
    if (n > 512) n = 512;
    src = g.ti_addr + (((tl * g.ti_width + sl) << g.ti_size) >> 1);
    d = t->tmem * 4;
    for (i = 0; i < n; i++, src += 8, acc += dxt) {
        u32 swap = (acc >> 11) & 1 ? 2 : 0, k;
        if (t->size == 3) {
            u32 a = t->tmem * 4 + i * 2;
            for (k = 0; k < 2; k++) {
                g.tmem[((a + k) ^ swap) & 0x3FF] = RAM16((src + k * 4) & (N64_RAM - 2));
                g.tmem[(((a + k) ^ swap) & 0x3FF) | 0x400] = RAM16(
                    (src + k * 4 + 2) & (N64_RAM - 2));
            }
        } else if (t->fmt == 1) {
            u32 a = d + i * 2;                              /* U V below, Y above */
            for (k = 0; k < 2; k++) {
                u32 p = RAM16((src + k * 4) & (N64_RAM - 2)),
                    q = RAM16((src + k * 4 + 2) & (N64_RAM - 2));
                g.tmem[((a + k) ^ swap) & 0x3FF] = (u16)((p & 0xFF00) | q >> 8);
                g.tmem[(((a + k) ^ swap) & 0x3FF) | 0x400] = (u16)((p & 0xFF) << 8 | (q & 0xFF));
            }
        } else
            for (k = 0; k < 4; k++)
                g.tmem[((d + i * 4 + k) ^ swap) & 0x7FF] = RAM16((src + k * 2) & (N64_RAM - 2));
    }
    took += n * 3;
}

/* Loads a rectangle of an image into texture memory. */
static void load_tile(const u32 *c) {
    Tile *t = &g.tile[(c[1] >> 24) & 7];
    u32 s0, s1, t0, t1, y, k;
    tile_size(t, c);
    s0 = t->sl >> 2;
    s1 = t->sh >> 2;
    t0 = t->tl >> 2;
    t1 = t->th >> 2;
    if (s1 < s0) return;
    for (y = t0; y <= t1; y++) {
        u32 src = g.ti_addr + (((y * g.ti_width + s0) << g.ti_size) >> 1),
            swap = (y - t0) & 1 ? 2 : 0;
        u32 d = t->tmem * 4 + (y - t0) * t->line * 4;
        u32 n = (((s1 - s0 + 1) << g.ti_size) + 3) >> 2;    /* halfwords */
        if (t->size == 3) {
            for (k = 0; k <= s1 - s0; k++, src += 4) {
                u32 a = ((d + k) ^ swap) & 0x3FF;
                g.tmem[a] = RAM16(src & (N64_RAM - 2));
                g.tmem[a | 0x400] = RAM16((src + 2) & (N64_RAM - 2));
            }
        } else if (t->fmt == 1) {
            for (k = 0; k * 2 <= s1 - s0; k++, src += 4) {
                u32 a = ((d + k) ^ swap) & 0x3FF, p = RAM16(src & (N64_RAM - 2)),
                    q = RAM16((src + 2) & (N64_RAM - 2));
                g.tmem[a] = (u16)((p & 0xFF00) | q >> 8);
                g.tmem[a | 0x400] = (u16)((p & 0xFF) << 8 | (q & 0xFF));
            }
        } else if (src & 1) {
            for (k = 0; k < n; k++, src += 2)
                g.tmem[((d + k) ^ swap) & 0x7FF] = (u16)(RAM8(src & (N64_RAM - 1)) << 8
                                                         | RAM8((src + 1) & (N64_RAM - 1)));
        } else
            for (k = 0; k < n; k++, src += 2)
                g.tmem[((d + k) ^ swap) & 0x7FF] = RAM16(src & (N64_RAM - 2));
        took += n;
        if (y - t0 > 1023) break;
    }
}

/* Loads a palette into the upper half of texture memory. */
static void load_tlut(const u32 *c) {
    Tile *t = &g.tile[(c[1] >> 24) & 7];
    u32 s0, s1, src, i, k, step;
    tile_size(t, c);
    s0 = t->sl >> 2; s1 = t->sh >> 2;
    step = 2 + (t->size > 2 ? 2 : t->size);
    src = g.ti_addr + ((t->tl >> 2) * g.ti_width + s0) * 2;
    for (i = 0; s0 + i <= s1 && i < 256; i++) {
        u16 v = RAM16((src + i * 2) & (N64_RAM - 2));
        /* Each color four times over. The entries follow one another when the
         * tile is marked as 4-bit, as games do, and lie apart otherwise. */
        for (k = 0; k < 4; k++) g.tmem[(t->tmem * 4 + (i << step) + k) & 0x7FF] = v;
    }
    took += i * 2;
}

/* A command's length in 32-bit words. */
static u32 command_words(u32 op) {
    if (op >= 8 && op < 16)
        return 8 + ((op & 4) ? 16 : 0) + ((op & 2) ? 16 : 0) + ((op & 1) ? 4 : 0);
    return op == 0x24 || op == 0x25 ? 4 : 2;
}

static s32 sign9(u32 v) { return (s32)(v << 23) >> 23; }

/* Carries out one command. */
static void command(const u32 *c) {
    u32 op = (c[0] >> 24) & 63;
    s64 done;
    took = 4;

    switch (op) {
    case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15: /* triangle */
        triangle(c, op);
        break;
    case 0x24: rectangle(c, 1, 0); break;                   /* texture rectangle */
    case 0x25: rectangle(c, 1, 1); break;                   /* the same, flipped */
    case 0x36: rectangle(c, 0, 0); break;                   /* fill rectangle */
    case 0x29:                                              /* everything drawn: tell the CPU */
        if (g.dp_busy < time_now()) g.dp_busy = time_now();
        /* It takes a while to say so. The RSP, which sent this, has a little
         * left to do, and Diddy Kong Racing can stop if it isn't done first. */
        done = g.dp_busy + 1000;
        /* Donkey Kong 64 divides by the fields since its last update without
         * looking for 0. After it has loaded a scene, its first picture takes
         * only 12 ms, and when the loading ends just as a field starts, two
         * updates fall in it: the story after a new game stopped for good. A
         * console's loading ends at another moment, which the timing here isn't
         * close enough to match. So a picture started and finished within a
         * field ends as the next starts; it couldn't be shown before that. */
        if (n64_whole_fields && g.dp_open == 1 && done < g.ev[EV_FRAME])
            done = g.ev[EV_FRAME] + 10000;
        set_event(EV_DP, done);
        g.dp_open = 0;
        break;
    case 0x2A:                                              /* set key GB */
        g.key_w[1] = (c[0] >> 12) & 0xFFF; g.key_w[2] = c[0] & 0xFFF;
        g.key_c[1] = c[1] >> 24;
        g.key_s[1] = (c[1] >> 16) & 255;
        g.key_c[2] = (c[1] >> 8) & 255;
        g.key_s[2] = c[1] & 255;
        m.dirty = 1;
        break;
    case 0x2B:                                              /* set key R */
        g.key_w[0] = (c[1] >> 16) & 0xFFF;
        g.key_c[0] = (c[1] >> 8) & 255;
        g.key_s[0] = c[1] & 255;
        m.dirty = 1;
        break;
    case 0x2C: {                                            /* set convert */
        u32 k0 = (c[0] >> 13) & 0x1FF, k1 = (c[0] >> 4) & 0x1FF, k2 = (c[0] & 15) << 5 | c[1] >> 27,
            k3 = (c[1] >> 18) & 0x1FF;
        g.k0 = sign9(k0) * 2 + 1;
        g.k1 = sign9(k1) * 2 + 1;
        g.k2 = sign9(k2) * 2 + 1;
        g.k3 = sign9(k3) * 2 + 1;
        g.k4 = (s32)((c[1] >> 9) & 0x1FF); g.k5 = (s32)(c[1] & 0x1FF);
        m.dirty = 1;
        break;
    }
    case 0x2D:                                              /* set scissor */
        g.sc_xh = (c[0] >> 12) & 0xFFF;
        g.sc_yh = c[0] & 0xFFF;
        g.sc_xl = (c[1] >> 12) & 0xFFF;
        g.sc_yl = c[1] & 0xFFF;
        g.sc_field = (c[1] >> 25) & 1; g.sc_odd = (c[1] >> 24) & 1;
        break;
    case 0x2E: g.prim_z = c[1] >> 16; g.prim_dz = c[1] & 0xFFFF; break; /* set primitive depth */
    case 0x2F: /* set other modes */
        g.som_hi = c[0];
        g.som_lo = c[1];
        m.dirty = 1;
        break;
    case 0x30: load_tlut(c); samp_ready = 0; break;         /* load palette */
    case 0x32: tile_size(&g.tile[(c[1] >> 24) & 7], c); samp_ready = 0; break; /* set tile size */
    case 0x33: load_block(c); samp_ready = 0; break;        /* load block */
    case 0x34: load_tile(c); samp_ready = 0; break;         /* load tile */
    case 0x35: {                                            /* set tile */
        Tile *t = &g.tile[(c[1] >> 24) & 7];
        t->fmt = (c[0] >> 21) & 7;
        t->size = (c[0] >> 19) & 3;
        t->line = (c[0] >> 9) & 0x1FF;
        t->tmem = c[0] & 0x1FF;
        t->pal = (c[1] >> 20) & 15;
        t->ct = (c[1] >> 19) & 1;
        t->mt = (c[1] >> 18) & 1;
        t->mask_t = (c[1] >> 14) & 15;
        t->shift_t = (c[1] >> 10) & 15;
        t->cs = (c[1] >> 9) & 1;
        t->ms = (c[1] >> 8) & 1;
        t->mask_s = (c[1] >> 4) & 15;
        t->shift_s = c[1] & 15;
        samp_ready = 0;
        break;
    }
    case 0x37: g.col_fill = c[1]; break;                    /* set fill color */
    case 0x38: g.col_fog = c[1]; m.dirty = 1; break;        /* set fog color */
    case 0x39: g.col_blend = c[1]; m.dirty = 1; break;      /* set blend color */
    /* set primitive color */
    case 0x3A:
        g.prim_minlev = (c[0] >> 8) & 31;
        g.prim_lodfrac = c[0] & 255;
        g.col_prim = c[1];
        m.dirty = 1;
        break;
    case 0x3B: g.col_env = c[1]; m.dirty = 1; break;        /* set environment color */
    case 0x3C: /* set combine mode */
        g.comb_hi = c[0];
        g.comb_lo = c[1];
        m.dirty = 1;
        break;
    case 0x3D:                                              /* set texture image */
        g.ti_fmt = (c[0] >> 21) & 7;
        g.ti_size = (c[0] >> 19) & 3;
        g.ti_width = (c[0] & 0x3FF) + 1;
        g.ti_addr = c[1] & 0xFFFFFF;
        break;
    case 0x3E: g.zi_addr = c[1] & 0xFFFFFF; break;          /* set depth image */
    case 0x3F:                                              /* set color image */
        g.ci_fmt = (c[0] >> 21) & 7;
        g.ci_size = (c[0] >> 19) & 3;
        g.ci_width = (c[0] & 0x3FF) + 1;
        g.ci_addr = c[1] & 0xFFFFFF;
        break;
    default: break;                                         /* syncs and nothing */
    }
    if (g.dp_busy < time_now()) g.dp_busy = time_now();
    g.dp_busy += took;
}

/* Reads commands from RDRAM, or from the RSP's data memory. One can come in
 * parts, so its words are gathered in dp_cmd. */
void rdp_run(void) {
    while (g.dp_cur < g.dp_end) {
        u32 a = g.dp_cur, n;
        if (g.dp_status & 1) {
            g.dp_cmd[g.dp_cmd_len++] = BSWAP32(*(u32 *)(g.dmem + (a & 0xFF8)));
            g.dp_cmd[g.dp_cmd_len++] = BSWAP32(*(u32 *)(g.dmem + (a & 0xFF8) + 4));
        } else {
            g.dp_cmd[g.dp_cmd_len++] = RAM32(a & (N64_RAM - 8));
            g.dp_cmd[g.dp_cmd_len++] = RAM32((a & (N64_RAM - 8)) + 4);
        }
        g.dp_cur += 8;
        n = command_words((g.dp_cmd[0] >> 24) & 63);
        if (g.dp_cmd_len >= n) { command(g.dp_cmd); g.dp_cmd_len = 0; }
    }
}

void rdp_state_loaded(void) { m.dirty = 1; samp_ready = 0; }
void rdp_reset(void) {
    g.dp_noise = 1;
    g.ci_width = g.ti_width = 1;
    rdp_state_loaded();
}
