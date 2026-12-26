/*
 * snes_rtc.c — the two cartridge clocks: the S-RTC (Daikaijuu Monogatari
 * II) at $2800-$2801, and the Epson RTC-4513 (Tengai Makyou Zero) behind the
 * SPC7110 at $4840-$4842.
 *
 * Original code, written from public hardware documentation. Both take and
 * give the time as 4-bit digits, one after another. The digits are kept in
 * the 16 bytes after the battery RAM, so the game save holds them. Time is
 * emulated time; the host adds the time a game wasn't running
 * (emu_advance_clock).
 */
#include "snes.h"

#define K g.rtc

static u32 kind;                          /* RTC_NONE, RTC_SHARP, RTC_EPSON */
static u32 at;                            /* where the digits are in g.sram */

/* Which clock the board has, and where its digits go. */
void rtc_setup(u32 which, u32 offset) { kind = which; at = offset; }
u32 rtc_kind(void) { return kind; }

static u8 *digits(void) { return g.sram + at; }

/* Days in a month, with leap years. */
static u32 month_days(u32 m, u32 year) {
    static const u8 days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 2 && year % 4 == 0 && (year % 100 || year % 400 == 0) ? 29 : days[(m - 1) % 12];
}

/* 0 is Sunday. */
static u32 weekday(u32 y, u32 m, u32 d) {
    static const u8 shift[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 1 || m > 12) return 0;
    if (m < 3 && y) y--;
    return (y + y / 4 - y / 100 + y / 400 + shift[m - 1] + d) % 7;
}

/* The Epson's control digits: D has HOLD (bit 0) and the calendar's enable
 * (bit 1); F has two stops (bits 0 and 1) and 24-hour time (bit 2). */
enum { E_WEEK = 12, E_D, E_E, E_F };

/* Moves the clock on by some seconds: digits to numbers, a sum, and back. */
static void add_time(u32 seconds) {
    u8 *p = digits();
    u32 sharp = kind == RTC_SHARP, pm = 0;
    u32 s = p[0] + (p[1] & 7) * 10u, mi = p[2] + (p[3] & 7) * 10u, h = p[4] + (p[5] & 3) * 10u;
    u32 d = p[6] + (p[7] & 3) * 10u, m, y, week = p[12] & 7, passed, t;
    if (sharp) { m = p[8]; y = 1000 + p[11] * 100u + p[10] * 10u + p[9]; }
    else {
        m = p[8] + (p[9] & 1) * 10u;
        y = p[10] + p[11] * 10u;
        y += y < 90 ? 2000 : 1900;
        if (!(p[E_F] & 4)) { pm = p[5] >> 2 & 1; h = h % 12 + pm * 12; }
    }
    t = s + mi * 60 + h * 3600;
    passed = seconds / 86400;
    t += seconds % 86400;
    passed += t / 86400;
    t %= 86400;
    p[0] = (u8)(t % 10); p[1] = (u8)((p[1] & 8) | t % 60 / 10);
    p[2] = (u8)(t / 60 % 10); p[3] = (u8)((p[3] & 8) | t / 60 % 60 / 10);
    h = t / 3600;
    if (!sharp && !(p[E_F] & 4)) { pm = h >= 12; h = h % 12 ? h % 12 : 12; }
    p[4] = (u8)(h % 10); p[5] = (u8)((p[5] & 8) | pm << 2 | h / 10);
    /* A date the game hasn't set stands still, and so does the Epson's when
     * the game uses those digits as memory. */
    if (!passed || d < 1 || m < 1 || m > 12 || (!sharp && !(p[E_D] & 2))) return;
    week = (week + passed) % 7;
    while (passed--)
        if (++d > month_days(m, y)) {
            d = 1;
            if (++m > 12) {
                m = 1;
                y++;
            }
        }
    p[6] = (u8)(d % 10); p[7] = (u8)((p[7] & 12) | d / 10);
    p[12] = (u8)((p[12] & 8) | week);
    if (sharp) {
        p[8] = (u8)m;
        p[9] = (u8)(y % 10);
        p[10] = (u8)(y / 10 % 10);
        p[11] = (u8)(y / 100 - 10);
    } else {
        p[8] = (u8)(m % 10);
        p[9] = (u8)((p[9] & 14) | m / 10);
        p[10] = (u8)(y % 10);
        p[11] = (u8)(y / 10 % 10);
    }
}

/* The Epson can be told to stand still. */
static u32 stopped(void) {
    return kind == RTC_EPSON && ((digits()[E_F] & 3) || (digits()[E_D] & 1));
}

u32 snes_clock_held;

/* Counts master cycles, and adds a second when one is full. */
void rtc_clock(u32 master_cycles) {
    if (snes_clock_held) return;
    K.time += master_cycles;
    if (K.time < g.master) return;
    K.time -= g.master;
    if (stopped()) return;
    add_time(1);
    if (kind == RTC_EPSON) K.wrap = 1;
}

/* The host's emu_advance_clock. */
void rtc_advance(u32 seconds) {
    if (!seconds || stopped()) return;
    add_time(seconds);
    if (kind == RTC_EPSON) K.wrap = 1;
}

/* A save can hold any bytes, so the digits are cut to four bits; a clock
 * that never ran says so (LOST) and starts on 1 January. */
static void check(void) {
    u8 *p = digits();
    u32 i, any = 0;
    for (i = 0; i < 16; i++) any |= p[i] &= 15;
    if (any || kind != RTC_EPSON) return;
    p[1] = 8;
    p[6] = p[8] = 1;
    p[E_D] = 2;
    p[E_F] = 4;
}

/* ---- S-RTC. $E starts a command: 0 sets the time (12 digits follow), 4
 * clears it. $D turns to reading, which gives $F, the 13 digits, $F... ---- */

enum { S_READY, S_COMMAND, S_WRITE, S_READ };

static u8 sharp_read(void) {
    if (K.step != S_READ) return 0;
    if (K.index == 0) { K.index = 1; return 15; }
    if (K.index > 13) { K.index = 0; return 15; }
    return digits()[K.index++ - 1] & 15;
}

/* Commands and digits written to $2801: 13 starts a reading, 14 a command,
 * and a setting comes digit by digit. */
static void sharp_write(u8 v) {
    u8 *p = digits();
    v &= 15;
    if (v == 13) {
        K.step = S_READ;
        K.index = 0;
        return;
    }
    if (v == 14) { K.step = S_COMMAND; return; }
    if (v == 15) return;
    if (K.step == S_COMMAND) {
        K.step = v == 0 ? S_WRITE : S_READY;
        K.index = 0;
        if (v == 4) memset(p, 0, 13);
    } else if (K.step == S_WRITE && K.index < 12) {
        p[K.index++] = v;
        if (K.index == 12)
            p[12] = (u8)weekday(1000 + p[11] * 100u + p[10] * 10u + p[9], p[8], p[6] + p[7] * 10u);
    }
}

/* ---- RTC-4513: chip select, a command (3 write, $C read), the first
 * digit's number, then digits ---- */

/* $4840 selects the chip, $4841 is a digit, $4842 says it is ready. */
static u8 epson_read(u32 reg) {
    if (reg == 0x4840) return K.select;
    if (reg == 0x4842) return 0x80;                         /* ready */
    if (!K.select || K.step < 2 || K.command != 12) return K.data;
    {
        u32 i = K.index;
        u8 v = digits()[i];
        K.index = (i + 1) & 15;
        /* The top bit of these says that the time changed while selected. */
        if (i == 3 || i == 5 || i == 7 || i == 9 || i == 12) v = (u8)((v & 7) | (K.wrap ? 8 : 0));
        if (i == E_D) v &= 11;                              /* no interrupts */
        return v;
    }
}

/* $4840 selects the chip, and $4841 takes a command, a register number, then
 * digits. */
static void epson_write(u32 reg, u8 v) {
    u8 *p = digits();
    if (reg == 0x4840) {
        v &= 1;
        if (v != K.select) check();
        if (!v) { p[E_F] &= 6; K.wrap = 0; }                /* RESET and TEST end */
        if (v != K.select) K.step = 0;
        K.select = v;
        return;
    }
    if (reg != 0x4841 || !K.select) return;
    K.data = v &= 15;
    if (K.step == 0) {
        if (v == 3 || v == 12) {
            K.command = v;
            K.step = 1;
        }
        return;
    }
    if (K.step == 1) {
        K.index = v;
        K.step = 2;
        return;
    }
    if (K.command != 3) return;
    if (K.index == E_D) {
        if (v & 8) {                                        /* to the nearest minute */
            u32 up = (p[1] & 7) >= 3;
            p[0] = 0;
            p[1] &= 8;
            if (up) add_time(60);
        }
        v &= 3;
    }
    if (K.index == E_F && (v & 1)) { p[0] = 0; p[1] &= 8; }
    p[K.index] = v;
    K.index = (K.index + 1) & 15;
}

/* The registers of whichever clock is there. */
u8 rtc_read(u32 reg) {
    return kind == RTC_SHARP ? (reg == 0x2800 ? sharp_read() : g.mdr) : epson_read(reg);
}
void rtc_write(u32 reg, u8 v) {
    if (kind == RTC_EPSON) epson_write(reg, v);
    else if (reg == 0x2801) sharp_write(v);
}

u32 rtc_state_ok(const Rtc *s) { return s->index < 16 && s->step < 4; }
