/*
 * snes_spc7110.c — the SPC7110 (Tengai Makyou Zero, Momotarou Dentetsu Happy,
 * Super Power League 4): a memory mapper, a graphics decompressor, a reader for
 * its data ROM and a multiply/divide unit.
 *
 * Original code, written from public hardware documentation; the compressed
 * format is known thanks to neviksti and Andreas Naive. The first 1 MiB of the
 * ROM is the program, at $C0-$CF; the rest is data, which shows 1 MiB at a time
 * at $D0, $E0 and $F0 and is what the chip itself reads. A 7 MiB file (a
 * translation) has 1 MiB more, at $40-$4F.
 *
 * The decompressor is a binary arithmetic decoder whose contexts are the pixels
 * already decoded nearby. Its output, 8 pixels at a time in 1, 2 or 4
 * bitplanes, comes through $4800, also seen in all of bank $50. The chip's
 * answers are ready at once here.
 */
#include "snes.h"

#define S g.spc

static const u8 *sp_rom;                  /* 0: no SPC7110 on the board */
static u32 sp_size;                       /* the data ROM's */

#define PROGRAM 0x100000u

/* The game's ROM, whose first 1 MiB isn't data; no ROM means no chip. */
void spc_setup(const u8 *rom_in, u32 size) {
    sp_rom = rom_in;
    sp_size = size > 0x600000 ? 0x500000 : size - PROGRAM;
}
u32 spc_cart(void) { return sp_rom != 0; }

void spc_reset(void) {
    memset(&S, 0, sizeof S);
    S.reg[0x32] = 1;
    S.reg[0x33] = 2;
}

/* ---- the ROMs ---- */

/* Where a data ROM address is in the file, or ~0. $4834 gives the ROM's
 * size, 1 to 8 MiB; a 5 MiB game has 4 of data. */
static u32 data_offset(u32 a) {
    u32 code = S.reg[0x34] & 3;
    if (code != 3 && (a & 0x400000)) return ~0u;
    return PROGRAM + rom_repeat(a & ((PROGRAM << code) - 1), sp_size);
}

/* A byte of the data ROM. */
static u8 data_read(u32 a) {
    u32 o = data_offset(a & 0xFFFFFF);
    return o == ~0u ? 0 : sp_rom[o];
}

/* $C0-$FF, and the upper halves of $00-$3F and $80-$BF; $40-$4F. */
u32 spc_rom_offset(u32 addr) {
    u32 block = addr >> 20 & 3, a = addr & 0xFFFFF;
    if ((addr >> 20) == 4) return 0x600000 + a;
    if (!block) return a;
    /* a 2 MiB program ROM, which no game has */
    if (block == 1 && (S.reg[0x34] & 4)) return a;
    return data_offset((u32)(S.reg[0x30 + block] & 7) << 20 | a);
}

u8 spc_rom_read(u32 addr) {
    u32 o = spc_rom_offset(addr);
    return o == ~0u ? 0 : sp_rom[o];
}

/* $4830 bit 7: the cartridge's RAM can be reached. */
u32 spc_ram_on(void) { return S.reg[0x30] & 0x80; }

/* ---- the decompressor ---- */

/* Each context's state: the unlikely symbol's share of the range, and the
 * next state after an unlikely and after a likely one. */
static const u8 model[53][3] = {
    {90, 1, 1},
    {37, 6, 2},
    {17, 8, 3},
    {8, 10, 4},
    {3, 12, 5},
    {1, 15, 5},
    {90, 7, 7},
    {63, 19, 8},
    {44, 21, 9},
    {32, 22, 10},
    {23, 23, 11},
    {17, 25, 12},
    {12, 26, 13},
    {9, 28, 14},
    {7, 29, 15},
    {5, 31, 16},
    {4, 32, 17},
    {3, 34, 18},
    {2, 35, 5},
    {90, 20, 20},
    {72, 39, 21},
    {58, 40, 22},
    {46, 42, 23},
    {38, 44, 24},
    {31, 45, 25},
    {25, 46, 26},
    {21, 25, 27},
    {17, 26, 28},
    {14, 26, 29},
    {11, 27, 30},
    {9, 28, 31},
    {8, 29, 32},
    {7, 30, 33},
    {5, 31, 34},
    {4, 33, 35},
    {4, 33, 36},
    {3, 34, 37},
    {2, 35, 38},
    {2, 36, 5},
    {88, 39, 40},
    {77, 47, 41},
    {67, 48, 42},
    {59, 49, 43},
    {52, 50, 44},
    {46, 51, 45},
    {41, 44, 46},
    {37, 45, 24},
    {86, 47, 48},
    {79, 47, 49},
    {71, 48, 50},
    {65, 49, 51},
    {60, 50, 52},
    {55, 51, 43},
};

/* `sofar` with one more bit, decoded in this context. */
static u32 bit_in(u32 context, u32 sofar) {
    const u8 *m = model[S.state[context]];
    u32 bit = S.invert[context], limit = S.range - m[0];
    if ((u32)S.value >> 8 >= limit) {                       /* the unlikely one */
        bit ^= 1;
        S.value = (u16)(S.value - (limit << 8));
        S.range = m[0];
        S.state[context] = m[1];
        if (m[0] > 80) S.invert[context] ^= 1;
    } else {
        S.range = (u16)limit;
        if (limit < 128) S.state[context] = m[2];
    }
    while (S.range < 128) {
        if (!S.bits) {
            S.value |= data_read(S.src);
            S.src = (S.src + 1) & 0xFFFFFF;
            S.bits = 8;
        }
        S.range = (u16)(S.range << 1);
        S.value = (u16)(S.value << 1);
        S.bits--;
    }
    return sofar << 1 | bit;
}

/* Moves color x to the front of an order. */
static void to_front(u8 *order, u32 x) {
    u32 i = 0, held = x, t;
    do {
        t = order[i];
        order[i++] = (u8)held;
        held = t;
    } while (held != x && i < 16);
}

/* Which of three neighbors are the same color. */
static u32 alike(u32 a, u32 b, u32 c) {
    return a == b ? (b == c ? 0 : 1) : b == c ? 2 : a == c ? 3 : 4;
}

/* The next 8 pixels, as one byte for each bitplane, to S.row. The decoded
 * bits of a pixel choose a color from an order kept by last use, with the
 * neighbors' colors put first: a, the last pixel (in 4 colors, the one
 * before it); b, the one above; and c, the one before b. */
static void decode_row(void) {
    static const u8 fourth[15] = { 0, 0, 0, 15, 17, 19, 21, 23, 25, 25, 25, 25, 25, 27, 29 };
    u32 i, k, d, n = 1u << S.mode, mask = (1u << n) - 1;
    /* 4 pixels at once, against those 16 back */
    if (S.mode == 0) {
        for (i = 0; i < 30; i += 15) {
            d = bit_in(i, 0);
            d = bit_in(i + 1 + d, d);
            d = bit_in(i + 3 + d, d);
            d = bit_in(i + 7 + d, d);
            S.out = S.out << 4 | ((S.out >> 12 ^ d) & 15);
        }
        S.row[0] = (u8)S.out;
        return;
    }
    for (i = 0; i < 8; i++) {
        u32 a = S.out >> (S.mode == 1 ? 2 : 0) & mask, b = S.out >> 7 * n & mask,
            near = alike(a, b, S.corner);
        u8 order[16];
        if (S.mode == 1) {
            d = bit_in(near, 0);
            d = bit_in(near * 2 + 5 + d, d);
        } else {
            d = bit_in(0, 0);
            d = bit_in(1 + d, d);
            k = d >= 2 ? d + 11 : near + 3 + d * 5;
            d = bit_in(k, d);
            d = bit_in(fourth[k] + (d & 1), d);
        }
        to_front(S.order, a);
        memcpy(order, S.order, 16);
        to_front(order, S.corner);
        to_front(order, b);
        to_front(order, a);
        S.out = S.out << n | order[d];
        S.corner = (u8)b;
    }
    for (k = 0; k < n; k++) {
        u32 v = 0;
        for (i = 0; i < 8; i++) v = v << 1 | (S.out >> ((8 - i) * n - 1 - k) & 1);
        S.row[k] = (u8)v;
    }
}

/* $4801-$4804 name an entry in a directory: the mode and where the data is. */
static void directory(void) {
    u32 a = (S.reg[1] | (u32)S.reg[2] << 8 | (u32)S.reg[3] << 16) + S.reg[4] * 4u;
    S.next_mode = data_read(a);
    S.next_src = (u32)data_read(a + 1) << 16 | (u32)data_read(a + 2) << 8 | data_read(a + 3);
}

/* Starts decompressing at the entry chosen, skipping rows if $480B asks for
 * it. */
static void start(void) {
    u32 i, skip = S.reg[0x0B] & 2 ? S.reg[5] | (u32)S.reg[6] << 8 : 0;
    if (S.next_mode > 2) return;
    S.mode = S.next_mode;
    S.src = S.next_src;
    S.out = 0;
    S.corner = 0;
    S.range = 256;
    S.value = (u16)(data_read(S.src) << 8);
    S.src = (S.src + 1) & 0xFFFFFF;
    S.bits = 0;
    S.pos = 0;
    for (i = 0; i < 16; i++) S.order[i] = (u8)i;
    memset(S.state, 0, sizeof S.state);
    memset(S.invert, 0, sizeof S.invert);
    decode_row();
    while (skip--) decode_row();
    S.reg[0x0C] |= 0x80;
}

/* The next byte. Rows go out as 8 x 8 tiles, the first two bitplanes line
 * by line, then the other two. $4807 can skip rows, to turn a picture. */
static u8 unpacked(void) {
    u32 y, step, v;
    if (!(S.reg[0x0C] & 0x80)) return 0;
    if (!S.pos) for (y = 0; y < 8; y++) {
        if (S.mode == 0) S.tile[y] = S.row[0];
        else { S.tile[y * 2] = S.row[0]; S.tile[y * 2 + 1] = S.row[1]; }
        if (S.mode == 2) { S.tile[y * 2 + 16] = S.row[2]; S.tile[y * 2 + 17] = S.row[3]; }
        for (step = S.reg[0x0B] & 1 ? S.reg[7] : 1; step; step--) decode_row();
    }
    v = S.tile[S.pos];
    S.pos = (u8)((S.pos + 1) & ((8u << S.mode) - 1));
    return (u8)v;
}

/* ---- $4810-$481A: reads the data ROM at a base, with an offset and steps ---- */

/* The address, and a pair of registers as a number. $4818 holds the settings:
 * bit 0 steps by $4816, 1 adds the offset ($4814), 2 and 3 make step and offset
 * signed, 4 steps the offset instead of the address, 5 and 6 say which access
 * adds the offset to the address. */
static u32 base(void) { return S.reg[0x11] | (u32)S.reg[0x12] << 8 | (u32)S.reg[0x13] << 16; }
static void set_base(u32 v) {
    S.reg[0x11] = (u8)v;
    S.reg[0x12] = (u8)(v >> 8);
    S.reg[0x13] = (u8)(v >> 16);
}
static u32 word(u32 r, u32 is_signed) {
    u32 v = S.reg[r] | (u32)S.reg[r + 1] << 8;
    return is_signed ? (u32)(s32)(s16)v : v;
}
static u32 offset(void) { return word(0x14, S.reg[0x18] & 8); }
static void fetch(void) { S.reg[0x10] = data_read(base() + (S.reg[0x18] & 2 ? offset() : 0)); }
static void add_offset(u32 when) {
    if (S.reg[0x18] >> 5 == when) {
        set_base(base() + offset());
        fetch();
    }
}

/* After a read of $4810: on to the next byte. */
static void advance(void) {
    u32 by = S.reg[0x18] & 1 ? word(0x16, S.reg[0x18] & 4) : 1;
    if (S.reg[0x18] & 16) {
        by += offset();
        S.reg[0x14] = (u8)by;
        S.reg[0x15] = (u8)(by >> 8);
    } else set_base(base() + by);
    fetch();
}

/* ---- $4820-$482F: multiply and divide ---- */

/* The result at $4828-$482B. */
static void answer(u32 v) { u32 i; for (i = 0; i < 4; i++) S.reg[0x28 + i] = (u8)(v >> 8 * i); }

/* The multiply and divide unit, with signed numbers if $482E says so. */
static void multiply(void) {
    u32 neg = S.reg[0x2E] & 1;
    answer(word(0x20, neg) * word(0x24, neg));
    S.reg[0x2F] = 1;
}

static void divide(void) {
    u32 n = word(0x20, 0) | word(0x22, 0) << 16, d = word(0x26, 0), q = 0, rest = n;
    if (S.reg[0x2E] & 1) {
        s32 sn = (s32)n, sd = (s16)d;
        /* also the one quotient that doesn't fit */
        if (sd == -1) { q = 0u - n; rest = 0; }
        else if (sd) { q = (u32)(sn / sd); rest = (u32)(sn % sd); }
    } else if (d) { q = n / d; rest = n % d; }
    answer(q);
    S.reg[0x2C] = (u8)rest;
    S.reg[0x2D] = (u8)(rest >> 8);
}

/* ---- the registers, $4800-$483F ---- */

/* Reads a register. $4800 counts $4809 down with each byte given. */
u8 spc_read(u32 a) {
    u32 r = a & 0x3F, v;
    switch (r) {
    case 0x00:
        v = word(0x09, 0) - 1;
        S.reg[0x09] = (u8)v;
        S.reg[0x0A] = (u8)(v >> 8);
        return unpacked();
    case 0x10: v = S.reg[0x10]; advance(); return (u8)v;
    case 0x1A: add_offset(3); return 0;
    case 0x08: return 0;
    default:
        return (r >= 0x0D && r < 0x10) || r == 0x19 || (r > 0x1A && r < 0x20) || r > 0x34
            ? g.mdr
            : S.reg[r];
    }
}

/* The registers, $4800-$4842. The last byte of an address or a number starts
 * the work. */
void spc_write(u32 a, u8 v) {
    u32 r = a & 0x3F;
    switch (r) {
    case 0x00: case 0x08: case 0x0C: case 0x10: case 0x1A: /* these can only be read */
        break;
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2F: break;
    case 0x04: S.reg[r] = v; directory(); break;
    case 0x06:
        S.reg[r] = v;
        S.reg[0x0C] &= 0x7F;
        start();
        break;
    case 0x0B: S.reg[r] = v & 3; break;
    case 0x13: S.reg[r] = v; fetch(); break;
    case 0x14: S.reg[r] = v; add_offset(1); break;
    case 0x15:
        S.reg[r] = v;
        if (S.reg[0x18] & 2) fetch();
        add_offset(2);
        break;
    case 0x18: S.reg[r] = v & 0x7F; fetch(); break;
    case 0x25: S.reg[r] = v; multiply(); break;
    case 0x27: S.reg[r] = v; divide(); break;
    case 0x2E: S.reg[r] = v & 1; break;
    case 0x30: S.reg[r] = v & 0x87; break;
    case 0x31: case 0x32: case 0x33: case 0x34: S.reg[r] = v & 7; break;
    default: S.reg[r] = v; break;
    }
}

/* Values from a save state that index the tables above. */
u32 spc_state_ok(const Spc7110 *s) {
    u32 i;
    if (s->mode > 2 || s->pos >= 8u << s->mode || s->corner > 15 || s->bits > 8 || s->range > 256)
        return 0;
    for (i = 0; i < 32; i++) if (s->state[i] > 52 || s->invert[i] > 1) return 0;
    for (i = 0; i < 16; i++) if (s->order[i] > 15) return 0;
    return 1;
}
