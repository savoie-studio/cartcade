/*
 * gb_chips.c — the rarer cartridge chips: MBC7 (tilt sensor and serial
 * EEPROM), HuC3 (clock), TAMA5 (clock and 32 bytes of RAM), the Game Boy
 * Camera, the MMM01 (several games on one cartridge) and the MBC6 (flash
 * memory). The common ones are in gb_bus.c.
 *
 * Original code, written from the chips' public descriptions (Pan Docs).
 * Tilt and the camera's picture come from the host as input, like the
 * buttons. Clocks run on emulated time.
 */
#include "gb.h"

/* What the host gives, set between frames (see gb_core.c). */
s32 gb_tilt_x, gb_tilt_y;               /* 1024: one g. Positive: left side down, top side down */
u8 gb_camera_image[GB_CAM_W * GB_CAM_H];

static u8 bcd(u32 v) { return (u8)((v / 10) << 4 | v % 10); }

/* ---- MBC7 --------------------------------------------------------------
 * $A000-$AFFF holds registers chosen by address bits 4-7 once both RAM
 * enables are set. Its 256-byte EEPROM (93LC56, 16-bit words) hangs on four
 * wires: chip select, clock, data in, data out. */

enum { EE_IDLE, EE_COMMAND, EE_READ, EE_WRITE };

static void ee_word(u32 a, u16 v) {
    g.cart_ram[(a & 127) * 2] = (u8)v;
    g.cart_ram[(a & 127) * 2 + 1] = (u8)(v >> 8);
}

/* The EEPROM's clock rises with a bit on its input. */
static void ee_clock(u32 in) {
    u32 i;
    switch (g.ee_step) {
    case EE_IDLE:
        /* the start bit */
        if (in) {
            g.ee_step = EE_COMMAND;
            g.ee_bits = 0;
            g.ee_shift = 0;
        }
        break;
    case EE_COMMAND:                        /* two opcode bits and eight address bits */
        g.ee_shift = (u16)(g.ee_shift << 1 | in);
        if (++g.ee_bits < 10) break;
        g.ee_addr = g.ee_shift & 127;
        g.ee_op = (u8)(g.ee_shift >> 8 & 3);
        g.ee_bits = 0;
        g.ee_step = EE_IDLE;
        if (g.ee_op == 2) {
            g.ee_step = EE_READ;
            g.ee_shift = (u16)(g.cart_ram[g.ee_addr * 2] | g.cart_ram[g.ee_addr * 2 + 1] << 8);
            g.ee_out = 0;                   /* a dummy 0 comes first */
        } else if (g.ee_op == 1) {
            g.ee_step = EE_WRITE;
        } else if (g.ee_op == 3) {
            if (g.ee_unlocked) ee_word(g.ee_addr, 0xFFFF);
            g.ee_out = 1;
        } else {
            switch (g.ee_shift >> 6 & 3) {
            case 0: g.ee_unlocked = 0; break;
            case 1: g.ee_op = 0x81; g.ee_step = EE_WRITE; break;              /* write all */
            case 2: if (g.ee_unlocked) for (i = 0; i < 128; i++) ee_word(i, 0xFFFF); break;
            default: g.ee_unlocked = 1; break;
            }
            g.ee_out = 1;
        }
        break;
    case EE_READ:
        g.ee_out = (u8)(g.ee_shift >> 15);
        g.ee_shift = (u16)(g.ee_shift << 1);
        if (++g.ee_bits == 16) {            /* goes on with the next word */
            g.ee_bits = 0;
            g.ee_addr = (g.ee_addr + 1) & 127;
            g.ee_shift = (u16)(g.cart_ram[g.ee_addr * 2] | g.cart_ram[g.ee_addr * 2 + 1] << 8);
        }
        break;
    default:
        g.ee_shift = (u16)(g.ee_shift << 1 | in);
        if (++g.ee_bits < 16) break;
        if (g.ee_unlocked) {
            if (g.ee_op == 0x81) for (i = 0; i < 128; i++) ee_word(i, g.ee_shift);
            else ee_word(g.ee_addr, g.ee_shift);
        }
        g.ee_step = EE_IDLE;
        g.ee_out = 1;                       /* done at once */
        break;
    }
}

/* The sensor's number for a tilt. */
static u16 tilt_value(s32 t) {
    if (t > 4096) t = 4096;
    if (t < -4096) t = -4096;
    return (u16)(0x81D0 + t * 0x70 / 1024);
}

/* The tilt sensor's registers and the EEPROM's data line. */
static u8 mbc7_read(u16 addr) {
    if (!g.ram_enable || !g.chip_on || addr >= 0xB000) return 0xFF;
    switch (addr >> 4 & 15) {
    case 2: return (u8)g.tilt_x;
    case 3: return (u8)(g.tilt_x >> 8);
    case 4: return (u8)g.tilt_y;
    case 5: return (u8)(g.tilt_y >> 8);
    case 6: return 0;
    case 8: return (u8)(g.ee_pins | g.ee_out);
    default: return 0xFF;
    }
}

static void mbc7_write(u16 addr, u8 v) {
    if (addr < 0x2000) { g.ram_enable = (v & 15) == 10; return; }
    if (addr < 0x4000) { g.rom_bank = v & 0x7F; return; }
    if (addr < 0x6000) { g.chip_on = v == 0x40; return; }
    if (addr < 0xA000 || addr >= 0xB000 || !g.ram_enable || !g.chip_on) return;
    switch (addr >> 4 & 15) {
    case 0:
        if (v == 0x55) { g.tilt_x = g.tilt_y = 0x8000; g.tilt_ready = 1; }
        break;
    case 1:                                 /* one reading for each erase */
        if (v == 0xAA && g.tilt_ready) {
            g.tilt_x = tilt_value(gb_tilt_x);
            g.tilt_y = tilt_value(gb_tilt_y);
            g.tilt_ready = 0;
        }
        break;
    case 8:
        if (!(v & 0x80)) g.ee_step = EE_IDLE;
        else if ((v & 0x40) && !(g.ee_pins & 0x40)) ee_clock(v >> 1 & 1);
        g.ee_pins = v & 0xC2;
        break;
    default: break;
    }
}

/* ---- Clock memory: 4-bit cells, kept two to a byte after the cartridge
 * RAM so the game save holds them ---- */

static u32 cell(u32 i) { return g.cart_ram[g.cart_ram_size + i / 2] >> (i & 1) * 4 & 15; }
static void set_cell(u32 i, u32 v) {
    u8 *p = &g.cart_ram[g.cart_ram_size + i / 2];
    *p = (u8)(i & 1 ? (*p & 0x0F) | (v & 15) << 4 : (*p & 0xF0) | (v & 15));
}

/* ---- HuC3 --------------------------------------------------------------
 * A small processor keeps the time and 96 cells of memory. The game sets a
 * command (mode $B), starts it (mode $D) and reads the answer (mode $C).
 * Cells $10-$12 hold the minute of the day, $13-$15 the day. */

static u32 cells12(u32 i) { return cell(i) | cell(i + 1) << 4 | cell(i + 2) << 8; }
static void set_cells12(u32 i, u32 v) {
    set_cell(i, v);
    set_cell(i + 1, v >> 4);
    set_cell(i + 2, v >> 8);
}

/* Moves the clock on. 1440 minutes make a day. */
static void huc3_minutes(u32 n) {
    u32 t = cells12(0x10) + n % 1440, days = cells12(0x13) + n / 1440;
    if (t >= 1440) { days += t / 1440; t %= 1440; }
    set_cells12(0x10, t);
    set_cells12(0x13, days);
}

/* Reads or writes a cell of memory, sets the address, or copies the time. */
static void huc3_command(void) {
    u32 arg = g.chip_reg[0] & 15, a = g.chip_reg[2], i;
    switch (g.chip_reg[0] >> 4 & 7) {
    case 1: g.chip_reg[1] = (u8)(a < 96 ? cell(a) : 0); g.chip_reg[2]++; break;
    case 2: g.chip_reg[1] = (u8)(a < 96 ? cell(a) : 0); break;
    case 3: if (a < 96) set_cell(a, arg); g.chip_reg[2]++; break;
    case 4: g.chip_reg[2] = (u8)((a & 0xF0) | arg); break;
    case 5: g.chip_reg[2] = (u8)((a & 0x0F) | arg << 4); break;
    case 6:
        /* time to the exchange cells */
        if (arg == 0) for (i = 0; i < 6; i++) set_cell(i, cell(0x10 + i));
        if (arg == 1) { for (i = 0; i < 6; i++) set_cell(0x10 + i, cell(i)); g.clock_seconds = 0; }
        /* status: ready */
        if (arg == 2) g.chip_reg[1] = 1;
        /* $E: the alarm's tone, not heard */
        break;
    default: break;
    }
}

/* What $A000-$BFFF shows depends on the mode the game picked: RAM, an answer
 * from the clock, or the infrared port. */
static u8 huc3_read(u16 addr) {
    switch (g.chip_on) {
    case 0x0: case 0xA:
        return g.cart_ram_size
            ? g.cart_ram[(g.ram_bank * 0x2000u + (addr & 0x1FFF)) % g.cart_ram_size]
            : 0xFF;
    case 0xC: return (u8)(0x80 | (g.chip_reg[0] & 0x70) | g.chip_reg[1]);
    case 0xD: return 0xFF;                  /* bit 0: ready */
    case 0xE: return 0xC0;                  /* no infrared light seen */
    default: return 0xFF;
    }
}

static void huc3_write(u16 addr, u8 v) {
    if (addr < 0x2000) g.chip_on = v & 15;
    else if (addr < 0x4000) g.rom_bank = v & 0x7F;
    else if (addr < 0x6000) g.ram_bank = v & 3;
    else if (addr >= 0xA000) {
        if (g.chip_on == 0xA && g.cart_ram_size)
            g.cart_ram[(g.ram_bank * 0x2000u + (addr & 0x1FFF)) % g.cart_ram_size] = v;
        else if (g.chip_on == 0xB) g.chip_reg[0] = v & 0x7F;
        else if (g.chip_on == 0xD && !(v & 1)) huc3_command();
    }
}

/* ---- TAMA5 -------------------------------------------------------------
 * Two 4-bit ports: $A001 chooses a register, $A000 is its value. Registers
 * 0 and 1 hold the ROM bank; 4 and 5 a byte to write; writing 7 (the low
 * address) starts the operation in bits 1-3 of register 6. Behind it are 32
 * bytes of RAM and a TC8521 clock with four pages of 16 cells: time, alarm,
 * and two of free memory. */

enum { T_SEC, T_MIN = 2, T_HOUR = 4, T_WEEKDAY = 6, T_DAY = 7, T_MONTH = 9, T_YEAR = 11 };

/* Two cells as a decimal number. */
static u32 pair(u32 i) { return cell(i) + 10 * cell(i + 1); }
static void set_pair(u32 i, u32 v) { set_cell(i, bcd(v)); set_cell(i + 1, bcd(v) >> 4); }

/* Moves the clock on, through days, months and leap years. */
static void tama5_seconds(u32 n) {
    static const u8 days[13] = { 31, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    u32 t = pair(T_SEC) + pair(T_MIN) * 60 + pair(T_HOUR) * 3600 + n % 86400,
        passed = n / 86400 + t / 86400;
    u32 d = pair(T_DAY), m = pair(T_MONTH), y = pair(T_YEAR);
    t %= 86400;
    set_pair(T_SEC, t % 60); set_pair(T_MIN, t / 60 % 60); set_pair(T_HOUR, t / 3600);
    if (!passed) return;
    set_cell(T_WEEKDAY, (cell(T_WEEKDAY) + passed) % 7);
    while (passed--) {
        u32 last = m <= 12 ? days[m] : 31;
        if (m == 2 && y % 4 == 0) last = 29;
        if (++d > last) {
            d = 1;
            if (++m > 12) {
                m = 1;
                y = (y + 1) % 100;
            }
        }
    }
    set_pair(T_DAY, d); set_pair(T_MONTH, m); set_pair(T_YEAR, y);
}

/* Answers come four bits at a time, picked by the register written last. */
static u8 tama5_read(u16 addr) {
    u32 a = (g.chip_reg[6] & 1u) << 4 | g.chip_reg[7], v = 0;
    if (addr & 1) return 0xFF;
    if (g.chip_on == 10) return 0xF1;                       /* ready */
    if (g.chip_on != 12 && g.chip_on != 13) return 0xF1;
    switch (g.chip_reg[6] >> 1) {
    case 1: v = g.cart_ram[a]; break;
    case 2:
        if (a == 6) v = bcd(pair(T_MIN));
        if (a == 7) v = bcd(pair(T_HOUR));
        break;
    case 4: if (g.chip_reg[7] & 1) v = cell((g.chip_reg[7] >> 1 & 3) * 16u + g.chip_reg[4]); break;
    default: break;
    }
    return (u8)(0xF0 | (g.chip_on == 13 ? v >> 4 : v & 15));
}

static void tama5_write(u16 addr, u8 v) {
    u32 a, byte;
    if (addr < 0xA000) return;
    if (addr & 1) { g.chip_on = v & 15; return; }
    g.chip_reg[g.chip_on] = v & 15;
    if (g.chip_on < 2) { g.rom_bank = (u16)(g.chip_reg[0] | (g.chip_reg[1] & 1) << 4); return; }
    if (g.chip_on != 7) return;
    a = (g.chip_reg[6] & 1u) << 4 | g.chip_reg[7];
    byte = (u32)g.chip_reg[5] << 4 | g.chip_reg[4];
    switch (g.chip_reg[6] >> 1) {
    case 0: g.cart_ram[a] = (u8)byte; break;
    case 2:
        if (a == 4) {
            set_cell(T_MIN, byte);
            set_cell(T_MIN + 1, byte >> 4);
            set_pair(T_SEC, 0);
        }
        if (a == 5) { set_cell(T_HOUR, byte); set_cell(T_HOUR + 1, byte >> 4); }
        break;
    case 4:
        if (!(g.chip_reg[7] & 1) && g.chip_reg[4] < 13)
            set_cell((g.chip_reg[7] >> 1 & 3) * 16u + g.chip_reg[4], g.chip_reg[5]);
        break;
    default: break;
    }
}

/* ---- Game Boy Camera ---------------------------------------------------
 * 128 KiB of RAM and a sensor chip whose 54 registers replace the RAM when
 * bit 4 of the bank is set. A capture takes the sensor's picture through
 * exposure, edge enhancement and a 4 x 4 dither matrix into tiles at $A100
 * of RAM bank 0. */

/* What the sensor makes of a pixel, by its gain and exposure. */
static s32 cam_pixel(s32 x, s32 y, u32 exposure) {
    /* the amplifier's steps of 1.5 dB from 14 dB, x 64 / 5 */
    static const u16 gains[32] = {
        64, 76, 90, 108, 128, 152, 181, 215, 256, 304, 362, 431, 512, 609, 724, 861,
        128, 152, 181, 215, 256, 304, 362, 431, 512, 609, 724, 861, 1024, 1218, 1448, 1722 };
    s32 v;
    if (x < 0) x = 0;
    if (x >= GB_CAM_W) x = GB_CAM_W - 1;
    if (y < 0) y = 0;
    if (y >= GB_CAM_H) y = GB_CAM_H - 1;
    v = (s32)((u64)gb_camera_image[y * GB_CAM_W + x] * exposure * gains[g.cam_reg[1] & 31] >> 18);
    return v > 1023 ? 1023 : v;
}

static void cam_capture(void) {
    /* edge enhancement, in quarters */
    static const u8 ratios[8] = { 2, 3, 4, 5, 8, 12, 16, 20 };
    u32 exposure = (u32)g.cam_reg[2] << 8 | g.cam_reg[3];
    s32 ratio = (g.cam_reg[1] & 0xE0) == 0xE0 ? ratios[g.cam_reg[4] >> 4 & 7] : 0;
    s32 x, y;
    for (y = 0; y < GB_CAM_H; y++) {
        for (x = 0; x < GB_CAM_W; x++) {
            const u8 *m = &g.cam_reg[6 + ((y & 3) * 4 + (x & 3)) * 3];
            u8 *tile = &g.cart_ram[0x100 + (y >> 3) * 256 + (x >> 3) * 16 + (y & 7) * 2];
            s32 v = cam_pixel(x, y, exposure);
            u32 shade, bit = 7 - (x & 7);
            if (ratio)
                v += (4 * v - cam_pixel(x - 1, y, exposure) - cam_pixel(x + 1, y, exposure)
                         - cam_pixel(x, y - 1, exposure) - cam_pixel(x, y + 1, exposure))
                    * ratio / 4;
            if (g.cam_reg[4] & 8) v = 255 - v;
            shade = v < m[0] ? 3 : v < m[1] ? 2 : v < m[2] ? 1 : 0;
            tile[0] = (u8)((tile[0] & ~(1u << bit)) | (shade & 1) << bit);
            tile[1] = (u8)((tile[1] & ~(1u << bit)) | (shade >> 1) << bit);
        }
    }
}

static u8 cam_read(u16 addr) {
    if (g.ram_bank & 0x10) return (addr & 0x7F) == 0 ? g.cam_reg[0] & 7 : 0;
    if (g.cam_left) return 0;               /* the sensor has the RAM */
    return g.cart_ram[(g.ram_bank & 15) * 0x2000u + (addr & 0x1FFF)];
}

static void cam_write(u16 addr, u8 v) {
    if (addr < 0x2000) g.ram_enable = (v & 15) == 10;
    else if (addr < 0x4000) g.rom_bank = v & 0x3F;
    else if (addr < 0x6000) g.ram_bank = v & 0x1F;
    else if (addr >= 0xA000) {
        if (g.ram_bank & 0x10) {
            u32 r = addr & 0x7F;
            if (r >= sizeof g.cam_reg) return;
            if (r) { g.cam_reg[r] = v; return; }
            if ((v & 1) && !(g.cam_reg[0] & 1))
                g.cam_left = 4
                    * (32446u + (g.cam_reg[1] & 0x80 ? 0 : 512)
                        + 16u * ((u32)g.cam_reg[2] << 8 | g.cam_reg[3]));
            if (!(v & 1)) g.cam_left = 0;
            g.cam_reg[0] = v & 7;
        } else if (g.ram_enable && !g.cam_left) {
            g.cart_ram[(g.ram_bank & 15) * 0x2000u + (addr & 0x1FFF)] = v;
        }
    }
}

/* ---- MMM01 --------------------------------------------------------------
 * Several games behind a menu. At power-on the last 32 KiB of the ROM, the
 * menu, fill $0000-$7FFF. It sets which banks a game gets and maps it;
 * from then on the chip is an MBC1 that can't reach the other games.
 * chip_reg[0-3]: the last values in its four registers, by address:
 *   0: RAM enable, 4-5 RAM bank mask, 6 map the game
 *   1: 0-4 ROM bank, 5-6 ROM bank middle
 *   2: 0-1 RAM bank, 2-3 RAM bank high, 4-5 ROM bank high, 6 mode locked
 *   3: 0 MBC1 mode, 2-5 mask of ROM bank bits 1-4, 6 multiplex
 * Bank bits under a mask choose the game and can't be written. Multiplex
 * swaps the RAM bank and the ROM bank's middle, for games over 512 KiB. */
static void mmm01_banks(void) {
    u32 rom_mask = g.chip_reg[3] >> 1 & 0x1Eu, ram_mask = g.chip_reg[0] >> 4 & 3u;
    u32 low = g.chip_reg[1] & 0x1Fu, mid = g.chip_reg[1] >> 5 & 3u, high = g.chip_reg[2] >> 4 & 3u;
    u32 ram = g.chip_reg[2] & 3u, ram0 = g.chip_reg[3] & 1 ? ram : ram & ram_mask,
        multiplex = g.chip_reg[3] & 0x40u;
    if (!g.chip_on) {
        g.rom0_bank = (u16)(gb_rom_size / 0x4000 - 2);
        g.rom_bank = (u16)(g.rom0_bank + 1);
    } else {
        g.rom0_bank = (u16)(high << 7 | (multiplex ? ram0 : mid) << 5 | (low & rom_mask));
        g.rom_bank = (u16)(high << 7 | (multiplex ? ram : mid) << 5 | low | !(low & ~rom_mask));
    }
    g.ram_bank = (u8)((g.chip_reg[2] & 0x0C) | (multiplex ? mid : ram0));
}

static u8 mmm01_read(u16 addr) {
    if (!g.ram_enable || !g.cart_ram_size) return 0xFF;
    return g.cart_ram[(g.ram_bank * 0x2000u + (addr & 0x1FFF)) % g.cart_ram_size];
}

static void mmm01_write(u16 addr, u8 v) {
    u32 r = addr >> 13, can;
    if (addr >= 0xA000) {
        if (g.ram_enable && g.cart_ram_size)
            g.cart_ram[(g.ram_bank * 0x2000u + (addr & 0x1FFF)) % g.cart_ram_size] = v;
        return;
    }
    if (r == 0) {
        g.ram_enable = (v & 15) == 10;
        can = g.chip_on ? 0 : 0x70;
    } else if (r == 1) can = (g.chip_on ? 0x1Fu : 0x7Fu) & ~(g.chip_reg[3] >> 1 & 0x1Eu);
    else if (r == 2) can = (g.chip_on ? 0x03u : 0x7Fu) & ~(g.chip_reg[0] >> 4 & 3u);
    else can = (g.chip_on ? 0x01u : 0x7Du) & ~(g.chip_reg[2] >> 6 & 1u);
    g.chip_reg[r] = (u8)((g.chip_reg[r] & ~can) | (v & can));
    if (g.chip_reg[0] & 0x40) g.chip_on = 1;
    mmm01_banks();
}

/* ---- MBC6 ---------------------------------------------------------------
 * Net de Get only. $4000 and $6000 are separate 8 KiB windows, each onto the
 * ROM or a 1 MiB flash chip (Macronix MX29F008) that keeps downloaded games;
 * $A000 and $B000 are separate 4 KiB windows onto 32 KiB of RAM. The flash
 * takes commands as writes: $AA to $5555, $55 to $2AAA, then the command.
 * Erasing and programming are done at once here. */

u8 *gb_mbc6_mem;
#define M g.mbc6
#define FLASH (gb_mbc6_mem + MBC6_RAM)
#define FLASH_HIDDEN (FLASH + MBC6_FLASH)
#define FLASH_PROTECTED (FLASH_HIDDEN[256])

enum { FL_READ, FL_ID, FL_HIDDEN, FL_STATUS, FL_PROGRAM, FL_PROGRAM_HIDDEN };

/* Reads the flash, or in its other modes its names and its state. */
static u8 flash_read(u32 a) {
    if (!M.flash_on) return 0xFF;
    switch (M.mode) {
    case FL_READ: return FLASH[a];
    case FL_ID:
        return (a & 3) == 0 ? 0xC2
            : (a & 3) == 1 ? 0x81
            : (a & 3) == 2 && FLASH_PROTECTED == 1 ? 0xC2
            : 0;
    case FL_HIDDEN: return FLASH_HIDDEN[a & 255];
    default: return (u8)(0x80 | (FLASH_PROTECTED == 1 ? 2 : 0));        /* finished */
    }
}

static u32 sector0_open(void) { return M.unlocked && FLASH_PROTECTED != 1; }

/* 128 bytes, then a write to the last one's address again to store them.
 * Programming can only clear bits. */
static void flash_program(u32 a, u8 v) {
    u32 i, base = M.last & ~127u;
    u8 *to = M.mode == FL_PROGRAM ? FLASH + base : FLASH_HIDDEN + (base & 128);
    if (!M.count || a != M.last) {
        if (!M.count) memset(M.page, 0xFF, sizeof M.page);
        M.page[a & 127] = v;
        M.last = a;
        if (M.count < 128) M.count++;
        return;
    }
    if (v != 0xF0 && (M.mode == FL_PROGRAM ? base >= 0x20000 || sector0_open() : M.unlocked))
        for (i = 0; i < 128; i++) to[i] &= M.page[i];
    M.count = 0;
    M.mode = v == 0xF0 ? FL_READ : FL_STATUS;
}

static void flash_command(u32 a, u8 v) {        /* the sixth write */
    u32 first = sector0_open() ? 0 : 0x20000;
    M.mode = FL_STATUS;
    if (M.command == 0x80 && v == 0x30) {
        if (a >= first) memset(FLASH + (a & ~0x1FFFFu), 0xFF, 0x20000);
    } else if (M.command == 0x80 && v == 0x10) memset(FLASH + first, 0xFF, MBC6_FLASH - first);
    else if (M.command == 0x77 && v == 0x77) M.mode = FL_HIDDEN;
    else if (M.command == 0x60 && v == 0x04) { if (M.unlocked) memset(FLASH_HIDDEN, 0xFF, 256); }
    else if (M.command == 0x60 && v == 0xE0) { M.mode = FL_PROGRAM_HIDDEN; M.count = 0; }
    else if (M.command == 0x60 && v == 0x40) { if (M.unlocked) FLASH_PROTECTED = 0; }
    else if (M.command == 0x60 && v == 0x20) { if (M.unlocked) FLASH_PROTECTED = 1; }
    else M.mode = FL_READ;
}

/* The flash's commands: each is a fixed run of writes, then its mode or the
 * bytes to program. */
static void flash_write(u32 a, u8 v) {
    u32 at = a & 0x7FFF;
    if (!M.flash_on) return;
    if (M.mode == FL_PROGRAM || M.mode == FL_PROGRAM_HIDDEN) { flash_program(a, v); return; }
    if (v == 0xF0) {
        M.mode = FL_READ;
        M.step = 0;
        return;
    }
    switch (M.step) {
    case 0: case 3: if (at == 0x5555 && v == 0xAA) M.step++; else M.step = 0; break;
    case 1: case 4: if (at == 0x2AAA && v == 0x55) M.step++; else M.step = 0; break;
    case 2:
        M.step = 0;
        if (at != 0x5555) break;
        M.command = v;
        if (v == 0x80 || v == 0x60 || v == 0x77) M.step = 3;
        else if (v == 0x90) M.mode = FL_ID;
        else if (v == 0xA0) { M.mode = FL_PROGRAM; M.count = 0; }
        break;
    default: M.step = 0; flash_command(a, v); break;
    }
}

static void flash_new(void);

/* Two halves of ROM or flash, two halves of RAM, each with its own bank. */
static u8 mbc6_read(u16 addr) {
    u32 w;
    if (addr < 0x8000) {
        w = addr >> 13 & 1;
        if (M.from_flash[w]) return flash_read((M.rom[w] & 0x7Fu) << 13 | (addr & 0x1FFF));
        return gb_rom[((M.rom[w] & 0x7Fu) << 13 | (addr & 0x1FFF)) % gb_rom_size];
    }
    if (!g.ram_enable) return 0xFF;
    return gb_mbc6_mem[(M.ram[addr >> 12 & 1] & 7u) << 12 | (addr & 0xFFF)];
}

static void mbc6_write(u16 addr, u8 v) {
    u32 w = addr >> 12 & 1;
    if (addr >= 0xA000) {
        if (g.ram_enable) gb_mbc6_mem[(M.ram[w] & 7u) << 12 | (addr & 0xFFF)] = v;
    } else if (addr >= 0x4000) {
        w = addr >> 13 & 1;
        if (M.from_flash[w]) flash_write((M.rom[w] & 0x7Fu) << 13 | (addr & 0x1FFF), v);
    } else if (addr >= 0x2000) {
        if (addr & 0x800) M.from_flash[w] = v >> 3 & 1;
        else M.rom[w] = v & 0x7F;
    } else switch (addr >> 10) {
        case 0: g.ram_enable = (v & 15) == 10; break;
        case 1: M.ram[0] = v & 7; break;
        case 2: M.ram[1] = v & 7; break;
        case 3: M.flash_on = v & 1; flash_new(); break;
        case 4: M.unlocked = v & 1; break;
        default: break;
    }
}

/* A new flash chip is erased. A save without a flash part (all zeros, or
 * all $FF, which marks none) counts as new too; the mark follows the
 * protection byte. The host may put a save in after the reset, so this is
 * looked at again when the game turns the flash on. */
static void flash_new(void) {
    if (FLASH_HIDDEN[257] == 0x6B) return;
    memset(FLASH, 0xFF, MBC6_FLASH + 256);
    FLASH_PROTECTED = 0;
    FLASH_HIDDEN[257] = 0x6B;
}

static void mbc6_reset(void) {
    flash_new();
    memset(&M, 0, sizeof M);
    M.rom[0] = 2;
    M.rom[1] = 3;
}

#undef M

/* ---- For gb_bus.c and gb_core.c ---- */

/* Passes a read, write or stretch of time to the chip on this cartridge. */
u8 chip_read(u16 addr) {
    switch (g.mbc) {
    case MBC_7: return mbc7_read(addr);
    case MBC_HUC3: return huc3_read(addr);
    case MBC_TAMA5: return tama5_read(addr);
    case MBC_MMM01: return mmm01_read(addr);
    case MBC_6: return mbc6_read(addr);
    default: return cam_read(addr);
    }
}

void chip_write(u16 addr, u8 v) {
    switch (g.mbc) {
    case MBC_7: mbc7_write(addr, v); break;
    case MBC_HUC3: huc3_write(addr, v); break;
    case MBC_TAMA5: tama5_write(addr, v); break;
    case MBC_MMM01: mmm01_write(addr, v); break;
    case MBC_6: mbc6_write(addr, v); break;
    default: cam_write(addr, v); break;
    }
}

void chip_tick(u32 dots) {
    if (g.cam_left) {
        if (g.cam_left > dots) g.cam_left -= dots;
        else {
            g.cam_left = 0;
            cam_capture();
            g.cam_reg[0] &= 6;
        }
    }
    if (gb_clock_held || (g.mbc != MBC_HUC3 && g.mbc != MBC_TAMA5)) return;
    g.rtc_dots += dots;
    if (g.rtc_dots < GB_CLOCK) return;
    g.rtc_dots -= GB_CLOCK;
    if (g.mbc == MBC_TAMA5) tama5_seconds(1);
    else if (++g.clock_seconds >= 60) { g.clock_seconds = 0; huc3_minutes(1); }
}

/* The chips' own state at power-on. */
void chip_reset(void) {
    g.chip_reg[4] = 0;
    g.tilt_x = g.tilt_y = 0x8000;
    g.ee_out = 1;
    if (g.mbc == MBC_MMM01) mmm01_banks();
    if (g.mbc == MBC_6) mbc6_reset();
    /* a new save: 1 January 2000, a Saturday */
    if (g.mbc == MBC_TAMA5 && !pair(T_DAY)) {
        set_pair(T_DAY, 1); set_pair(T_MONTH, 1); set_cell(T_WEEKDAY, 6);
    }
}

/* The host's emu_advance_clock for these clocks. */
void chip_advance_clock(u32 seconds) {
    if (g.mbc == MBC_TAMA5) { tama5_seconds(seconds); return; }
    huc3_minutes(seconds / 60);
    g.clock_seconds = (u8)(g.clock_seconds + seconds % 60);
    if (g.clock_seconds >= 60) { g.clock_seconds -= 60; huc3_minutes(1); }
}
