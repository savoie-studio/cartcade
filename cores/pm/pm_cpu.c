/*
 * pm_cpu.c — the processor, a Seiko Epson S1C88: 8 bits with some 16-bit
 * sums, and banks for 24-bit addresses.
 *
 * The instructions and their times follow pokemon-mini.net's tables. The
 * names here are Epson's: SC for the page's F, BR for N, EP for I, XP and YP
 * for Xi and Yi, CB and NB for V and U.
 */
#include "pm.h"

s32 pm_until;
u32 pm_speed = 100, pm_speed_rest;

#define cpu pm.cpu
/* The registers as bytes, in the order instructions number them. */
#define REG8 ((u8 *)cpu.r)
enum { A, B, L, H };

void pm_cpu_reset(void) {
    memset(&cpu, 0, sizeof cpu);
    cpu.sc = SC_LEVEL;
    cpu.cb = cpu.nb = 1;
}

/* ------------------------------------------------------------- memory */

/* Addresses of code: the upper half of the 64 KiB is a window on a bank. */
static u32 code_address(u32 pc) {
    return pc & 0x8000 ? (u32)cpu.cb << 15 | (pc & 0x7FFF) : pc;
}

static u32 next8(void) { return pm_read(code_address(cpu.pc++)); }
static u32 next16(void) { u32 low = next8(); return low | next8() << 8; }

static u32 at_hl(void) { return (u32)cpu.ep << 16 | cpu.r[HL]; }
static u32 at_ix(void) { return (u32)cpu.xp << 16 | cpu.r[IX]; }
static u32 at_iy(void) { return (u32)cpu.yp << 16 | cpu.r[IY]; }
static u32 at_br(void) { return (u32)cpu.ep << 16 | (u32)cpu.br << 8 | next8(); }
static u32 at_plain(void) { return (u32)cpu.ep << 16 | next16(); }

/* IX or IY and a signed distance; the bank stays. */
static u32 at_index(u32 which, u32 distance) {
    u32 bank = which == IX ? cpu.xp : cpu.yp;
    return bank << 16 | ((cpu.r[which] + (u32)(s32)(s8)distance) & 0xFFFF);
}

/* The address of IX+dd, IY+dd, IX+L or IY+L. */
static u32 at_indexed(u32 kind) {
    return at_index(kind & 1 ? IY : IX, kind & 2 ? REG8[L] : next8());
}

/* The next byte of a word: addresses wrap within the bank. */
static u32 after(u32 address) { return (address & 0xFF0000) | ((address + 1) & 0xFFFF); }

static u32 read16(u32 address) {
    u32 low = pm_read(address);
    return low | (u32)pm_read(after(address)) << 8;
}
static void write16(u32 address, u32 value) {
    pm_write(address, value & 0xFF);
    pm_write(after(address), value >> 8 & 0xFF);
}

static void push(u32 value) { pm_write(--cpu.sp, value & 0xFF); }
static u32 pop(void) { return pm_read(cpu.sp++); }
static void push16(u32 value) { push(value >> 8); push(value); }
static u32 pop16(void) { u32 low = pop(); return low | pop() << 8; }

/* --------------------------------------------------------------- sums */

static void set_flags(u32 mask, u32 value) { cpu.sc = (u8)((cpu.sc & ~mask) | value); }

/* Zero and sign of a byte; the other two flags stay. */
static u32 logic(u32 v) {
    set_flags(SC_Z | SC_N, (v ? 0 : SC_Z) | (v & 0x80 ? SC_N : 0));
    return v;
}

static u32 carry(void) { return cpu.sc >> 1 & 1; }

static u32 add_bits(u32 a, u32 b, u32 c, u32 bits) {
    u32 top = 1u << (bits - 1), all = top * 2 - 1, sum = a + b + c, v = sum & all;
    set_flags(SC_Z | SC_C | SC_V | SC_N, (v ? 0 : SC_Z) | (sum > all ? SC_C : 0)
        | (~(a ^ b) & (a ^ v) & top ? SC_V : 0) | (v & top ? SC_N : 0));
    return v;
}
static u32 sub_bits(u32 a, u32 b, u32 c, u32 bits) {
    u32 top = 1u << (bits - 1), all = top * 2 - 1, v = (a - b - c) & all;
    set_flags(SC_Z | SC_C | SC_V | SC_N, (v ? 0 : SC_Z) | (a < b + c ? SC_C : 0)
        | ((a ^ b) & (a ^ v) & top ? SC_V : 0) | (v & top ? SC_N : 0));
    return v;
}

/* A decimal sum or difference of one or two digits. */
static u32 add_decimal(u32 a, u32 b, u32 c, u32 digits) {
    u32 v = 0, i;
    for (i = 0; i < digits * 4; i += 4) {
        u32 digit = (a >> i & 15) + (b >> i & 15) + c;
        c = digit > 9;
        v |= ((c ? digit + 6 : digit) & 15) << i;
    }
    set_flags(SC_Z | SC_C | SC_V | SC_N, (v ? 0 : SC_Z) | (c ? SC_C : 0));
    return v;
}
static u32 sub_decimal(u32 a, u32 b, u32 c, u32 digits) {
    u32 v = 0, i;
    for (i = 0; i < digits * 4; i += 4) {
        u32 digit = (a >> i & 15) - (b >> i & 15) - c;
        c = digit > 15;
        v |= ((c ? digit - 6 : digit) & 15) << i;
    }
    set_flags(SC_Z | SC_C | SC_V | SC_N, (v ? 0 : SC_Z) | (c ? SC_C : 0));
    return v;
}

/* Sums of bytes follow the decimal and the 4-bit switch. */
static u32 add8(u32 a, u32 b, u32 c) {
    u32 half = cpu.sc & SC_U;
    if (half) { a &= 15; b &= 15; }
    if (cpu.sc & SC_D) return add_decimal(a, b, c, half ? 1 : 2);
    return add_bits(a, b, c, half ? 4 : 8);
}
static u32 sub8(u32 a, u32 b, u32 c) {
    u32 half = cpu.sc & SC_U;
    if (half) { a &= 15; b &= 15; }
    if (cpu.sc & SC_D) return sub_decimal(a, b, c, half ? 1 : 2);
    return sub_bits(a, b, c, half ? 4 : 8);
}

/* The eight sums, in the order the instructions have them. A comparison
 * gives back `a`. */
enum { ADD, ADC, SUB, SBC, AND, OR, CP, XOR };
static u32 sum8(u32 kind, u32 a, u32 b) {
    switch (kind) {
    case ADD: return add8(a, b, 0);
    case ADC: return add8(a, b, carry());
    case SUB: return sub8(a, b, 0);
    case SBC: return sub8(a, b, carry());
    case AND: return logic(a & b);
    case OR: return logic(a | b);
    case CP: sub_bits(a, b, 0, 8); return a;
    default: return logic(a ^ b);
    }
}

/* Shifts and rotations, NOT and NEG: instructions CE 80 to CE A7. */
static u32 shift8(u32 kind, u32 v) {
    u32 out = v >> 7, r;
    switch (kind) {
    case 0:                             /* left, watching the sign */
        r = v << 1 & 0xFF;
        set_flags(SC_V, (v ^ r) & 0x80 ? SC_V : 0);
        break;
    case 1: r = v << 1 & 0xFF; break;
    case 2: out = v & 1; r = v >> 1 | (v & 0x80); set_flags(SC_V, 0); break;
    case 3: out = v & 1; r = v >> 1; break;
    case 4: r = (v << 1 | carry()) & 0xFF; break;
    case 5: r = (v << 1 | v >> 7) & 0xFF; break;
    case 6: out = v & 1; r = v >> 1 | carry() << 7; break;
    case 7: out = v & 1; r = (v >> 1 | v << 7) & 0xFF; break;
    case 8: return logic(~v & 0xFF);
    default: return sub8(0, v, 0);
    }
    set_flags(SC_C, out ? SC_C : 0);
    return logic(r);
}

/* Counting up or down changes only the zero flag. */
static u32 count_zero(u32 v) { set_flags(SC_Z, v ? 0 : SC_Z); return v; }
static void count8(u8 *p, u32 by) { *p = (u8)count_zero((*p + by) & 0xFF); }
static void count16(u16 *p, u32 by) { *p = (u16)count_zero((*p + by) & 0xFFFF); }

/* HL divided by A: the result in L, the rest in H. One too large for a byte
 * changes nothing. */
static void divide(void) {
    u32 by = REG8[A], n = cpu.r[HL], result;
    if (!by) {
        emu_note("division by zero", cpu.pc);
        cpu.dead = 1;
        return;
    }
    result = n / by;
    if (result > 0xFF) {
        set_flags(SC_Z | SC_C | SC_V | SC_N, SC_V | SC_N);
        return;
    }
    REG8[H] = (u8)(n % by);
    REG8[L] = (u8)result;
    set_flags(SC_C | SC_V, 0);
    logic(result);
}

static void multiply(void) {
    u32 v = (u32)REG8[L] * REG8[A];
    cpu.r[HL] = (u16)v;
    set_flags(SC_Z | SC_C | SC_V | SC_N, (v ? 0 : SC_Z) | (v & 0x8000 ? SC_N : 0));
}

static void swap16(u16 *a, u16 *b) { u16 t = *a; *a = *b; *b = t; }

/* -------------------------------------------------------------- jumps */

static void jump(u32 to) { cpu.pc = (u16)to; cpu.cb = cpu.nb; }

static void push_return(void) { push(cpu.cb); push16(cpu.pc); }

/* A jump or call by a distance, counted from the instruction's last byte.
 * One that isn't taken drops a new bank. Returns whether it was taken. */
static u32 branch(u32 distance, u32 taken, u32 call) {
    if (!taken) { cpu.nb = cpu.cb; return 0; }
    if (call) push_return();
    jump(cpu.pc + distance - 1);
    return 1;
}

static u32 near(void) { return (u32)(s32)(s8)next8(); }

/* C, NC, Z, NZ */
static u32 simple_condition(u32 kind) {
    return (cpu.sc & (kind & 2 ? SC_Z : SC_C) ? 1u : 0u) ^ (kind & 1);
}

/* The sixteen of CE E0 to CE FF. The last eight are about four lines that
 * nothing drives here: they are always off. */
static u32 long_condition(u32 kind) {
    u32 z = cpu.sc & SC_Z, less = !(cpu.sc & SC_V) != !(cpu.sc & SC_N);
    switch (kind) {
    case 0: return less;
    case 1: return less || z;
    case 2: return !less && !z;
    case 3: return !less;
    case 4: return cpu.sc & SC_V;
    case 5: return !(cpu.sc & SC_V);
    case 6: return !(cpu.sc & SC_N);
    case 7: return cpu.sc & SC_N;
    default: return kind < 12;
    }
}

static void return_now(void) {
    cpu.pc = (u16)pop16();
    cpu.cb = cpu.nb = (u8)pop();
}

/* A call through a vector in the BIOS, or the same as a jump. Without a
 * BIOS file, pm_bios.c does what it asks for. */
static void system_call(u32 vector, u32 call) {
    if (!pm_has_bios) {
        cpu.nb = cpu.cb;
        pm_bios_call(vector >> 1);
        if (!call) return_now();
        return;
    }
    if (call) { push_return(); push(cpu.sc); }
    jump(read16(vector));
}

/* An interrupt gets in: `number` as pokemon-mini.net counts them. */
void pm_cpu_interrupt(u32 number, u32 level) {
    push_return();
    push(cpu.sc);
    cpu.sc = (u8)((cpu.sc & ~SC_LEVEL) | level << 6);
    cpu.halted = cpu.stopped = 0;
    if (pm_has_bios) {
        jump(read16(number * 2));
    } else {
        /* the BIOS goes on to these places in the cartridge */
        u32 place = number <= 0x10 ? number - 2 : number == 0x14 ? 26
            : number == 0x15 ? 15 : number - 6;
        cpu.nb = 0;
        jump(0x2102 + place * 6);
    }
    pm.now += 28;
}

/* ------------------------------------------------------- instructions */

/* Where the second half of a byte move comes from: codes 4 to 7. */
static u32 source_address(u32 code) {
    switch (code & 3) {
    case 0: return at_br();
    case 1: return at_hl();
    case 2: return at_ix();
    default: return at_iy();
    }
}

/* CE and CF lead to two more tables of instructions. Each function returns
 * the cycles the instruction took. */
static u32 table_ce(void) {
    u32 op = next8(), low = op & 7, address, v;
    if (op < 0x40) {                    /* sums with IX+dd and so on, and into [HL] */
        if (low < 4) {
            REG8[A] = (u8)sum8(op >> 3, REG8[A], pm_read(at_indexed(low)));
            return 16;
        }
        address = at_hl();
        v = low == 4 ? REG8[A] : low == 5 ? next8() : pm_read(low == 6 ? at_ix() : at_iy());
        v = sum8(op >> 3, pm_read(address), v);
        if (op >> 3 != CP) pm_write(address, v);
        return low == 4 ? 16 : 20;
    }
    if (op < 0x60) {                    /* moves between a register and IX+dd and so on */
        address = at_indexed(low & 3);
        if (low < 4) REG8[op >> 3 & 3] = pm_read(address);
        else pm_write(address, REG8[op >> 3 & 3]);
        return 16;
    }
    if (op < 0x80) {
        if (low > 3 || (op & 0x18) == 0x10) goto unknown;
        v = pm_read(at_indexed(low));
        pm_write(op < 0x68 ? at_hl() : op < 0x70 ? at_ix() : at_iy(), v);
        return 20;
    }
    if (op < 0xA8) {
        u32 kind = (op - 0x80) >> 2;
        if ((op & 3) < 2) {
            REG8[op & 1] = (u8)shift8(kind, REG8[op & 1]);
            return 12;
        }
        address = op & 1 ? at_hl() : at_br();
        pm_write(address, shift8(kind, pm_read(address)));
        return op & 1 ? 16 : 20;
    }
    if (op >= 0xE0) {
        v = near();
        address = branch(v, long_condition(op & 15), op & 0x10);
        return op & 0x10 && address ? 24 : 12;
    }
    switch (op) {
    case 0xA8: REG8[B] = REG8[A] & 0x80 ? 0xFF : 0; return 12;
    case 0xAE: cpu.halted = 1; return 8;
    case 0xAF: cpu.halted = cpu.stopped = 1; return 8;
    case 0xB0: case 0xB1: case 0xB2: v = AND; break;
    case 0xB4: case 0xB5: case 0xB6: v = OR; break;
    case 0xB8: case 0xB9: case 0xBA: v = XOR; break;
    case 0xBC: case 0xBD: case 0xBE: v = CP; break;
    case 0xBF: sub_bits(cpu.br, next8(), 0, 8); return 12;
    case 0xC0: REG8[A] = cpu.br; return 8;
    case 0xC1: REG8[A] = cpu.sc; return 8;
    case 0xC2: cpu.br = REG8[A]; return 8;
    case 0xC3: cpu.sc = REG8[A]; cpu.hold = 1; return 12;
    case 0xC4: cpu.nb = (u8)next8(); cpu.hold = 1; return 16;
    case 0xC5: cpu.ep = (u8)next8(); return 12;
    case 0xC6: cpu.xp = (u8)next8(); return 12;
    case 0xC7: cpu.yp = (u8)next8(); return 12;
    case 0xC8: REG8[A] = cpu.cb; return 8;
    case 0xC9: REG8[A] = cpu.ep; return 8;
    case 0xCA: REG8[A] = cpu.xp; return 8;
    case 0xCB: REG8[A] = cpu.yp; return 8;
    case 0xCC: cpu.nb = REG8[A]; cpu.hold = 1; return 12;
    case 0xCD: cpu.ep = REG8[A]; return 8;
    case 0xCE: cpu.xp = REG8[A]; return 8;
    case 0xCF: cpu.yp = REG8[A]; return 8;
    case 0xD0: case 0xD1: case 0xD2: case 0xD3: REG8[op & 3] = pm_read(at_plain()); return 20;
    case 0xD4: case 0xD5: case 0xD6: case 0xD7: pm_write(at_plain(), REG8[op & 3]); return 20;
    case 0xD8: multiply(); return 48;
    case 0xD9: divide(); return 52;
    default: goto unknown;
    }
    /* B, L or H and a number */
    REG8[(op & 3) + 1] = (u8)sum8(v, REG8[(op & 3) + 1], next8());
    return 12;
unknown:
    emu_note("unknown instruction", 0xCE00 | op);
    return 8;
}

/* A 16-bit sum: 0 ADD, 1 ADC, 2 SUB, 3 SBC, 6 CP. */
static u32 sum16(u32 kind, u32 a, u32 b) {
    u32 c = kind == 1 || kind == 3 ? carry() : 0;
    if (kind == 6) { sub_bits(a, b, 0, 16); return a; }
    return kind & 2 ? sub_bits(a, b, c, 16) : add_bits(a, b, c, 16);
}

static u32 table_cf(void) {
    u32 op = next8(), address;
    u16 *to;
    if (op < 0x40) {                    /* BA or HL with any of the four */
        u32 kind = op >> 2 & 7;
        if (kind == 4 || kind == 5 || kind == 7) goto unknown;
        to = &cpu.r[op >> 5];
        *to = (u16)sum16(kind, *to, cpu.r[op & 3]);
        return 16;
    }
    if (op < 0x60) {                    /* IX, IY or SP with BA or HL */
        static const u8 kinds[4] = { 0, 2, 8, 6 };
        u32 kind = kinds[op >> 3 & 3], which = op >> 1 & 3;
        if (which == 3 || kind == 8 || (kind == 6 && which != 2)) goto unknown;
        to = which == 2 ? &cpu.sp : &cpu.r[IX + which];
        *to = (u16)sum16(kind, *to, cpu.r[op & 1]);
        return 16;
    }
    if (op < 0x64) {
        to = &cpu.r[op & 1];
        *to = (u16)sum16(op & 2 ? 3 : 1, *to, next16());
        return 16;
    }
    if (op >= 0x70 && op < 0x78) {
        address = (cpu.sp + near()) & 0xFFFF;
        if (op & 4) write16(address, cpu.r[op & 3]);
        else cpu.r[op & 3] = (u16)read16(address);
        return 24;
    }
    if (op >= 0xC0 && op < 0xE0 && (op & 0x18) != 8) {
        address = op < 0xC8 ? at_hl() : op < 0xD8 ? at_ix() : at_iy();
        if (op & 4) write16(address, cpu.r[op & 3]);
        else cpu.r[op & 3] = (u16)read16(address);
        return 20;
    }
    if (op >= 0xE0 && op < 0xF0) { cpu.r[op >> 2 & 3] = cpu.r[op & 3]; return 8; }
    switch (op) {
    case 0x68: cpu.sp = (u16)sum16(0, cpu.sp, next16()); return 16;
    case 0x6A: cpu.sp = (u16)sum16(2, cpu.sp, next16()); return 16;
    case 0x6C: sum16(6, cpu.sp, next16()); return 16;
    case 0x6E: cpu.sp = (u16)next16(); return 16;
    case 0x78: cpu.sp = (u16)read16(at_plain()); return 24;
    case 0x7C: write16(at_plain(), cpu.sp); return 24;
    case 0xB0: case 0xB1: case 0xB2: case 0xB3: push(REG8[op & 3]); return 12;
    case 0xB4: case 0xB5: case 0xB6: case 0xB7: REG8[op & 3] = (u8)pop(); return 12;
    case 0xB8: case 0xB9:
        push16(cpu.r[BA]);
        push16(cpu.r[HL]);
        push16(cpu.r[IX]);
        push16(cpu.r[IY]);
        push(cpu.br);
        if (op == 0xB8) return 48;
        push(cpu.ep);
        push(cpu.xp);
        push(cpu.yp);
        return 60;
    case 0xBC: case 0xBD:
        if (op == 0xBD) {
            cpu.yp = (u8)pop();
            cpu.xp = (u8)pop();
            cpu.ep = (u8)pop();
        }
        cpu.br = (u8)pop();
        cpu.r[IY] = (u16)pop16();
        cpu.r[IX] = (u16)pop16();
        cpu.r[HL] = (u16)pop16();
        cpu.r[BA] = (u16)pop16();
        return op == 0xBC ? 32 : 40;
    case 0xF0: case 0xF1: case 0xF2: case 0xF3: cpu.sp = cpu.r[op & 3]; return 8;
    case 0xF4: cpu.r[HL] = cpu.sp; return 8;
    case 0xF5: cpu.r[HL] = cpu.pc; return 8;
    case 0xF8: cpu.r[BA] = cpu.sp; return 8;
    case 0xF9: cpu.r[BA] = cpu.pc; return 8;
    case 0xFA: cpu.r[IX] = cpu.sp; return 8;
    case 0xFE: cpu.r[IY] = cpu.sp; return 8;
    default: break;
    }
unknown:
    emu_note("unknown instruction", 0xCF00 | op);
    return 8;
}

/* Instructions 0x80 to 0xFF, but for CE and CF. */
static u32 upper_half(u32 op) {
    static const u8 bits[4] = { AND, OR, XOR, CP };
    u32 address, v;
    u8 t;
    switch (op) {
    case 0x80: case 0x81: case 0x82: case 0x83: count8(&REG8[op & 3], 1); return 8;
    case 0x88: case 0x89: case 0x8A: case 0x8B: count8(&REG8[op & 3], ~0u); return 8;
    case 0x84: count8(&cpu.br, 1); return 8;
    case 0x8C: count8(&cpu.br, ~0u); return 8;
    case 0x85: case 0x8D: case 0x86: case 0x8E:
        address = op & 1 ? at_br() : at_hl();
        pm_write(address, count_zero((pm_read(address) + (op & 8 ? ~0u : 1)) & 0xFF));
        return op & 1 ? 16 : 12;
    case 0x87: count16(&cpu.sp, 1); return 8;
    case 0x8F: count16(&cpu.sp, ~0u); return 8;
    case 0x90: case 0x91: case 0x92: case 0x93: count16(&cpu.r[op & 3], 1); return 8;
    case 0x98: case 0x99: case 0x9A: case 0x9B: count16(&cpu.r[op & 3], ~0u); return 8;
    case 0x94: logic(REG8[A] & REG8[B]); return 8;
    case 0x95: v = pm_read(at_hl()); logic(v & next8()); return 12;
    case 0x96: logic(REG8[A] & next8()); return 8;
    case 0x97: logic(REG8[B] & next8()); return 8;
    case 0x9C: cpu.sc &= (u8)next8(); cpu.hold = 1; return 12;
    case 0x9D: cpu.sc |= (u8)next8(); cpu.hold = 1; return 12;
    case 0x9E: cpu.sc ^= (u8)next8(); cpu.hold = 1; return 12;
    case 0x9F: cpu.sc = (u8)next8(); cpu.hold = 1; return 12;
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: push16(cpu.r[op & 3]); return 16;
    case 0xA4: push(cpu.br); return 12;
    case 0xA5: push(cpu.ep); return 12;
    case 0xA6: push(cpu.xp); push(cpu.yp); return 16;
    case 0xA7: push(cpu.sc); return 12;
    case 0xA8: case 0xA9: case 0xAA: case 0xAB: cpu.r[op & 3] = (u16)pop16(); return 12;
    case 0xAC: cpu.br = (u8)pop(); return 8;
    case 0xAD: cpu.ep = (u8)pop(); return 8;
    case 0xAE: cpu.yp = (u8)pop(); cpu.xp = (u8)pop(); return 12;
    case 0xAF: cpu.sc = (u8)pop(); cpu.hold = 1; return 8;
    case 0xB0: case 0xB1: case 0xB2: case 0xB3: REG8[op & 3] = (u8)next8(); return 8;
    case 0xB4: cpu.br = (u8)next8(); return 8;
    case 0xB5: pm_write(at_hl(), next8()); return 12;
    case 0xB6: pm_write(at_ix(), next8()); return 12;
    case 0xB7: pm_write(at_iy(), next8()); return 12;
    case 0xB8: case 0xB9: case 0xBA: case 0xBB:
        cpu.r[op & 3] = (u16)read16(at_plain());
        return 20;
    case 0xBC: case 0xBD: case 0xBE: case 0xBF:
        write16(at_plain(), cpu.r[op & 3]);
        return 20;
    case 0xC0: case 0xC1: case 0xC2: case 0xC3:
        cpu.r[op & 3] = (u16)sum16(0, cpu.r[op & 3], next16());
        return 12;
    case 0xC4: case 0xC5: case 0xC6: case 0xC7: cpu.r[op & 3] = (u16)next16(); return 12;
    case 0xC8: case 0xC9: case 0xCA: swap16(&cpu.r[BA], &cpu.r[op - 0xC7]); return 12;
    case 0xCB: swap16(&cpu.r[BA], &cpu.sp); return 12;
    case 0xCC: t = REG8[A]; REG8[A] = REG8[B]; REG8[B] = t; return 8;
    case 0xCD:
        address = at_hl();
        t = pm_read(address);
        pm_write(address, REG8[A]);
        REG8[A] = t;
        return 12;
    case 0xD0: case 0xD1: case 0xD2: case 0xD3:
        cpu.r[op & 3] = (u16)sum16(2, cpu.r[op & 3], next16());
        return 12;
    case 0xD4: case 0xD5: case 0xD6: case 0xD7: sum16(6, cpu.r[op & 3], next16()); return 12;
    case 0xD8: case 0xD9: case 0xDA: case 0xDB:
        address = at_br();
        v = pm_read(address);
        v = sum8(bits[op & 3], v, next8());
        if (op == 0xDB) return 16;
        pm_write(address, v);
        return 20;
    case 0xDC: v = pm_read(at_br()); logic(v & next8()); return 16;
    case 0xDD: address = at_br(); pm_write(address, next8()); return 16;
    case 0xDE: REG8[A] = (u8)(REG8[B] << 4 | (REG8[A] & 15)); return 8;
    case 0xDF: REG8[B] = REG8[A] >> 4; REG8[A] &= 15; return 8;
    case 0xE0: case 0xE1: case 0xE2: case 0xE3:
        v = near();
        return branch(v, simple_condition(op & 3), 1) ? 20 : 8;
    case 0xE4: case 0xE5: case 0xE6: case 0xE7:
        v = near();
        branch(v, simple_condition(op & 3), 0);
        return 8;
    case 0xE8: case 0xE9: case 0xEA: case 0xEB:
        v = next16();
        return branch(v, simple_condition(op & 3), 1) ? 24 : 12;
    case 0xEC: case 0xED: case 0xEE: case 0xEF:
        v = next16();
        branch(v, simple_condition(op & 3), 0);
        return 12;
    case 0xF0: v = near(); branch(v, 1, 1); return 20;
    case 0xF1: v = near(); branch(v, 1, 0); return 8;
    case 0xF2: v = next16(); branch(v, 1, 1); return 24;
    case 0xF3: v = next16(); branch(v, 1, 0); return 12;
    case 0xF4: jump(cpu.r[HL]); return 8;
    case 0xF5: v = near(); count8(&REG8[B], ~0u); branch(v, REG8[B], 0); return 16;
    case 0xF6: REG8[A] = (u8)(REG8[A] << 4 | REG8[A] >> 4); return 8;
    case 0xF7:
        address = at_hl();
        v = pm_read(address);
        pm_write(address, (v << 4 | v >> 4) & 0xFF);
        return 12;
    case 0xF8: return_now(); return 8;
    case 0xF9:                          /* a waiting interrupt can't starve the program */
        cpu.sc = (u8)pop();
        return_now();
        cpu.hold = 1;
        return 8;
    case 0xFA: return_now(); cpu.pc += 2; return 8;
    case 0xFB: address = at_plain(); v = read16(address); push_return(); jump(v); return 20;
    case 0xFC: system_call(next8(), 1); return 20;
    case 0xFD: system_call(next8(), 0); return 8;
    case 0xFF: return 8;
    default: emu_note("unknown instruction", op); return 8;
    }
}

/* One instruction; returns its cycles. */
static u32 step(void) {
    u32 op = next8(), low = op & 7, address, v;
    if (op < 0x40) {                    /* sums with A */
        static const u8 cycles[8] = { 8, 8, 8, 8, 12, 16, 8, 8 };
        v = low < 2 ? REG8[low] : low == 2 ? next8() : low == 3 ? pm_read(at_hl())
            : pm_read(low == 4 ? at_br() : low == 5 ? at_plain() : low == 6 ? at_ix() : at_iy());
        REG8[A] = (u8)sum8(op >> 3, REG8[A], v);
        return cycles[low];
    }
    if (op < 0x60) {                    /* moves into a register */
        REG8[op >> 3 & 3] = low < 4 ? REG8[low] : pm_read(source_address(low));
        return low < 4 ? 4 : low == 4 ? 12 : 8;
    }
    if (op < 0x80) {                    /* moves into memory */
        u32 to = op >> 3 & 3;           /* [IX], [HL], [IY], [BR+n] */
        if (op == 0x7C) { emu_note("unknown instruction", op); return 8; }
        if (to == 3) {
            address = at_br();
            v = low < 4 ? REG8[low] : pm_read(source_address(low));
            pm_write(address, v);
            return low < 4 ? 12 : 16;
        }
        v = low < 4 ? REG8[low] : pm_read(source_address(low));
        pm_write(to == 0 ? at_ix() : to == 1 ? at_hl() : at_iy(), v);
        return low < 4 ? 8 : low == 4 ? 16 : 12;
    }
    if (op == 0xCE) return table_ce();
    if (op == 0xCF) return table_cf();
    return upper_half(op);
}

/* Adds an instruction's time, shorter when overclocked. */
static void spend(u32 cycles) {
    if (pm_speed != 100) {
        cycles = cycles * 100 + pm_speed_rest;
        pm_speed_rest = cycles % pm_speed;
        cycles /= pm_speed;
    }
    pm.now += (s32)cycles;
}

void pm_cpu_run(void) {
    while (pm.now < pm_until) {
        if (pm.asleep) { pm.now = pm_until; return; }
        if (cpu.hold) cpu.hold = 0;
        else if (pm_irq_level > cpu.sc >> 6) pm_cpu_interrupt(pm_irq_waiting(), pm_irq_level);
        if (cpu.halted || cpu.dead) { pm.now = pm_until; return; }
        spend(step());
    }
}
