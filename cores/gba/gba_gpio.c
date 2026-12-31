/*
 * gba_gpio.c — the cartridge's general-purpose port (0x080000C4-0x080000C9)
 * and what some cartridges wire to it: the S-3511 real-time clock (Pokémon
 * Ruby, Sapphire and Emerald, Boktai, ...) and Boktai's solar sensor.
 *
 * The port has four pins. 0x080000C4 holds their levels, 0x080000C6 says
 * which ones the game drives (1) and which the cartridge drives (0), and bit
 * 0 of 0x080000C8 makes the three registers readable (otherwise those
 * addresses read as ROM).
 *
 * The clock runs on emulated time, so play stays deterministic. Its time
 * and settings are kept in the save memory, in GBA_RTC_BYTES after the
 * game's own data, so it carries on from where it stopped the next time
 * the game is played; the host can then add the time that passed
 * (emu_advance_clock). A fresh clock starts at 1 January 2000, 00:00.
 */
#include "gba.h"

/* Clock bytes in the save footer: year, month, day, weekday, hour (24-hour),
 * minute, second (all BCD), the control register, then "RTC1". */
enum {
    RTC_YEAR, RTC_MONTH, RTC_DAY, RTC_WEEKDAY, RTC_HOUR, RTC_MINUTE, RTC_SECOND, RTC_CONTROL,
    RTC_MAGIC
};

/* What the host says the cartridge's sensors feel, set between frames.
 * Light: 0 (dark) to 255; the start value is a sunny day but not full sun
 * (Boktai's gauge shows a few bars). Tilt: 1024 is one g; positive x means
 * the left side is down, positive y the top. Spin: how fast the console is
 * turned like a wheel, clockwise positive, 1024 a quick twist. */
u32 gba_light = 0x60;
s32 gba_tilt_x, gba_tilt_y, gba_spin;

/* What a cartridge has wired to its port, by its game code. */
u32 gpio_cart_features(const u8 *rom, u32 size) {
    /* Game codes (header 0xAC) of cartridges with the clock, the solar
     * sensor, or both. Only the first three letters: the fourth is the
     * region. */
    static const struct { char code[4]; u32 features; } carts[] = {
        /* Pokémon Ruby, Sapphire, Emerald */
        { "AXV", GPIO_RTC }, { "AXP", GPIO_RTC }, { "BPE", GPIO_RTC },
        /* Rockman EXE 4.5, Sennen Kazoku */
        { "BR4", GPIO_RTC }, { "BKA", GPIO_RTC },
        { "U3I", GPIO_RTC | GPIO_SOLAR }, { "U32", GPIO_RTC | GPIO_SOLAR },     /* Boktai 1, 2 */
        { "U33", GPIO_RTC | GPIO_SOLAR },                                       /* Boktai 3 */
        /* WarioWare: Twisted! */
        { "RZW", GPIO_GYRO | GPIO_RUMBLE },
        { "V49", GPIO_RUMBLE },                                                 /* Drill Dozer */
        /* Yoshi Topsy-Turvy, Koro Koro Puzzle */
        { "KYG", GPIO_TILT }, { "KHP", GPIO_TILT },
    };
    u32 i;
    if (size < 0xB0) return 0;
    for (i = 0; i < sizeof carts / sizeof carts[0]; i++)
        if (memcmp(rom + 0xAC, carts[i].code, 3) == 0) return carts[i].features;
    return 0;
}

/* ---------------------------------------------------------------- clock */

static u8 *clock_bytes(void) { return g.save + save_data_size(); }

static u32 bcd(u32 v) { return (v / 10) << 4 | v % 10; }
static u32 unbcd(u32 v) { return (v >> 4) * 10 + (v & 15); }

/* The clock as after its reset command: 1 January 2000, midnight. */
static void clock_reset(void) {
    u8 *c = clock_bytes();
    memset(c, 0, GBA_RTC_BYTES);
    c[RTC_YEAR] = 0x00; c[RTC_MONTH] = 0x01; c[RTC_DAY] = 0x01;
    c[RTC_WEEKDAY] = 6;                      /* 1 January 2000 was a Saturday */
    c[RTC_CONTROL] = 0x40;                   /* 24-hour mode */
    memcpy(c + RTC_MAGIC, "RTC1", 4);
}

/* A save without the clock bytes (new, or made elsewhere) gets a fresh
 * clock. */
static u8 *clock_valid(void) {
    u8 *c = clock_bytes();
    if (memcmp(c + RTC_MAGIC, "RTC1", 4) != 0) clock_reset();
    return c;
}

static u32 days_in_month(u32 month, u32 year) {
    static const u8 days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month == 2 && year % 4 == 0) return 29;    /* 2000-2099: every fourth year */
    return month >= 1 && month <= 12 ? days[month - 1] : 31;
}

/* On to the next day. */
static void clock_day(u8 *c) {
    u32 d = unbcd(c[RTC_DAY]) + 1, mo = unbcd(c[RTC_MONTH]), y = unbcd(c[RTC_YEAR]);
    c[RTC_WEEKDAY] = (u8)((c[RTC_WEEKDAY] + 1) % 7);
    if (d > days_in_month(mo, y)) { d = 1; mo++; }
    if (mo > 12) { mo = 1; y = (y + 1) % 100; }
    c[RTC_DAY] = (u8)bcd(d); c[RTC_MONTH] = (u8)bcd(mo); c[RTC_YEAR] = (u8)bcd(y);
}

/* On to the next second. */
static void clock_second(void) {
    u8 *c = clock_valid();
    u32 s = unbcd(c[RTC_SECOND]) + 1, m = unbcd(c[RTC_MINUTE]), h = unbcd(c[RTC_HOUR] & 0x3F);
    if (s >= 60) { s = 0; m++; }
    if (m >= 60) { m = 0; h++; }
    if (h >= 24) { h = 0; clock_day(c); }
    c[RTC_SECOND] = (u8)bcd(s); c[RTC_MINUTE] = (u8)bcd(m); c[RTC_HOUR] = (u8)bcd(h);
}

/* The seconds that passed while the game wasn't running. A save without a
 * clock has nothing to move on from. */
u32 gpio_advance_clock(u32 seconds) {
    u8 *c = clock_bytes();
    u32 t, days;
    if (!(g.gpio_features & GPIO_RTC)) return 0;
    if (memcmp(c + RTC_MAGIC, "RTC1", 4) != 0) return 1;
    t = unbcd(c[RTC_SECOND]) + unbcd(c[RTC_MINUTE]) * 60 + unbcd(c[RTC_HOUR] & 0x3F) * 3600
        + seconds % 86400;
    days = seconds / 86400 + t / 86400;
    t %= 86400;
    c[RTC_SECOND] = (u8)bcd(t % 60);
    c[RTC_MINUTE] = (u8)bcd(t / 60 % 60);
    c[RTC_HOUR] = (u8)bcd(t / 3600);
    while (days--) clock_day(c);
    return 1;
}

u32 gba_clock_held;

/* Time for the clock and the motor (pin 3). */
void gpio_run(u32 cycles) {
    if ((g.gpio_features & GPIO_RUMBLE) && (g.gpio_data & g.gpio_dir & 8))
        g.rumble_cycles += cycles;
    if (gba_clock_held || !(g.gpio_features & GPIO_RTC)) return;
    g.rtc_cycles += cycles;
    while (g.rtc_cycles >= GBA_CLOCK) { g.rtc_cycles -= GBA_CLOCK; clock_second(); }
}

/* Bytes each command transfers: 0 reset, 2 date and time, 3 force interrupt,
 * 4 control, 6 time. */
static const u8 command_bytes[8] = { 0, 0, 7, 0, 1, 0, 3, 0 };

static u32 command_of(u32 cmd) { return (cmd >> 4) & 7; }

/* The byte the clock sends for the current position of a read command. */
static u32 clock_out_byte(void) {
    u8 *c = clock_valid();
    u32 cmd = command_of(g.rtc_cmd), i = g.rtc_index;
    if (cmd == 4) return c[RTC_CONTROL];
    if (cmd == 6) i += RTC_HOUR;
    if (cmd != 2 && cmd != 6) return 0;
    if (i == RTC_HOUR && !(c[RTC_CONTROL] & 0x40)) {     /* 12-hour mode: bit 7 = PM */
        u32 h = unbcd(c[RTC_HOUR]);
        return bcd(h % 12) | (h >= 12 ? 0x80 : 0);
    }
    return c[i];
}

/* A byte of a write command. */
static void clock_in_byte(u32 b) {
    u8 *c = clock_valid();
    u32 cmd = command_of(g.rtc_cmd), i = g.rtc_index;
    if (cmd == 4) { c[RTC_CONTROL] = (u8)(b & 0x6A); return; }
    if (cmd == 6) i += RTC_HOUR;
    if ((cmd != 2 && cmd != 6) || i > RTC_SECOND) return;
    if (i == RTC_HOUR) {
        u32 h = unbcd(b & 0x3F);
        if (!(c[RTC_CONTROL] & 0x40) && (b & 0x80) && h < 12) h += 12;
        b = bcd(h % 24);
    }
    c[i] = (u8)b;
}

/* A whole byte arrived from the game: a command, or data for one. */
static void clock_byte(void) {
    u32 b = g.rtc_bits & 0xFF;
    g.rtc_bits = 0;
    g.rtc_bits_read = 0;
    if (!g.rtc_active) {
        if ((b & 15) != 6) return;           /* every command starts 0110 */
        g.rtc_cmd = b;
        g.rtc_index = 0;
        g.rtc_count = command_bytes[command_of(b)];
        g.rtc_active = g.rtc_count > 0;
        if (command_of(b) == 0) clock_reset();
        return;
    }
    clock_in_byte(b);
    if (++g.rtc_index >= g.rtc_count) g.rtc_active = 0;
}

/* Sets the pins the cartridge drives (those the game doesn't). */
static void drive_pins(u32 mask, u32 value) {
    mask &= ~g.gpio_dir;
    g.gpio_data = (g.gpio_data & ~mask) | (value & mask);
}

/* Pins: 0 SCK (clock), 1 SIO (data), 2 CS (select). A transfer starts with
 * SCK high and CS low, then CS high; each bit is set with SCK low and taken
 * on SCK going high; CS low ends it. Commands and data are sent LSB first. */
static void clock_pins(void) {
    u32 p = g.gpio_data;
    switch (g.rtc_step) {
    case 0:
        if ((p & 5) == 1) g.rtc_step = 1;
        break;
    case 1:
        if ((p & 5) == 5) g.rtc_step = 2;
        else if ((p & 5) != 1) g.rtc_step = 0;
        break;
    default:
        if (!(p & 1)) {
            g.rtc_bits = (g.rtc_bits & ~(1u << g.rtc_bits_read))
                | ((p >> 1) & 1) << g.rtc_bits_read;
        } else if (p & 4) {
            if (!g.rtc_active || !(g.rtc_cmd & 0x80)) {
                if (++g.rtc_bits_read == 8) clock_byte();
            } else {
                drive_pins(2, ((clock_out_byte() >> g.rtc_bits_read) & 1) << 1);
                if (++g.rtc_bits_read == 8) {
                    g.rtc_bits_read = 0;
                    if (++g.rtc_index >= g.rtc_count) g.rtc_active = 0;
                }
            }
        } else {
            g.rtc_bits = g.rtc_bits_read = 0;
            g.rtc_active = 0;
            g.rtc_step = p & 1;
            drive_pins(2, 0);
        }
        break;
    }
}

/* ----------------------------------------------------------- solar sensor */

/* Pins: 0 clock, 1 reset, 2 chip select (low for the sensor), 3 the
 * sensor's output. After a reset the game counts clock pulses until the
 * output goes high: the brighter the light, the sooner. */
static void solar_pins(void) {
    u32 p = g.gpio_data;
    if (p & 4) return;
    if (p & 2) g.solar_count = 0;
    if ((p & 1) && g.solar_edge) g.solar_count++;
    g.solar_edge = !(p & 1);
    drive_pins(8, g.solar_count >= 0xFF - gba_light ? 8 : 0);
}

/* ------------------------------------------------------------ gyro sensor */

static s32 within(s32 v, s32 limit) { return v < -limit ? -limit : v > limit ? limit : v; }

/* Pins: 0 takes a reading, 1 is the clock, 2 sends it: 16 bits, highest
 * first, the next one on each falling edge of the clock. */
static void gyro_pins(void) {
    u32 p = g.gpio_data;
    if (p & 1) g.gyro_sample = (u32)(0x6C0 + within(gba_spin, 1024) * 0x323 / 1024);
    if (g.gyro_edge && !(p & 2)) {
        drive_pins(4, (g.gyro_sample >> 15 & 1) << 2);
        g.gyro_sample <<= 1;
    }
    g.gyro_edge = p >> 1 & 1;
}

/* ------------------------------------------------------------ tilt sensor */

/* Not on the port: it answers in the save memory's address range. Writing
 * 55h to 8000h and AAh to 8100h takes a reading; 8200h-8500h give it. */
u32 tilt_read(u32 addr) {
    switch (addr & 0xFF00) {
    case 0x8200: return g.tilt_x & 0xFF;
    case 0x8300: return (g.tilt_x >> 8 & 15) | 0x80;          /* bit 7: ready */
    case 0x8400: return g.tilt_y & 0xFF;
    case 0x8500: return g.tilt_y >> 8 & 15;
    default: return 0xFF;
    }
}

/* The game asks for a tilt reading with two writes, $55 and then $AA. */
void tilt_write(u32 addr, u32 v) {
    if ((addr & 0xFF00) == 0x8000 && v == 0x55) g.tilt_armed = 1;
    if ((addr & 0xFF00) == 0x8100 && v == 0xAA && g.tilt_armed) {
        g.tilt_x = (u32)(0x392 + within(gba_tilt_x, 2048) * 0xE3 / 1024);
        g.tilt_y = (u32)(0x3A0 + within(gba_tilt_y, 2048) * 0xE3 / 1024);
        g.tilt_armed = 0;
    }
}

/* -------------------------------------------------------------- registers */

/* Whether an address shows the port and not the ROM. */
u32 gpio_readable(u32 addr) {
    u32 o = addr & 0x01FFFFFF;
    return g.gpio_features && (g.gpio_ctrl & 1) && o >= 0xC4 && o < 0xCA;
}

/* The three registers in the ROM's space: data, direction and whether they
 * can be read. A write returns 1 if it was for them. */
u32 gpio_read16(u32 addr) {
    switch (addr & 0x01FFFFFE) {
    case 0xC4: return g.gpio_data & 15;
    case 0xC6: return g.gpio_dir & 15;
    default: return g.gpio_ctrl & 1;
    }
}

u32 gpio_write16(u32 addr, u32 v) {
    u32 o = addr & 0x01FFFFFE;
    if (!g.gpio_features || o < 0xC4 || o > 0xC8) return 0;
    if (o == 0xC4) {
        g.gpio_data = (g.gpio_data & ~g.gpio_dir) | (v & g.gpio_dir & 15);
        if (g.gpio_features & GPIO_RTC) clock_pins();
        if (g.gpio_features & GPIO_SOLAR) solar_pins();
        if (g.gpio_features & GPIO_GYRO) gyro_pins();
    } else if (o == 0xC6) {
        g.gpio_dir = v & 15;
    } else {
        g.gpio_ctrl = v & 1;
    }
    return 1;
}

/* ------------------------------------------------- 64 MiB cartridges */

/* Five GBA Videos are twice the size the console can see. Their "Matrix
 * Memory" shows a few 512-byte blocks of the ROM at a time, below 0x08002000
 * (the start of the ROM always stays). Its registers, seen as halfwords by
 * the films' own programs:
 *   0x08800184  where in the ROM (32 bits; the top four are flags)
 *   0x08800188  the address to show it at (32 bits)
 *   0x0880018C  how many blocks, up to 8
 *   0x08800180  1 or 0x11: do it
 * At power-on it does what three words of the ROM at 0x100 say, in the same
 * order. */
#define BANK_SOURCE (GBA_ROM_MAX - 512)

static void bank_show(u32 from, u32 to, u32 count) {
    u32 i, at = (to & 0x01FFFFFF) >> 9;
    if (count > 8) count = 8;
    for (i = 0; i < count; i++)
        if (at + i >= 1 && at + i < 16) g.bank_from[at + i] = (from + i * 512) & BANK_SOURCE;
}

static u32 bank_word(const u8 *p) {
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

/* Whether a ROM too large for the console has the words to start with. */
u32 bank_ok(const u8 *rom) {
    u32 to = bank_word(rom + 0x104), count = bank_word(rom + 0x108);
    return bank_word(rom + 0x100) >> 28 == 1 && to >> 13 == 0x08000000 >> 13 && !(to & 511)
        && count >= 1 && count <= 8;
}

void bank_reset(void) {
    u32 i;
    g.bank_from[0] = 0;
    for (i = 1; i < 16; i++) g.bank_from[i] = 1;
    bank_show(bank_word(gba_rom + 0x100), bank_word(gba_rom + 0x104), bank_word(gba_rom + 0x108));
}

void bank_write(u32 addr, u32 v) {
    u32 i = (addr >> 1) & 7;
    if ((addr & 0x01FFFFF0) != 0x00800180) return;
    g.bank_reg[i] = (u16)v;
    if (i == 0 && (v & 1))
        bank_show(g.bank_reg[2] | (u32)g.bank_reg[3] << 16,
            g.bank_reg[4] | (u32)g.bank_reg[5] << 16, g.bank_reg[6]);
}
