/*
 * gba_ereader.c — the e-Reader: a cartridge with a small camera that reads
 * the dots printed along the edge of a card as it is pulled through.
 *
 * The host hands over what one strip of dots holds (emu_card_scan). Once the
 * e-Reader's program turns its camera on, the strip moves past, and the
 * program films it, finds the dots and puts their errors right as it would
 * with a card.
 *
 * What it knows of the hardware and of the dots comes from GBATEK, but for
 * one thing: the program takes black dots as ones, not as zeros. Not
 * documented there, and chosen here: how long a line of the picture takes,
 * and how fast the card moves.
 */
#include "gba.h"

/* The picture: 320 x 246 dots, black or white, and the time between two. */
#define CAM_W 320
#define CAM_H 246u
#define CAM_LINES 280u          /* with those that aren't sent */
#define CAM_LINE_CYCLES 1032u   /* 320 dots and 196 of pause, at 8 MHz */

#define DOT 3                   /* one printed dot, as the camera sees it */
#define STRIP_TOP 63            /* where the strip is in the picture, and */
#define STRIP_ROWS 40           /* how many dots high it is */
#define BLOCK_DOTS 35           /* across, with one of its two address columns */
#define BLOCK_BYTES 104
#define CARD_WAIT 12u           /* pictures of an empty slot before the card comes */
#define CARD_STEP 20            /* how far it moves between two pictures: half as fast */
                                /* as the program was seen to manage */

#define IRQ_CARTRIDGE 0x2000

/* Control register 0 (0x0E00FFB0) and 1. */
enum { SIO_DATA = 1, SIO_CLOCK = 2, SIO_OUT = 4, LIGHT_ON = 8, SCAN_ON = 16, POWER_ON = 64 };
enum { LINE_READY = 2 };

/* What the bytes on the camera's serial line are. */
enum { SIO_IDLE, SIO_ADDRESS, SIO_INDEX, SIO_WRITE, SIO_READ };

static u8 card_buf[EREADER_STRIP_MAX];

/* --------------------------------------------------------------- the card */

/* The number printed in the address column at the left of block `block`. */
static u32 address_of(u32 block, u32 short_strip) {
    u32 i, a = 0x3FF, n = block + (short_strip ? 1 : 25);
    for (i = 1; i <= n; i++) {
        a ^= (i & (0u - i)) * 0x769;
        if (!(i & 7)) a ^= 0x769;
        if (!(i & 15)) a ^= 0x769 * 2;
        if (!(i & 31)) a ^= 0x769 * 4 ^ 0x769;
    }
    return a & 0xFFFF;
}

/* One of a block's 1040 data dots. Each half byte is printed as five dots,
 * chosen so that no more than two black ones ever meet. */
static u32 data_dot(u32 block, u32 n) {
    static const u8 five[16] = {
        0x00, 0x01, 0x02, 0x12, 0x04, 0x05, 0x06, 0x16,
        0x08, 0x09, 0x0A, 0x14, 0x0C, 0x0D, 0x11, 0x10 };
    u32 v = g.er_strip[block * BLOCK_BYTES + n / 10];
    return five[n % 10 < 5 ? v >> 4 : v & 15] >> (4 - n % 5) & 1;
}

/* Whether the dot in this column and row of the strip is black.
 *
 * Between the blocks are the address columns, with a round mark above and
 * below. A broken line joins the marks. A block has 3 short rows, 26 long
 * ones, level with the address columns, and 3 short ones. */
static u32 strip_dot(s32 column, s32 row) {
    s32 blocks = (s32)(g.er_strip_size / BLOCK_BYTES), block, x, bit, mark_row;
    if (row < 0 || row >= STRIP_ROWS || column < 0) return 0;

    /* The marks, 5 dots across, without their corners */
    mark_row = row < 5 ? row : row - (STRIP_ROWS - 5);
    if (mark_row >= 0 && mark_row < 5 && column % BLOCK_DOTS < 5)
        return column / BLOCK_DOTS <= blocks
            && ((mark_row && mark_row != 4) || (column % BLOCK_DOTS % 4));

    block = (column - 2) / BLOCK_DOTS;
    x = (column - 2) % BLOCK_DOTS;              /* 0: the address column */
    if (x < 0 || block > blocks) return 0;
    if (x == 0) {
        bit = row - 7;                          /* a dot, 8 blank ones, the number, a blank */
        if (bit < 9 || bit > 24) return bit == 0;
        return address_of((u32)block, g.er_strip_size < EREADER_STRIP_MAX) >> (24 - bit) & 1;
    }
    if (block == blocks) return 0;
    if (row == 2 || row == STRIP_ROWS - 3)
        return (x >= 6 && x <= 16 && !(x & 1)) || (x >= 19 && x <= 29 && (x & 1));
    if (row >= 7 && row < 33) return data_dot((u32)block, 78 + (u32)((row - 7) * 34 + x - 1));
    if (row < 4 || row >= 36 || x < 5 || x > 30) return 0;
    return data_dot((u32)block, (u32)((row < 7 ? row - 4 : row + 4) * 26 + x - 5));
}

/* The strip's length, as the camera sees it. */
static s32 strip_width(void) {
    return (s32)(g.er_strip_size / BLOCK_BYTES * BLOCK_DOTS + 5) * DOT;
}

/* Whether the camera sees black there: a dot, or the empty slot. */
static u32 dark(u32 x, u32 y) {
    s32 on_card = g.er_x + (s32)x;
    if (!g.er_strip_size) return 1;
    if (on_card < -CAM_W / 2 || on_card >= strip_width() + CAM_W / 2) return 1;
    if (on_card < 0) return 0;
    return strip_dot(on_card / DOT, ((s32)y - STRIP_TOP + 3 * DOT) / DOT - 3);
}

/* ------------------------------------------------------------- the camera */

/* The camera's settings travel over two wires, as on an I2C bus: a start, 8
 * bits and an answer for each byte, and a stop. The program writes them and
 * reads some back. Only the memory for them matters here. */
static void serial_byte(void) {
    u32 v = g.er_sio_byte;
    switch (g.er_sio_mode) {
    case SIO_ADDRESS:
        g.er_sio_mode = v == 0x22 ? SIO_INDEX : v == 0x23 ? SIO_READ : SIO_IDLE;
        break;
    case SIO_INDEX:
        g.er_sio_index = (u8)(v & 0x7F);
        g.er_sio_mode = SIO_WRITE;
        break;
    case SIO_WRITE:
        if (g.er_sio_index) g.er_camera[g.er_sio_index] = (u8)v;
        g.er_sio_index = (g.er_sio_index + 1) & 0x7F;
        break;
    default: break;
    }
}

static void serial_write(u32 old, u32 now) {
    u32 data = now & SIO_DATA, was = old & SIO_DATA;
    if (old & now & SIO_CLOCK) {
        if (!(now & SIO_OUT) || data == was) return;
        g.er_sio_mode = data ? SIO_IDLE : SIO_ADDRESS;          /* a stop, or a start */
        g.er_sio_bit = 0;
        return;
    }
    if (!((old ^ now) & SIO_CLOCK) || g.er_sio_mode == SIO_IDLE) return;
    if (now & SIO_CLOCK) {                                      /* a bit is taken */
        if (g.er_sio_bit < 8 && g.er_sio_mode != SIO_READ)
            g.er_sio_byte = (u8)(g.er_sio_byte << 1 | data);
        if (g.er_sio_bit == 8 && g.er_sio_mode == SIO_READ) {
            if (data && (now & SIO_OUT)) g.er_sio_mode = SIO_IDLE;      /* that was the last */
            g.er_sio_index = (g.er_sio_index + 1) & 0x7F;
        }
        g.er_sio_bit++;
        return;
    }
    if (g.er_sio_bit == 9) {
        g.er_sio_bit = 0;
        serial_byte();
    }
}

/* What the camera puts on the data wire: the bits of a byte that is read, and
 * a 0 to answer one that was written. */
static u32 serial_read(void) {
    u32 bit = g.er_sio_bit ? g.er_sio_bit - 1u : 0;
    if (!(g.er_ctrl[0] & SIO_CLOCK)) bit = g.er_sio_bit;
    if (g.er_sio_mode != SIO_READ || bit > 7) return 0;
    return g.er_camera[g.er_sio_index] >> (7 - bit) & 1;
}

static u32 filming(void) {
    u32 on = POWER_ON | SCAN_ON;
    return (g.er_ctrl[0] & on) == on;
}

/* The card leaves the slot. */
static void card_out(void) {
    g.er_whole = g.er_x + CAM_W >= strip_width();
    g.er_strip_size = 0;
}

/* The next picture: the card moves on. */
static void next_picture(void) {
    g.er_line = 0;
    if (!g.er_strip_size) return;
    if (g.er_wait) { g.er_wait--; return; }
    g.er_x += CARD_STEP;
    if (g.er_x >= strip_width() + CAM_W) card_out();
}

/* Cycles until the camera's next line. */
u32 ereader_horizon(u32 most) {
    u32 left = CAM_LINE_CYCLES - g.er_cycles;
    if (!(g.gpio_features & GPIO_EREADER) || !filming()) return most;
    return left < most ? left : most;
}

void ereader_run(u32 cycles) {
    if (!filming()) return;
    for (g.er_cycles += cycles; g.er_cycles >= CAM_LINE_CYCLES; ) {
        g.er_cycles -= CAM_LINE_CYCLES;
        if (++g.er_line >= CAM_LINES) next_picture();
        if (g.er_line >= CAM_H || !(g.er_ctrl[0] & LIGHT_ON)) continue;
        if (!(g.er_ctrl[1] & LINE_READY)) irq_raise(IRQ_CARTRIDGE);
        g.er_ctrl[1] |= LINE_READY;
    }
}

/* ---------------------------------------------------------- its registers */

/* 0x0DF80000 to 0x0DFDFFFF: two plain registers, then the line just filmed,
 * its first dot in the lowest bit of the last byte, black as a 1, and how
 * bright the picture is. */
u32 ereader_read16(u32 addr) {
    u32 i, v = 0, at = addr & 0xFE;
    if (addr >= 0x0DFE0000) return 0xFFFF;
    if (addr < 0x0DFA0000) return g.er_plain;
    if (addr < 0x0DFC0000) return g.er_reset | 4;
    time_sync();
    if (at < 0x28) {
        for (i = 0; i < 16; i++) v |= dark((0x26 - at) * 8 + i, g.er_line) << (i ^ 8);
        return v;
    }
    if (at < 0x88) return g.er_strip_size ? 0x50 : 0;           /* the brightest of a part, */
    return at == 0x88 && g.er_strip_size ? 0x10 : 0;            /* the darkest of it all */
}

void ereader_write16(u32 addr, u32 v) {
    if (addr >= 0x0DF80000 && addr < 0x0DFA0000) g.er_plain = v & 0x0F;
    if (addr >= 0x0DFA0000 && addr < 0x0DFC0000) g.er_reset = v & 0x10A;
}

/* The last 128 bytes of the save memory's space are the camera's control. */
u32 ereader_owns(u32 addr) {
    return (g.gpio_features & GPIO_EREADER) && (addr & 0xFFFF) >= 0xFF80;
}

u32 ereader_read8(u32 addr) {
    u32 at = addr & 0x3F;
    time_sync();
    if (at < 0x30) return g.er_limits[at];
    if (at == 0x30)
        return g.er_ctrl[0] & SIO_OUT ? g.er_ctrl[0] : (g.er_ctrl[0] & ~1u) | serial_read();
    if (at == 0x31) return g.er_ctrl[1] | 0x80;
    return at == 0x32 || at == 0x33 ? g.er_light[at - 0x32] : 0;
}

void ereader_write8(u32 addr, u32 v) {
    u32 at = addr & 0x3F, old = g.er_ctrl[0];
    time_sync();
    if (at < 0x30) g.er_limits[at] = (u8)(v & 0x7F);
    if (at == 0x30) {
        u32 was_filming = filming();
        g.er_ctrl[0] = (u8)(v & 0x7F);
        /* It has seen enough of the card, or gave up. */
        if (was_filming && !filming() && g.er_strip_size && !g.er_wait) card_out();
        serial_write(old, v);
        if (v & ~old & SCAN_ON) {
            g.er_line = CAM_LINES - 1;          /* line 0 is next */
            g.er_cycles = 0;
        }
    }
    /* The program can only clear the flag for a new line. */
    if (at == 0x31) g.er_ctrl[1] = (u8)((v & 0x30) | (g.er_ctrl[1] & v & LINE_READY));
    if (at == 0x32 || at == 0x33) g.er_light[at - 0x32] = (u8)v;
    time_plan();
}

/* ----------------------------------------------------- power on, and cards */

/* The factory measured each camera and left the result in the save memory.
 * One that has nothing there gets the usual values. */
static void calibrate(void) {
    static const char name[] = "Card-E Reader 2001";
    u8 *at = g.save + 0xD000;
    u32 i, sum = 0, row, column;
    if (!memcmp(at, name, sizeof name - 1)) return;
    memset(at, 0, 0x1000);
    memcpy(at, name, sizeof name - 1);
    for (i = 0; i < 48; i++) {
        row = i / 8;
        column = i % 8;
        at[0x16 + i] = row == 0 || row == 5 || column == 0 || column == 7 ? 0x28 : 0x34;
    }
    at[0x46] = 0x1B;                            /* where the picture starts */
    at[0x47] = 0x0B;                            /* brightness */
    at[0x49] = 0x10;                            /* the light */
    at[0x4E] = 0x77;
    at[0x52] = 1;                               /* which camera */
    for (i = 0; i < 0x1000; i += 2) sum += (u32)at[i] | (u32)at[i + 1] << 8;
    sum = ~(sum + (sum >> 16));
    at[0x14] = (u8)sum;
    at[0x15] = (u8)(sum >> 8);
    memcpy(g.save + 0xE000, at, 0x1000);
}

void ereader_reset(void) {
    if (!(g.gpio_features & GPIO_EREADER)) return;
    calibrate();
    g.er_camera[0] = 0x12;                      /* which chip it is */
}

/* Where the host puts a strip: 1872 bytes for a short one, 2912 for a long. */
EMU_EXPORT u8 *emu_card_buffer(void) { return card_buf; }

/* Puts it in the slot. It goes through once the program films. Returns 0 if
 * this isn't a strip, or the game has no card reader. */
EMU_EXPORT u32 emu_card_scan(u32 size) {
    if (!(g.gpio_features & GPIO_EREADER)) return 0;
    if (size != EREADER_STRIP_MAX && size != 18 * BLOCK_BYTES) return 0;
    memcpy(g.er_strip, card_buf, size);
    g.er_strip_size = size;
    g.er_x = -CAM_W;
    g.er_wait = CARD_WAIT;
    g.er_whole = 0;
    return 1;
}

/* What the reader is doing: 1 filming, 2 a card is in the slot; 4 the last one
 * was seen to its end. */
EMU_EXPORT u32 emu_card_state(void) {
    return (filming() ? 1u : 0) | (g.er_strip_size ? 2u : 0) | (g.er_whole ? 4u : 0);
}
