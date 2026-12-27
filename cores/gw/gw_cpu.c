/*
 * gw_cpu.c — Sharp's SM5A, SM510, SM511 and SM512: a 4-bit processor, a
 * clock divider and a screen driver on one chip.
 *
 * Original code. What the chips do was learned from MAME's sm510 sources,
 * read as a description (docs/IDEAS.md).
 */
#include "gw.h"

/* ------------------------------------------------------------- shared */

/* The low 6 bits of the program counter don't count up: they shift right,
 * and a bit made from the two lowest comes in at the top. */
static u32 next_pc(u32 pc) {
    u32 in = ((pc ^ pc >> 1) & 1) ^ 1;
    return (pc & ~0x3Fu) | (pc >> 1 & 0x1F) | in << 5;
}

/* The SM5A has 1,856 bytes; its last page is there four times. */
static u32 program(u32 at) {
    if (gw_chip == SM5A) return gw_program[at >= 0x700 ? 0x700 | (at & 0x3F) : at];
    return gw_program[at & 0xFFF];
}

static u32 fetch(void) {
    u32 v = program(gw.pc);
    gw.pc = (u16)next_pc(gw.pc);
    gw.wait += gw.clock_div;
    return v;
}

/* The nibble of memory pointed to. The SM5A has 5 rows of 13. */
static u8 *ram(void) {
    u32 row = gw.bm, column = gw.bl;
    if (gw_chip == SM5A) {
        if (row > 4) row = 4;
        if (column > 12) column = 12;
    } else if (gw.high_ram) {
        row |= 4;
    }
    return &gw.ram[row << 4 | column];
}
static u32 ram_read(void) { return *ram() & 15; }

static void push(void) {
    gw.stack[1] = gw.stack[0];
    gw.stack[0] = gw.pc;
}

static void skip_if(u32 yes) { if (yes) gw.skip = 1; }

/* Moves the pointer along its row. Both ways skip at the end, which on the
 * SM5A going up is halfway. */
static void pointer_up(void) {
    gw.bl = (gw.bl + 1) & 15;
    skip_if(gw.bl == (gw_chip == SM5A ? 8 : 0));
}
static void pointer_down(void) {
    gw.bl = (gw.bl - 1) & 15;
    skip_if(gw.bl == 15);
}

/* Adds, and skips when it doesn't fit, except for adding 10: that is how
 * programs count in tens. */
static void add_constant(u32 n) {
    u32 sum = gw.acc + n;
    gw.acc = sum & 15;
    skip_if(n != 10 && sum > 15);
}

/* The instructions that are the same on every chip. Returns 0 for others. */
static u32 run_shared(u32 op, u32 before) {
    u32 n = op & 3, v;
    u8 *m;
    switch (op >> 4) {
    case 0x1:
        if ((op & 12) == 8) {                       /* load */
            gw.acc = ram_read();
            gw.bm ^= n;
            return 1;
        }
        m = ram();                                  /* exchange */
        v = *m & 15;
        *m = gw.acc;
        gw.acc = (u8)v;
        gw.bm ^= n;
        if ((op & 12) == 4) pointer_up();
        if ((op & 12) == 12) pointer_down();
        return 1;
    case 0x2:                                       /* only the first of several counts */
        if (before >> 4 != 2) gw.acc = op & 15;
        return 1;
    case 0x3: add_constant(op & 15); return 1;
    }
    switch (op) {
    case 0x04: case 0x05: case 0x06: case 0x07: *ram() &= (u8)~(1u << n); return 1;
    case 0x0C: case 0x0D: case 0x0E: case 0x0F: *ram() |= (u8)(1u << n); return 1;
    case 0x08: gw.acc = (gw.acc + ram_read()) & 15; return 1;
    case 0x09:
        v = gw.acc + ram_read() + gw.carry;
        gw.acc = v & 15;
        gw.carry = (u8)(v >> 4);
        skip_if(gw.carry);
        return 1;
    case 0x0A: gw.acc ^= 15; return 1;
    case 0x0B: v = gw.acc; gw.acc = gw.bl; gw.bl = (u8)v; return 1;
    case 0x51: skip_if(gw_read_b()); return 1;
    case 0x52: skip_if(!gw.carry); return 1;
    case 0x53: skip_if(gw.acc == ram_read()); return 1;
    case 0x54: case 0x55: case 0x56: case 0x57: skip_if(ram_read() >> n & 1); return 1;
    case 0x58: skip_if(!gw.second); gw.second = 0; return 1;
    case 0x5A: skip_if(!gw.acc); return 1;
    case 0x5B: skip_if(gw.acc == gw.bl); return 1;
    case 0x64: pointer_up(); return 1;
    case 0x66: gw.carry = 0; return 1;
    case 0x67: gw.carry = 1; return 1;
    case 0x6C: pointer_down(); return 1;
    }
    return 0;
}

/* --------------------------------------------------------------- SM5A */

/* What a digit looks like on its 4 outputs, in two halves; the last rows
 * are for the second half (CN on). */
static const u8 digits[32] = {
    14, 0, 12, 8, 2, 10, 14, 2, 14, 10, 0, 0, 2, 10, 2, 2,
    11, 9, 7, 15, 13, 14, 14, 11, 15, 15, 4, 0, 13, 14, 4, 0,
};
static u32 digit(void) {
    u32 second_half = gw.bp >> 3 & 1;
    return digits[second_half << 4 | gw.acc] | (second_half ? 0 : gw.mx);
}

static void shift_out(u32 v) {
    memmove(gw.out_next, gw.out_next + 1, 8);
    gw.out_next[8] = (u8)v;
}

static void run_sm5a(u32 op, u32 argument, u32 before) {
    u32 page = gw.stack[0] >> 6 & 15;               /* where SSR put it */
    if (op >= 0xC0) {                               /* call */
        if (gw.in_sub) {
            gw.pc = (u16)((gw.pc & ~0xFFu) | (op << 2 & 0xC0) | (op & 15));
            return;
        }
        gw.in_sub = 1;
        push();
        gw.pc = (u16)(before >> 4 == 7 ? (u32)gw.cb << 10 | page << 6 | (op & 63)
                                       : 0x400 | (op & 63));
        return;
    }
    if (op >= 0x80) {                               /* jump */
        gw.pc = (u16)(gw.in_sub ? (gw.pc & ~63u) | (op & 63)
                                : (u32)gw.cb << 10 | page << 6 | (op & 63));
        return;
    }
    if (op >= 0x70) {
        gw.stack[0] = (u16)((gw.stack[0] & ~0x3C0u) | (op & 15) << 6);
        return;
    }
    if (op >> 4 == 4) {
        gw.bm = op & 3;
        gw.bl = (op >> 2 & 3) | (op & 12 ? 8 : 0);
        return;
    }
    if (run_shared(op, before)) return;
    switch (op) {
    case 0x00: break;
    case 0x01: gw.r = gw.acc; break;
    case 0x02: gw.bm |= 4; break;
    case 0x03: gw.bp = gw.acc; break;
    case 0x50: skip_if(gw_read_ba()); break;
    case 0x59: memcpy(gw.out + 7, gw.out_next + 7, 2); break;
    case 0x5C: memcpy(gw.out, gw.out_next, 9); break;
    case 0x5D: shift_out(digit()); break;
    case 0x5E:
        if (argument == 0) gw.halted = 1;
        else if (argument == 4) gw.acc = gw.divider >> 11 & 15;
        else emu_note("unknown instruction 5E", argument);
        break;
    case 0x5F: gw.bl = argument & 15; gw.bm = argument >> 4 & 7; break;
    case 0x60: gw.bp ^= 8; break;
    case 0x61: gw.out_next[7] = gw.out_next[8]; gw.out_next[8] = (u8)digit(); break;
    case 0x62: shift_out(gw.acc & 7); break;
    case 0x63: shift_out(gw.acc | 8); break;
    case 0x65: gw.divider &= 0x3F; break;
    case 0x68: gw.mx = gw.acc = 0; break;
    case 0x69: gw.mx = 1; break;
    case 0x6A: gw.acc = (u8)gw_read_k(); break;
    case 0x6B: gw.bm &= 3; break;
    case 0x6D: gw.cb ^= 1; break;
    case 0x6E: case 0x6F:
        gw.in_sub = 0;
        gw.pc = gw.stack[0];
        skip_if(op == 0x6F);
        break;
    default: emu_note("unknown instruction", op);
    }
}

/* ------------------------------------------------ SM510, SM511, SM512 */

static void jump_far(u32 page, u32 to) { gw.pc = (u16)((to & 0xC0) << 4 | page << 6 | (to & 63)); }

static void shift_w(u32 bit) {
    gw.w = (u8)(gw.w << 1 | bit);
    if (gw_chip == SM510) gw.s = gw.w;
}

static void return_to(u32 skipping) {
    gw.pc = gw.stack[0];
    gw.stack[0] = gw.stack[1];
    skip_if(skipping);
}

static void rotate(void) {
    u32 low = gw.acc & 1;
    gw.acc = (u8)(gw.acc >> 1 | gw.carry << 3);
    gw.carry = (u8)low;
}

/* The instructions whose places the SM511 and SM512 use for others. */
static void run_sm510_only(u32 op) {
    switch (op) {
    case 0x00: break;
    case 0x01: gw.bp = gw.acc; break;
    case 0x60: gw.y = gw.acc; break;
    case 0x61: gw.r = gw.acc; break;
    case 0x68: skip_if(gw.divider >> 14 & 1); break;
    case 0x69: skip_if(gw.divider >> 11 & 1); break;
    case 0x6A: gw.acc = (u8)gw_read_k(); break;
    case 0x6B: rotate(); break;
    case 0x6D: gw.bleeder = gw.carry; break;
    default: emu_note("unknown instruction", op);
    }
}

static void run_sm511_only(u32 op, u32 argument) {
    switch (op) {
    case 0x00: rotate(); break;
    case 0x01: gw.acc = gw.divider >> 11 & 15; break;
    case 0x50: gw.acc = (u8)gw_read_k(); break;
    case 0x5C: gw.x = gw.acc; break;
    case 0x61: gw.melody_at = (u8)argument; gw.melody_step = 0; break;
    case 0x6D: gw.s = gw.w; break;
    case 0x60:
        switch (argument) {
        case 0x30: gw.melody_on = 0; break;
        case 0x31: gw.melody_on = 1; break;
        case 0x32: skip_if(gw.melody_end); gw.melody_end = 0; break;
        case 0x33: gw.y = gw.acc; break;
        case 0x34: gw.bleeder = gw.carry; break;
        case 0x35: gw.bp = gw.acc; break;
        case 0x36: gw.clock_div = 2; break;
        case 0x37: gw.clock_div = 4; break;
        default: emu_note("unknown instruction 60", argument);
        }
        break;
    default: emu_note("unknown instruction", op);
    }
}

static void run_sm510(u32 op, u32 argument, u32 before, u32 at) {
    if (op >= 0xC0) {                               /* call through the table in page 0 */
        u32 to = program(op & 63);
        push();
        gw.wait += gw.clock_div;
        jump_far(4, to);
        return;
    }
    if (op >= 0x80) { gw.pc = (u16)((gw.pc & ~63u) | (op & 63)); return; }
    if (gw_chip == SM510 ? op >= 0x7C : op >> 2 == 0x68 >> 2) {
        push();
        jump_far(op & 3, argument);
        return;
    }
    if (op >= 0x70) { jump_far(op & 15, argument); return; }
    if (op >> 4 == 4) {
        gw.bm = (gw.bm & 4) | (op & 3);
        gw.bl = (op >> 2 & 3) | (op & 12 ? 12 : 0);
        return;
    }
    if (run_shared(op, before)) return;
    switch (op) {
    case 0x02: break;                               /* SBM: see step() */
    case 0x03: gw.pc = (u16)((at & ~15u) | gw.acc); break;
    case 0x59: gw.l = gw.acc; break;
    case 0x5D: gw.halted = 1; break;
    case 0x5E: skip_if(gw_read_ba()); break;
    case 0x5F: gw.bl = argument & 15; gw.bm = argument >> 4 & 7; break;
    case 0x62: shift_w(0); break;
    case 0x63: shift_w(1); break;
    case 0x65: gw.divider = 0; break;
    case 0x6E: return_to(0); break;
    case 0x6F: return_to(1); break;
    default:
        if (gw_chip == SM510) run_sm510_only(op);
        else run_sm511_only(op, argument);
    }
}

/* ------------------------------------------------------------ running */

static u32 has_argument(u32 op) {
    if (op == 0x5F) return 1;
    if (gw_chip == SM5A) return op == 0x5E;
    if (op >> 4 == 7) return 1;
    return gw_chip != SM510 && (op == 0x60 || op == 0x61 || op >> 2 == 0x68 >> 2);
}

static void step(void) {
    u32 at = gw.pc, before = gw.op, op = fetch(), argument = has_argument(op) ? fetch() : 0;
    if (gw.skip) {                                  /* read, but not done */
        gw.skip = 0;
        gw.op = 0;
        gw.high_ram = 0;
        return;
    }
    gw.op = (u8)op;
    if (gw_chip == SM5A) {
        run_sm5a(op, argument, before);
        return;
    }
    run_sm510(op, argument, before, at);
    gw.high_ram = op == 0x02;                       /* for the next instruction alone */
}

/* The melody chip in the SM511 and SM512 plays notes from its own memory:
 * bits 0 to 3 are the note (1 ends the tune), bit 4 an octave up, bit 5 a
 * note twice as long. A note is a square wave whose four quarters differ by
 * a tick, for a better tune. */
static void melody_tick(void) {
    static const u8 quarters[4][12] = {
        { 7, 8, 8, 9, 9, 10, 11, 11, 12, 13, 14, 14 },
        { 8, 8, 9, 9, 10, 11, 11, 12, 13, 13, 14, 15 },
        { 8, 8, 9, 9, 10, 10, 11, 12, 12, 13, 14, 15 },
        { 8, 9, 9, 10, 10, 11, 11, 12, 13, 14, 14, 15 },
    };
    u32 command = gw_melody[gw.melody_at], note = command & 15, out = 0;
    if (note >= 2 && note <= 13) {
        out = gw.melody_phase & gw.melody_on & 1;
        if (++gw.melody_count >= quarters[gw.melody_phase][note - 2] << (command & 16 ? 0 : 1)) {
            gw.melody_count = 0;
            gw.melody_phase = (gw.melody_phase + 1) & 3;
        }
    } else if (note == 1) {
        gw.melody_end = 1;
    }
    if (!(gw.divider & 0x7F)) {
        gw.melody_step = (gw.melody_step + 1) & (command & 32 ? 31 : 15);
        if (!gw.melody_step) gw.melody_at++;
    }
    gw.sound_level = (u8)out;
}

void gw_cpu_tick(void) {
    gw.divider = (gw.divider + 1) & 0x7FFF;
    if (!gw.divider) gw.second = 1;
    if (gw_chip == SM511 || gw_chip == SM512) melody_tick();
    if (gw.wait) gw.wait--;
    if (gw.wait) return;
    if (gw.halted) {                                /* until a button or a new second */
        if (!gw.second && !gw_read_k()) return;
        gw.halted = 0;
        gw.wait = gw.clock_div;
        gw.pc = gw_chip == SM5A ? 0 : 0x400;
        gw.cb = 0;
        return;
    }
    step();
}

/* As the ACL switch does on the back. The rest is as it was. */
void gw_cpu_reset(void) {
    gw.skip = gw.halted = gw.op = gw.high_ram = 0;
    gw.wait = 0;
    gw.bp = 1;
    gw.bleeder = gw.y = gw.melody_on = 0;
    gw.clock_div = gw_chip == SM511 || gw_chip == SM512 ? 4 : 2;
    gw.r = 0;
    gw.pc = 0xDC0;
    if (gw_chip == SM5A) {
        gw.pc = gw.stack[0] = 0x3C0;
        gw.r = 15;
        gw.second = 1;
        gw.divider = 0;
        gw.l = gw.x = gw.mx = gw.cb = gw.in_sub = 0;
        memset(gw.out, 0, sizeof gw.out);
        memset(gw.out_next, 0, sizeof gw.out_next);
    }
}

u32 gw_segment_on(u32 number) {
    u32 group = number >> 6, pin = number >> 2 & 15, common = number & 3;
    static const u8 rows[4] = { 6, 7, 0, 5 };       /* where in memory each group is */
    if (!(gw.bp & 1)) return 0;
    if (gw_chip == SM5A) {
        if (number >= 72) return 0;
        return (number & 1 ? gw.out_next : gw.out)[number >> 3] >> (number >> 1 & 3) & 1;
    }
    if (gw.bleeder) return 0;
    if (group == 2) {                               /* bs: Y makes L's blink, once a second */
        u32 lit = gw.divider >> 14 ? gw.l & ~gw.y : gw.l;
        return pin == 0 ? lit >> common & 1 : pin == 1 ? gw.x >> common & 1 : 0;
    }
    if (group == 3 && gw_chip != SM512) return 0;
    return gw.ram[rows[group] << 4 | pin] >> common & 1;
}
