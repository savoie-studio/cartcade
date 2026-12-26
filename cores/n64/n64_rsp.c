/*
 * n64_rsp.c — the RSP: the Reality Signal Processor, a small MIPS
 * processor with eight-lane vector arithmetic that runs each game's own
 * graphics and sound programs.
 *
 * Original code from public descriptions. The vector unit uses
 * WebAssembly's 128-bit vectors: lane i of a register is element i, and a
 * flag is a lane of all ones or zeros.
 */
#include "n64.h"
#include <wasm_simd128.h>

typedef v128_t V;

/* Decoded instructions, from g.imem; redone when that changes. */
static u8  op_of[1024];
static u32 word_of[1024];
static u32 stale = 1;

/* The reciprocal tables, computed: 1/x and 1/sqrt(x) rounded as the chip's
 * ROMs are. */
static u16 rcp_table[512], rsq_table[512];
static u32 tables_ready;

/* The tables behind the reciprocal and square-root instructions, worked out
 * by their formulas. */
static void make_tables(void) {
    u32 i;
    rcp_table[0] = 0xFFFF;
    for (i = 1; i < 512; i++) rcp_table[i] = (u16)(((1ull << 34) / (i + 512) + 1) >> 8);
    for (i = 0; i < 512; i++) {
        u64 a = (i + 512) >> (i & 1), lo = 1u << 17, hi = 1u << 19;
        while (hi - lo > 1) {                       /* the largest b with a * b * b < 2^44 */
            u64 m = (lo + hi) / 2;
            if (a * m * m < 1ull << 44) lo = m; else hi = m;
        }
        rsq_table[i] = (u16)(lo >> 1);
    }
    tables_ready = 1;
}

/* Which source lane each lane of the second operand comes from, as byte
 * indices for a swizzle: the instruction's 4-bit element field. */
static const u8 lanes[16][8] = {
    { 0,1,2,3,4,5,6,7 }, { 0,1,2,3,4,5,6,7 }, { 0,0,2,2,4,4,6,6 }, { 1,1,3,3,5,5,7,7 },
    { 0,0,0,0,4,4,4,4 }, { 1,1,1,1,5,5,5,5 }, { 2,2,2,2,6,6,6,6 }, { 3,3,3,3,7,7,7,7 },
    { 0,0,0,0,0,0,0,0 }, { 1,1,1,1,1,1,1,1 }, { 2,2,2,2,2,2,2,2 }, { 3,3,3,3,3,3,3,3 },
    { 4,4,4,4,4,4,4,4 }, { 5,5,5,5,5,5,5,5 }, { 6,6,6,6,6,6,6,6 }, { 7,7,7,7,7,7,7,7 } };
static u8 swiz[16][16] __attribute__((aligned(16)));

/* ---- operation numbers ---- */
enum {
    R_NOP, R_SLL, R_SRL, R_SRA, R_SLLV, R_SRLV, R_SRAV, R_JR, R_JALR, R_BREAK,
    R_ADD, R_SUB, R_AND, R_OR, R_XOR, R_NOR, R_SLT, R_SLTU,
    R_BLTZ, R_BGEZ, R_BLTZAL, R_BGEZAL, R_J, R_JAL, R_BEQ, R_BNE, R_BLEZ, R_BGTZ,
    R_ADDI, R_SLTI, R_SLTIU, R_ANDI, R_ORI, R_XORI, R_LUI,
    R_MFC0, R_MTC0, R_MFC2, R_CFC2, R_MTC2, R_CTC2,
    R_LB, R_LH, R_LW, R_LBU, R_LHU, R_SB, R_SH, R_SW,
    R_LBV, R_LSV, R_LLV, R_LDV, R_LQV, R_LRV, R_LPV, R_LUV, R_LHV, R_LFV, R_LTV,
    R_SBV, R_SSV, R_SLV, R_SDV, R_SQV, R_SRV, R_SPV, R_SUV, R_SHV, R_SFV, R_SWV, R_STV,
    R_VEC           /* + function, 64 of them */
};

/* The operation of an instruction. Unknown ones do nothing. */
static u32 decode(u32 w) {
    static const u8 special[64] = {[0] = R_SLL,
        [2] = R_SRL,
        [3] = R_SRA,
        [4] = R_SLLV,
        [6] = R_SRLV,
        [7] = R_SRAV,
        [8] = R_JR,
        [9] = R_JALR,
        [13] = R_BREAK,
        [32] = R_ADD,
        [33] = R_ADD,
        [34] = R_SUB,
        [35] = R_SUB,
        [36] = R_AND,
        [37] = R_OR,
        [38] = R_XOR,
        [39] = R_NOR,
        [42] = R_SLT,
        [43] = R_SLTU};
    static const u8 plain[64] = {
        [2] = R_J,     [3] = R_JAL,  [4] = R_BEQ,   [5] = R_BNE,    [6] = R_BLEZ,  [7] = R_BGTZ,
        [8] = R_ADDI,  [9] = R_ADDI, [10] = R_SLTI, [11] = R_SLTIU, [12] = R_ANDI, [13] = R_ORI,
        [14] = R_XORI, [15] = R_LUI, [32] = R_LB,   [33] = R_LH,    [35] = R_LW,   [36] = R_LBU,
        [37] = R_LHU,  [39] = R_LW,  [40] = R_SB,   [41] = R_SH,    [43] = R_SW
    };
    static const u8 load[32] = {
        R_LBV, R_LSV, R_LLV, R_LDV, R_LQV, R_LRV, R_LPV, R_LUV, R_LHV, R_LFV, R_NOP, R_LTV};
    static const u8 store[32] = {
        R_SBV, R_SSV, R_SLV, R_SDV, R_SQV, R_SRV, R_SPV, R_SUV, R_SHV, R_SFV, R_SWV, R_STV};
    u32 op = w >> 26, rs = (w >> 21) & 31;
    if (!w) return R_NOP;
    switch (op) {
    case 0: return special[w & 63];
    case 1:
        switch ((w >> 16) & 31) {
        case 0: return R_BLTZ;
        case 1: return R_BGEZ;
        case 16: return R_BLTZAL;
        case 17: return R_BGEZAL;
        }
        return R_NOP;
    case 16: return rs == 0 ? R_MFC0 : rs == 4 ? R_MTC0 : R_NOP;
    case 18:
        if (rs & 16) return R_VEC + (w & 63);
        return rs == 0 ? R_MFC2 : rs == 2 ? R_CFC2 : rs == 4 ? R_MTC2 : rs == 6 ? R_CTC2 : R_NOP;
    case 50: return load[(w >> 11) & 31];
    case 58: return store[(w >> 11) & 31];
    }
    return plain[op];
}

void rsp_imem_changed(void) { stale = 1; }
/* Decodes the program memory again, where it changed. */
static void decode_all(void) {
    u32 i;
    for (i = 0; i < 1024; i++) {
        u32 w = BSWAP32(((u32 *)g.imem)[i]);
        if (w != word_of[i] || stale == 2) { word_of[i] = w; op_of[i] = (u8)decode(w); }
    }
    stale = 0;
}

/* ---- registers shared with the CPU ---- */

/* A transfer moves its data at once, but takes its time: about 3.7 bytes in
 * a processor cycle. A second one can wait for the first. RSP programs ask
 * whether there is room for another, or whether all are done, and ask again
 * until it's so: here the first question waits for the answer. */
#define T_DMA_START 8           /* before the first bytes, in processor cycles. Estimate */
static s32 rsp_left;            /* RSP cycles before the end of the slice; 0 when the CPU runs */
#define RSP_TIME(c) ((s64)(c) * 3 * cpu_cost >> 6)      /* RSP cycles in processor cycles */
/* The time where the RSP is, and how many of its cycles until another time. */
static s64 sp_now(void) { return time_now() - RSP_TIME(rsp_left); }
static s32 rsp_wait(s64 until) {
    const s64 t = until - sp_now();
    return t > 0 ? (s32)((t * 64 + 3 * cpu_cost - 1) / (3 * cpu_cost)) : 0;
}

/* A transfer between RDRAM (d) and the RSP's memory (m), in `count` rows of
 * `len` bytes, with `skip` bytes between the rows in RDRAM. */
static void sp_dma(u32 to_sp, u32 v) {
    u32 len = (v & 0xFF8) + 8, count = ((v >> 12) & 0xFF) + 1, skip = (v >> 20) & 0xFF8;
    u32 m = g.sp_mem & 0xFF8, d = g.sp_dram & 0xFFFFF8, i;
    u8 *mem = g.sp_mem & 0x1000 ? g.imem : g.dmem;
    const s64 now = sp_now();
    g.sp_dma_next = g.sp_dma_end > now ? g.sp_dma_end : now;
    g.sp_dma_end = g.sp_dma_next + (T_DMA_START + (s64)len * count * 10 / 37) * cpu_cost / 32;
    while (count--) {
        for (i = 0; i < len; i += 4) {
            u32 *w = (u32 *)(mem + (m & 0xFFC)), a = d & (N64_RAM - 4);
            if (to_sp) *w = d < N64_RAM ? BSWAP32(RAM32(a)) : 0;
            else if (d < N64_RAM) {
                u32 x = BSWAP32(*w);
                RAM32(a) = x;
                NINTH32(a, x);
            }
            m += 4; d += 4;
        }
        d += skip;
    }
    if (to_sp && mem == g.imem) stale = 1;
    g.sp_mem_now = (g.sp_mem & 0x1000) | (m & 0xFF8);
    g.sp_dram_now = (d - skip) & 0xFFFFF8;
    g.sp_mem_last = (g.sp_mem & 0x1000) | ((m - 8) & 0xFF8);
}

/* The RSP's registers, as its own program and the CPU see them. */
u32 sp_reg_read(u32 n) {
    switch (n) {
    case 0: return g.sp_mem_now;                            /* MEM_ADDR */
    case 1: return g.sp_dram_now;                           /* DRAM_ADDR */
    case 2: case 3: return 0xFF8;                           /* RD_LEN, WR_LEN */
    case 4: /* STATUS */
        return g.sp_status | (g.sp_dma_end > sp_now() ? 4 : 0) | (g.sp_dma_next > sp_now() ? 8 : 0);
    case 5: return g.sp_dma_next > sp_now();                /* DMA_FULL */
    case 6: return g.sp_dma_end > sp_now();                 /* DMA_BUSY */
    case 7: { /* SEMAPHORE */
        u32 v = g.sp_sema;
        g.sp_sema = 1;
        return v;
    }
    }
    return 0;
}

void sp_reg_write(u32 n, u32 v) {
    u32 i;
    switch (n) {
    case 0: g.sp_mem = v & 0x1FF8; break;                   /* MEM_ADDR */
    case 1: g.sp_dram = v & 0xFFFFF8; break;                /* DRAM_ADDR */
    case 2: sp_dma(1, v); break;                            /* RD_LEN */
    case 3: sp_dma(0, v); break;                            /* WR_LEN */
    case 4:
        /* STATUS: pairs of clear and set bits */
        if ((v & 3) == 1) { if (g.sp_status & 1) g.sp_credit = 0; g.sp_status &= ~1u; }
        if ((v & 3) == 2) g.sp_status |= 1;
        if (v & 4) g.sp_status &= ~2u;
        if ((v & 0x18) == 8) mi_clear(INT_SP);
        if ((v & 0x18) == 0x10) mi_raise(INT_SP);
        if ((v & 0x60) == 0x20) g.sp_status &= ~0x20u;
        if ((v & 0x60) == 0x40) g.sp_status |= 0x20;
        if ((v & 0x180) == 0x80) g.sp_status &= ~0x40u;
        if ((v & 0x180) == 0x100) g.sp_status |= 0x40;
        for (i = 0; i < 8; i++) {
            u32 c = (v >> (9 + i * 2)) & 3;
            if (c == 1) g.sp_status &= ~(0x80u << i);
            if (c == 2) g.sp_status |= 0x80u << i;
        }
        end_slice();
        break;
    case 7:                                                 /* SEMAPHORE */
        g.sp_sema = 0;
        /* The 6105 chip's boot code leaves the RSP counting down from 200000
         * while the CPU loads the game, and games later refuse to draw
         * properly if the count isn't what a real console gets (4C000 to
         * 4FFFF). It depends on memory delays that aren't imitated. */
        if (!(g.sp_status & 1) && g.sp_pc >= 0x1E8 && g.sp_pc <= 0x1F8
            && *(u32 *)(g.imem + 0x1E4) == BSWAP32(0x3C050020u))
            g.sr[5] = 0x4E000;
        break;
    }
}

/* The RDP's command registers, which both can reach too. */
u32 dp_reg_read(u32 n) {
    switch (n) {
    case 0: return g.dp_start;                              /* START */
    case 1: return g.dp_end;                                /* END */
    case 2: return g.dp_cur;                                /* CURRENT */
    /* STATUS */
    case 3:
        return g.dp_status | 0x80
            | (g.dp_busy > time_now() ? 0x68
            : g.dp_open ? 0x28
            : 0)
            | (g.dp_valid ? 0x400 : 0);
    case 4: return (u32)((u64)time_now() * 2 / 3) & 0xFFFFFF; /* CLOCK */
    }
    return 0;
}

void dp_reg_write(u32 n, u32 v) {
    switch (n) {
    case 0: if (!g.dp_valid) g.dp_start = v & 0xFFFFF8; g.dp_valid = 1; break; /* START */
    case 1:                                                 /* END */
        g.dp_end = v & 0xFFFFF8;
        if (g.dp_valid) { g.dp_cur = g.dp_start; g.dp_valid = 0; }
        if (!(g.dp_status & 2)) { if (!g.dp_open) g.dp_open = 1; rdp_run(); }
        break;
    case 3:                                                 /* STATUS */
        if (v & 1) g.dp_status &= ~1u;
        if (v & 2) g.dp_status |= 1;
        if (v & 4) { g.dp_status &= ~2u; rdp_run(); }
        if (v & 8) g.dp_status |= 2;
        if (v & 16) g.dp_status &= ~4u;
        if (v & 32) g.dp_status |= 4;
        break;
    }
}

/* ---- vector helpers ---- */

/* Short names for the vector instructions used all over this file. */
#define ZERO wasm_i16x8_const_splat(0)
#define LD(p) wasm_v128_load(p)
#define ST(p, v) wasm_v128_store(p, v)
#define SEL(m, a, b) wasm_v128_bitselect(a, b, m)       /* m ? a : b */
#define NOT(a) wasm_v128_not(a)
#define AND(a, b) wasm_v128_and(a, b)
#define OR(a, b) wasm_v128_or(a, b)
#define ADD16(a, b) wasm_i16x8_add(a, b)
#define SUB16(a, b) wasm_i16x8_sub(a, b)

/* Eight flags from eight bits; flags_to is the way back. */
static inline V flags_from(u32 bits) {
    const V bit = wasm_i16x8_const(1, 2, 4, 8, 16, 32, 64, 128);
    return wasm_i16x8_eq(AND(wasm_i16x8_splat((s16)bits), bit), bit);
}
#define flags_to(v) (wasm_i16x8_bitmask(v))

/* acc = the 32-bit products lo:hi, extended by sign. */
static inline void acc_set(V lo, V hi, V sign) {
    ST(g.accl, lo);
    ST(g.accm, hi);
    ST(g.acch, sign);
}
/* acc += the 48-bit value h:m:l */
static inline void acc_add(V l, V m, V h) {
    V al = ADD16(LD(g.accl), l), c = wasm_u16x8_lt(al, l);          /* all ones: carry */
    V am = ADD16(LD(g.accm), m), c2 = wasm_u16x8_lt(am, m), am2 = SUB16(am, c),
      c3 = AND(c, wasm_i16x8_eq(am2, ZERO));
    ST(g.accl, al);
    ST(g.accm, am2);
    ST(g.acch, SUB16(SUB16(ADD16(LD(g.acch), h), c2), c3));
}
/* acc >> 16, limited to a signed halfword */
static inline V clamp_mid(void) {
    V m = LD(g.accm), h = LD(g.acch);
    return wasm_i16x8_narrow_i32x4(wasm_i16x8_shuffle(m, h, 0, 8, 1, 9, 2, 10, 3, 11),
                                   wasm_i16x8_shuffle(m, h, 4, 12, 5, 13, 6, 14, 7, 15));
}
/* The low halfword, or 0 or FFFF where acc >> 16 doesn't fit one. */
static inline V clamp_low(void) {
    V m = LD(g.accm), h = LD(g.acch), fits = wasm_i16x8_eq(h, wasm_i16x8_shr(m, 15));
    return SEL(fits, LD(g.accl), NOT(wasm_i16x8_shr(h, 15)));
}
/* acc >> 16, limited to 0..7FFF; above that FFFF */
static inline V clamp_unsigned(void) {
    V m = LD(g.accm), h = LD(g.acch), neg = wasm_i16x8_shr(h, 15);
    V big = OR(wasm_i16x8_ne(h, ZERO), wasm_i16x8_shr(m, 15));
    return wasm_v128_andnot(OR(m, big), neg);
}
/* The upper halves of eight products: both signed, both unsigned. */
#define HIGHS(a, b) wasm_i16x8_shuffle(a, b, 1, 3, 5, 7, 9, 11, 13, 15)
static inline V mulhi_ss(V a, V b) {
    return HIGHS(wasm_i32x4_extmul_low_i16x8(a, b), wasm_i32x4_extmul_high_i16x8(a, b));
}
static inline V mulhi_uu(V a, V b) {
    return HIGHS(wasm_u32x4_extmul_low_u16x8(a, b), wasm_u32x4_extmul_high_u16x8(a, b));
}
/* a signed, b unsigned */
static inline V mulhi_su(V a, V b) { return SUB16(mulhi_uu(a, b), AND(wasm_i16x8_shr(a, 15), b)); }

/* One element of a register, with its sign. */
static s32 lane_get(const u16 *v, u32 i) { return (s16)v[i & 7]; }

/* VRCP, VRSQ and their L and H forms: 1/x and 1/sqrt(x) from the tables. A
 * 32-bit number goes in and comes out in halves, by two instructions. */
static void reciprocal(u32 w, u32 fn) {
    u32 vd = (w >> 6) & 31, de = (w >> 11) & 7, e = (w >> 21) & 15, vt = (w >> 16) & 31;
    V t = wasm_i8x16_swizzle(LD(g.vr[vt]), LD(swiz[e]));
    s32 in = lane_get(g.vr[vt], e), data, mask, res;
    u32 sh, idx;
    if ((fn & 3) == 2) {                            /* VRCPH, VRSQH */
        g.divin = (u32)in & 0xFFFF;
        g.divdp = 1;
        ST(g.accl, t);
        g.vr[vd][de] = (u16)g.divout;
        return;
    }
    if ((fn & 3) == 1 && g.divdp) in = (s32)(g.divin << 16 | ((u32)in & 0xFFFF));
    mask = in >> 31;
    data = in ^ mask;
    if (in > -32768) data -= mask;
    if (!data) res = 0x7FFFFFFF;
    else if (in == -32768) res = (s32)0xFFFF0000;
    else {
        sh = (u32)__builtin_clz((u32)data);
        idx = (((u32)data << sh) & 0x7FC00000u) >> 22;
        if (fn & 4) {
            res = (s32)((0x10000u | rsq_table[(idx & 0x1FE) | (sh & 1)]) << 14);
            res = (s32)((u32)res >> ((31 - sh) >> 1)) ^ mask;
        } else {
            res = (s32)((0x10000u | rcp_table[idx]) << 14);
            res = (s32)((u32)res >> (31 - sh)) ^ mask;
        }
    }
    g.divdp = 0;
    g.divout = ((u32)res >> 16) & 0xFFFF;
    ST(g.accl, t);
    g.vr[vd][de] = (u16)res;
}

/* Instructions for video decoding that few games use, an element at a time. */
static void rare_vector(u32 w, u32 fn) {
    u32 vd = (w >> 6) & 31, vs = (w >> 11) & 31, vt = (w >> 16) & 31, e = (w >> 21) & 15, i;
    u16 from[8];                                    /* the result may replace it */
    memcpy(from, g.vr[vt], sizeof from);
    for (i = 0; i < 8; i++) {
        s32 s = lane_get(g.vr[vs], i), t = lane_get(from, lanes[e][i]);
        s64 acc = (s64)((u64)(u16)g.acch[i] << 48 | (u64)g.accm[i] << 32 | (u64)g.accl[i] << 16)
            >> 16;
        s32 r;
        switch (fn) {
        case 3: {                                   /* VMULQ */
            s32 p = s * t;
            if (p < 0) p += 31;
            acc = (s64)p << 16;
            r = p >> 1;
            r = (r > 32767 ? 32767 : r < -32768 ? -32768 : r) & ~15;
            break;
        }
        case 11: {                                  /* VMACQ */
            s32 p = (s32)(acc >> 16);
            if (p < 0 && !(p & 32)) p += 32;
            else if (p >= 32 && !(p & 32)) p -= 32;
            acc = (s64)p << 16 | (acc & 0xFFFF);
            r = p >> 1;
            r = (r > 32767 ? 32767 : r < -32768 ? -32768 : r) & ~15;
            break;
        }
        default: {                                  /* VRNDP, VRNDN */
            s64 p = (vs & 1) ? (s64)t << 16 : t;
            if (fn == 2 ? acc >= 0 : acc < 0) acc += p;
            acc = (s64)((u64)acc << 16) >> 16;      /* 48 bits */
            r = (s32)(acc >> 16 > 32767 ? 32767 : acc >> 16 < -32768 ? -32768 : acc >> 16);
        }
        }
        g.acch[i] = (u16)(acc >> 32); g.accm[i] = (u16)(acc >> 16); g.accl[i] = (u16)acc;
        g.vr[vd][i] = (u16)r;
    }
}

/* ---- vector loads and stores ---- */

/* A register's byte i in the chip's order, and a byte of data memory. */
#define BYTE(r, i) (((u8 *)g.vr[r])[(i) ^ 1])
#define DM(a) (g.dmem[(a) & 0xFFF])

/* The usual moves: 2, 4 or 8 bytes between memory and a register's even
 * bytes, neither running past its end. Lanes are in the host's order, so the
 * bytes of each pair change places. Returns 0 if it isn't one of those. */
static inline u64 swap_pairs(u64 x) {
    return (x >> 8 & 0x00FF00FF00FF00FFull) | (x & 0x00FF00FF00FF00FFull) << 8;
}
static inline u32 easy(u32 a, u32 e, u32 n) {
    return !(e & 1) && e + n <= 16 && (a & 0xFFF) + n <= 4096;
}

/* The loads of 2, 4 and 8 bytes that neither wrap in memory nor pass the end of
 * the register. Returns 0 for the others, which take the long way. */
static inline u32 quick_load(u32 op, u32 w, u32 base) {
    const u32 e = (w >> 7) & 15, off = (u32)((s32)(w << 25) >> 25), size = op - R_LBV,
              a = base + (off << size);
    u8 *const v = (u8 *)g.vr[(w >> 16) & 31] + e;
    const u8 *const m = g.dmem + (a & 0xFFF);
    if (!easy(a, e, 1u << size)) return 0;
    if (op == R_LSV) {
        u16 x;
        __builtin_memcpy(&x, m, 2);
        x = BSWAP16(x);
        __builtin_memcpy(v, &x, 2);
    } else if (op == R_LLV) {
        u32 x;
        __builtin_memcpy(&x, m, 4);
        x = (u32)swap_pairs(x);
        __builtin_memcpy(v, &x, 4);
    } else {
        u64 x;
        __builtin_memcpy(&x, m, 8);
        x = swap_pairs(x);
        __builtin_memcpy(v, &x, 8);
    }
    return 1;
}
static inline u32 quick_store(u32 op, u32 w, u32 base) {
    const u32 e = (w >> 7) & 15, off = (u32)((s32)(w << 25) >> 25), size = op - R_SBV,
              a = base + (off << size);
    const u8 *const v = (const u8 *)g.vr[(w >> 16) & 31] + e;
    u8 *const m = g.dmem + (a & 0xFFF);
    if (!easy(a, e, 1u << size)) return 0;
    if (op == R_SSV) {
        u16 x;
        __builtin_memcpy(&x, v, 2);
        x = BSWAP16(x);
        __builtin_memcpy(m, &x, 2);
    } else if (op == R_SLV) {
        u32 x;
        __builtin_memcpy(&x, v, 4);
        x = (u32)swap_pairs(x);
        __builtin_memcpy(m, &x, 4);
    } else {
        u64 x;
        __builtin_memcpy(&x, v, 8);
        x = swap_pairs(x);
        __builtin_memcpy(m, &x, 8);
    }
    return 1;
}

/* Every form of vector load, a byte at a time. */
static __attribute__((noinline)) void vector_load(u32 op, u32 w, u32 base) {
    u32 vt = (w >> 16) & 31, e = (w >> 7) & 15, i, end;
    s32 off = (s32)(w << 25) >> 25;
    u32 a;
    switch (op) {
    case R_LBV: BYTE(vt, e) = DM(base + (u32)off); break;
    case R_LSV: a = base + (u32)off * 2; end = e + 2; goto bytes;
    case R_LLV: a = base + (u32)off * 4; end = e + 4; goto bytes;
    case R_LDV: a = base + (u32)off * 8; end = e + 8; goto bytes;
    case R_LQV: a = base + (u32)off * 16; end = e + 16 - (a & 15);
    bytes:
        if (end > 16) end = 16;
        for (i = e; i < end; i++) BYTE(vt, i) = DM(a++);
        break;
    case R_LRV:
        a = base + (u32)off * 16;
        i = 16 - (a & 15) + e;
        a &= ~15u;
        for (; i < 16; i++) BYTE(vt, i) = DM(a++);
        break;
    /* Packed bytes: each becomes the upper part of an element. */
    case R_LPV: case R_LUV:
        a = base + (u32)off * 8;
        end = (a & 7) - e;
        a &= ~7u;
        for (i = 0; i < 8; i++)
            g.vr[vt][i] = (u16)(DM(a + ((end + i) & 15)) << (op == R_LPV ? 8 : 7));
        break;
    case R_LHV:
        a = base + (u32)off * 16;
        end = (a & 7) - e;
        a &= ~7u;
        for (i = 0; i < 8; i++) g.vr[vt][i] = (u16)(DM(a + ((end + i * 2) & 15)) << 7);
        break;
    case R_LFV: {
        u16 t[8];
        a = base + (u32)off * 16;
        end = (a & 7) - e;
        a &= ~7u;
        for (i = 0; i < 4; i++) {
            t[i] = (u16)(DM(a + ((end + i * 4) & 15)) << 7);
            t[i + 4] = (u16)(DM(a + ((end + i * 4 + 8) & 15)) << 7);
        }
        for (i = e; i < e + 8 && i < 16; i++) BYTE(vt, i) = ((u8 *)t)[i ^ 1];
        break;
    }
    /* A diagonal across eight registers, to turn rows into columns. */
    case R_LTV: {
        u32 first, reg = e >> 1;
        a = base + (u32)off * 16;
        first = a & ~7u;
        a = (e + (a & 8)) & 15;
        for (i = 0; i < 8; i++) {
            u32 r = (vt & ~7u) + ((reg + i) & 7);
            BYTE(r, i * 2) = DM(first + ((a + i * 2) & 15));
            BYTE(r, i * 2 + 1) = DM(first + ((a + i * 2 + 1) & 15));
        }
        break;
    }
    }
}

/* The stores, likewise. */
static __attribute__((noinline)) void vector_store(u32 op, u32 w, u32 base) {
    u32 vt = (w >> 16) & 31, e = (w >> 7) & 15, i, n;
    s32 off = (s32)(w << 25) >> 25;
    u32 a;
    switch (op) {
    case R_SBV: DM(base + (u32)off) = BYTE(vt, e); break;
    case R_SSV: a = base + (u32)off * 2; n = 2; goto bytes;
    case R_SLV: a = base + (u32)off * 4; n = 4; goto bytes;
    case R_SDV: a = base + (u32)off * 8; n = 8; goto bytes;
    case R_SQV: a = base + (u32)off * 16; n = 16 - (a & 15);
    bytes:
        for (i = 0; i < n; i++) DM(a + i) = BYTE(vt, (e + i) & 15);
        break;
    case R_SRV: {
        u32 from;
        a = base + (u32)off * 16;
        n = a & 15;
        from = 16 - n;
        a &= ~15u;
        for (i = 0; i < n; i++) DM(a + i) = BYTE(vt, (e + i + from) & 15);
        break;
    }
    case R_SPV: case R_SUV:
        a = base + (u32)off * 8;
        for (i = e; i < e + 8; i++) {
            u32 pack = ((i & 15) < 8) == (op == R_SPV);
            DM(a) = (u8)(g.vr[vt][i & 7] >> (pack ? 8 : 7));
            a++;
        }
        break;
    case R_SHV:
        a = base + (u32)off * 16;
        n = a & 7;
        a &= ~7u;
        for (i = 0; i < 8; i++) {
            u32 b = e + i * 2;
            DM(a + ((n + i * 2) & 15)) = (u8)(BYTE(vt, b & 15) << 1 | BYTE(vt, (b + 1) & 15) >> 7);
        }
        break;
    case R_SFV: {
        static const s8 from[16][4] = {
            { 0,1,2,3 }, { 6,7,4,5 }, { -1 }, { -1 }, { 1,2,3,0 }, { 7,4,5,6 }, { -1 }, { -1 },
            { 4,5,6,7 }, { -1 }, { -1 }, { 3,0,1,2 }, { 5,6,7,4 }, { -1 }, { -1 }, { 0,1,2,3 } };
        a = base + (u32)off * 16;
        n = a & 7;
        a &= ~7u;
        for (i = 0; i < 4; i++)
            DM(a + ((n + i * 4) & 15)) = from[e][0] < 0 ? 0 : (u8)(g.vr[vt][from[e][i]] >> 7);
        break;
    }
    case R_SWV:
        a = base + (u32)off * 16;
        n = a & 7;
        a &= ~7u;
        for (i = 0; i < 16; i++) DM(a + ((n + i) & 15)) = BYTE(vt, (e + i) & 15);
        break;
    case R_STV:
        a = base + (u32)off * 16;
        n = (a & 7) - (e & ~1u);
        a &= ~7u;
        for (i = 0; i < 8; i++) {
            u32 r = (vt & ~7u) + i, el = 16 - (e & ~1u) + i * 2;
            DM(a + ((n + i * 2) & 15)) = BYTE(r, el & 15);
            DM(a + ((n + i * 2 + 1) & 15)) = BYTE(r, (el + 1) & 15);
        }
        break;
    }
}

/* The flag registers: VCO, VCC and VCE, eight or sixteen bits. */
static u32 cfc2(u32 n) {
    switch (n & 3) {
    case 0: return flags_to(LD(g.vco_c)) | flags_to(LD(g.vco_n)) << 8; /* VCO */
    case 1: return flags_to(LD(g.vcc_l)) | flags_to(LD(g.vcc_h)) << 8; /* VCC */
    default: return flags_to(LD(g.vce));
    }
}
static void ctc2(u32 n, u32 v) {
    switch (n & 3) {
    case 0: ST(g.vco_c, flags_from(v & 255)); ST(g.vco_n, flags_from((v >> 8) & 255)); break;
    case 1: ST(g.vcc_l, flags_from(v & 255)); ST(g.vcc_h, flags_from((v >> 8) & 255)); break;
    default: ST(g.vce, flags_from(v & 255));
    }
}

/* ---- the interpreter ---- */

/* The fields of the instruction in hand, a branch, and the vector operands: VD
 * the result's register, VS the first, VTE the second with its elements spread
 * as the instruction asks. */
#define RS ((w >> 21) & 31)
#define RT ((w >> 16) & 31)
#define RD ((w >> 11) & 31)
#define SA ((w >> 6) & 31)
#define IMM ((u32)(s32)(s16)w)
#define GO(c) do { if (c) npc = (at + 4 + (IMM << 2)) & 0xFFC; } while (0)
#define VD g.vr[(w >> 6) & 31]
#define VS LD(g.vr[(w >> 11) & 31])
#define VTE wasm_i8x16_swizzle(LD(g.vr[(w >> 16) & 31]), LD(swiz[(w >> 21) & 15]))

/* Runs the RSP's program, one cycle an instruction. */
s32 rsp_run(s32 cycles) {
    u32 *const r = g.sr;
    u32 pc = g.sp_pc, npc = g.sp_npc;
    if (!tables_ready) make_tables();
    while (cycles > 0) {
        const u32 at = pc;
        u32 w, op;
        if (stale) decode_all();
        w = word_of[at >> 2];
        op = op_of[at >> 2];
        pc = npc;
        npc = (npc + 4) & 0xFFC;
        cycles--;
        r[0] = 0;
        switch (op) {
        case R_NOP: break;
        case R_SLL: r[RD] = r[RT] << SA; break;
        case R_SRL: r[RD] = r[RT] >> SA; break;
        case R_SRA: r[RD] = (u32)((s32)r[RT] >> SA); break;
        case R_SLLV: r[RD] = r[RT] << (r[RS] & 31); break;
        case R_SRLV: r[RD] = r[RT] >> (r[RS] & 31); break;
        case R_SRAV: r[RD] = (u32)((s32)r[RT] >> (r[RS] & 31)); break;
        case R_JR: npc = r[RS] & 0xFFC; break;
        case R_JALR: {
            u32 t = r[RS] & 0xFFC;
            r[RD] = (at + 8) & 0xFFC;
            npc = t;
            break;
        }
        case R_BREAK:
            g.sp_status |= 3;
            if (g.sp_status & 0x40) mi_raise(INT_SP);
            cycles = 0;
            break;
        case R_ADD: r[RD] = r[RS] + r[RT]; break;
        case R_SUB: r[RD] = r[RS] - r[RT]; break;
        case R_AND: r[RD] = r[RS] & r[RT]; break;
        case R_OR: r[RD] = r[RS] | r[RT]; break;
        case R_XOR: r[RD] = r[RS] ^ r[RT]; break;
        case R_NOR: r[RD] = ~(r[RS] | r[RT]); break;
        case R_SLT: r[RD] = (s32)r[RS] < (s32)r[RT]; break;
        case R_SLTU: r[RD] = r[RS] < r[RT]; break;
        case R_BLTZ: GO((s32)r[RS] < 0); break;
        case R_BGEZ: GO((s32)r[RS] >= 0); break;
        case R_BLTZAL: {
            u32 c = (s32)r[RS] < 0;
            r[31] = (at + 8) & 0xFFC;
            GO(c);
            break;
        }
        case R_BGEZAL: {
            u32 c = (s32)r[RS] >= 0;
            r[31] = (at + 8) & 0xFFC;
            GO(c);
            break;
        }
        case R_JAL: r[31] = (at + 8) & 0xFFC; /* fall through */
        case R_J: npc = (w << 2) & 0xFFC; break;
        case R_BEQ: GO(r[RS] == r[RT]); break;
        case R_BNE: GO(r[RS] != r[RT]); break;
        case R_BLEZ: GO((s32)r[RS] <= 0); break;
        case R_BGTZ: GO((s32)r[RS] > 0); break;
        case R_ADDI: r[RT] = r[RS] + IMM; break;
        case R_SLTI: r[RT] = (s32)r[RS] < (s32)IMM; break;
        case R_SLTIU: r[RT] = r[RS] < IMM; break;
        case R_ANDI: r[RT] = r[RS] & (w & 0xFFFF); break;
        case R_ORI: r[RT] = r[RS] | (w & 0xFFFF); break;
        case R_XORI: r[RT] = r[RS] ^ (w & 0xFFFF); break;
        case R_LUI: r[RT] = w << 16; break;
        case R_MFC0:
            rsp_left = cycles;
            if (RD == 5 || RD == 6)
                rsp_left = cycles -= rsp_wait(RD == 5 ? g.sp_dma_next : g.sp_dma_end);
            r[RT] = RD & 8 ? dp_reg_read(RD & 7) : sp_reg_read(RD & 7);
            rsp_left = 0;
            /* Transfers move their data at once here, but a program may
             * watch the address go by, and it has gone back to 0 at the end
             * of the memory. So the first look sees the last step. */
            if (RD == 0 && (g.sp_mem_last & 1)) { r[RT] = g.sp_mem_last & ~1u; g.sp_mem_last = 0; }
            if (RD >= 4 && RD <= 6) g.sp_mem_last = 0;
            if (RD == 7 && r[RT]) cycles = 0;       /* waiting for the CPU to let go */
            break;
        case R_MTC0:
            if (RD & 8) dp_reg_write(RD & 7, r[RT]);
            else {
                rsp_left = cycles;
                sp_reg_write(RD & 7, r[RT]);
                rsp_left = 0;
                if (RD == 2 || RD == 3) g.sp_mem_last |= 1;
                if (g.sp_status & 1) cycles = 0;
            }
            break;
        case R_MFC2: {
            u32 e = (w >> 7) & 15, vs = RD;
            r[RT] = (u32)(s32)(s16)(BYTE(vs, e) << 8 | BYTE(vs, (e + 1) & 15));
            break;
        }
        case R_MTC2: {
            u32 e = (w >> 7) & 15, vs = RD;
            BYTE(vs, e) = (u8)(r[RT] >> 8);
            if (e < 15) BYTE(vs, e + 1) = (u8)r[RT];
            break;
        }
        case R_CFC2: r[RT] = (u32)(s32)(s16)cfc2(RD); break;
        case R_CTC2: ctc2(RD, r[RT]); break;
        case R_LB: r[RT] = (u32)(s32)(s8)DM(r[RS] + IMM); break;
        case R_LBU: r[RT] = DM(r[RS] + IMM); break;
        case R_LH: {
            u32 a = r[RS] + IMM;
            r[RT] = (u32)(s32)(s16)(DM(a) << 8 | DM(a + 1));
            break;
        }
        case R_LHU: {
            u32 a = r[RS] + IMM;
            r[RT] = (u32)DM(a) << 8 | DM(a + 1);
            break;
        }
        case R_LW: {
            u32 a = (r[RS] + IMM) & 0xFFF;
            if (a <= 0xFFC) {
                u32 v;
                __builtin_memcpy(&v, g.dmem + a, 4);
                r[RT] = BSWAP32(v);
            } else
                r[RT] = (u32)DM(a) << 24 | (u32)DM(a + 1) << 16 | (u32)DM(a + 2) << 8 | DM(a + 3);
            break;
        }
        case R_SB: DM(r[RS] + IMM) = (u8)r[RT]; break;
        case R_SH: {
            u32 a = r[RS] + IMM;
            DM(a) = (u8)(r[RT] >> 8);
            DM(a + 1) = (u8)r[RT];
            break;
        }
        case R_SW: {
            u32 a = (r[RS] + IMM) & 0xFFF, v = r[RT];
            if (a <= 0xFFC) { v = BSWAP32(v); __builtin_memcpy(g.dmem + a, &v, 4);
            } else {
                DM(a) = (u8)(v >> 24);
                DM(a + 1) = (u8)(v >> 16);
                DM(a + 2) = (u8)(v >> 8);
                DM(a + 3) = (u8)v;
            }
            break;
        }
        case R_LQV: {
            u32 a = r[RS] + ((u32)((s32)(w << 25) >> 25) << 4);
            if (!((w >> 7) & 15) && !(a & 15)) {
                ST(g.vr[RT],
                    wasm_i8x16_shuffle(LD(g.dmem + (a & 0xFF0)), ZERO, 1, 0, 3, 2, 5, 4, 7, 6, 9, 8,
                        11, 10, 13, 12, 15, 14));
                break;
            }
            vector_load(op, w, r[RS]);
            break;
        }
        case R_SQV: {
            u32 a = r[RS] + ((u32)((s32)(w << 25) >> 25) << 4);
            if (!((w >> 7) & 15) && !(a & 15)) {
                ST(g.dmem + (a & 0xFF0),
                    wasm_i8x16_shuffle(
                        LD(g.vr[RT]), ZERO, 1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14));
                break;
            }
            vector_store(op, w, r[RS]);
            break;
        }
        case R_LSV: if (!quick_load(R_LSV, w, r[RS])) vector_load(op, w, r[RS]); break;
        case R_LLV: if (!quick_load(R_LLV, w, r[RS])) vector_load(op, w, r[RS]); break;
        case R_LDV: if (!quick_load(R_LDV, w, r[RS])) vector_load(op, w, r[RS]); break;
        case R_SSV: if (!quick_store(R_SSV, w, r[RS])) vector_store(op, w, r[RS]); break;
        case R_SLV: if (!quick_store(R_SLV, w, r[RS])) vector_store(op, w, r[RS]); break;
        case R_SDV: if (!quick_store(R_SDV, w, r[RS])) vector_store(op, w, r[RS]); break;
        case R_LBV: case R_LRV: case R_LPV: case R_LUV: case R_LHV: case R_LFV: case R_LTV:
            vector_load(op, w, r[RS]);
            break;
        case R_SBV: case R_SRV: case R_SPV: case R_SUV: case R_SHV: case R_SFV: case R_SWV:
        case R_STV:
            vector_store(op, w, r[RS]);
            break;

        /* ---- multiplies ---- */
        case R_VEC + 0: case R_VEC + 1: {               /* VMULF, VMULU: a fraction, rounded */
            V s = VS, t = VTE, lo = wasm_i16x8_mul(s, t), hi = mulhi_ss(s, t);
            V l2 = wasm_i16x8_shl(lo, 1), h2 = OR(wasm_i16x8_shl(hi, 1), wasm_u16x8_shr(lo, 15));
            V half = wasm_i16x8_const_splat((s16)0x8000), rl = ADD16(l2, half),
              c = wasm_u16x8_lt(rl, half);
            V m = SUB16(h2, c);
            /* The 33-bit product's sign is hi's, but -1 x -1 rounds up past
             * it. */
            acc_set(rl, m, SUB16(wasm_i16x8_shr(hi, 15), AND(c, wasm_i16x8_eq(m, ZERO))));
            ST(VD, op == R_VEC ? clamp_mid() : clamp_unsigned());
            break;
        }
        case R_VEC + 8: case R_VEC + 9: {               /* VMACF, VMACU */
            V s = VS, t = VTE, lo = wasm_i16x8_mul(s, t), hi = mulhi_ss(s, t);
            acc_add(wasm_i16x8_shl(lo, 1), OR(wasm_i16x8_shl(hi, 1), wasm_u16x8_shr(lo, 15)),
                wasm_i16x8_shr(hi, 15));
            ST(VD, op == R_VEC + 8 ? clamp_mid() : clamp_unsigned());
            break;
        }
        case R_VEC + 4: { /* VMUDL */
            V l = mulhi_uu(VS, VTE);
            acc_set(l, ZERO, ZERO);
            ST(VD, l);
            break;
        }
        case R_VEC + 12: /* VMADL */
            acc_add(mulhi_uu(VS, VTE), ZERO, ZERO);
            ST(VD, clamp_low());
            break;
        case R_VEC + 5: {                               /* VMUDM */
            V s = VS, t = VTE, hi = mulhi_su(s, t);
            acc_set(wasm_i16x8_mul(s, t), hi, wasm_i16x8_shr(hi, 15));
            ST(VD, hi);
            break;
        }
        case R_VEC + 13: {                              /* VMADM */
            V s = VS, t = VTE, hi = mulhi_su(s, t);
            acc_add(wasm_i16x8_mul(s, t), hi, wasm_i16x8_shr(hi, 15));
            ST(VD, clamp_mid());
            break;
        }
        case R_VEC + 6: {                               /* VMUDN */
            V s = VS, t = VTE, hi = mulhi_su(t, s), lo = wasm_i16x8_mul(s, t);
            acc_set(lo, hi, wasm_i16x8_shr(hi, 15));
            ST(VD, lo);
            break;
        }
        case R_VEC + 14: {                              /* VMADN */
            V s = VS, t = VTE, hi = mulhi_su(t, s);
            acc_add(wasm_i16x8_mul(s, t), hi, wasm_i16x8_shr(hi, 15));
            ST(VD, clamp_low());
            break;
        }
        case R_VEC + 7: {                               /* VMUDH */
            V s = VS, t = VTE;
            acc_set(ZERO, wasm_i16x8_mul(s, t), mulhi_ss(s, t));
            ST(VD, clamp_mid());
            break;
        }
        case R_VEC + 15: {                              /* VMADH */
            V s = VS, t = VTE, lo = wasm_i16x8_mul(s, t), m = ADD16(LD(g.accm), lo);
            ST(g.accm, m);
            ST(g.acch, SUB16(ADD16(LD(g.acch), mulhi_ss(s, t)), wasm_u16x8_lt(m, lo)));
            ST(VD, clamp_mid());
            break;
        }
        case R_VEC + 2: case R_VEC + 3: case R_VEC + 10: case R_VEC + 11:
            rare_vector(w, op - R_VEC);
            break;

        /* ---- add, subtract, compare ---- */
        case R_VEC + 16: {                              /* VADD */
            V s = VS, t = VTE, c = LD(g.vco_c);
            ST(g.accl, SUB16(ADD16(s, t), c));
            ST(VD,
                wasm_i16x8_add_sat(
                    wasm_i16x8_sub_sat(wasm_i16x8_min(s, t), c), wasm_i16x8_max(s, t)));
            ST(g.vco_c, ZERO); ST(g.vco_n, ZERO);
            break;
        }
        case R_VEC + 17: {                              /* VSUB */
            V s = VS, t = VTE, c = LD(g.vco_c), t1 = SUB16(t, c), ts = wasm_i16x8_sub_sat(t, c);
            ST(g.accl, SUB16(s, t1));
            ST(VD, wasm_i16x8_add_sat(wasm_i16x8_sub_sat(s, ts), wasm_i16x8_gt(ts, t1)));
            ST(g.vco_c, ZERO); ST(g.vco_n, ZERO);
            break;
        }
        case R_VEC + 19: {                              /* VABS */
            V s = VS, t = VTE, neg = wasm_i16x8_shr(s, 15), z = wasm_i16x8_eq(s, ZERO);
            V x = wasm_v128_andnot(wasm_v128_xor(t, neg), z);
            ST(g.accl, SUB16(x, neg));
            ST(VD, wasm_i16x8_sub_sat(x, neg));
            break;
        }
        case R_VEC + 20: {                              /* VADDC */
            V s = VS, x = ADD16(s, VTE);
            ST(g.accl, x); ST(g.vco_c, wasm_u16x8_lt(x, s)); ST(g.vco_n, ZERO);
            ST(VD, x);
            break;
        }
        case R_VEC + 21: {                              /* VSUBC */
            V s = VS, t = VTE, x = SUB16(s, t);
            ST(g.accl, x); ST(g.vco_c, wasm_u16x8_lt(s, t)); ST(g.vco_n, wasm_i16x8_ne(s, t));
            ST(VD, x);
            break;
        }
        case R_VEC + 29: {                              /* VSAR */
            u32 e = (w >> 21) & 15;
            ST(VD, e == 8 ? LD(g.acch) : e == 9 ? LD(g.accm) : e == 10 ? LD(g.accl) : ZERO);
            break;
        }
        /* VLT, VEQ, VNE, VGE */
        case R_VEC + 32: case R_VEC + 33: case R_VEC + 34: case R_VEC + 35: {

            V s = VS, t = VTE, eq = wasm_i16x8_eq(s, t), n = LD(g.vco_n), c, x;
            if (op == R_VEC + 32) c = OR(wasm_i16x8_lt(s, t), AND(eq, AND(n, LD(g.vco_c))));
            else if (op == R_VEC + 33) c = wasm_v128_andnot(eq, n);
            else if (op == R_VEC + 34) c = OR(NOT(eq), n);
            else c = OR(wasm_i16x8_gt(s, t), wasm_v128_andnot(eq, AND(n, LD(g.vco_c))));
            x = SEL(c, s, t);
            ST(g.vcc_l, c);
            ST(g.vcc_h, ZERO);
            ST(g.vco_c, ZERO);
            ST(g.vco_n, ZERO);
            ST(g.accl, x); ST(VD, x);
            break;
        }
        case R_VEC + 36: {                              /* VCL */
            V s = VS, t = VTE, c = LD(g.vco_c), n = LD(g.vco_n), e = LD(g.vce), l = LD(g.vcc_l),
              h = LD(g.vcc_h);
            V sum = ADD16(s, t), zero = wasm_i16x8_eq(sum, ZERO), nocarry = wasm_u16x8_ge(sum, s);
            V le = SEL(e, OR(zero, nocarry), AND(zero, nocarry)), ge = wasm_u16x8_ge(s, t), x;
            l = SEL(wasm_v128_andnot(c, n), le, l);
            h = SEL(OR(c, n), h, ge);
            x = SEL(c, SEL(l, wasm_i16x8_neg(t), s), SEL(h, t, s));
            ST(g.vcc_l, l);
            ST(g.vcc_h, h);
            ST(g.vco_c, ZERO);
            ST(g.vco_n, ZERO);
            ST(g.vce, ZERO);
            ST(g.accl, x); ST(VD, x);
            break;
        }
        case R_VEC + 37: {                              /* VCH */
            V s = VS, t = VTE, sg = wasm_i16x8_shr(wasm_v128_xor(s, t), 15),
              tn = wasm_i16x8_shr(t, 15);
            V nt = wasm_v128_xor(t, sg), d = ADD16(SUB16(s, nt), sg);       /* s + t, or s - t */
            V z = wasm_i16x8_eq(d, ZERO), e = AND(sg, wasm_i16x8_eq(d, wasm_i16x8_const_splat(-1)));
            V ge = SEL(sg, tn, wasm_i16x8_ge(d, ZERO)), le = SEL(sg, wasm_i16x8_le(d, ZERO), tn);
            V x = SEL(SEL(sg, le, ge), SUB16(nt, sg), s);
            ST(g.vcc_l, le); ST(g.vcc_h, ge); ST(g.vce, e);
            ST(g.vco_c, sg); ST(g.vco_n, NOT(OR(z, e)));
            ST(g.accl, x); ST(VD, x);
            break;
        }
        case R_VEC + 38: {                              /* VCR */
            V s = VS, t = VTE, sg = wasm_i16x8_shr(wasm_v128_xor(s, t), 15),
              tn = wasm_i16x8_shr(t, 15);
            V nt = wasm_v128_xor(t, sg);
            V le = SEL(sg, wasm_i16x8_le(s, nt), tn), ge = SEL(sg, tn, wasm_i16x8_ge(s, t));
            V x = SEL(SEL(sg, le, ge), nt, s);
            ST(g.vcc_l, le);
            ST(g.vcc_h, ge);
            ST(g.vce, ZERO);
            ST(g.vco_c, ZERO);
            ST(g.vco_n, ZERO);
            ST(g.accl, x); ST(VD, x);
            break;
        }
        case R_VEC + 39: {                              /* VMRG */
            V x = SEL(LD(g.vcc_l), VS, VTE);
            ST(g.accl, x); ST(g.vco_c, ZERO); ST(g.vco_n, ZERO);
            ST(VD, x);
            break;
        }
        case R_VEC + 40: { /* VAND */
            V x = AND(VS, VTE);
            ST(g.accl, x);
            ST(VD, x);
            break;
        }
        case R_VEC + 41: { /* VNAND */
            V x = NOT(AND(VS, VTE));
            ST(g.accl, x);
            ST(VD, x);
            break;
        }
        case R_VEC + 42: { /* VOR */
            V x = OR(VS, VTE);
            ST(g.accl, x);
            ST(VD, x);
            break;
        }
        case R_VEC + 43: { /* VNOR */
            V x = NOT(OR(VS, VTE));
            ST(g.accl, x);
            ST(VD, x);
            break;
        }
        case R_VEC + 44: { /* VXOR */
            V x = wasm_v128_xor(VS, VTE);
            ST(g.accl, x);
            ST(VD, x);
            break;
        }
        case R_VEC + 45: { /* VNXOR */
            V x = NOT(wasm_v128_xor(VS, VTE));
            ST(g.accl, x);
            ST(VD, x);
            break;
        }
        case R_VEC + 48: case R_VEC + 49: case R_VEC + 50: case R_VEC + 52:
        case R_VEC + 53: case R_VEC + 54:
            reciprocal(w, op - R_VEC);
            break;
        case R_VEC + 51: {                              /* VMOV */
            u16 x[8] __attribute__((aligned(16)));
            u32 de = RD & 7;
            ST(x, VTE);
            ST(g.accl, LD(x));
            VD[de] = x[de];
            break;
        }
        case R_VEC + 55: case R_VEC + 63: break;
        default:                                        /* the rest store the sum and give 0 */
            ST(g.accl, ADD16(VS, VTE));
            ST(VD, ZERO);
            break;
        }
    }
    r[0] = 0;
    g.sp_pc = pc;
    g.sp_npc = npc;
    return cycles;
}

/* Stopped, as at power-on. Makes the swizzle patterns from `lanes`. */
void rsp_reset(void) {
    u32 i, j;
    for (i = 0; i < 16; i++)
        for (j = 0; j < 8; j++) {
            swiz[i][j * 2] = (u8)(lanes[i][j] * 2);
            swiz[i][j * 2 + 1] = (u8)(lanes[i][j] * 2 + 1);
        }
    g.sp_status = 1;
    g.sp_npc = 4;
    stale = 2;
}
