/*
 * gba_cpu.c — the ARM7TDMI processor: ARM and Thumb instruction sets,
 * banked registers, exceptions and interrupts.
 *
 * While an instruction runs, r[15] reads as its address plus 8 (ARM) or
 * plus 4 (Thumb), as on the hardware's three-stage pipeline. Between
 * instructions r[15] is the address of the next one.
 */
#include "gba.h"

/* CPSR's flags: negative, zero, carry, overflow; IRQ and FIQ off; Thumb. */
#define FLAG_N 0x80000000u
#define FLAG_Z 0x40000000u
#define FLAG_C 0x20000000u
#define FLAG_V 0x10000000u
#define FLAG_I 0x80u
#define FLAG_F 0x40u
#define FLAG_T 0x20u

#define R g.cpu.r
#define CPSR g.cpu.cpsr

static u32 branched;     /* the running instruction wrote the program counter */
static u32 cur_addr;     /* address of the running instruction */

static inline u32 ror32(u32 v, u32 n) { n &= 31; return n ? (v >> n) | (v << (32 - n)) : v; }
static inline u32 thumb(void) { return (CPSR & FLAG_T) != 0; }

/* ---------------------------------------------------------------- memory
 * Addresses pass through unaligned: the memory map aligns them, except that
 * save memory, on an 8-bit bus, uses the exact byte. */

static u32 rd32(u32 a) { g.cpu.fetch_n = 1; return bus_read(a, 32, 0); }
static u32 rd16(u32 a) { g.cpu.fetch_n = 1; return bus_read(a, 16, 0); }
static u32 rd8(u32 a)  { g.cpu.fetch_n = 1; return bus_read(a, 8, 0); }
static void wr32(u32 a, u32 v) { g.cpu.fetch_n = 1; bus_write(a, v, 32, 0); }
static void wr16(u32 a, u32 v) { g.cpu.fetch_n = 1; bus_write(a, v, 16, 0); }
static void wr8(u32 a, u32 v)  { g.cpu.fetch_n = 1; bus_write(a, v, 8, 0); }
/* One of a run of words (LDM, STM): sequential after the first. */
static u32 rd_run(u32 a, u32 *seq) {
    u32 v = bus_read(a, 32, *seq);
    g.cpu.fetch_n = 1;
    *seq = 1;
    return v;
}
static void wr_run(u32 a, u32 v, u32 *seq) {
    bus_write(a, v, 32, *seq);
    g.cpu.fetch_n = 1;
    *seq = 1;
}
static void idle(u32 n) { g.cpu.fetch_n = 1; bus_idle(n); }

/* LDR from a misaligned address rotates the word. */
static u32 load_word(u32 a) { return ror32(rd32(a), (a & 3) * 8); }

/* -------------------------------------------------------- modes and banks */

/* Which set of banked registers a mode uses. */
static u32 bank_of(u32 mode) {
    switch (mode & 0x1F) {
    case MODE_FIQ: return BANK_FIQ;
    case MODE_IRQ: return BANK_IRQ;
    case MODE_SVC: return BANK_SVC;
    case MODE_ABT: return BANK_ABT;
    case MODE_UND: return BANK_UND;
    default: return BANK_USR;
    }
}

/* Changes the processor's mode, and with it the registers that have a copy for
 * each: R13 and R14, and R8-R12 for FIQ. */
void cpu_set_mode(u32 mode) {
    u32 old = bank_of(CPSR), now = bank_of(mode), i;
    loop_seen = 1;
    if (old != now) {
        g.cpu.bank_r13[old] = R[13];
        g.cpu.bank_r14[old] = R[14];
        if (old == BANK_FIQ) {
            for (i = 0; i < 5; i++) {
                g.cpu.fiq_r8_12[i] = R[8 + i];
                R[8 + i] = g.cpu.usr_r8_12[i];
            }
        }
        if (now == BANK_FIQ) {
            for (i = 0; i < 5; i++) {
                g.cpu.usr_r8_12[i] = R[8 + i];
                R[8 + i] = g.cpu.fiq_r8_12[i];
            }
        }
        R[13] = g.cpu.bank_r13[now];
        R[14] = g.cpu.bank_r14[now];
    }
    CPSR = (CPSR & ~0x1Fu) | (mode & 0x1F);
}

/* Replaces the whole CPSR, switching register banks if the mode changes. */
static void set_cpsr(u32 v) {
    cpu_set_mode(v & 0x1F);
    CPSR = v | 0x10;    /* bit 4 always reads as 1 on the ARM7TDMI */
}

/* The current mode's saved CPSR; 0 in the modes with none. */
static u32 *spsr_ptr(void) {
    u32 b = bank_of(CPSR);
    return b == BANK_USR ? 0 : &g.cpu.spsr[b];
}

static void jump(u32 addr) {
    R[15] = thumb() ? addr & ~1u : addr & ~3u;
    branched = 1;
}

/* Used by the built-in BIOS: SoftReset starts the game again in ARM state. */
void cpu_branch(u32 addr) {
    CPSR &= ~FLAG_T;
    R[15] = addr & ~3u;
    branched = 1;
}

/* Used by the built-in BIOS to run the SWI instruction again (IntrWait). */
void cpu_repeat_instruction(void) { R[15] = cur_addr; branched = 1; }

/* Enters an exception's mode at its vector, with interrupts off. */
static void exception(u32 vector, u32 mode, u32 lr) {
    u32 old = CPSR;
    cpu_set_mode(mode);
    g.cpu.spsr[bank_of(mode)] = old;
    R[14] = lr;
    CPSR = (CPSR & ~FLAG_T) | FLAG_I;
    R[15] = vector;
    branched = 1;
}

/* ------------------------------------------------------------------ reset */

void cpu_reset(u32 skip_bios) {
    memset(&g.cpu, 0, sizeof g.cpu);
    CPSR = MODE_SVC | FLAG_I | FLAG_F;
    if (skip_bios) {
        /* The state the BIOS leaves when it starts a game. */
        g.cpu.bank_r13[BANK_SVC] = 0x03007FE0;
        g.cpu.bank_r13[BANK_IRQ] = 0x03007FA0;
        CPSR = MODE_SVC;
        R[13] = 0x03007FE0;
        cpu_set_mode(MODE_SYS);
        R[13] = 0x03007F00;
        R[15] = 0x08000000;
        g.cpu.last_bios_opcode = 0xE129F000;
    } else {
        R[15] = 0;
    }
}

/* --------------------------------------------------------------- shifter */

/* For each condition, the flags it passes with: bit n for N Z C V = n. */
static u32 cond_ok(u32 cond) {
#define WHERE(test) (IF(0, test) | IF(1, test) | IF(2, test) | IF(3, test) | \
                     IF(4, test) | IF(5, test) | IF(6, test) | IF(7, test) | \
                     IF(8, test) | IF(9, test) | IF(10, test) | IF(11, test) | \
                     IF(12, test) | IF(13, test) | IF(14, test) | IF(15, test))
#define IF(f, test) (test((f) >> 3 & 1, (f) >> 2 & 1, (f) >> 1 & 1, (f) & 1) ? 1u << (f) : 0)
#define EQ(n, z, c, v) (z)
#define CS(n, z, c, v) (c)
#define MI(n, z, c, v) (n)
#define VS(n, z, c, v) (v)
#define HI(n, z, c, v) ((c) && !(z))
#define GE(n, z, c, v) ((n) == (v))
#define GT(n, z, c, v) (!(z) && (n) == (v))
#define PAIR(test) (u16)WHERE(test), (u16)~WHERE(test)
    static const u16 passes[16] = {
        PAIR(EQ), PAIR(CS), PAIR(MI), PAIR(VS), PAIR(HI), PAIR(GE), PAIR(GT),
        0xFFFF, 0,                      /* always; never, on ARMv4 */
    };
    return passes[cond] >> (CPSR >> 28) & 1;
}

/* Shift by an immediate amount: an amount of 0 has special meanings. */
static u32 shift_imm(u32 type, u32 v, u32 amt, u32 *c) {
    switch (type) {
    case 0:
        if (!amt) return v;
        *c = (v >> (32 - amt)) & 1;
        return v << amt;
    case 1:
        if (!amt) { *c = v >> 31; return 0; }
        *c = (v >> (amt - 1)) & 1;
        return v >> amt;
    case 2:
        if (!amt) { *c = v >> 31; return (u32)((s32)v >> 31); }
        *c = (v >> (amt - 1)) & 1;
        return (u32)((s32)v >> amt);
    default:
        /* RRX */
        if (!amt) {
            u32 out = (*c << 31) | (v >> 1);
            *c = v & 1;
            return out;
        }
        *c = (v >> (amt - 1)) & 1;
        return ror32(v, amt);
    }
}

/* Shift by a register: only the bottom byte counts, and 0 changes nothing. */
static u32 shift_reg(u32 type, u32 v, u32 amt, u32 *c) {
    if (!amt) return v;
    switch (type) {
    case 0:
        if (amt < 32) { *c = (v >> (32 - amt)) & 1; return v << amt; }
        *c = amt == 32 ? v & 1 : 0;
        return 0;
    case 1:
        if (amt < 32) { *c = (v >> (amt - 1)) & 1; return v >> amt; }
        *c = amt == 32 ? v >> 31 : 0;
        return 0;
    case 2:
        if (amt < 32) { *c = (v >> (amt - 1)) & 1; return (u32)((s32)v >> amt); }
        *c = v >> 31;
        return (u32)((s32)v >> 31);
    default:
        amt &= 31;
        if (!amt) { *c = v >> 31; return v; }
        *c = (v >> (amt - 1)) & 1;
        return ror32(v, amt);
    }
}

/* Flags from a result. */
static void set_nz(u32 v) {
    CPSR = (CPSR & ~(FLAG_N | FLAG_Z)) | (v & FLAG_N) | (v ? 0 : FLAG_Z);
}
static void set_c(u32 c) { CPSR = (CPSR & ~FLAG_C) | (c ? FLAG_C : 0); }
static void set_v(u32 v) { CPSR = (CPSR & ~FLAG_V) | (v ? FLAG_V : 0); }

/* a + b + carry, and the flags if s is set. */
static u32 op_add(u32 a, u32 b, u32 carry, u32 s) {
    u64 r = (u64)a + b + carry;
    u32 res = (u32)r;
    if (s) {
        set_nz(res);
        set_c((u32)(r >> 32));
        set_v((~(a ^ b) & (a ^ res)) >> 31);
    }
    return res;
}
static u32 op_sub(u32 a, u32 b, u32 carry, u32 s) {   /* a - b - !carry */
    u64 r = (u64)a - b - (carry ? 0 : 1);
    u32 res = (u32)r;
    if (s) {
        set_nz(res);
        set_c(!(r >> 32));
        set_v(((a ^ b) & (a ^ res)) >> 31);
    }
    return res;
}

/* Internal cycles of a multiply: fewer when the multiplier's top bytes are
 * all zeros (or, for signed forms, all ones). */
static u32 mul_cycles(u32 m, u32 sign) {
    if ((m >> 8) == 0 || (sign && (m >> 8) == 0xFFFFFF)) return 1;
    if ((m >> 16) == 0 || (sign && (m >> 16) == 0xFFFF)) return 2;
    if ((m >> 24) == 0 || (sign && (m >> 24) == 0xFF)) return 3;
    return 4;
}

/* ------------------------------------------------------------------- ARM */

/* The 16 arithmetic and logic instructions. */
static void arm_data(u32 op) {
    u32 opc = (op >> 21) & 15, s = (op >> 20) & 1, rn = (op >> 16) & 15, rd = (op >> 12) & 15;
    u32 c = (CPSR >> 29) & 1, op2, a, res = 0;
    if (op & (1u << 25)) {
        u32 rot = ((op >> 8) & 15) * 2;
        op2 = ror32(op & 0xFF, rot);
        if (rot) c = op2 >> 31;
        a = R[rn];
    } else {
        u32 rm = op & 15, type = (op >> 5) & 3;
        if (op & 0x10) {
            /* Register-specified shift: one more cycle, and PC reads 4
             * further on. */
            u32 v = rm == 15 ? R[15] + 4 : R[rm];
            op2 = shift_reg(type, v, R[(op >> 8) & 15] & 0xFF, &c);
            a = rn == 15 ? R[15] + 4 : R[rn];
            idle(1);
        } else {
            op2 = shift_imm(type, R[rm], (op >> 7) & 31, &c);
            a = R[rn];
        }
    }
    switch (opc) {
    case 0x0: res = a & op2; break;                              /* AND */
    case 0x1: res = a ^ op2; break;                              /* EOR */
    case 0x2: res = op_sub(a, op2, 1, s && rd != 15); break;     /* SUB */
    case 0x3: res = op_sub(op2, a, 1, s && rd != 15); break;     /* RSB */
    case 0x4: res = op_add(a, op2, 0, s && rd != 15); break;     /* ADD */
    case 0x5: res = op_add(a, op2, (CPSR >> 29) & 1, s && rd != 15); break;   /* ADC */
    case 0x6: res = op_sub(a, op2, (CPSR >> 29) & 1, s && rd != 15); break;   /* SBC */
    case 0x7: res = op_sub(op2, a, (CPSR >> 29) & 1, s && rd != 15); break;   /* RSC */
    case 0x8: res = a & op2; break;                              /* TST */
    case 0x9: res = a ^ op2; break;                              /* TEQ */
    case 0xA: res = op_sub(a, op2, 1, 1); break;                 /* CMP */
    case 0xB: res = op_add(a, op2, 0, 1); break;                 /* CMN */
    case 0xC: res = a | op2; break;                              /* ORR */
    case 0xD: res = op2; break;                                  /* MOV */
    case 0xE: res = a & ~op2; break;                             /* BIC */
    default:  res = ~op2; break;                                 /* MVN */
    }
    if (opc >= 8 && opc <= 11) {
        /* Tests always set flags; the logical ones take C from the shifter. */
        if (opc == 8 || opc == 9) { set_nz(res); set_c(c); }
        if (rd == 15) {
            /* TSTP and friends (ARMv2 leftovers): CPSR = SPSR. */
            u32 *sp = spsr_ptr();
            if (sp) set_cpsr(*sp);
        }
        return;
    }
    if (s && rd != 15) {
        u32 logical = opc <= 1 || opc >= 0xC || opc == 8 || opc == 9;
        if (logical) { set_nz(res); set_c(c); }
    }
    R[rd] = res;
    if (rd == 15) {
        if (s) {
            u32 *sp = spsr_ptr();
            if (sp) set_cpsr(*sp);
        }
        jump(res);
    }
}

/* MRS and MSR: CPSR or SPSR to a register and back. */
static void arm_psr(u32 op) {
    u32 use_spsr = (op >> 22) & 1;
    if (!(op & (1u << 21))) {                       /* MRS */
        u32 *sp = spsr_ptr();
        R[(op >> 12) & 15] = use_spsr ? (sp ? *sp : CPSR) : CPSR;
        return;
    }
    {                                               /* MSR */
        u32 v, mask = 0;
        if (op & (1u << 25)) v = ror32(op & 0xFF, ((op >> 8) & 15) * 2);
        else v = R[op & 15];
        if (op & (1u << 19)) mask |= 0xFF000000u;
        if (op & (1u << 18)) mask |= 0x00FF0000u;
        if (op & (1u << 17)) mask |= 0x0000FF00u;
        if (op & (1u << 16)) mask |= 0x000000FFu;
        if (use_spsr) {
            u32 *sp = spsr_ptr();
            if (sp) *sp = (*sp & ~mask) | (v & mask);
            loop_seen = 1;
        } else {
            if ((CPSR & 0x1F) == MODE_USR) mask &= 0xFF000000u;   /* user mode: flags only */
            mask &= ~FLAG_T;                                       /* MSR can't switch to Thumb */
            set_cpsr((CPSR & ~mask) | (v & mask));
        }
    }
}

/* MUL and MLA. */
static void arm_multiply(u32 op) {
    u32 rd = (op >> 16) & 15, rn = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;
    u32 res = R[rm] * R[rs];
    idle(mul_cycles(R[rs], 1));
    if (op & (1u << 21)) { res += R[rn]; idle(1); }
    R[rd] = res;
    if (op & (1u << 20)) set_nz(res);
}

/* UMULL, UMLAL, SMULL and SMLAL: a 64-bit result. */
static void arm_multiply_long(u32 op) {
    u32 hi = (op >> 16) & 15, lo = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;
    u32 sign = (op >> 22) & 1;
    u64 res;
    if (sign) res = (u64)((s64)(s32)R[rm] * (s64)(s32)R[rs]);
    else res = (u64)R[rm] * (u64)R[rs];
    idle(mul_cycles(R[rs], sign) + 1);
    if (op & (1u << 21)) { res += ((u64)R[hi] << 32) | R[lo]; idle(1); }
    R[lo] = (u32)res;
    R[hi] = (u32)(res >> 32);
    if (op & (1u << 20)) {
        CPSR = (CPSR & ~(FLAG_N | FLAG_Z)) | ((u32)(res >> 32) & FLAG_N) | (res ? 0 : FLAG_Z);
    }
}

/* SWP and SWPB: reads and writes in one go. */
static void arm_swap(u32 op) {
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15, rm = op & 15, addr = R[rn], v;
    if (op & (1u << 22)) {
        v = rd8(addr);
        wr8(addr, R[rm] & 0xFF);
    } else {
        v = load_word(addr);
        wr32(addr, R[rm]);
    }
    R[rd] = v;
    idle(1);
}

/* Loads and stores of halfwords, and loads with a sign. The bits: p the offset
 * is added before the access, u added rather than taken off, w the base
 * changes, l load. */
static void arm_halfword(u32 op) {
    u32 p = (op >> 24) & 1, u = (op >> 23) & 1, w = (op >> 21) & 1, l = (op >> 20) & 1;
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15, sh = (op >> 5) & 3;
    u32 off = (op & (1u << 22)) ? (((op >> 4) & 0xF0) | (op & 0xF)) : R[op & 15];
    u32 base = R[rn], addr = p ? (u ? base + off : base - off) : base, v = 0;
    if (l) {
        if (sh == 1) v = ror32(rd16(addr), (addr & 1) * 8);                  /* LDRH */
        else if (sh == 2) v = (u32)(s32)(s8)rd8(addr);                       /* LDRSB */
        else if (addr & 1) v = (u32)(s32)(s8)rd8(addr);                      /* LDRSH, misaligned */
        else v = (u32)(s32)(s16)rd16(addr);                                  /* LDRSH */
        idle(1);
    } else {
        wr16(addr, (rd == 15 ? R[15] + 4 : R[rd]) & 0xFFFF);                 /* STRH */
    }
    if (!p) { addr = u ? base + off : base - off; R[rn] = addr; }
    else if (w) R[rn] = addr;
    if (l) {
        R[rd] = v;
        if (rd == 15) jump(v);
    }
}

/* LDR, STR, LDRB and STRB; b: a byte. */
static void arm_single(u32 op) {
    u32 p = (op >> 24) & 1, u = (op >> 23) & 1, b = (op >> 22) & 1, w = (op >> 21) & 1,
        l = (op >> 20) & 1;
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15, off, base, addr, v = 0;
    if (op & (1u << 25)) {
        u32 c = (CPSR >> 29) & 1;
        off = shift_imm((op >> 5) & 3, R[op & 15], (op >> 7) & 31, &c);
    } else {
        off = op & 0xFFF;
    }
    base = R[rn];
    addr = p ? (u ? base + off : base - off) : base;
    if (l) {
        v = b ? rd8(addr) : load_word(addr);
        idle(1);
    } else {
        u32 val = rd == 15 ? R[15] + 4 : R[rd];
        if (b) wr8(addr, val & 0xFF); else wr32(addr, val);
    }
    if (!p) R[rn] = u ? base + off : base - off;
    else if (w) R[rn] = addr;
    if (l) {
        R[rd] = v;
        if (rd == 15) jump(v);
    }
}

/* LDM and STM: any of the 16 registers, lowest at the lowest address. */
static void arm_block(u32 op) {
    u32 p = (op >> 24) & 1, u = (op >> 23) & 1, s = (op >> 22) & 1, w = (op >> 21) & 1,
        l = (op >> 20) & 1;
    u32 rn = (op >> 16) & 15, list = op & 0xFFFF, seq = 0, n = 0, i, base = R[rn], addr, end_base;
    u32 user_bank = s && !(l && (list & 0x8000));
    u32 old_mode = CPSR & 0x1F;
    for (i = 0; i < 16; i++) if (list & (1u << i)) n++;
    if (!list) { list = 0x8000; n = 16; }    /* empty list: R15 only, but the base moves by 64 */
    if (u) { addr = p ? base + 4 : base; end_base = base + n * 4; }
    else   { addr = p ? base - n * 4 : base - n * 4 + 4; end_base = base - n * 4; }
    if ((op & 0xFFFF) == 0) {
        /* Empty list quirk: transfers R15 at the address the first register
         * would use. */
        if (u) { addr = p ? base + 4 : base; end_base = base + 0x40; }
        else   { addr = p ? base - 0x40 : base - 0x3C; end_base = base - 0x40; }
    }
    if (user_bank) cpu_set_mode(MODE_USR);
    if (l) {
        if (w) R[rn] = end_base;   /* a loaded base register overrides this below */
        for (i = 0; i < 16; i++) {
            if (!(list & (1u << i))) continue;
            R[i] = rd_run(addr, &seq);
            addr += 4;
        }
        idle(1);
        if (user_bank) cpu_set_mode(old_mode);
        if (list & 0x8000) {
            if (s) { u32 *sp = spsr_ptr(); if (sp) set_cpsr(*sp); }
            jump(R[15]);
        }
    } else {
        u32 first = 1;
        for (i = 0; i < 16; i++) {
            if (!(list & (1u << i))) continue;
            {
                u32 v = i == 15 ? R[15] + 4 : R[i];
                /* The base stores its original value only if it's first. */
                if (i == rn && !first && w) v = end_base;
                wr_run(addr, v, &seq);
            }
            addr += 4;
            first = 0;
        }
        if (user_bank) cpu_set_mode(old_mode);
        if (w) R[rn] = end_base;
    }
}

/* A BIOS call: by the built-in BIOS, or as an exception into the user's. */
static void swi(u32 number, u32 lr) {
    if (!gba_bios_real) {
        bios_running = loop_seen = 1;
        bios_hle_swi(number);
        bios_running = 0;
        return;
    }
    exception(0x08, MODE_SVC, lr);
}

/* Decodes by bits 25-27. */
static void arm_execute(u32 op) {
    if (!cond_ok(op >> 28)) return;
    switch ((op >> 25) & 7) {
    case 0:
        if ((op & 0x0FFFFFF0u) == 0x012FFF10u) {                  /* BX */
            u32 v = R[op & 15];
            if (v & 1) CPSR |= FLAG_T; else CPSR &= ~FLAG_T;
            jump(v);
            return;
        }
        if ((op & 0x90) == 0x90) {
            if ((op & 0x0FC000F0u) == 0x00000090u) { arm_multiply(op); return; }
            if ((op & 0x0F8000F0u) == 0x00800090u) { arm_multiply_long(op); return; }
            if ((op & 0x0FB00FF0u) == 0x01000090u) { arm_swap(op); return; }
            if (op & 0x60) { arm_halfword(op); return; }
        }
        if ((op & 0x01900000u) == 0x01000000u) { arm_psr(op); return; }
        arm_data(op);
        return;
    case 1:
        if ((op & 0x01900000u) == 0x01000000u) { arm_psr(op); return; }
        arm_data(op);
        return;
    case 2:
        arm_single(op);
        return;
    case 3:
        if (op & 0x10) {                                          /* undefined */
            emu_note("undefined-op", op);
            exception(0x04, MODE_UND, R[15] - 4);
            return;
        }
        arm_single(op);
        return;
    case 4:
        arm_block(op);
        return;
    case 5: {                                                     /* B, BL */
        s32 off = (s32)(op << 8) >> 6;
        if (op & (1u << 24)) R[14] = R[15] - 4;
        jump(R[15] + (u32)off);
        return;
    }
    case 6:
        exception(0x04, MODE_UND, R[15] - 4);    /* no coprocessors */
        return;
    default:                                                      /* SWI */
        if (op & (1u << 24)) swi((op >> 16) & 0xFF, R[15] - 4);
        else exception(0x04, MODE_UND, R[15] - 4);
        return;
    }
}

/* ----------------------------------------------------------------- Thumb */

/* LDMIA and STMIA: any of R0-R7. */
static void thumb_block(u32 base_reg, u32 list, u32 load) {
    u32 addr = R[base_reg], i, n = 0, seq = 0;
    for (i = 0; i < 8; i++) if (list & (1u << i)) n++;
    if (!list) {
        /* Empty list quirk: R15 is transferred and the base moves by 64. */
        if (load) { R[base_reg] = addr + 0x40; jump(rd32(addr)); }
        else { wr32(addr, R[15] + 2); R[base_reg] = addr + 0x40; }
        return;
    }
    if (load) {
        R[base_reg] = addr + n * 4;
        for (i = 0; i < 8; i++) if (list & (1u << i)) { R[i] = rd_run(addr, &seq); addr += 4; }
        idle(1);
    } else {
        u32 first = 1, end = addr + n * 4;
        for (i = 0; i < 8; i++) {
            if (!(list & (1u << i))) continue;
            wr_run(addr, (i == base_reg && !first) ? end : R[i], &seq);
            addr += 4;
            first = 0;
        }
        R[base_reg] = end;
    }
}

/* Decodes by the top three bits. */
static void thumb_execute(u32 op) {
    switch (op >> 13) {
    case 0: {
        u32 rd = op & 7, rs = (op >> 3) & 7;
        if ((op >> 11) == 3) {                                  /* ADD/SUB */
            u32 v = (op & 0x400) ? (op >> 6) & 7 : R[(op >> 6) & 7];
            R[rd] = (op & 0x200) ? op_sub(R[rs], v, 1, 1) : op_add(R[rs], v, 0, 1);
        } else {                                                /* LSL/LSR/ASR imm */
            u32 c = (CPSR >> 29) & 1;
            R[rd] = shift_imm((op >> 11) & 3, R[rs], (op >> 6) & 31, &c);
            set_nz(R[rd]); set_c(c);
        }
        return;
    }
    case 1: {                                                   /* MOV/CMP/ADD/SUB imm8 */
        u32 rd = (op >> 8) & 7, imm = op & 0xFF;
        switch ((op >> 11) & 3) {
        case 0: R[rd] = imm; set_nz(imm); break;
        case 1: op_sub(R[rd], imm, 1, 1); break;
        case 2: R[rd] = op_add(R[rd], imm, 0, 1); break;
        default: R[rd] = op_sub(R[rd], imm, 1, 1); break;
        }
        return;
    }
    case 2:
        if ((op >> 10) == 0x10) {                               /* ALU */
            u32 rd = op & 7, rs = R[(op >> 3) & 7], d = R[rd], c = (CPSR >> 29) & 1, res;
            switch ((op >> 6) & 15) {
            case 0x0: /* AND */
                res = d & rs;
                set_nz(res);
                R[rd] = res;
                break;
            case 0x1: /* EOR */
                res = d ^ rs;
                set_nz(res);
                R[rd] = res;
                break;
            case 0x2: /* LSL */
                res = shift_reg(0, d, rs & 0xFF, &c);
                set_nz(res);
                set_c(c);
                R[rd] = res;
                idle(1);
                break;
            case 0x3: /* LSR */
                res = shift_reg(1, d, rs & 0xFF, &c);
                set_nz(res);
                set_c(c);
                R[rd] = res;
                idle(1);
                break;
            case 0x4: /* ASR */
                res = shift_reg(2, d, rs & 0xFF, &c);
                set_nz(res);
                set_c(c);
                R[rd] = res;
                idle(1);
                break;
            case 0x5: R[rd] = op_add(d, rs, c, 1); break; /* ADC */
            case 0x6: R[rd] = op_sub(d, rs, c, 1); break; /* SBC */
            case 0x7: /* ROR */
                res = shift_reg(3, d, rs & 0xFF, &c);
                set_nz(res);
                set_c(c);
                R[rd] = res;
                idle(1);
                break;
            case 0x8: set_nz(d & rs); break; /* TST */
            case 0x9: R[rd] = op_sub(0, rs, 1, 1); break; /* NEG */
            case 0xA: op_sub(d, rs, 1, 1); break; /* CMP */
            case 0xB: op_add(d, rs, 0, 1); break; /* CMN */
            case 0xC: /* ORR */
                res = d | rs;
                set_nz(res);
                R[rd] = res;
                break;
            case 0xD: /* MUL */
                res = d * rs;
                idle(mul_cycles(d, 1));
                set_nz(res);
                R[rd] = res;
                break;
            case 0xE: /* BIC */
                res = d & ~rs;
                set_nz(res);
                R[rd] = res;
                break;
            default: /* MVN */
                res = ~rs;
                set_nz(res);
                R[rd] = res;
                break;
            }
            return;
        }
        if ((op >> 10) == 0x11) {                               /* hi registers, BX */
            u32 rd = (op & 7) | ((op >> 4) & 8), rs = (op >> 3) & 15;
            u32 v = R[rs];
            switch ((op >> 8) & 3) {
            case 0: R[rd] += v; if (rd == 15) jump(R[15]); break;   /* ADD */
            case 1: op_sub(R[rd], v, 1, 1); break;                  /* CMP */
            case 2: R[rd] = v; if (rd == 15) jump(v); break;        /* MOV */
            default:
                if (v & 1) CPSR |= FLAG_T; else CPSR &= ~FLAG_T;
                jump(v);
                break;
            }
            return;
        }
        if ((op >> 11) == 9) {                                  /* LDR PC-relative */
            R[(op >> 8) & 7] = rd32((R[15] & ~2u) + (op & 0xFF) * 4);
            idle(1);
            return;
        }
        {                                                       /* register offset */
            u32 rd = op & 7, addr = R[(op >> 3) & 7] + R[(op >> 6) & 7];
            switch ((op >> 9) & 7) {
            case 0: wr32(addr, R[rd]); break;                                    /* STR */
            case 1: wr16(addr, R[rd] & 0xFFFF); break;                           /* STRH */
            case 2: wr8(addr, R[rd] & 0xFF); break;                              /* STRB */
            case 3: R[rd] = (u32)(s32)(s8)rd8(addr); idle(1); break;             /* LDRSB */
            case 4: R[rd] = load_word(addr); idle(1); break;                     /* LDR */
            case 5: R[rd] = ror32(rd16(addr), (addr & 1) * 8); idle(1); break;   /* LDRH */
            case 6: R[rd] = rd8(addr); idle(1); break;                           /* LDRB */
            default:                                                             /* LDRSH */
                R[rd] = (addr & 1) ? (u32)(s32)(s8)rd8(addr) : (u32)(s32)(s16)rd16(addr);
                idle(1);
                break;
            }
            return;
        }
    case 3: {                                                   /* immediate offset */
        u32 rd = op & 7, base = R[(op >> 3) & 7], imm = (op >> 6) & 31;
        if (op & 0x1000) {
            u32 addr = base + imm;
            if (op & 0x800) { R[rd] = rd8(addr); idle(1); } else wr8(addr, R[rd] & 0xFF);
        } else {
            u32 addr = base + imm * 4;
            if (op & 0x800) { R[rd] = load_word(addr); idle(1); } else wr32(addr, R[rd]);
        }
        return;
    }
    case 4:
        if (op & 0x1000) {                                      /* SP-relative */
            u32 rd = (op >> 8) & 7, addr = R[13] + (op & 0xFF) * 4;
            if (op & 0x800) { R[rd] = load_word(addr); idle(1); } else wr32(addr, R[rd]);
        } else {                                                /* halfword */
            u32 rd = op & 7, addr = R[(op >> 3) & 7] + ((op >> 6) & 31) * 2;
            if (op & 0x800) { R[rd] = ror32(rd16(addr), (addr & 1) * 8); idle(1); }
            else wr16(addr, R[rd] & 0xFFFF);
        }
        return;
    case 5:
        if (!(op & 0x1000)) {                                   /* ADD rd, PC/SP, imm */
            u32 rd = (op >> 8) & 7;
            R[rd] = ((op & 0x800) ? R[13] : (R[15] & ~2u)) + (op & 0xFF) * 4;
            return;
        }
        if ((op & 0xF00) == 0) {                                /* ADD SP, imm */
            u32 imm = (op & 0x7F) * 4;
            R[13] = (op & 0x80) ? R[13] - imm : R[13] + imm;
            return;
        }
        if ((op & 0x600) == 0x400) {                            /* PUSH / POP */
            u32 list = op & 0xFF, extra = (op >> 8) & 1, i, n = 0, seq = 0;
            for (i = 0; i < 8; i++) if (list & (1u << i)) n++;
            if (op & 0x800) {
                u32 addr = R[13];
                if (!list && !extra) {
                    jump(rd32(addr));
                    R[13] = addr + 0x40;
                    return;
                }
                for (i = 0; i < 8; i++)
                    if (list & (1u << i)) {
                        R[i] = rd_run(addr, &seq);
                        addr += 4;
                    }
                if (extra) {
                    u32 pc = rd_run(addr, &seq);
                    addr += 4;
                    jump(pc);
                }
                R[13] = addr;
                idle(1);
            } else {
                u32 addr;
                if (!list && !extra) {
                    R[13] -= 0x40;
                    wr32(R[13], R[15] + 2);
                    return;
                }
                addr = R[13] - (n + extra) * 4;
                R[13] = addr;
                for (i = 0; i < 8; i++)
                    if (list & (1u << i)) {
                        wr_run(addr, R[i], &seq);
                        addr += 4;
                    }
                if (extra) wr_run(addr, R[14], &seq);
            }
            return;
        }
        exception(0x04, MODE_UND, R[15] - 2);
        return;
    case 6:
        if (!(op & 0x1000)) {                                   /* LDMIA / STMIA */
            thumb_block((op >> 8) & 7, op & 0xFF, (op >> 11) & 1);
            return;
        }
        if ((op & 0xF00) == 0xF00) { swi(op & 0xFF, R[15] - 2); return; }
        if ((op & 0xF00) == 0xE00) { exception(0x04, MODE_UND, R[15] - 2); return; }
        if (cond_ok((op >> 8) & 15)) jump(R[15] + (u32)((s32)(s8)(op & 0xFF) * 2));
        return;
    default:
        if (!(op & 0x1000)) {
            if (op & 0x800) { exception(0x04, MODE_UND, R[15] - 2); return; }
            jump(R[15] + (u32)(((s32)(op << 21)) >> 20));       /* B */
            return;
        }
        if (!(op & 0x800)) {                                    /* BL, first half */
            R[14] = R[15] + (u32)(((s32)(op << 21)) >> 9);
        } else {                                                /* BL, second half */
            u32 target = R[14] + (op & 0x7FF) * 2;
            R[14] = (R[15] - 2) | 1;
            jump(target);
        }
        return;
    }
}

/* ------------------------------------------------------------------- run */

/* Where the opcode at a (halfword-aligned) is, in the memories most code runs
 * from; 0 for the others. The cartridge's first bytes hold no code, and its
 * port is among them. */
static inline const u8 *code_at(u32 a) {
    u32 off = a & 0x01FFFFFF;
    if (a >> 24 == 3) return g.iwram + (a & 0x7FFF);
    if (a < 0x08000000 || a >= 0x0D000000 || off < 0x100
        || (off = cart_banked ? bank_offset(off) : off & gba_rom_mask) >= gba_rom_size
        || off + 3 >= gba_rom_size)
        return 0;
    return gba_rom + off;
}

/* An opcode fetch. BIOS code is read directly: the read protection only
 * applies to data reads from outside it. */
static u32 fetch(u32 a, u32 seq) {
    const u8 *p;
    u32 v;
    /* a change of the flag comes after the fetch, so it acts one opcode late */
    g.cpu.irq_on = !(CPSR & FLAG_I);
    if (thumb()) {
        a &= ~1u;
        bus_fetch(a, 16, seq);
        p = code_at(a);
        v = a < 0x4000 ? (u32)gba_bios[a] | (u32)gba_bios[a + 1] << 8
            : p ? (u32)p[0] | (u32)p[1] << 8
            : mem_read16(a);
    } else {
        a &= ~3u;
        bus_fetch(a, 32, seq);
        p = code_at(a);
        v = a < 0x4000 ? (u32)gba_bios[a] | (u32)gba_bios[a + 1] << 8 | (u32)gba_bios[a + 2] << 16
                | (u32)gba_bios[a + 3] << 24
            : p ? (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24
            : mem_read32(a);
    }
    if (a < 0x4000) g.cpu.last_bios_opcode = v;
    return v;
}

/* After a branch: both opcodes of the pipeline are fetched anew. */
static void refill(void) {
    u32 size = thumb() ? 2 : 4;
    g.cpu.pipe[0] = fetch(R[15], 0);
    g.cpu.pipe[1] = fetch(R[15] + size, 1);
    g.cpu.pipe_valid = 1;
    g.cpu.fetch_n = 0;
}

/* The pipeline holds the next two opcodes, fetched before the current one
 * runs: an instruction that overwrites them doesn't change what runs, as on
 * the hardware. A branch refills it. */
void cpu_step(void) {
    u32 addr, op, size, fetch_n, woke = 0;
    branched = 0;
    if (g.cpu.halted) {
        if (!(g.cpu.halted == 2 ? cpu_stop_over() : cpu_awake())) { bus_sleep(); return; }
        g.cpu.halted = 0;
        /* one that arrives as the CPU wakes is up to two cycles too late for
         * it */
        woke = R[15] < 0x4000;
    }
    if (!g.cpu.pipe_valid) refill();
    size = thumb() ? 2 : 4;
    if (g.cpu.irq_on && cpu_irq_line(woke * 2)) {
        /* The fetch under way is made, and thrown away. */
        fetch(R[15] + 2 * size, !g.cpu.fetch_n);
        exception(0x18, MODE_IRQ, R[15] + 4);
        refill();
        return;
    }
    addr = R[15];
    cur_addr = addr;
    op = g.cpu.pipe[0];
    R[15] = addr + 2 * size;
    g.cpu.pipe[0] = g.cpu.pipe[1];
    fetch_n = g.cpu.fetch_n;
    g.cpu.fetch_n = 0;
    g.cpu.pipe[1] = fetch(addr + 2 * size, !fetch_n);
    if (size == 2) thumb_execute(op); else arm_execute(op);
    if (branched) {
        refill();
        if (addr - R[15] < 64) loop_back(R[15]);
    } else R[15] = addr + size;
}
