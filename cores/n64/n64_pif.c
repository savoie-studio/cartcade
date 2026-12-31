/*
 * n64_pif.c — the PIF's serial commands (controllers, Controller Paks and
 * the cartridge's EEPROM) and the save chips on the cartridge's own bus
 * (SRAM and FlashRAM).
 */
#include "n64.h"

/* ---- which save chip a cartridge has ----
 * Nothing in the file says, so this goes by the game's two-letter code (at
 * 3Ch in the header), from public lists of the cartridges. Games not here
 * have none of their own; many of those use a Controller Pak. */
static const char codes_eeprom_4k[] =
    "WR TW HF OS TC ER AG AB S3 TN BN BK FH MU BC BH HA BM BV BD CT CH CG P2 XO CU CX DY DQ DR N6 "
    "DU JM FW F2 "
    "KA FG GL GV GE HP PG IJ IC FY KI LL LR KT LB MW ML TM MI MG MO MS MR CR EA PW PY PT RA WQ SU "
    "SN K2 SV FX "
    "S6 NA RS SW SC SA B6 SM SS TX T6 TP TJ RC TR TB GU IR VL VY WC AD WU YK MZ K4";
static const char
    codes_eeprom_16k[] = "B7 GT FU CW CZ D6 DO D2 3D MX GC IM NB MV M8 EV PP UB PD RZ R7 EP YS";
static const char codes_sram[] = "TE VB B5 RE FZ SI G6 GP YW HY IB PS PA P4 J5 P6 PE JG ZL KG MF "
                                 "RI UT UM OB PM A2 VP WL W2 WX AL";
static const char codes_sram_96k[] = "DZ";       /* Dezaemon 3D: three chips' worth */
static const char codes_flash[] = "CC DA AF JF KJ ZS M6 CK MQ PN PF PO P3 RH SQ T9 W4 DP";

/* Whether a game's two letters are in a list. */
static u32 listed(const char *list, u32 a, u32 b) {
    for (; list[0]; list += list[2] ? 3 : 2) if ((u8)list[0] == a && (u8)list[1] == b) return 1;
    return 0;
}
/* Finds the game's save chip in the lists above. */
void cart_find_save(void) {
    u32 a = rom[0x3C ^ 3], b = rom[0x3D ^ 3];
    cart_eeprom = listed(codes_eeprom_4k, a, b) ? 512 : listed(codes_eeprom_16k, a, b) ? 2048 : 0;
    cart_sram = listed(codes_sram, a, b) ? 0x8000 : listed(codes_sram_96k, a, b) ? 0x18000 : 0;
    cart_flash = listed(codes_flash, a, b) ? 0x20000 : 0;
}
u32 cart_save_size(void) { return cart_eeprom + cart_sram + cart_flash; }

/* The game's own save, then the Controller Pak, one after the other. */
#define EEPROM g.save
#define PAK (g.save + cart_save_size())

/* ---- Controller Pak ---- */

/* The checksum a controller sends with each block of 32 bytes. */
static u8 pak_crc(const u8 *d) {
    u32 c = 0, i, b;
    for (i = 0; i <= 32; i++)
        for (b = 0x80; b; b >>= 1) {
            u32 top = c & 0x80;
            c = (c << 1) & 0xFF;
            if (i < 32 && (d[i] & b)) c |= 1;
            if (top) c ^= 0x85;
        }
    return (u8)c;
}

/* An empty, formatted Pak: a label in four places, the table of free
 * pages twice, and the empty list of notes. */
void pak_format(void) {
    static const u8 at[4] = { 1, 3, 4, 6 };
    u8 *p = PAK;
    u32 i, k, sum = 0;
    memset(p, 0, 0x8000);
    for (i = 0; i < 4; i++) {
        u8 *b = p + at[i] * 32;
        for (k = 0; k < 24; k++) b[k] = (u8)(0x40 + k * 7);    /* a serial number: any will do */
        b[25] = 1;                                              /* a Pak */
        b[26] = 1;                                              /* of one bank */
        for (sum = 0, k = 0; k < 28; k += 2) sum += (u32)b[k] << 8 | b[k + 1];
        b[28] = (u8)(sum >> 8); b[29] = (u8)sum;
        sum = 0xFFF2 - sum;
        b[30] = (u8)(sum >> 8); b[31] = (u8)sum;
    }
    for (i = 1; i < 3; i++) {
        u8 *t = p + i * 256;
        for (k = 5; k < 128; k++) t[k * 2 + 1] = 3;             /* free */
        for (sum = 0, k = 10; k < 256; k++) sum += t[k];
        t[1] = (u8)sum;
    }
}

/* Turns a Rumble Pak's motor on or off, and adds up how long it ran. */
static void motor(u32 port, u32 on) {
    s64 t = time_now();
    if (g.rumble_on[port]) g.rumble_ran[port] += t - g.rumble_since[port];
    g.rumble_on[port] = on;
    g.rumble_since[port] = t;
}

/* One command to a controller: tx is what was sent (nt bytes), rx takes the
 * answer (nr bytes), and status says if there was none. */
static void controller(u32 port, const u8 *tx, u32 nt, u8 *rx, u32 nr, u8 *status) {
    const u32 has = n64_accessory[port];
    u32 i, a;
    if (has == PORT_EMPTY) { *status |= 0x80; return; }
    switch (tx[0]) {
    case 0x00: case 0xFF:                                   /* what are you? */
        if (nr > 0) rx[0] = 0x05;
        if (nr > 1) rx[1] = 0x00;
        if (nr > 2) rx[2] = has == PORT_BARE ? 2 : 1;   /* whether a Pak is in */
        break;
    case 0x01:                                              /* buttons and stick */
        if (nr > 0) rx[0] = (u8)(g.input[port] >> 8);
        if (nr > 1) rx[1] = (u8)g.input[port];
        if (nr > 2) rx[2] = (u8)g.stick[port][0];
        if (nr > 3) rx[3] = (u8)g.stick[port][1];
        break;
    case 0x02:                                              /* read the pak */
        if (nt < 3 || nr < 33) { *status |= 0x40; break; }
        a = ((u32)tx[1] << 8 | tx[2]) & 0xFFE0;
        if (has == PORT_GAME_BOY) gbpak_read(port, a, rx);
        else
            for (i = 0; i < 32; i++)
                rx[i] = has == PORT_PAK ? (a < 0x8000 ? PAK[a + i] : 0)
                : has == PORT_RUMBLE && (a >> 12) == 8 ? 0x80 : 0;
        rx[32] = (u8)(pak_crc(rx) ^ (has == PORT_BARE ? 0xFF : 0));
        break;
    case 0x03:                                              /* write to the pak */
        if (nt < 35 || nr < 1) { *status |= 0x40; break; }
        a = ((u32)tx[1] << 8 | tx[2]) & 0xFFE0;
        if (has == PORT_PAK && a < 0x8000) for (i = 0; i < 32; i++) PAK[a + i] = tx[3 + i];
        if (has == PORT_RUMBLE && (a >> 12) == 12) motor(port, tx[34] & 1);
        if (has == PORT_GAME_BOY) gbpak_write(port, a, tx + 3);
        rx[0] = (u8)(pak_crc(tx + 3) ^ (has == PORT_BARE ? 0xFF : 0));
        break;
    default: *status |= 0x80; break;
    }
}

/* One command to the EEPROM on the cartridge, in blocks of 8 bytes. */
static void eeprom(const u8 *tx, u32 nt, u8 *rx, u32 nr, u8 *status) {
    u32 i, mask = cart_eeprom / 8 - 1;
    if (!cart_eeprom) {
        *status |= 0x80;
        emu_note("asked for an EEPROM it isn't listed with", tx[0]);
        return;
    }
    switch (tx[0]) {
    case 0x00: case 0xFF:                                   /* what are you? */
        if (nr > 0) rx[0] = 0;
        if (nr > 1) rx[1] = cart_eeprom > 512 ? 0xC0 : 0x80;
        if (nr > 2) rx[2] = 0;
        break;
    case 0x04:                                              /* read 8 bytes */
        if (nt < 2) break;
        for (i = 0; i < 8 && i < nr; i++) rx[i] = EEPROM[(tx[1] & mask) * 8 + i];
        break;
    case 0x05:                                              /* write 8 bytes */
        if (nt < 10) break;
        for (i = 0; i < 8; i++) EEPROM[(tx[1] & mask) * 8 + i] = tx[2 + i];
        if (nr) rx[0] = 0;
        break;
    default: *status |= 0x80;
    }
}

/* ---- someone else's code: the 6105 lock-out chip's answer ----
 * By X-Scale, who worked out the method and its two tables from recorded
 * answers (2011, BSD 2-clause license: LICENSE-cic-6105.txt; see LICENSES.md).
 * Rewritten here to work in place on the PIF's memory. A few late games send
 * this challenge, 30 numbers of 4 bits, and stop if the answer is wrong. */
static void challenge(void) {
    static const u8 table[2][16] = {
        { 4, 7, 10, 7, 14, 5, 14, 1, 12, 15, 8, 15, 6, 3, 6, 9 },
        { 4, 1, 10, 7, 14, 5, 14, 1, 12, 9, 8, 5, 6, 3, 12, 9 } };
    u32 i, key = 11, which = 0;
    for (i = 0; i < 30; i++) {
        u32 in = (g.pif_ram[0x30 + i / 2] >> ((i & 1) ? 0 : 4)) & 15;
        u32 out = (key + 5 * in) & 15, sign, mag;
        g.pif_ram[0x30 + i / 2] = (u8)((i & 1) ? (g.pif_ram[0x30 + i / 2] & 0xF0) | out
            : (g.pif_ram[0x30 + i / 2] & 15) | out << 4);
        key = table[which][out];
        sign = out >> 3;
        mag = (sign ? ~out : out) & 7;
        if (mag % 3 != 1) sign ^= 1;
        if (which && (out == 1 || out == 9)) sign = 1;
        if (which && (out == 11 || out == 14)) sign = 0;
        which = sign;
    }
    g.pif_ram[0x2E] = g.pif_ram[0x2F] = 0;
}

/* ---- our own again ----
 * Carries out the commands in the PIF's memory, one after another: each is a
 * device's turn. Returns how long it takes, in cycles. A device's bytes go over one slow
 * wire, 4 microseconds a bit, so a block of a Controller Pak takes over a
 * millisecond. */
u32 pif_run(void) {
    u8 *p = g.pif_ram;
    u32 i = 0, ch = 0, cmd = p[63], time = 20400;
    if (cmd & 2) {
        challenge();
        p[63] = 0;
        return time;
    }
    if (cmd & 0x7E) p[63] = 0;
    /* The commands stay in PIF RAM: each read runs them again. */
    while (i < 63 && ch < 6) {
        u32 nt = p[i], nr;
        u8 *st;
        if (nt == 0xFE) break;
        if (nt == 0xFF || nt == 0xFD) {
            i++;
            time += 2130;
            continue;
        }
        if (nt == 0) {
            ch++;
            i++;
            time += 2130;
            continue;
        }
        if (i + 1 >= 63) break;
        nr = p[i + 1] & 0x3F;
        nt &= 0x3F;
        st = &p[i + 1];
        *st &= 0x3F;
        if (i + 2 + nt + nr > 63) break;
        if (nt) {
            if (ch < 4) controller(ch, p + i + 2, nt, p + i + 2 + nt, nr, st);
            else if (ch == 4) eeprom(p + i + 2, nt, p + i + 2 + nt, nr, st);
            else *st |= 0x80;
            time += *st & 0x80 ? 27000 : 16500 + 3000 * (nt + nr);
        }
        i += 2 + nt + nr;
        ch++;
    }
    return time;
}

/* ---- SRAM and FlashRAM ---- */

enum { FLASH_READ, FLASH_STATUS, FLASH_ERASE, FLASH_WRITE };
#define FLASH_ID 0x1111800100C2001Eull

/* Where an address is in the SRAM. The 96 KB kind is three parts of 32 KB,
 * 40000h apart; past the third there is nothing, given as cart_sram. */
static u32 sram_at(u32 a) {
    u32 part = cart_sram > 0x8000 ? (a >> 18) & 3 : 0;
    return part < 3 ? part * 0x8000 + (a & 0x7FFF) : cart_sram;
}
static u8 sram_get(u32 a) {
    u32 at = sram_at(a);
    return at < cart_sram ? g.save[at] : 0;
}
static void sram_put(u32 a, u8 v) {
    u32 at = sram_at(a);
    if (at < cart_sram) g.save[at] = v;
}

/* The CPU reading the save chip directly. FlashRAM gives its status. */
u32 cart_read(u32 a) {
    if (a >= 0x08000000u && cart_flash)
        return (a & 4) ? (u32)g.flash_status : (u32)(g.flash_status >> 32);
    if (a >= 0x08000000u && cart_sram) {
        a &= ~3u;
        return (u32)sram_get(a) << 24 | (u32)sram_get(a + 1) << 16
            | (u32)sram_get(a + 2) << 8 | sram_get(a + 3);
    }
    return (a & 0xFFFF) << 16 | (a & 0xFFFF);
}

/* The CPU writing to it: for SRAM data, for FlashRAM commands. */
void cart_write(u32 a, u32 v) {
    u32 i;
    if (a < 0x08000000u) return;
    if (cart_sram) {
        for (i = 0; i < 4; i++) sram_put((a & ~3u) + i, (u8)(v >> (24 - 8 * i)));
        return;
    }
    if (!cart_flash || (a & 0x1FFFF) != 0x10000) return;
    switch (v >> 24) {
    case 0x4B: g.flash_off = (v & 0xFFFF) * 128; break;     /* the block to erase */
    case 0x78: /* erase mode */
        g.flash_mode = FLASH_ERASE;
        g.flash_status = 0x1111800800C2001Eull;
        break;
    case 0xA5: /* the page to write */
        g.flash_off = (v & 0xFFFF) * 128;
        g.flash_status = 0x1111800400C2001Eull;
        break;
    case 0xB4: g.flash_mode = FLASH_WRITE; break;           /* write mode */
    case 0xD2:                                              /* do it */
        if (g.flash_mode == FLASH_ERASE) memset(g.save + (g.flash_off & 0x1C000), 0xFF, 0x4000);
        else if (g.flash_mode == FLASH_WRITE)
            for (i = 0; i < 128; i++) g.save[(g.flash_off & 0x1FF80) + i] = g.flash_page[i];
        break;
    case 0xE1: g.flash_mode = FLASH_STATUS; g.flash_status = FLASH_ID; break; /* status mode */
    case 0xF0: /* read mode */
        g.flash_mode = FLASH_READ;
        g.flash_status = 0x1111800400C2001Eull;
        break;
    }
}

/* A transfer from the save chip to RDRAM, and back. FlashRAM keeps what is
 * written in a page of 128 bytes until the command to store it. */
void save_dma_read(u32 cart, u32 dram, u32 len) {
    u32 i, a = cart & 0x3FFFFFF;
    if (!cart_flash && !cart_sram) emu_note("asked for save memory it isn't listed with", cart);
    if (cart_flash) {
        if (g.flash_mode == FLASH_STATUS) {
            for (i = 0; i < len; i++)
                RAM8((dram + i) & (N64_RAM - 1)) = (u8)(g.flash_status >> (56 - 8 * (i & 7)));
            return;
        }
        for (i = 0; i < len; i++)
            RAM8((dram + i) & (N64_RAM - 1)) = g.save[((a & 0xFFFF) * 2 + i) & 0x1FFFF];
        return;
    }
    if (cart_sram)
        for (i = 0; i < len; i++) RAM8((dram + i) & (N64_RAM - 1)) = sram_get(a + i);
}

/* The other way. Flash takes it as the page to program next. */
void save_dma_write(u32 cart, u32 dram, u32 len) {
    u32 i, a = cart & 0x3FFFFFF;
    if (cart_flash) {
        for (i = 0; i < 128; i++)
            g.flash_page[i] = i < len ? RAM8((dram + i) & (N64_RAM - 1)) : 0xFF;
        return;
    }
    if (cart_sram)
        for (i = 0; i < len; i++) sram_put(a + i, RAM8((dram + i) & (N64_RAM - 1)));
}
