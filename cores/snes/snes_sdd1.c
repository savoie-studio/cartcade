/*
 * snes_sdd1.c — the S-DD1 (Street Fighter Alpha 2, Star Ocean): a memory
 * mapper and a graphics decompressor that feeds DMA transfers.
 *
 * Original code; the format is as Andreas Naive worked it out. The
 * compressed data is a bit stream of Golomb codes. Eight decoders share it,
 * one for each code length; each output bit asks the decoder its context's
 * probability state calls for, and the context comes from bits already
 * decoded in the same bitplane.
 *
 * Registers: $4800 and $4801 each have a bit per DMA channel; a transfer
 * from $C0-$FF on a channel with both set is decompressed, and then loses
 * its $4801 bit. $4804-$4807 choose the 1 MiB ROM banks at $C0, $D0, $E0
 * and $F0.
 */
#include "snes.h"

#define D g.sdd1

static const u8 *sd_rom;                  /* 0: no S-DD1 on the board */
static u32 sd_size;

/* Probability states: code length, next state after a full run of the
 * likely bit, next state after the unlikely one. */
static const u8 evolve[33][3] = {
    {0,25,25}, {0,2,1}, {0,3,1}, {0,4,2}, {0,5,3}, {1,6,4}, {1,7,5}, {1,8,6}, {1,9,7},
    {2,10,8}, {2,11,9}, {2,12,10}, {2,13,11}, {3,14,12}, {3,15,13}, {3,16,14}, {3,17,15},
    {4,18,16}, {4,19,17}, {5,20,18}, {5,21,19}, {6,22,20}, {6,23,21}, {7,24,22}, {7,24,23},
    {0,26,1}, {1,27,2}, {2,28,4}, {3,29,8}, {4,30,12}, {5,31,16}, {6,32,18}, {7,24,22},
};

/* The game's ROM; none means no chip. */
void sdd1_setup(const u8 *rom, u32 size) { sd_rom = rom; sd_size = size; }
u32 sdd1_cart(void) { return sd_rom != 0; }

/* Power on: the first four banks in order. */
void sdd1_reset(void) {
    u32 i;
    for (i = 0; i < 4; i++) D.bank[i] = (u8)i;
}

/* Where an address in $C0-$FF is in the ROM, by the bank registers. */
u32 sdd1_rom_offset(u32 addr) {
    return ((u32)(D.bank[addr >> 20 & 3] & 15) << 20 | (addr & 0xFFFFF)) % sd_size;
}
u8 sdd1_rom_read(u32 addr) { return sd_rom[sdd1_rom_offset(addr)]; }

/* The registers, $4800-$4807: which transfers to unpack, and the ROM banks. */
u8 sdd1_read(u32 reg) {
    switch (reg) {
    case 0x4800: return D.enable;
    case 0x4801: return D.start;
    case 0x4804: case 0x4805: case 0x4806: case 0x4807: return D.bank[reg & 3];
    default: return g.mdr;
    }
}

void sdd1_write(u32 reg, u8 v) {
    switch (reg) {
    case 0x4800: D.enable = v; break;
    case 0x4801: D.start = v; break;
    case 0x4804: case 0x4805: case 0x4806: case 0x4807: D.bank[reg & 3] = v; break;
    default: break;
    }
}

/* ---- the decompressor ---- */

/* The next n (0 to 8) bits of the stream. */
static u32 take(u32 n) {
    u32 two = (u32)sdd1_rom_read(D.src) << 8 | sdd1_rom_read(D.src + 1), end = D.bits + n;
    D.src += end >> 3;
    D.bits = end & 7;
    return two >> (16 - end) & ((1u << n) - 1);
}

/* A decoder's next run of likely bits: a full one, or after a 1 a short one
 * that an unlikely bit ends. The short one's length is sent inverted and
 * lowest bit first. */
static void next_run(u32 len) {
    u32 sent, n = 0, k;
    if (!take(1)) { D.run[len] = (u8)(1u << len); return; }
    sent = take(len);
    for (k = 0; k < len; k++, sent >>= 1) n = n * 2 + !(sent & 1);
    D.run[len] = (u8)n;
    D.miss[len] = 1;
}

/* The next bit in a context. At the end of a run the context moves to
 * another state; in the first two an unlikely bit also swaps which bit is
 * the likely one. */
static u32 context_bit(u32 c) {
    const u8 *e = evolve[D.state[c]];
    u32 len = e[0], likely = D.likely[c], unlikely;
    if (!(D.run[len] | D.miss[len])) next_run(len);
    unlikely = !D.run[len];
    if (unlikely) D.miss[len] = 0; else D.run[len]--;
    if (!(D.run[len] | D.miss[len])) {
        if (unlikely && D.state[c] < 2) D.likely[c] = !likely;
        D.state[c] = e[1 + unlikely];
    }
    return likely ^ unlikely;
}

/* The next bit of the picture. Bits come from the two planes of a pair in
 * turn, and every 128 bits (a tile) from the next pair; in Mode 7 pictures
 * from all eight planes in turn. The context is bits already seen in the
 * same plane: from the line above, and just before. */
static u32 plane_bit(void) {
    static const u8 pairs[3] = { 1, 4, 2 };
    static const u16 above[4] = { 0x1C0, 0x180, 0x0C0, 0x180 };
    u32 pair = D.plane >> 1, seen, bit;
    if (D.planes == 3) D.plane = D.count & 7;
    else {
        if (!D.count) pair = (pair + 1) & (pairs[D.planes] - 1u);
        D.plane = (u8)(pair * 2 + (D.count & 1));
    }
    D.count = (D.count + 1) & 127;
    seen = D.before[D.plane];
    bit = context_bit((D.plane & 1u) * 16 + ((seen & above[D.contexts]) >> 5)
        + (seen & (D.contexts == 3 ? 3 : 1)));
    D.before[D.plane] = (u16)(seen * 2 + bit);
    return bit;
}

/* A DMA transfer starts. Returns 1 when its data is to be decompressed. */
u32 sdd1_dma_start(u32 channel, u32 addr) {
    u32 i;
    u8 head;
    if (!sd_rom || !(D.enable & D.start & (1u << channel)) || addr < 0xC00000) return 0;
    D.src = addr;
    head = sdd1_rom_read(addr);
    D.planes = head >> 6;
    D.contexts = head >> 4 & 3;
    D.bits = 4;
    D.count = 0;
    D.plane = D.planes == 0 ? 1 : D.planes == 1 ? 7 : 3;
    D.have_second = 0;
    for (i = 0; i < 8; i++) {
        D.run[i] = 0;
        D.miss[i] = 0;
        D.before[i] = 0;
    }
    for (i = 0; i < 32; i++) { D.state[i] = 0; D.likely[i] = 0; }
    return 1;
}

/* The next decompressed byte. Bitplanes come in pairs: eight bits of each are
 * decoded together, and the second byte waits its turn. */
u8 sdd1_dma_byte(void) {
    u32 i, a = 0, b = 0;
    if (D.planes == 3) {
        for (i = 0; i < 8; i++) a |= plane_bit() << i;
        return (u8)a;
    }
    if (D.have_second) { D.have_second = 0; return D.second; }
    for (i = 0; i < 8; i++) { a = a << 1 | plane_bit(); b = b << 1 | plane_bit(); }
    D.second = (u8)b;
    D.have_second = 1;
    return (u8)a;
}

/* The transfer is over, and with it the channel's $4801 bit. */
void sdd1_dma_end(u32 channel) { D.start &= (u8)~(1u << channel); D.active = 0; }

/* Values from a save state that index the tables above. */
u32 sdd1_state_ok(const Sdd1 *s) {
    u32 i;
    if (s->bits > 7 || s->plane > 7 || s->planes > 3 || s->contexts > 3) return 0;
    for (i = 0; i < 32; i++) if (s->state[i] > 32) return 0;
    return 1;
}
