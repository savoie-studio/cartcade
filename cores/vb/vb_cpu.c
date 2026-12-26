/*
 * vb_cpu.c — the processor: an NEC V810 at 20 MHz, with the few
 * instructions Nintendo had added.
 *
 * Instruction times are the ones in NEC's manual. What it leaves open is
 * estimated: how long memory takes, the floating-point instructions (whose
 * times it gives as ranges) and bit strings.
 */
#include "vb.h"

#define R vb.cpu.r

/* The overclock setting in percent, and the part of a cycle left over. */
u32 vb_speed = 100, vb_speed_rest;

/* Lets time pass for the processor. */
static inline void spend(u32 cycles) {
    if (vb_speed != 100) {
        cycles = cycles * 100 + vb_speed_rest;
        vb_speed_rest = cycles % vb_speed;
        cycles /= vb_speed;
    }
    vb.now += (s32)cycles;
}

void vb_cpu_reset(void) {
    memset(&vb.cpu, 0, sizeof vb.cpu);
    vb.cpu.pc = 0xFFFFFFF0;
    vb.cpu.psw = PSW_NP;
    vb.cpu.ecr = 0xFFF0;
}

/* ---- Exceptions and interrupts ---- */

/* An exception while another is being handled goes to a handler of its own;
 * one during that stops the processor for good. */
static void exception(u32 code, u32 handler, u32 back) {
    VbCpu *c = &vb.cpu;
    if (c->psw & PSW_NP) {
        vb_write32(0, code | 0xFFFF0000);
        vb_write32(4, c->psw);
        vb_write32(8, c->pc);
        c->dead = 1;
        emu_note("processor stopped by exception", code);
        return;
    }
    if (c->psw & PSW_EP) {
        c->ecr = (c->ecr & 0xFFFF) | code << 16;
        c->fepsw = c->psw;
        c->fepc = back;
        c->psw |= PSW_NP;
        c->pc = 0xFFFFFFD0;
    } else {
        c->ecr = (c->ecr & 0xFFFF0000) | code;
        c->eipsw = c->psw;
        c->eipc = back;
        c->psw |= PSW_EP;
        c->pc = handler;
    }
    c->psw = (c->psw | PSW_ID) & ~(u32)PSW_AE;
}

/* Takes an interrupt, if the status word lets it through. */
void vb_cpu_interrupt(u32 level) {
    VbCpu *c = &vb.cpu;
    if (c->dead || c->psw & (PSW_NP | PSW_EP | PSW_ID) || level < (c->psw >> 16 & 15)) return;
    exception(0xFE00 | level << 4, 0xFFFFFE00 | level << 4, c->pc);
    c->psw = (c->psw & ~0xF0000u) | (level + 1) << 16;
    c->halted = 0;
    spend(15);
}

/* ---- Arithmetic ---- */

static inline void flags_zs(u32 v) {
    vb.cpu.psw = (vb.cpu.psw & ~(u32)(PSW_Z | PSW_S | PSW_OV)) | (v == 0 ? PSW_Z : 0)
        | (v >> 31 ? PSW_S : 0);
}

static inline u32 add(u32 a, u32 b) {
    u32 v = a + b;
    vb.cpu.psw = (vb.cpu.psw & ~15u) | (v == 0 ? PSW_Z : 0) | (v >> 31 ? PSW_S : 0)
        | ((~(a ^ b) & (a ^ v)) >> 31 ? PSW_OV : 0) | (v < a ? PSW_CY : 0);
    return v;
}

static inline u32 sub(u32 a, u32 b) {
    u32 v = a - b;
    vb.cpu.psw = (vb.cpu.psw & ~15u) | (v == 0 ? PSW_Z : 0) | (v >> 31 ? PSW_S : 0)
        | (((a ^ b) & (a ^ v)) >> 31 ? PSW_OV : 0) | (a < b ? PSW_CY : 0);
    return v;
}

/* The carry takes the last bit shifted out. */
static u32 shift(u32 v, u32 n, u32 kind) {
    u32 out = 0;
    if (n) {
        if (kind == 0) {
            out = v >> (32 - n) & 1;
            v <<= n;
        } else {
            out = v >> (n - 1) & 1;
            v = kind == 1 ? v >> n : (u32)((s32)v >> n);
        }
    }
    flags_zs(v);
    vb.cpu.psw = (vb.cpu.psw & ~(u32)PSW_CY) | (out ? PSW_CY : 0);
    return v;
}

static void multiply(u32 to, u32 by, u32 is_signed) {
    u64 v = is_signed ? (u64)((s64)(s32)R[to] * (s32)by) : (u64)R[to] * by;
    u64 whole = is_signed ? (u64)(s64)(s32)(u32)v : (u32)v;
    R[30] = (u32)(v >> 32);
    R[to] = (u32)v;
    flags_zs((u32)v);
    if (v != whole) vb.cpu.psw |= PSW_OV;
}

/* 0 if the divisor is. */
static u32 divide(u32 to, u32 by, u32 is_signed) {
    u32 a = R[to], q, rest, over = 0;
    if (!by) return 0;
    if (!is_signed) {
        q = a / by;
        rest = a % by;
    } else if (a == 0x80000000 && by == 0xFFFFFFFF) {
        q = a;
        rest = 0;
        over = PSW_OV;
    } else {
        q = (u32)((s32)a / (s32)by);
        rest = (u32)((s32)a % (s32)by);
    }
    R[30] = rest;
    R[to] = q;
    flags_zs(q);
    vb.cpu.psw |= over;
    return 1;
}

/* The 16 conditions of branches and SETF. The upper 8 are the lower ones
 * turned around. */
static inline u32 holds(u32 cond) {
    u32 p = vb.cpu.psw, yes;
    switch (cond & 7) {
    case 0: yes = p & PSW_OV; break;
    case 1: yes = p & PSW_CY; break;
    case 2: yes = p & PSW_Z; break;
    case 3: yes = p & (PSW_CY | PSW_Z); break;
    case 4: yes = p & PSW_S; break;
    case 5: yes = 1; break;
    case 6: yes = (p >> 2 ^ p >> 1) & 1; break;
    default: yes = ((p >> 2 ^ p >> 1) & 1) | (p & PSW_Z); break;
    }
    return (yes != 0) ^ (cond >> 3);
}

/* ---- Floating point ---- */

static inline float as_float(u32 v) { union { u32 u; float f; } x; x.u = v; return x.f; }
static inline u32 as_bits(float v) { union { u32 u; float f; } x; x.f = v; return x.u; }

/* A number the processor can't work with: endless, no number, or one too
 * small to be written in the normal way. */
static u32 reserved(u32 v) {
    u32 e = v >> 23 & 255;
    return e == 255 || (e == 0 && (v & 0x7FFFFF));
}

/* A floating-point error: the flag that says which, then the exception. */
static u32 float_error(u32 flag, u32 code) {
    vb.cpu.psw |= flag;
    exception(code, 0xFFFFFF60, vb.cpu.pc);
    return 0;
}

static void float_flags(u32 v, u32 with_carry) {
    flags_zs(v << 1 ? v : 0);
    if (with_carry)
        vb.cpu.psw = (vb.cpu.psw & ~(u32)PSW_CY) | (vb.cpu.psw & PSW_S ? PSW_CY : 0);
}

/* Rounds an exact result to a float and stores it. `inexact` says that it
 * was already rounded. */
static u32 float_store(u32 to, double exact, u32 inexact) {
    float f = (float)exact;
    u32 v = as_bits(f);
    if ((v >> 23 & 255) == 255) return float_error(PSW_FOV, 0xFF64);
    if ((v >> 23 & 255) == 0 && exact != 0.0) {
        vb.cpu.psw |= PSW_FUD;
        v = 0;
    } else if (inexact || (double)f != exact) {
        vb.cpu.psw |= PSW_FPR;
    }
    float_flags(v, 1);
    R[to] = v;
    return 1;
}

/* To an integer: the nearest one (the even one of two as near), or without
 * its fraction. */
static u32 float_to_int(u32 to, u32 from, u32 cut) {
    double d = as_float(from), rest;
    s32 v;
    if (reserved(from)) return float_error(PSW_FRO, 0xFF60);
    if (d >= 2147483648.0 || d < -2147483648.0) return float_error(PSW_FIV, 0xFF70);
    v = (s32)d;
    rest = d - v;
    if (rest != 0) vb.cpu.psw |= PSW_FPR;
    if (!cut) {
        if (rest > 0.5 || (rest == 0.5 && v & 1)) v++;
        if (rest < -0.5 || (rest == -0.5 && v & 1)) v--;
    }
    flags_zs((u32)v);
    R[to] = (u32)v;
    return 1;
}

/* The instructions that share one opcode: floating point and Nintendo's.
 * Returns 0 if one raised an exception, else the cycles taken. */
static u32 extended(u32 sub_op, u32 to, u32 from) {
    u32 a = R[to], b = R[from], i, v;
    double x, y;
    switch (sub_op) {
    case 0x02:                                                  /* CVT.WS */
        float_store(to, (double)(s32)b, 0);
        return 10;
    case 0x03: return float_to_int(to, b, 0) ? 12 : 0;          /* CVT.SW */
    case 0x0B: return float_to_int(to, b, 1) ? 12 : 0;          /* TRNC.SW */
    case 0x08:                                                  /* XB */
        R[to] = (a & 0xFFFF0000) | (a << 8 & 0xFF00) | (a >> 8 & 0xFF);
        return 6;
    case 0x09: R[to] = a >> 16 | a << 16; return 1;             /* XH */
    case 0x0A:                                                  /* REV */
        for (i = v = 0; i < 32; i++) v = v << 1 | (b >> i & 1);
        R[to] = v;
        return 22;
    case 0x0C: R[to] = a * (u32)sign(b, 17); return 9;          /* MPYHW */
    case 0x00: case 0x04: case 0x05: case 0x06: case 0x07: break;
    default:
        exception(0xFF90, 0xFFFFFF90, vb.cpu.pc);
        return 0;
    }
    if (reserved(a) || reserved(b)) return float_error(PSW_FRO, 0xFF60);
    x = as_float(a);
    y = as_float(b);
    switch (sub_op) {
    case 0x00:                                                  /* CMPF.S */
        float_flags(x == y ? 0 : x < y ? 0x80000001 : 1, 1);
        return 8;
    case 0x04: return float_store(to, x + y, 0) ? 16 : 0;       /* ADDF.S */
    case 0x05: return float_store(to, x - y, 0) ? 18 : 0;       /* SUBF.S */
    case 0x06: return float_store(to, x * y, 0) ? 18 : 0;       /* MULF.S */
    default:                                                    /* DIVF.S */
        if (y == 0)
            return x == 0 ? float_error(PSW_FIV, 0xFF70) : float_error(PSW_FZD, 0xFF68);
        v = x / y * y != x;
        return float_store(to, x / y, v) ? 44 : 0;
    }
}

/* ---- Bit strings ----
 * Copying, combining and searching runs of bits of any length. Each call
 * does one word of the work and leaves the registers saying what is left,
 * so an interrupt can come in between. They return 1 when all is done. */

static u32 string_search(u32 want, u32 down) {
    u32 word, n = 0, at = R[27] & 31;
    R[30] &= ~3u;
    R[27] = at;
    vb.cpu.psw |= PSW_Z;
    if (!R[28]) return 1;
    word = vb_read32(R[30]);
    for (;;) {
        u32 hit = (word >> at & 1) == want;
        if (hit) vb.cpu.psw &= ~(u32)PSW_Z; else n++;
        R[28]--;
        at = (at + (down ? 31 : 1)) & 31;
        if (at == (down ? 31 : 0)) {
            R[30] += down ? (u32)-4 : 4;
            R[27] = at;
            R[29] += n;
            return hit || !R[28];
        }
        if (hit || !R[28]) {
            R[27] = at;
            R[29] += n;
            return 1;
        }
    }
}

static u32 string_combine(u32 how) {
    u32 at = R[27] & 31, to = R[26] & 31, n = 32 - to, src, dst, mask, v;
    R[30] &= ~3u;
    R[29] &= ~3u;
    if (n > R[28]) n = R[28];
    if (n) {
        src = vb_read32(R[30]) >> at;
        if (at + n > 32) src |= vb_read32(R[30] + 4) << (32 - at);
        dst = vb_read32(R[29]);
        if (how & 4) src = ~src;
        v = dst >> to;
        switch (how & 3) {
        case 0: v |= src; break;
        case 1: v &= src; break;
        case 2: v ^= src; break;
        default: v = src; break;
        }
        mask = (n == 32 ? 0xFFFFFFFF : (1u << n) - 1) << to;
        vb_write32(R[29], (dst & ~mask) | (v << to & mask));
    }
    R[28] -= n;
    at += n;
    to += n;
    R[30] += at >> 5 << 2;
    R[29] += to >> 5 << 2;
    R[27] = at & 31;
    R[26] = to & 31;
    return !R[28];
}

/* ---- System registers ---- */

static void system_write(u32 which, u32 v) {
    VbCpu *c = &vb.cpu;
    u32 i, first, count;
    switch (which) {
    case 0: c->eipc = v & ~1u; break;
    case 1: c->eipsw = v & 0xFF3FF; break;
    case 2: c->fepc = v & ~1u; break;
    case 3: c->fepsw = v & 0xFF3FF; break;
    case 5:
        c->psw = v & 0xFF3FF;
        if (v & PSW_AE) emu_note("address trap turned on", c->adtre);
        break;
    case 24:                                        /* CHCW: the instruction cache */
        c->cache_on = v >> 1 & 1;
        if (v & 1) {
            first = v >> 20;
            count = v >> 8 & 0xFFF;
            for (i = first; i < 128 && i < first + count; i++) c->cache[i] = 0;
        }
        if (v & 0x30) emu_note("cache copied to or from memory", v);
        break;
    case 25: c->adtre = v & ~1u; break;
    case 29: c->sr29 = v; break;
    case 31: c->sr31 = v; break;
    default: break;
    }
}

static u32 system_read(u32 which) {
    const VbCpu *c = &vb.cpu;
    switch (which) {
    case 0: return c->eipc;
    case 1: return c->eipsw;
    case 2: return c->fepc;
    case 3: return c->fepsw;
    case 4: return c->ecr;
    case 5: return c->psw;
    case 6: return 0x5346;                          /* which processor this is */
    case 7: return 0xE0;                            /* how floating point works */
    case 24: return c->cache_on << 1;
    case 25: return c->adtre;
    case 29: return c->sr29;
    case 30: return 4;
    case 31: return c->sr31 >> 31 ? 0 - c->sr31 : c->sr31;
    default: return 0;
    }
}

/* ---- Running ---- */

/* The time an instruction's halfword takes to arrive. The cache holds
 * blocks of 8 bytes, each read in two halves. */
static inline u32 fetch_time(u32 pc) {
    u32 *block, half, tag;
    if (!vb.cpu.cache_on) return 1u + vb_wait[pc >> 24 & 7];
    block = &vb.cpu.cache[pc >> 3 & 127];
    half = 1 + (pc >> 2 & 1);
    tag = pc & ~0x3FFu;
    if ((*block & ~0x3FFu) != tag) *block = tag;
    if (*block & half) return 0;
    *block |= half;
    return 2 * (2u + vb_wait[pc >> 24 & 7]);
}

static inline u32 fetch(u32 pc) {
    if ((pc >> 24 & 7) == 7) return get16(vb_rom + (pc & vb_rom_mask));
    return vb_read16(pc);
}

/* Loads are quicker one after another, and the first two stores go into a
 * buffer while the processor carries on. */
static inline u32 load_time(u32 a, u32 words) {
    u32 wait = vb_wait[a >> 24 & 7], t = vb.cpu.loads ? 4 : 5;
    vb.cpu.loads = 1;
    return t + wait + words * (2 + wait);
}

static inline u32 store_time(u32 a, u32 words) {
    u32 wait = vb_wait[a >> 24 & 7], n = vb.cpu.stores;
    if (n < 2) vb.cpu.stores++;
    return n < 2 ? 1 : 4 + wait + words * (2 + wait);
}

/* Runs instructions until vb_until. */
void vb_cpu_run(void) {
    VbCpu *c = &vb.cpu;
    while (vb.now < vb_until) {
        u32 pc = c->pc, op = fetch(pc), t = 1 + fetch_time(pc);
        u32 code = op >> 10, to = op >> 5 & 31, from = op & 31, next = pc + 2, a, imm = 0;
        if (code >= 0x28) {
            imm = fetch(pc + 2);
            t += fetch_time(pc + 2);
            next = pc + 4;
        }
        if ((code & 0x34) != 0x30) c->loads = 0;
        if ((code & 0x34) != 0x34) c->stores = 0;
        switch (code) {
        case 0x00: R[to] = R[from]; break;                      /* MOV */
        case 0x01: R[to] = add(R[to], R[from]); break;          /* ADD */
        case 0x02: R[to] = sub(R[to], R[from]); break;          /* SUB */
        case 0x03: sub(R[to], R[from]); break;                  /* CMP */
        case 0x04: R[to] = shift(R[to], R[from] & 31, 0); break;    /* SHL */
        case 0x05: R[to] = shift(R[to], R[from] & 31, 1); break;    /* SHR */
        case 0x06: next = R[from] & ~1u; t += 2; break;         /* JMP */
        case 0x07: R[to] = shift(R[to], R[from] & 31, 2); break;    /* SAR */
        case 0x08: multiply(to, R[from], 1); t += 12; break;    /* MUL */
        case 0x0A: multiply(to, R[from], 0); t += 12; break;    /* MULU */
        case 0x09: case 0x0B:                                   /* DIV, DIVU */
            t += code == 0x09 ? 37 : 35;
            if (!divide(to, R[from], code == 0x09)) {
                exception(0xFF80, 0xFFFFFF80, pc);
                next = c->pc;
            }
            break;
        case 0x0C: flags_zs(R[to] |= R[from]); break;           /* OR */
        case 0x0D: flags_zs(R[to] &= R[from]); break;           /* AND */
        case 0x0E: flags_zs(R[to] ^= R[from]); break;           /* XOR */
        case 0x0F: flags_zs(R[to] = ~R[from]); break;           /* NOT */
        case 0x10: R[to] = (u32)sign(from, 5); break;           /* MOV number */
        case 0x11: R[to] = add(R[to], (u32)sign(from, 5)); break;   /* ADD */
        case 0x12: R[to] = holds(from & 15); break;             /* SETF */
        case 0x13: sub(R[to], (u32)sign(from, 5)); break;       /* CMP */
        case 0x14: R[to] = shift(R[to], from, 0); break;        /* SHL */
        case 0x15: R[to] = shift(R[to], from, 1); break;        /* SHR */
        case 0x17: R[to] = shift(R[to], from, 2); break;        /* SAR */
        case 0x16: c->psw &= ~(u32)PSW_ID; t += 11; vb_until = 0; break;    /* CLI */
        case 0x1E: c->psw |= PSW_ID; t += 11; break;            /* SEI */
        case 0x18:                                              /* TRAP */
            exception(0xFFA0 + from, from < 16 ? 0xFFFFFFA0 : 0xFFFFFFB0, next);
            next = c->pc;
            t += 14;
            break;
        case 0x19:                                              /* RETI */
            if (c->psw & PSW_NP) {
                next = c->fepc;
                c->psw = c->fepsw;
            } else {
                next = c->eipc;
                c->psw = c->eipsw;
            }
            t += 9;
            vb_until = 0;
            break;
        case 0x1A: c->halted = 1; vb_until = 0; break;          /* HALT */
        case 0x1C: system_write(from, R[to]); t += 7; vb_until = 0; break;  /* LDSR */
        case 0x1D: R[to] = system_read(from); t += 7; break;    /* STSR */
        case 0x1F:                                              /* bit strings */
            if (from < 4) {
                if (!string_search(from >> 1, from & 1)) next = pc;
            } else if (from & 8 && from < 16) {
                if (!string_combine(from & 7)) next = pc;
            } else {
                exception(0xFF90, 0xFFFFFF90, pc);
                next = c->pc;
            }
            t += 11;
            break;
        case 0x20: case 0x21: case 0x22: case 0x23:             /* branches */
        case 0x24: case 0x25: case 0x26: case 0x27:
            if (holds(op >> 9 & 15)) {
                next = (pc + (u32)sign(op, 9)) & ~1u;
                t += 2;
            }
            break;
        case 0x28: R[to] = R[from] + (u32)sign(imm, 16); break; /* MOVEA */
        case 0x29: R[to] = add(R[from], (u32)sign(imm, 16)); break;     /* ADDI */
        case 0x2B: R[31] = pc + 4;                              /* JAL */
            /* fall through */
        case 0x2A:                                              /* JR */
            next = (pc + (u32)sign((op & 0x3FF) << 16 | imm, 26)) & ~1u;
            t += 2;
            break;
        case 0x2C: flags_zs(R[to] = R[from] | imm); break;      /* ORI */
        case 0x2D: flags_zs(R[to] = R[from] & imm); break;      /* ANDI */
        case 0x2E: flags_zs(R[to] = R[from] ^ imm); break;      /* XORI */
        case 0x2F: R[to] = R[from] + (imm << 16); break;        /* MOVHI */
        case 0x30: case 0x38:                                   /* LD.B, IN.B */
            a = R[from] + (u32)sign(imm, 16);
            t += load_time(a, 0) - 1;
            R[to] = code == 0x30 ? (u32)sign(vb_read8(a), 8) : vb_read8(a);
            break;
        case 0x31: case 0x39:                                   /* LD.H, IN.H */
            a = (R[from] + (u32)sign(imm, 16)) & ~1u;
            t += load_time(a, 0) - 1;
            R[to] = code == 0x31 ? (u32)sign(vb_read16(a), 16) : vb_read16(a);
            break;
        case 0x33: case 0x3B:                                   /* LD.W, IN.W */
            a = (R[from] + (u32)sign(imm, 16)) & ~3u;
            t += load_time(a, 1) - 1;
            R[to] = vb_read32(a);
            break;
        case 0x34: case 0x3C:                                   /* ST.B, OUT.B */
            a = R[from] + (u32)sign(imm, 16);
            t += store_time(a, 0) - 1;
            vb_write8(a, R[to]);
            break;
        case 0x35: case 0x3D:                                   /* ST.H, OUT.H */
            a = (R[from] + (u32)sign(imm, 16)) & ~1u;
            t += store_time(a, 0) - 1;
            vb_write16(a, R[to]);
            break;
        case 0x37: case 0x3F:                                   /* ST.W, OUT.W */
            a = (R[from] + (u32)sign(imm, 16)) & ~3u;
            t += store_time(a, 1) - 1;
            vb_write32(a, R[to]);
            break;
        case 0x3A:                                              /* CAXI */
            a = (R[from] + (u32)sign(imm, 16)) & ~3u;
            imm = vb_read32(a);
            sub(R[to], imm);
            if (c->psw & PSW_Z) vb_write32(a, R[30]); else R[to] = imm;
            t += 25;
            break;
        case 0x3E:                                              /* floating point and more */
            a = extended(imm >> 10, to, from);
            if (a) t += a - 1; else next = c->pc;
            break;
        default:
            emu_note("unknown instruction", op);
            exception(0xFF90, 0xFFFFFF90, pc);
            next = c->pc;
            break;
        }
        R[0] = 0;
        c->pc = next;
        spend(t);
        if (c->dead) return;
    }
}
