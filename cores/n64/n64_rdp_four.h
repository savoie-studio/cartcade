/*
 * n64_rdp_four.h: part of n64_rdp.c. Draws a line four pixels at a time.
 *
 * draw_line() in n64_rdp.c takes a pixel through all its steps, and asks at
 * each what the game's settings are. Here a step does four neighboring pixels
 * at once, one vector for each of red, green, blue and alpha, and what the
 * settings choose is looked up once a line, as pointers to where each value
 * will be (Mix, Blend). Pixels that don't reach a step are masked out.
 *
 * It gives exactly what draw_line() gives. Lines of one to three pixels and
 * the few settings that four_can() turns down are left to that one.
 * tests/n64_draw.mjs draws with both and compares.
 *
 * That drawing several pixels at once can be exact was shown by Angrylion's
 * RDP and by ParaLLEl-RDP. The way it is done here, and the code, are our own.
 */

#define VAND(a, b) wasm_v128_and(a, b)
#define VOR(a, b) wasm_v128_or(a, b)
#define VSHL(a, n) wasm_i32x4_shl(a, n)
#define VSAR(a, n) wasm_i32x4_shr(a, n)
#define VSHR(a, n) wasm_u32x4_shr(a, n)
#define VEQ(a, b) wasm_i32x4_eq(a, b)
#define VGT(a, b) wasm_i32x4_gt(a, b)
#define VGE(a, b) wasm_i32x4_ge(a, b)
#define PICK(mask, a, b) wasm_v128_bitselect(a, b, mask)
#define ON(flag) SPLAT((flag) ? -1 : 0)

typedef struct { V c[4]; } Four;                /* four pixels' R, G, B, A */

/* start, start + step, and two more */
static inline V ramp(s32 start, s32 step) {
    return VADD(SPLAT(start), VMUL(SPLAT(step), wasm_i32x4_const(0, 1, 2, 3)));
}

/* Halfwords in RDRAM lie in swapped pairs. `a` is a multiple of 4. */
static inline V load_halves(const u8 *p) {
    V v = wasm_u32x4_load16x4(p);
    return wasm_i32x4_shuffle(v, v, 1, 0, 3, 2);
}

/* Four pixels or depths into memory, only where the mask is set. Memory is
 * kept in swapped words, so the halves are put in that order. */
static inline void store_halves(u8 *p, V v, V mask) {
    V old = wasm_v128_load64_zero(p);
    v = PICK(
        mask, v, wasm_u32x4_extend_low_u16x8(wasm_i16x8_shuffle(old, old, 1, 0, 3, 2, 4, 5, 6, 7)));
    v = wasm_i32x4_shuffle(v, v, 1, 0, 3, 2);
    wasm_v128_store64_lane(p, wasm_u16x8_narrow_i32x4(v, v), 0);
}
/* Four bytes as four lanes, and back, only where the mask is set. */
static inline V load_bytes(const u8 *p) {
    return wasm_u32x4_extend_low_u16x8(wasm_u16x8_extend_low_u8x16(wasm_v128_load32_zero(p)));
}
static inline void store_bytes(u8 *p, V v, V mask) {
    v = PICK(mask, v, load_bytes(p));
    v = wasm_u16x8_narrow_i32x4(v, v);
    wasm_v128_store32_lane(p, wasm_u8x16_narrow_i16x8(v, v), 0);
}

/* A table of 16 small numbers, looked up by the four numbers in i. */
static inline V small(V table, V i) { return VAND(wasm_i8x16_swizzle(table, i), SPLAT(255)); }

/* ---- depth: z_decode and z_encode ---- */

/* The 14-bit depth format, three bits of exponent and eleven of value, to 18
 * bits and back. */
static inline V z_decode4(V v) {
    V e = VAND(VSHR(v, 11), SPLAT(7));
    V base = small(
        wasm_u8x16_const(0, 0x40, 0x60, 0x70, 0x78, 0x7C, 0x7E, 0x7F, 0, 0, 0, 0, 0, 0, 0, 0), e);
    V step = small(wasm_u8x16_const(64, 32, 16, 8, 4, 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0), e);
    return VADD(VSHL(base, 11), VMUL(VAND(v, SPLAT(0x7FF)), step));
}
static inline V z_encode4(V z) {
    /* The number of ones at the top, from the exponent of the rest as a
     * float. */
    V rest = wasm_f32x4_convert_i32x4(wasm_v128_xor(z, SPLAT(0x3FFFF)));
    V e = wasm_i32x4_min(wasm_i32x4_max(VSUB(SPLAT(127 + 17), VSHR(rest, 23)), SPLAT(0)), SPLAT(7));
    V up = small(wasm_u8x16_const(1, 2, 4, 8, 16, 32, 64, 64, 0, 0, 0, 0, 0, 0, 0, 0), e);
    return VOR(VSHL(e, 11), VAND(VSHR(VMUL(z, up), 6), SPLAT(0x7FF)));
}

/* ---- textures ---- */

/* Five bits to eight, as the chip repeats the top ones. */
static inline V expand_five(V v) { return VOR(VSHL(v, 3), VSHR(v, 2)); }

/* Four texels as packed R, G, B, A, like texel(). */
static inline V colors16(V c) {
    V five = SPLAT(31);
    V r = expand_five(VSHR(c, 11)), gr = expand_five(VAND(VSHR(c, 6), five)),
      b = expand_five(VAND(VSHR(c, 1), five));
    V a = VAND(wasm_i32x4_neg(VAND(c, SPLAT(1))), SPLAT(255));
    return VOR(VOR(VSHL(r, 24), VSHL(gr, 16)), VOR(VSHL(b, 8), a));
}
static inline V colors_ia(V c) {
    return VOR(VMUL(VSHR(c, 8), SPLAT(0x01010100)), VAND(c, SPLAT(255)));
}

/* Texture memory and the palette, looked up a lane at a time: WebAssembly has
 * no quicker way. */
#define AT(v, i) ((u32)wasm_i32x4_extract_lane(v, i))
#define TM(i) g.tmem[AT(at4, i)]
#define TM_FOUR() wasm_i32x4_make(TM(0), TM(1), TM(2), TM(3))
#define PAL(i) g.tmem[0x400 + AT(at4, i) * 4]
#define PAL_FOUR() wasm_i32x4_make(PAL(0), PAL(1), PAL(2), PAL(3))

/* The bytes at four byte addresses in texture memory. */
static inline V tmem_bytes(V a) {
    V at4 = VAND(VSHR(a, 1), SPLAT(0x7FF)), v = TM_FOUR(), odd = VEQ(VAND(a, SPLAT(1)), SPLAT(1));
    return VAND(PICK(odd, v, VSHR(v, 8)), SPLAT(255));
}

/* texel() for four pixels. */
static V texel4(const Sampler *s, V x, V y) {
    V row = VADD(SPLAT((s32)s->base), VMUL(y, SPLAT((s32)s->line))),
      flip = VSHL(VAND(y, SPLAT(1)), 2), at4, v;
    switch (s->kind) {
    case TF_RGBA16: case TF_IA16:
        at4 = VAND(VSHR(wasm_v128_xor(VADD(row, VSHL(x, 1)), flip), 1), SPLAT(0x7FF));
        v = TM_FOUR();
        return s->kind == TF_RGBA16 ? colors16(v) : colors_ia(v);
    case TF_RGBA32:
        at4 = VAND(VSHR(wasm_v128_xor(VADD(row, VSHL(x, 1)), flip), 1), SPLAT(0x3FF));
        v = VSHL(TM_FOUR(), 16);
        at4 = VOR(at4, SPLAT(0x400));
        return VOR(v, TM_FOUR());
    case TF_CI8: at4 = tmem_bytes(VAND(wasm_v128_xor(VADD(row, x), flip), SPLAT(0x7FF))); break;
    case TF_CI16: case TF_CI32:
        at4 = VAND(VSHR(wasm_v128_xor(VADD(row, VSHL(x, 1)), flip), 1), SPLAT(0x3FF));
        at4 = VSHR(TM_FOUR(), 8);
        break;
    case TF_I8: return VMUL(tmem_bytes(wasm_v128_xor(VADD(row, x), flip)), SPLAT(0x01010101));
    case TF_IA8:
        v = tmem_bytes(wasm_v128_xor(VADD(row, x), flip));
        return VOR(VMUL(VSHR(v, 4), SPLAT(0x11111100)), VMUL(VAND(v, SPLAT(15)), SPLAT(17)));
    default:                                    /* two texels to a byte */
        v = wasm_v128_xor(VADD(row, VSHR(x, 1)), flip);
        if (s->kind == TF_CI4) v = VAND(v, SPLAT(0x7FF));
        v = tmem_bytes(v);
        v = VAND(PICK(VEQ(VAND(x, SPLAT(1)), SPLAT(1)), v, VSHR(v, 4)), SPLAT(15));
        if (s->kind == TF_I4) return VMUL(v, SPLAT(0x11111111));
        if (s->kind == TF_IA4) {
            V i = VSHR(v, 1);
            i = VOR(VOR(VSHL(i, 5), VSHL(i, 2)), VSHR(i, 1));
            return VOR(
                VMUL(i, SPLAT(0x01010100)), VAND(wasm_i32x4_neg(VAND(v, SPLAT(1))), SPLAT(255)));
        }
        at4 = VOR(SPLAT((s32)s->pal), v);
        break;
    }
    v = PAL_FOUR();
    return m.tlut_ia ? colors_ia(v) : colors16(v);
}

/* axis() for four pixels. */
static inline void axis4(V c, u32 shift, u32 lo, u32 hi, u32 clamp, s32 last, u32 mask_bits,
    u32 and_, u32 mirror, V *t0, V *t1, V *frac) {
    V over, a, b;
    c = VSAR(VSHL(c, 16), 16);
    c = shift < 11 ? VSAR(c, shift) : VSAR(VSHL(VSHL(c, 16 - shift), 16), 16);
    over = VGE(VSAR(c, 3), SPLAT((s32)hi));
    c = VSUB(c, SPLAT((s32)(lo << 3)));
    *frac = VAND(c, SPLAT(31));
    a = VSAR(c, 5);
    if (clamp) {
        V under = wasm_v128_andnot(VGT(SPLAT(0), a), over);
        a = PICK(over, SPLAT(last), wasm_v128_andnot(a, under));
        *frac = wasm_v128_andnot(*frac, VOR(over, under));
    }
    b = VADD(a, SPLAT(1));
    if (mask_bits) {
        if (mirror) {
            a = wasm_v128_xor(a, VSAR(VSHL(a, 31 - mask_bits), 31));
            b = wasm_v128_xor(b, VSAR(VSHL(b, 31 - mask_bits), 31));
        }
        a = VAND(a, SPLAT((s32)and_)); b = VAND(b, SPLAT((s32)and_));
    }
    *t0 = a; *t1 = b;
}

/* Packed colors to one vector for each of R, G, B and A. */
static inline void unpack(Four *out, V v) {
    out->c[0] = VSHR(v, 24);
    out->c[1] = VAND(VSHR(v, 16), SPLAT(255));
    out->c[2] = VAND(VSHR(v, 8), SPLAT(255));
    out->c[3] = VAND(v, SPLAT(255));
}

/* sample() for four pixels of the same tile. */
static __attribute__((noinline)) void sample4(Four *out, const Sampler *s, V cs, V ct) {
    const Tile *t = s->t;
    V x0, x1, y0, y1, fs, ft;
    axis4(cs, t->shift_s, t->sl, t->sh, s->clamp_s, s->max_s, t->mask_s, s->and_s, t->ms, &x0, &x1,
        &fs);
    axis4(ct, t->shift_t, t->tl, t->th, s->clamp_t, s->max_t, t->mask_t, s->and_t, t->mt, &y0, &y1,
        &ft);
    if (!m.bilinear || !wasm_v128_any_true(VOR(fs, ft))) { unpack(out, texel4(s, x0, y0)); return; }
    /* Three of the four texels around the point: the two at the ends of the
     * diagonal, and the nearer of the other two. */
    V beyond = VGE(VADD(fs, ft), SPLAT(32));
    V a = texel4(s, x1, y0), b = texel4(s, x0, y1),
      c = texel4(s, PICK(beyond, x1, x0), PICK(beyond, y1, y0));
    V wa = PICK(beyond, VSUB(SPLAT(32), ft), fs), wb = PICK(beyond, VSUB(SPLAT(32), fs), ft);
    /* Two colors at a time, in 16 bits each. */
    V low = SPLAT(0x00FF00FF), round = wasm_i16x8_const_splat(16), rb, ga, c0;
    wa = VOR(wa, VSHL(wa, 16)); wb = VOR(wb, VSHL(wb, 16));
#define FILTER(part) \
    (c0 = part(c), wasm_i16x8_add(c0, wasm_i16x8_shr(wasm_i16x8_add(wasm_i16x8_add( \
        wasm_i16x8_mul(wasm_i16x8_sub(part(a), c0), wa), \
        wasm_i16x8_mul(wasm_i16x8_sub(part(b), c0), wb)), round), 5)))
#define HIGH_PART(v) VAND(VSHR(v, 8), low)
#define LOW_PART(v) VAND(v, low)
    rb = FILTER(HIGH_PART); ga = FILTER(LOW_PART);
    if (m.mid) {                                /* right in the middle: the average of all four */
        V middle = VAND(VEQ(fs, SPLAT(16)), VEQ(ft, SPLAT(16)));
        if (wasm_v128_any_true(middle)) {
            V d = texel4(s, x0, y0), two = wasm_i16x8_const_splat(2);
#define AVERAGE(part) \
    wasm_i16x8_shr( \
        wasm_i16x8_add(wasm_i16x8_add(wasm_i16x8_add(part(a), part(b)), \
        wasm_i16x8_add(part(c), part(d))), two), 2)
            rb = PICK(middle, AVERAGE(HIGH_PART), rb); ga = PICK(middle, AVERAGE(LOW_PART), ga);
        }
    }
    out->c[0] = VSAR(rb, 16); out->c[2] = VSAR(VSHL(rb, 16), 16);
    out->c[1] = VSAR(ga, 16); out->c[3] = VSAR(VSHL(ga, 16), 16);
}

/* divide() for four pixels, where inv is 32768 / w. */
static inline V divide4(V v, V inv, V w_ok) {
    V r = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_mul(wasm_f32x4_convert_i32x4(v), inv));
    r = wasm_i32x4_max(wasm_i32x4_min(r, SPLAT(0x7FFF)), SPLAT(-0x8000));
    return PICK(w_ok, r, wasm_v128_xor(VSAR(v, 31), SPLAT(0x7FFF)));
}

/* level_of_detail() for four pixels. */
static inline V away(V v) { return wasm_v128_xor(v, VSAR(v, 31)); }
static V detail4(V s, V t, V sx, V tx, V sy, V ty, V *t0, V *t1) {
    V most = SPLAT((s32)pr.levels), one = SPLAT(1), first = SPLAT((s32)pr.tile);
    V lod = wasm_i32x4_max(wasm_i32x4_max(away(VSUB(sx, s)), away(VSUB(tx, t))),
                           wasm_i32x4_max(away(VSUB(sy, s)), away(VSUB(ty, t))));
    V magnify, distant, l, frac;
    lod = wasm_i32x4_max(wasm_i32x4_min(lod, SPLAT(0x7FFF)), SPLAT((s32)g.prim_minlev));
    magnify = VGT(SPLAT(32), lod);
    l = wasm_i32x4_max(VAND(VSHR(lod, 5), SPLAT(255)), one);
    l = wasm_v128_andnot(VSUB(VSHR(wasm_f32x4_convert_i32x4(l), 23), SPLAT(127)), magnify);
    distant = VOR(VGT(VAND(lod, SPLAT(0x6000)), SPLAT(0)), VGE(l, most));
    frac = small(wasm_u8x16_const(128, 64, 32, 16, 8, 4, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0), l);
    frac = VAND(VSHR(VMUL(VSHL(lod, 3), frac), 7), SPLAT(255));
    if (!m.sharpen && !m.detail) frac = PICK(distant, SPLAT(255), wasm_v128_andnot(frac, magnify));
    l = PICK(distant, most, l);
    if (m.sharpen) frac = VOR(frac, VAND(magnify, SPLAT(-256)));
    if (m.lod) {
        V base = VADD(first, l);
        if (!m.detail) {
            *t0 = base;
            *t1 = VADD(base, wasm_v128_andnot(one, m.sharpen ? distant : VOR(distant, magnify)));
        } else {
            *t0 = VADD(base, wasm_v128_andnot(one, magnify));
            *t1 = VADD(VADD(base, one), wasm_v128_andnot(one, VOR(distant, magnify)));
        }
    }
    return frac;
}

/* sample4() where the pixels may be from different tiles. */
static void sample_tiles(Four *out, V tiles, V live, V cs, V ct) {
    V left = live, now;
    u32 k;
    tiles = VAND(tiles, SPLAT(7));
    do {
        u32 n = (u32)wasm_i32x4_extract_lane(tiles, 0);
        if (!wasm_i32x4_extract_lane(left, 0))
            n = wasm_i32x4_extract_lane(left, 1) ? AT(tiles, 1)
            : wasm_i32x4_extract_lane(left, 2) ? AT(tiles, 2)
            : AT(tiles, 3);
        now = VEQ(tiles, SPLAT((s32)n));
        if (!wasm_v128_any_true(wasm_v128_andnot(live, now))) {
            sample4(out, sampler(n), cs, ct);
            return;
        }
        Four part;
        sample4(&part, sampler(n), cs, ct);
        for (k = 0; k < 4; k++) out->c[k] = PICK(now, part.c[k], out->c[k]);
        left = wasm_v128_andnot(left, now);
    } while (wasm_v128_any_true(left));
}

/* ---- color ---- */

/* The combiner's formula for one color of one cycle: where its four values
 * are. */
typedef struct { const V *a, *b, *c, *d; u32 plain; } Mix;

/* Finds the places for the combiner's inputs, and what needs no arithmetic. */
static void mix_set(Mix *mix, const Four *in, const Cycle *cy) {
    u32 i;
    for (i = 0; i < 4; i++) {
        u32 a = i < 3 ? cy->a : cy->aa, b = i < 3 ? cy->b : cy->ab, c = i < 3 ? cy->c : cy->ac,
            d = i < 3 ? cy->d : cy->ad;
#define PLACE(s) &in[(s) & 15].c[i == 3 || ((s) & SPLAT_A) ? 3 : i]
        mix[i].a = PLACE(a);
        mix[i].b = PLACE(b);
        mix[i].c = PLACE(c);
        mix[i].d = PLACE(d);
        mix[i].plain = a == b || (c & 15) == IN_ZERO;           /* only d is left */
    }
}
/* The formula, for four pixels. */
static inline V mix4(const Mix *x) {
    if (x->plain) return *x->d;
    V c = VSAR(VSHL(*x->c, 23), 23);
    return VADD(VSAR(VADD(VMUL(VSUB(*x->a, *x->b), c), SPLAT(0x80)), 8), *x->d);
}

/* Whether draw_line's result is the same here for these pixels and settings. */
static u32 four_can(u32 two, u32 textured, s32 y, s32 x0, s32 x1) {
    const u32 row = (u32)y * g.ci_width, bytes = g.ci_size == 3 ? 4 : 2,
              need_z = m.z_compare || m.z_update;
    const u32 from = g.ci_addr + (row + (u32)x0) * bytes, to = g.ci_addr + (row + (u32)x1) * bytes;
    const u32 zfrom = g.zi_addr + (row + (u32)x0) * 2, zto = g.zi_addr + (row + (u32)x1) * 2;
    if (g.ci_size < 2 || (g.ci_addr & (bytes - 1)) || from < 16 || to > N64_RAM - 32) return 0;
    if (need_z) {
        if ((g.zi_addr & 1) || zfrom < 16 || zto > N64_RAM - 32) return 0;
        if (bytes == 2 && ((g.ci_addr ^ g.zi_addr) & 2)) return 0;
        if (zfrom < to + 32 && from < zto + 32) return 0;
    }
    /* A first cycle that uses its own last result: that of the pixel before. */
    if (two
        && ((m.cc[0].a & 15) == IN_COMB || m.cc[0].b == IN_COMB || (m.cc[0].c & 15) == IN_COMB
            || m.cc[0].d == IN_COMB || m.cc[0].aa == IN_COMB || m.cc[0].ab == IN_COMB
            || m.cc[0].ad == IN_COMB))
        return 0;
    if (textured) {
        u32 k;                                  /* no video textures */
        for (k = 0; k <= (m.lod ? pr.levels + 2 : 1); k++)
            if (sampler(pr.tile + k)->kind == TF_YUV16) return 0;
    }
    return 1;
}

/* draw_line() for four pixels at a time, step by step in the same order. */
static inline __attribute__((always_inline)) void draw_four(
    const u32 two, const u32 textured, s32 y, s32 x0, s32 x1) {
    const u32 wide = g.ci_size == 3, row = (u32)y * g.ci_width, last = two ? 1 : 0;
    const u32 z_compare = m.z_compare, z_update = m.z_update, need_z = z_compare || z_update,
              z_prim = m.z_prim, zmode = m.zmode;
    const u32 persp = m.persp, use_t0 = m.use_t0, use_t1 = two && m.use_t1, use_shade = m.use_shade,
              read = m.read, aa = m.aa, force = m.force;
    const u32 cvg_x_alpha = m.cvg_x_alpha, alpha_cvg = m.alpha_cvg, alpha_compare = m.alpha_compare,
              color_on_cvg = m.color_on_cvg, cvg_dest = m.cvg_dest;
    const u32 a_sel[2] = { m.a[0], m.a[last] }, b_sel[2] = { m.b[0], m.b[last] };
    const u32 mem_blend = m.p[last] == 1 || m.m[last] == 1 || (two && (m.p[0] == 1 || m.m[0] == 1));
    const u32 dithered = m.rgb_dither != 3,
              dithered_alpha = m.rgb_dither != 3 || m.alpha_dither != 3;
    /* Halfwords are loaded in pairs, so the first pixel may be the second of
     * one. */
    const u32 address = (wide ? g.zi_addr : g.ci_addr) + (row + (u32)x0) * 2;
    const s32 start = x0 - (s32)(!wide || need_z ? (address >> 1) & 1 : 0), n = start - at_x;
    const u32 want_lod = textured && (m.lod || m.use_lod), use_next = m.use_next,
              noisy = m.use_noise || m.rgb_dither == 2 || m.alpha_dither == 2
        || (alpha_compare && m.alpha_noise);
    const Sampler *s0 = textured && (use_t0 || use_next) ? sampler(pr.tile) : 0,
                  *s1 = textured && use_t1 ? sampler(pr.tile + 1) : 0;
    Four in[IN_COUNT], pixel, mem;
    const V *from[4][3], *p[2][3], *q[2][3];    /* the blender's choices */
    Mix mix[2][4];
    V value[A_COUNT], step[A_COUNT], nudge[A_COUNT];
    V dith = SPLAT(7), adith = SPLAT(0), threshold = SPLAT((s32)(g.col_blend & 255)),
      dz = SPLAT((s32)(31 - __builtin_clz(dz_pix | 1)));
    V xs = ramp(start, 1);
    const V zero = SPLAT(0), byte = SPLAT(255), dz_low = SPLAT((s32)(dz_log & 3)),
            dz_high = SPLAT((s32)(dz_log >> 2));
    Four blend, fog, next;
    u32 i, k, ca = g.ci_addr + (row + (u32)start) * (wide ? 4 : 2),
              za = g.zi_addr + (row + (u32)start) * 2;
    s32 x;

    for (k = 0; k < 4; k++) next.c[k] = zero;
    for (i = 0; i < IN_COUNT; i++)
        for (k = 0; k < 4; k++) in[i].c[k] = SPLAT(((const s32 *)&m.in[i])[k]);
    for (k = 0; k < 3; k++) {
        blend.c[k] = SPLAT(((const s32 *)&m.blend)[k]); fog.c[k] = SPLAT(((const s32 *)&m.fog)[k]);
        from[0][k] = &pixel.c[k];
        from[1][k] = &mem.c[k];
        from[2][k] = &blend.c[k];
        from[3][k] = &fog.c[k];
        p[0][k] = from[m.p[0]][k]; p[1][k] = from[m.p[last]][k];
        q[0][k] = from[m.m[0]][k]; q[1][k] = from[m.m[last]][k];
    }
    mix_set(mix[0], in, &m.cc[0]); mix_set(mix[1], in, &m.cc[1]);
    for (i = 0; i < A_COUNT; i++) {
        value[i] = ramp((s32)((u32)at[i] + (u32)n * (u32)pr.dx[i]), pr.dx[i]);
        step[i] = SPLAT((s32)((u32)pr.dx[i] * 4));
        /* Where a pixel is partly covered, its values are taken nearer that
         * part. */
        nudge[i] = SPLAT((pr.dx[i] >> 2) + (pr.dy[i] >> 2));
    }
    if (dithered_alpha) {
        s32 d4[4], a4[4];
        for (k = 0; k < 4; k++) {
            u32 at4 = ((u32)y & 3) << 2 | ((u32)(start + (s32)k) & 3);
            d4[k] = m.rgb_dither == 0 ? dither_magic[at4]
                : m.rgb_dither == 1 ? dither_bayer[at4]
                : 7;
            a4[k] = m.alpha_dither == 3 ? 0
                : (m.rgb_dither & 1 ? dither_bayer[at4] : dither_magic[at4])
                    ^ (m.alpha_dither == 1 ? 7 : 0);
        }
        dith = wasm_v128_load(d4); adith = wasm_v128_load(a4);
    }

    for (x = start; x <= x1; x += 4, ca += wide ? 16 : 8, za += 8, xs = VADD(xs, SPLAT(4))) {
        V cvg = load_bytes(cover + x), live, partly, held, overflow, blends, sz = zero, alpha,
          shade_a = zero, out[3];
        live = VAND(VGT(cvg, zero), VAND(VGE(xs, SPLAT(x0)), VGE(SPLAT(x1), xs)));
        if (!wasm_v128_any_true(live)) goto on;
        partly = wasm_i32x4_ne(cvg, SPLAT(8));

        /* ---- depth ---- */
        if (z_prim) sz = SPLAT((s32)((g.prim_z & 0x7FFF) << 3));
        else if (need_z) {
            V z = VAND(VSAR(VADD(value[A_Z], VAND(nudge[A_Z], partly)), 13), SPLAT(0x7FFFF));
            sz = PICK(VGT(SPLAT(0x40000), z), z, VAND(VGT(SPLAT(0x60000), z), SPLAT(0x3FFFF)));
        }
        if (wide) {
            V c = wasm_v128_load(g.ram + ca);
            held = read ? VAND(VSHR(c, 5), SPLAT(7)) : SPLAT(7);
            if (mem_blend) {
                mem.c[0] = VSHR(c, 24);
                mem.c[1] = VAND(VSHR(c, 16), byte);
                mem.c[2] = VAND(VSHR(c, 8), byte);
            }
        } else {
            V c = read || mem_blend ? load_halves(g.ram + ca) : zero;
            held = read
                ? VOR(VSHL(VAND(c, SPLAT(1)), 2), VAND(load_bytes(n64_ninth + (ca >> 1)), SPLAT(3)))
                : SPLAT(7);
            if (mem_blend) {
                V five = SPLAT(0xF8);
                mem.c[0] = VAND(VSHR(c, 8), five);
                mem.c[1] = VAND(VSHR(c, 3), five);
                mem.c[2] = VAND(VSHL(c, 2), five);
            }
        }
        overflow = VGT(VAND(VADD(held, cvg), SPLAT(8)), zero);
        if (z_compare) {
            V raw = load_halves(g.ram + za), oz = z_decode4(VSHR(raw, 2)), exp = VSHR(raw, 13);
            /* Slopes as powers of two: the buffer's, a little more where depth
             * is coarse, or this surface's if that is steeper. */
            V slope = VOR(
                VSHL(VAND(raw, SPLAT(3)), 2), VAND(load_bytes(n64_ninth + (za >> 1)), SPLAT(3)));
            V coarse = VGT(SPLAT(3), exp), steepest = VEQ(slope, SPLAT(15)),
              same = VAND(coarse, steepest);
            V more = wasm_i32x4_max(VADD(slope, SPLAT(1)), VSUB(SPLAT(4), exp)), near, far, front,
              back, dzn, pass;
            slope = wasm_i32x4_max(PICK(wasm_v128_andnot(coarse, steepest), more, slope), dz);
            dzn = wasm_i32x4_trunc_sat_f32x4(VSHL(VADD(slope, SPLAT(127 + 3)), 23));
            back = VOR(same, VGE(VADD(sz, dzn), oz));
            near = VOR(same, VGE(oz, VSUB(sz, dzn)));
            front = VGT(oz, sz);
            far = VEQ(oz, SPLAT(0x3FFFF));
            blends = force ? SPLAT(-1) : aa ? wasm_v128_andnot(back, overflow) : zero;
            pass = zmode < 2 ? VOR(far, PICK(overflow, front, near))
                : zmode == 2 ? VOR(front, far)
                : wasm_v128_andnot(VAND(back, near), far);
            if (zmode == 1) {
                /* Surfaces that cut through each other: less is covered, the
                 * closer they are. */
                V cut = VAND(VAND(front, back), overflow);
                if (wasm_v128_any_true(cut)) {
                    s32 e4[4], o4[4], s4[4], c4[4];
                    wasm_v128_store(e4, slope);
                    wasm_v128_store(o4, oz);
                    wasm_v128_store(s4, sz);
                    wasm_v128_store(c4, cvg);
                    for (k = 0; k < 4; k++) {
                        u32 c = (((u32)((o4[k] >> e4[k]) - (s4[k] >> e4[k])) & 15) * (u32)c4[k]
                                    >> 3)
                            & 15;
                        c4[k] = c > 8 ? 8 : (s32)c;
                    }
                    cvg = PICK(cut, wasm_v128_load(c4), cvg);
                    partly = wasm_i32x4_ne(cvg, SPLAT(8));
                    pass = VOR(pass, cut);
                }
            }
            live = VAND(live, pass);
            if (!wasm_v128_any_true(live)) goto on;
        } else blends = force ? SPLAT(-1) : aa ? wasm_v128_not(overflow) : zero;

        /* ---- texture ---- */
        if (textured && (use_t0 || use_t1 || want_lod || use_next)) {
            V cs = VSAR(value[A_S], 16), ct = VSAR(value[A_T], 16);
            if (persp) {
                V w = VSAR(value[A_W], 16), ok = VGT(w, zero),
                  inv = wasm_f32x4_div(wasm_f32x4_splat(32768.0f), wasm_f32x4_convert_i32x4(w));
                cs = divide4(cs, inv, ok); ct = divide4(ct, inv, ok);
            }
            if (want_lod || use_next) {
                V sx = VSAR(VADD(value[A_S], SPLAT(pr.dx[A_S])), 16),
                  tx = VSAR(VADD(value[A_T], SPLAT(pr.dx[A_T])), 16);
                V sy = VSAR(VADD(value[A_S], SPLAT(pr.dy[A_S])), 16),
                  ty = VSAR(VADD(value[A_T], SPLAT(pr.dy[A_T])), 16);
                V t0 = SPLAT((s32)pr.tile), t1 = SPLAT((s32)pr.tile + 1);
                if (persp) {
                    V wx = VSAR(VADD(value[A_W], SPLAT(pr.dx[A_W])), 16),
                      wy = VSAR(VADD(value[A_W], SPLAT(pr.dy[A_W])), 16),
                      top = wasm_f32x4_splat(32768.0f);
                    V ix = wasm_f32x4_div(top, wasm_f32x4_convert_i32x4(wx)),
                      iy = wasm_f32x4_div(top, wasm_f32x4_convert_i32x4(wy));
                    V okx = VGT(wx, zero), oky = VGT(wy, zero);
                    sx = divide4(sx, ix, okx); tx = divide4(tx, ix, okx);
                    sy = divide4(sy, iy, oky); ty = divide4(ty, iy, oky);
                }
                if (want_lod) {
                    V frac = detail4(cs, ct, sx, tx, sy, ty, &t0, &t1);
                    for (k = 0; k < 4; k++) in[IN_LOD].c[k] = frac;
                }
                if (use_next) sample_tiles(&next, t0, live, sx, tx);
                if (use_t0) sample_tiles(&in[IN_T0], t0, live, cs, ct);
                if (use_t1) sample_tiles(&in[IN_T1], t1, live, cs, ct);
            } else {
                if (use_t0) sample4(&in[IN_T0], s0, cs, ct);
                if (use_t1) sample4(&in[IN_T1], s1, cs, ct);
            }
        }

        /* ---- color ---- */
        if (use_shade) {
            for (k = 0; k < 4; k++)
                in[IN_SHADE].c[k] = limit(
                    VSAR(VADD(value[A_R + k], VAND(nudge[A_R + k], partly)), 16));
            shade_a = in[IN_SHADE].c[3];
        }
        if (noisy) {
            /* The chip's random numbers go to the pixels in their order. */
            s32 l4[4], n4[4] = {0, 0, 0, 0}, d4[4] = {0, 0, 0, 0}, a4[4] = {0, 0, 0, 0},
                       t4[4] = {0, 0, 0, 0};
            wasm_v128_store(l4, live);
            for (k = 0; k < 4; k++) {
                if (!l4[k]) continue;
                if (m.use_noise) n4[k] = (s32)((noise() & 7) << 6 | 0x20);
                if (m.rgb_dither == 2) d4[k] = (s32)(noise() & 7);
                if (m.alpha_dither == 2) a4[k] = (s32)(noise() & 7);
                if (alpha_compare && m.alpha_noise) t4[k] = (s32)(noise() & 255);
            }
            if (m.use_noise) for (k = 0; k < 4; k++) in[IN_NOISE].c[k] = wasm_v128_load(n4);
            if (m.rgb_dither == 2) dith = wasm_v128_load(d4);
            if (m.alpha_dither == 2) adith = wasm_v128_load(a4);
            if (alpha_compare && m.alpha_noise) threshold = wasm_v128_load(t4);
        }
        if (two) {
            V c[4];
            for (k = 0; k < 4; k++) c[k] = extend(mix4(&mix[0][k]));
            for (k = 0; k < 4; k++) { in[IN_COMB].c[k] = c[k]; in[IN_T0].c[k] = in[IN_T1].c[k]; }
        }
        if (two || use_next) for (k = 0; k < 4; k++) in[IN_T1].c[k] = next.c[k];
        for (k = 0; k < 3; k++) pixel.c[k] = limit(mix4(&mix[1][k]));
        alpha = limit(mix4(&mix[1][3]));

        /* ---- coverage and alpha ---- */
        {
            V want = cvg, ta = zero;
            if (cvg_x_alpha) {
                V a9 = VSUB(alpha, VEQ(alpha, byte));           /* 255 counts as 256 */
                ta = VSAR(VADD(VMUL(a9, cvg), SPLAT(4)), 3);
                want = VAND(VSHR(ta, 5), SPLAT(15));
            }
            alpha = wasm_i32x4_min(
                alpha_cvg ? (cvg_x_alpha ? ta : VSHL(cvg, 5)) : VADD(alpha, adith), byte);
            if (alpha_compare) live = VAND(live, VGE(alpha, threshold));
            live = VAND(live, VGT(aa ? want : load_bytes(center + x), zero));
            if (!wasm_v128_any_true(live)) goto on;
            if (cvg_x_alpha) {
                overflow = PICK(
                    VEQ(want, cvg), overflow, VGT(VAND(VADD(held, want), SPLAT(8)), zero));
                cvg = want;
            }
        }

        /* ---- blend ---- */
#define WEIGHT_A(c) \
    (a_sel[c] == 0 ? alpha : a_sel[c] == 1 ? SPLAT((s32)(g.col_fog & 255)) \
        : a_sel[c] == 2 ? shade_a : zero)
#define WEIGHT_B(c, a) \
    (b_sel[c] == 0 ? VSUB(byte, a) : b_sel[c] == 1 ? VSHL(held, 5) \
        : b_sel[c] == 2 ? byte : zero)
        if (two) {
            V a = WEIGHT_A(0), wa = VSHR(a, 3), wb = VADD(VSHR(WEIGHT_B(0, a), 3), SPLAT(1)), c[3];
            for (k = 0; k < 3; k++)
                c[k] = VAND(VSHR(VADD(VMUL(*p[0][k], wa), VMUL(*q[0][k], wb)), 5), byte);
            for (k = 0; k < 3; k++) pixel.c[k] = c[k];
        }
        {
            V a = WEIGHT_A(1), wa = VSHR(a, 3), wb = VSHR(WEIGHT_B(1, a), 3),
              alone = wasm_v128_not(blends);
            if (b_sel[1] == 0 && a_sel[1] == 0) alone = VOR(alone, VEQ(a, byte));
            if (b_sel[1] == 1) { wa = VAND(wa, SPLAT(0x1C)); wb = VOR(wb, SPLAT(3)); }
            wb = VADD(wb, SPLAT(1));
            if (wasm_i32x4_all_true(alone)) for (k = 0; k < 3; k++) out[k] = *p[1][k];
            else {
                V inv = force ? zero
                    : wasm_f32x4_div(
                          wasm_f32x4_splat(1.0f), wasm_f32x4_convert_i32x4(VADD(wa, wb)));
                for (k = 0; k < 3; k++) {
                    V sum = VADD(VMUL(*p[1][k], wa), VMUL(*q[1][k], wb));
                    sum = force ? VAND(VSHR(sum, 5), byte)
                        : wasm_i32x4_min(wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_mul(
                                             wasm_f32x4_convert_i32x4(sum), inv)),
                              byte);
                    out[k] = PICK(alone, *p[1][k], sum);
                }
            }
            if (color_on_cvg) for (k = 0; k < 3; k++) out[k] = PICK(overflow, out[k], *q[1][k]);
        }
        if (dithered) for (k = 0; k < 3; k++) {
            V up = wasm_i32x4_min(VADD(VAND(out[k], SPLAT(0xF8)), SPLAT(8)), byte);
            out[k] = PICK(VGT(VAND(out[k], SPLAT(7)), dith), up, out[k]);
        }

        /* ---- write ---- */
        {
            V all = VADD(held, cvg), full = SPLAT(7), fc;
            fc = cvg_dest == 0 ? wasm_u32x4_min(PICK(blends, all, VSUB(cvg, SPLAT(1))), full)
                : cvg_dest == 1 ? VAND(all, full)
                : cvg_dest == 2 ? full
                : held;
            if (wide) {
                V c = VOR(
                    VOR(VSHL(out[0], 24), VSHL(out[1], 16)), VOR(VSHL(out[2], 8), VSHL(fc, 5)));
                wasm_v128_store(g.ram + ca, PICK(live, c, wasm_v128_load(g.ram + ca)));
            } else {
                V c = g.ci_fmt ? VOR(VSHL(out[0], 8), VSHL(fc, 5))
                    : VOR(VOR(VSHL(VSHR(out[0], 3), 11), VSHL(VSHR(out[1], 3), 6)),
                          VOR(VSHL(VSHR(out[2], 3), 1), VSHR(fc, 2)));
                store_halves(g.ram + ca, c, live);
                store_bytes(n64_ninth + (ca >> 1), VAND(fc, SPLAT(3)), live);
            }
            if (z_update) {
                store_halves(g.ram + za, VOR(VSHL(z_encode4(sz), 2), dz_high), live);
                store_bytes(n64_ninth + (za >> 1), dz_low, live);
            }
        }
    on:
        if (use_shade) for (k = A_R; k <= A_A; k++) value[k] = VADD(value[k], step[k]);
        if (textured) for (k = A_S; k <= A_W; k++) value[k] = VADD(value[k], step[k]);
        if (need_z) value[A_Z] = VADD(value[A_Z], step[A_Z]);
    }
}

/* Written out four times like line_1() and the others in n64_rdp.c. */
static __attribute__((noinline)) void four_1(s32 y, s32 x0, s32 x1) { draw_four(0, 0, y, x0, x1); }
static __attribute__((noinline)) void four_1t(s32 y, s32 x0, s32 x1) { draw_four(0, 1, y, x0, x1); }
static __attribute__((noinline)) void four_2(s32 y, s32 x0, s32 x1) { draw_four(1, 0, y, x0, x1); }
static __attribute__((noinline)) void four_2t(s32 y, s32 x0, s32 x1) { draw_four(1, 1, y, x0, x1); }
