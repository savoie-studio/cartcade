/*
 * snes_st018.c — the ST018 (Hayazashi Nidan Morita Shougi 2): an ARM
 * processor (version 3, 32-bit code only) at 21.44 MHz, with 128 KiB of
 * program, 32 KiB of data and 16 KiB of RAM inside. It runs the user's
 * firmware file, which the game can't do without.
 *
 * Original code, written from public hardware documentation. The console
 * and the chip exchange bytes through $3800-$3804. Each memory access, and
 * each internal step of a multiply or a load, is taken as one cycle; the
 * chip's real timing isn't known.
 *
 * The chip's RAM is kept in the unused end of g.sram (see ARM_RAM).
 */
#include "snes.h"

#define A g.arm
#define ARM_RAM (g.sram + SNES_SRAM_MAX - 0x4000)

#define PROGRAM_BYTES 0x20000u
#define DATA_BYTES 0x8000u

/* ---- the firmware ---- */

static u8 *arm_rom;                       /* the program, then the data */
static u32 arm_have;                      /* 1 program, 2 data */
static u32 arm_on;

/* A checksum (FNV-1a), to recognize firmware files. */
static u32 fnv(const u8 *p, u32 n) {
    u32 h = 0x811C9DC5u, i;
    for (i = 0; i < n; i++) h = (h ^ p[i]) * 0x01000193u;
    return h;
}

/* Takes the whole firmware or one half; returns what it was, or 0. */
const char *arm_add_firmware(const u8 *p, u32 size) {
    u32 hit = 0;
    if (size == ARM_FIRMWARE_BYTES && fnv(p, PROGRAM_BYTES) == ARM_PROGRAM_SUM &&
        fnv(p + PROGRAM_BYTES, DATA_BYTES) == ARM_DATA_SUM) hit = 3;
    else if (size == PROGRAM_BYTES && fnv(p, size) == ARM_PROGRAM_SUM) hit = 1;
    else if (size == DATA_BYTES && fnv(p, size) == ARM_DATA_SUM) hit = 2;
    if (!hit) return 0;
    if (!arm_rom) arm_rom = (u8 *)emu_alloc(ARM_FIRMWARE_BYTES);
    if (!arm_rom) return 0;
    memcpy(arm_rom + (hit == 2 ? PROGRAM_BYTES : 0), p, size);
    arm_have |= hit;
    return hit == 3 ? "ST018" : hit == 1 ? "ST018 program" : "ST018 data";
}

u32 arm_ready(void) { return arm_have == 3; }
void arm_setup(u32 on) { arm_on = on; }
u32 arm_cart(void) { return arm_on; }

/* ---- the registers ---- */

#define FLAG_N 0x80000000u
#define FLAG_Z 0x40000000u
#define FLAG_C 0x20000000u
#define FLAG_V 0x10000000u

enum { M_USER, M_FIQ, M_IRQ, M_SVC, M_ABORT, M_UNDEF };

/* The processor mode in a status word, as an index. */
static u32 mode_of(u32 cpsr) {
    switch (cpsr & 15) {
    case 1: return M_FIQ;
    case 2: return M_IRQ;
    case 3: return M_SVC;
    case 7: return M_ABORT;
    case 11: return M_UNDEF;
    default: return M_USER;
    }
}

/* Each mode has its own R13 and R14, and FIQ R8-R12 too. */
static void swap_banks(u32 from, u32 to) {
    u32 i;
    if (from == to) return;
    for (i = 0; i < 2; i++) { A.bank[from][i] = A.r[13 + i]; A.r[13 + i] = A.bank[to][i]; }
    if (from != M_FIQ && to != M_FIQ) return;
    for (i = 0; i < 5; i++) {
        u32 t = A.r[8 + i];
        A.r[8 + i] = A.fiq[i];
        A.fiq[i] = t;
    }
}

/* Changes the status word, and with a new mode the registers. */
static void set_cpsr(u32 v) {
    swap_banks(mode_of(A.cpsr), mode_of(v));
    A.cpsr = v | 0x10;
}

/* Enters an exception: the old status and return address are kept, interrupts
 * go off. */
static void exception(u32 vector, u32 mode_bits, u32 mode, u32 back) {
    u32 old = A.cpsr;
    set_cpsr((old & ~0x1Fu) | mode_bits | 0x80);
    A.spsr[mode] = old;
    A.r[14] = back;
    A.r[15] = vector;
}

/* Reset: the firmware needs a moment before it answers (`boot`). */
static void arm_reset(void) {
    memset(&A, 0, sizeof A);
    A.cpsr = 0xD3;
    A.boot = 65536;
}

void arm_power(void) { arm_reset(); }

/* ---- the chip's own bus ---- */

/* The byte ports: bit 0 a byte for the console, 2 a flag for it, 3 a byte
 * for the chip, 7 the chip has started. */
#define TO_SNES 1
#define SIGNAL 4
#define TO_ARM 8
#define STARTED 0x80

static u32 word_at(const u8 *p) {
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

/* Reads a byte or a word, which is always taken from a multiple of 4. */
static u32 load(u32 addr, u32 byte, u32 op) {
    const u8 *p;
    A.budget--;
    switch (addr >> 29) {
    case 0: p = arm_rom + (addr & (PROGRAM_BYTES - 1)); break;
    case 5: p = arm_rom + PROGRAM_BYTES + (addr & (DATA_BYTES - 1)); break;
    case 7: p = ARM_RAM + (addr & 0x3FFF); break;
    case 2:
        if ((addr & 0x3F) == 0x10 && (A.status & TO_ARM)) {
            A.status &= (u8)~TO_ARM;
            return A.for_arm;
        }
        return (addr & 0x3F) == 0x20 ? A.status : 0;
    case 3: return 0x40404001;
    default: return op;                                      /* nothing there: the last fetch */
    }
    return byte ? *p : word_at(p - (addr & 3));
}

/* A word or byte written: the chip's RAM, or the ports to the console. */
static void store(u32 addr, u32 v, u32 byte) {
    A.budget--;
    if (addr >> 29 == 7) {
        u8 *p = ARM_RAM + (addr & 0x3FFF);
        if (byte) { *p = (u8)v; return; }
        p -= addr & 3;
        p[0] = (u8)v;
        p[1] = (u8)(v >> 8);
        p[2] = (u8)(v >> 16);
        p[3] = (u8)(v >> 24);
    } else if (addr >> 29 == 2) {
        if ((addr & 0x3F) == 0) { A.for_snes = (u8)v; A.status |= TO_SNES; }
        if ((addr & 0x3F) == 0x10) A.status |= SIGNAL;
        /* $20-$2C set a timer nothing is known to use */
    }
}

/* ---- the processor ---- */

/* The ARM's rotate to the right. */
static u32 ror(u32 v, u32 n) { n &= 31; return n ? v >> n | v << (32 - n) : v; }

/* Whether an instruction's condition holds. */
static u32 condition(u32 c) {
    u32 f = A.cpsr, n = !!(f & FLAG_N), z = !!(f & FLAG_Z), cy = !!(f & FLAG_C), v = !!(f & FLAG_V),
        yes;
    switch (c >> 1) {
    case 0: yes = z; break;
    case 1: yes = cy; break;
    case 2: yes = n; break;
    case 3: yes = v; break;
    case 4: yes = cy && !z; break;
    case 5: yes = n == v; break;
    case 6: yes = !z && n == v; break;
    default: yes = 1; break;
    }
    return yes ^ (c & 1);
}

/* A shifted register; *carry changes as the shifter's carry does. */
static u32 shifted(u32 op, u32 *carry) {
    u32 v = A.r[op & 15], kind = op >> 5 & 3, n = op >> 7 & 31;
    if (op & 0x10) {                                         /* by a register */
        if ((op & 15) == 15) v += 4;
        n = A.r[op >> 8 & 15] & 255;
        A.budget--;
        if (!n) return v;
        if (n >= 32) {
            if (kind == 0) { *carry = n == 32 ? v & 1 : 0; return 0; }
            if (kind == 1) { *carry = n == 32 ? v >> 31 : 0; return 0; }
            if (kind == 2) { *carry = v >> 31; return (u32)((s32)v >> 31); }
            n &= 31;
            if (!n) { *carry = v >> 31; return v; }
        }
    } else if (!n) {                                         /* 0 stands for 32, or RRX */
        if (kind == 0) return v;
        if (kind == 1) { *carry = v >> 31; return 0; }
        if (kind == 2) { *carry = v >> 31; return (u32)((s32)v >> 31); }
        n = *carry;
        *carry = v & 1;
        return n << 31 | v >> 1;
    }
    switch (kind) {
    case 0: *carry = v >> (32 - n) & 1; return v << n;
    case 1: *carry = v >> (n - 1) & 1; return v >> n;
    case 2: *carry = v >> (n - 1) & 1; return (u32)((s32)v >> n);
    default: *carry = v >> (n - 1) & 1; return ror(v, n);
    }
}

/* a + b + c with its carry and overflow; subtractions pass a complement. */
static u32 add(u32 a, u32 b, u32 c, u32 *carry, u32 *over) {
    u64 sum = (u64)a + b + c;
    u32 r = (u32)sum;
    *carry = (u32)(sum >> 32);
    *over = (~(a ^ b) & (a ^ r)) >> 31;
    return r;
}

/* Data processing. Returns 1 if it wrote R15. */
static u32 alu(u32 op) {
    u32 code = op >> 21 & 15, rd = op >> 12 & 15, a = A.r[op >> 16 & 15], b, r;
    u32 cy = A.cpsr >> 29 & 1, cin = cy, over = A.cpsr >> 28 & 1;
    if (op & 0x02000000) {
        u32 n = op >> 7 & 30;
        b = ror(op & 255, n);
        if (n) cy = b >> 31;
    } else {
        if ((op & 0x10) && (op >> 16 & 15) == 15) a += 4;
        b = shifted(op, &cy);
    }
    switch (code) {
    case 0: case 8: r = a & b; break;
    case 1: case 9: r = a ^ b; break;
    case 2: case 10: r = add(a, ~b, 1, &cy, &over); break;
    case 3: r = add(b, ~a, 1, &cy, &over); break;
    case 4: case 11: r = add(a, b, 0, &cy, &over); break;
    case 5: r = add(a, b, cin, &cy, &over); break;
    case 6: r = add(a, ~b, cin, &cy, &over); break;
    case 7: r = add(b, ~a, cin, &cy, &over); break;
    case 12: r = a | b; break;
    case 13: r = b; break;
    case 14: r = a & ~b; break;
    default: r = ~b; break;
    }
    if (op & 0x00100000) {
        if (rd == 15) { if (mode_of(A.cpsr)) set_cpsr(A.spsr[mode_of(A.cpsr)]);
        } else
            A.cpsr = (A.cpsr & 0x0FFFFFFF) | (r & FLAG_N) | (r ? 0 : FLAG_Z) | cy << 29
                | over << 28;
    }
    if (code >= 8 && code <= 11) return 0;
    A.r[rd] = r;
    return rd == 15;
}

/* One word or byte. */
static u32 transfer(u32 op) {
    u32 rn = op >> 16 & 15, rd = op >> 12 & 15, base = A.r[rn], addr, off, v;
    u32 none = A.cpsr >> 29 & 1, byte = op >> 22 & 1;
    off = op & 0x02000000 ? shifted(op & ~0x10u, &none) : op & 0xFFF;
    addr = op & 0x00800000 ? base + off : base - off;
    if (op & 0x00100000) {
        v = load(op & 0x01000000 ? addr : base, byte, op);
        if (!byte) v = ror(v, ((op & 0x01000000 ? addr : base) & 3) * 8);
        A.budget--;
        if (!(op & 0x01000000) || (op & 0x00200000)) A.r[rn] = addr;
        A.r[rd] = v;
        return rd == 15;
    }
    store(op & 0x01000000 ? addr : base, A.r[rd] + (rd == 15 ? 4 : 0), byte);
    if (!(op & 0x01000000) || (op & 0x00200000)) A.r[rn] = addr;
    return 0;
}

/* Several registers. With the S bit, the user's own, or the way back from
 * an exception when R15 is loaded. */
static u32 block(u32 op) {
    u32 rn = op >> 16 & 15, base = A.r[rn], n = 0, i, addr, end, first = 1, reads = op & 0x00100000;
    u32 back = (op & 0x00400000) && reads && (op & 0x8000), mode = mode_of(A.cpsr);
    u32 user = (op & 0x00400000) && !back;
    for (i = 0; i < 16; i++) n += op >> i & 1;
    end = op & 0x00800000 ? base + n * 4 : base - n * 4;
    addr = op & 0x00800000 ? base : end;
    if (!(op & 0x01000000) == !(op & 0x00800000)) addr += 4;                      /* IB and DA */
    if (reads) A.budget--;
    if ((op & 0x00200000) && reads) A.r[rn] = end;
    if (user) swap_banks(mode, M_USER);
    for (i = 0; i < 16; i++) {
        if (!(op >> i & 1)) continue;
        if (reads) A.r[i] = load(addr, 0, op);
        else store(addr, A.r[i] + (i == 15 ? 4 : 0), 0);
        if (first && !reads && (op & 0x00200000) && !user) A.r[rn] = end;
        first = 0;
        addr += 4;
    }
    if (user) {
        swap_banks(M_USER, mode);
        if ((op & 0x00200000) && !reads) A.r[rn] = end;
    }
    if (back && mode) set_cpsr(A.spsr[mode]);
    return reads && (op & 0x8000);
}

/* One instruction. R15 reads as its address plus 8 meanwhile. */
static void step(void) {
    u32 pc = A.r[15], op = load(pc, 0, 0), jumped = 0, mode;
    A.r[15] = pc + 8;
    if (op >> 28 == 14 || condition(op >> 28)) switch (op >> 25 & 7) {
    case 0:
        if ((op & 0x0FC000F0) == 0x00000090) {                                    /* MUL, MLA */
            u32 r = A.r[op & 15] * A.r[op >> 8 & 15];
            if (op & 0x00200000) r += A.r[op >> 12 & 15];
            A.r[op >> 16 & 15] = r;
            if (op & 0x00100000) A.cpsr = (A.cpsr & 0x3FFFFFFF) | (r & FLAG_N) | (r ? 0 : FLAG_Z);
            A.budget -= 4;
            jumped = (op >> 16 & 15) == 15;
            break;
        }
        if ((op & 0x0FB00FF0) == 0x01000090) {                                    /* SWP */
            u32 addr = A.r[op >> 16 & 15], byte = op >> 22 & 1, v = load(addr, byte, op);
            store(addr, A.r[op & 15], byte);
            A.r[op >> 12 & 15] = byte ? v : ror(v, (addr & 3) * 8);
            break;
        }
        /* later ARMs only */
        if ((op & 0x90) == 0x90) { emu_note("arm-unknown", op); break; }
        /* fall through */
    case 1:
        if ((op & 0x01900000) != 0x01000000) { jumped = alu(op); break; }
        mode = mode_of(A.cpsr);                                                   /* MRS, MSR */
        if (!(op & 0x00200000))
            A.r[op >> 12 & 15] = op & 0x00400000 && mode ? A.spsr[mode] : A.cpsr;
        else {
            u32 v = op & 0x02000000 ? ror(op & 255, op >> 7 & 30) : A.r[op & 15];
            u32 mask = (op & 0x00080000 ? 0xF0000000u : 0)
                | (op & 0x00010000 && mode + (A.cpsr & 15) ? 0xFFu : 0);
            if (!(op & 0x00400000)) set_cpsr((A.cpsr & ~mask) | (v & mask));
            else if (mode) A.spsr[mode] = (A.spsr[mode] & ~mask) | (v & mask);
        }
        break;
    case 2: jumped = transfer(op); break;
    case 3:
        if (op & 0x10) {
            emu_note("arm-unknown", op);
            exception(4, 0x1B, M_UNDEF, pc + 4);
            jumped = 1;
            break;
        }
        jumped = transfer(op);
        break;
    case 4: jumped = block(op); break;
    case 5:
        if (op & 0x01000000) A.r[14] = pc + 4;
        A.r[15] = pc + 8 + (u32)((s32)(op << 8) >> 6);
        jumped = 1;
        break;
    case 6:
        emu_note("arm-unknown", op);
        exception(4, 0x1B, M_UNDEF, pc + 4);
        jumped = 1;
        break;
    default:
        if (op & 0x01000000) exception(8, 0x13, M_SVC, pc + 4);
        else exception(4, 0x1B, M_UNDEF, pc + 4);
        jumped = 1;
        break;
    }
    if (jumped) { A.r[15] &= ~3u; A.budget -= 2; }
    else A.r[15] = pc + 4;
}

/* ---- the console's side ---- */

/* The chip runs when the console looks at it, and at least once a line. */
void arm_clock(u32 master_cycles) { A.budget += (s32)master_cycles; }

/* Runs the time counted so far, or the last part of the start-up. */
void arm_catch_up(void) {
    if (A.held) { A.budget = 0; return; }
    if (A.boot) {
        if (A.budget < A.boot) {
            A.boot -= A.budget;
            A.budget = 0;
            return;
        }
        A.budget -= A.boot;
        A.boot = 0;
        A.status |= STARTED;
    }
    while (A.budget > 0) step();
}

/* $3800 takes the chip's byte, $3802 clears its flag, $3804 is the status. */
u8 arm_read(u32 a) {
    arm_catch_up();
    switch (a & 6) {
    case 0:
        if (!(A.status & TO_SNES)) return 0;
        A.status &= (u8)~TO_SNES;
        return A.for_snes;
    case 2: A.status &= (u8)~SIGNAL; return 0;
    case 4: return A.status;
    default: return 0;
    }
}

/* $3802 gives the chip a byte, $3804 holds it in reset. */
void arm_write(u32 a, u8 v) {
    arm_catch_up();
    if ((a & 6) == 2) { A.for_arm = v; A.status |= TO_ARM; }
    if ((a & 6) == 4) {
        if ((v & 1) && !A.held) arm_reset();
        A.held = v & 1;
    }
}

/* Values from a save state that must be in range. */
u32 arm_state_ok(const Arm *s) {
    return s->boot >= 0 && s->boot <= 65536 && s->budget < 0x100000 && s->budget > -0x100000
        && s->held < 2;
}
