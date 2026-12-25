/*
 * n64_gbpak.c — the Transfer Pak: a slot for a Game Boy cartridge on a
 * controller, one for each of the four. The game sees 16 KiB of the
 * cartridge's address space at a time, in blocks of 32 bytes.
 *
 * The Game Boy cartridge, with its save memory and clock, belongs to the
 * host, like the pak itself: a save state holds only the state of the pak
 * and of the cartridge's chip. Loading one doesn't bring back an older
 * Game Boy save.
 */
#include "n64.h"

enum { CHIP_NONE, CHIP_MBC1, CHIP_MBC2, CHIP_MBC3, CHIP_MBC5 };
#define GB_ROM_MAX 0x800000u
#define GB_CLOCK_BYTES 48u

static struct GbCart {
    u8 *data;                   /* the game, and the room kept for it */
    u32 room, size;
    u32 chip, battery, clock, ram_size;
    /* then the clock, laid out as in the Game Boy core's saves */
    u8  ram[0x20000 + GB_CLOCK_BYTES];
} gb_cart[4];

/* ---- the host's side ---- */

/* Room for a Game Boy game, which the player fills before emu_gb_cart_load. */
EMU_EXPORT u8 *emu_gb_cart_buffer(u32 port, u32 size) {
    struct GbCart *c;
    if (port > 3 || size < 0x8000 || size > GB_ROM_MAX) {
        emu_fail(EMU_ERR_ROM, "The file is too small or too large to be a Game Boy game.");
        return 0;
    }
    c = &gb_cart[port];
    c->size = 0;
    if (size > c->room) {
        c->data = (u8 *)emu_alloc(size);
        c->room = c->data ? size : 0;
        if (!c->data) emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    }
    return c->data;
}

/* The cartridge's chip as after power-on. */
static void unplug_chip(u32 port) {
    memset(&g.gbpak[port], 0, sizeof g.gbpak[port]);
    g.gbpak[port].rom_bank = 1;
}

/* Puts the game in the buffer into the slot; size 0 empties it. */
EMU_EXPORT s32 emu_gb_cart_load(u32 port, u32 size) {
    static const u32 ram[6] = { 0, 0x800, 0x2000, 0x8000, 0x20000, 0x10000 };
    struct GbCart *c;
    u32 type;
    if (port > 3) return emu_fail(EMU_ERR_ROM, "There is no such controller.");
    c = &gb_cart[port];
    c->size = 0;
    unplug_chip(port);
    if (!size) return EMU_OK;
    if (!c->data || size > c->room || size < 0x8000)
        return emu_fail(EMU_ERR_ROM, "The file is too small to be a Game Boy game.");
    type = c->data[0x147];
    c->battery = c->clock = 0;
    switch (type) {
    case 0x00: case 0x08: case 0x09: /* no chip */
        c->chip = CHIP_NONE;
        c->battery = type == 9;
        break;
    case 0x01: case 0x02: case 0x03: c->chip = CHIP_MBC1; c->battery = type == 3; break; /* MBC1 */
    case 0x05: case 0x06: c->chip = CHIP_MBC2; c->battery = type == 6; break; /* MBC2 */
    case 0x0F: case 0x10: /* MBC3 with a clock */
        c->chip = CHIP_MBC3;
        c->battery = c->clock = 1;
        break;
    case 0x11: case 0x12: case 0x13: /* MBC3 */
        c->chip = CHIP_MBC3;
        c->battery = type == 0x13;
        break;
    case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: /* MBC5 */
        c->chip = CHIP_MBC5;
        c->battery = type == 0x1B || type == 0x1E;
        break;
    default:
        return emu_fail(
            EMU_ERR_ROM, "This Game Boy cartridge's chip isn't supported in the Transfer Pak.");
    }
    c->ram_size = c->chip == CHIP_MBC2 ? 512 : c->data[0x149] < 6 ? ram[c->data[0x149]] : 0;
    /* it has no banks */
    if (c->chip == CHIP_NONE && c->ram_size > 0x2000) c->ram_size = 0x2000;
    memset(c->ram, 0, sizeof c->ram);
    c->size = size;
    return EMU_OK;
}

/* The cartridge's save memory, as the Game Boy core keeps it. */
EMU_EXPORT u8 *emu_gb_cart_save(u32 port) { return port < 4 ? gb_cart[port].ram : 0; }
EMU_EXPORT u32 emu_gb_cart_save_size(u32 port) {
    const struct GbCart *c = &gb_cart[port & 3];
    return port > 3 || !c->size || !c->battery ? 0 : c->ram_size + (c->clock ? GB_CLOCK_BYTES : 0);
}

/* The clock's registers: seconds, minutes, hours, days, and the ninth bit
 * of the days with the halt and carry flags. */
static u8 *clock_at(struct GbCart *c, u32 latched, u32 i) {
    return c->ram + c->ram_size + (latched ? 20 : 0) + i * 4;
}

/* The cartridge's battery keeps its clock going; only the host knows for how
 * long. Returns 1 if it has one. */
EMU_EXPORT u32 emu_gb_cart_advance(u32 port, u32 seconds) {
    struct GbCart *c = &gb_cart[port & 3];
    u32 flags, t, days;
    if (port > 3 || !c->size || !c->clock) return 0;
    flags = *clock_at(c, 0, 4);
    if (flags & 0x40) return 1;
    t = *clock_at(c, 0, 0) + *clock_at(c, 0, 1) * 60u + *clock_at(c, 0, 2) * 3600u
        + seconds % 86400;
    days = (*clock_at(c, 0, 3) | (flags & 1) << 8) + seconds / 86400 + t / 86400;
    t %= 86400;
    if (days > 511) { days &= 511; flags |= 0x80; }
    *clock_at(c, 0, 0) = (u8)(t % 60);
    *clock_at(c, 0, 1) = (u8)(t / 60 % 60);
    *clock_at(c, 0, 2) = (u8)(t / 3600);
    *clock_at(c, 0, 3) = (u8)days;
    *clock_at(c, 0, 4) = (u8)((flags & 0xC0) | days >> 8);
    return 1;
}

/* ---- the cartridge ---- */

/* The bank of save memory in use. An MBC1 in its simple mode has only the
 * first. */
static u32 ram_bank(const struct GbCart *c, const GbPak *p) {
    return c->chip == CHIP_MBC1 && !p->mode ? 0 : p->ram_bank;
}

/* A byte of the cartridge, by the Game Boy's address. */
static u8 cart_get(struct GbCart *c, const GbPak *p, u32 a) {
    if (a < 0x8000) {
        u32 bank = a >> 14;
        if (bank)
            bank = c->chip == CHIP_NONE ? 1
            : c->chip == CHIP_MBC1 ? p->rom_bank | (u32)p->ram_bank << 5 : p->rom_bank;
        else if (c->chip == CHIP_MBC1 && p->mode) bank = (u32)p->ram_bank << 5;
        return c->data[(bank * 0x4000 + (a & 0x3FFF)) % c->size];
    }
    if (a < 0xA000 || a >= 0xC000) return 0xFF;
    if (c->chip != CHIP_NONE && !p->ram_on) return 0xFF;
    if (c->chip == CHIP_MBC2) return 0xF0 | c->ram[a & 0x1FF];
    if (c->chip == CHIP_MBC3 && p->ram_bank >= 8)
        return c->clock && p->ram_bank < 13 ? *clock_at(c, 1, p->ram_bank - 8u) : 0xFF;
    if (!c->ram_size) return 0xFF;
    return c->ram[(ram_bank(c, p) * 0x2000 + (a & 0x1FFF)) % c->ram_size];
}

/* A write to the cartridge: below 8000h to the chip's registers, above that to
 * its save memory or clock. */
static void cart_put(struct GbCart *c, GbPak *p, u32 a, u8 v) {
    static const u8 used[5] = { 0x3F, 0x3F, 0x1F, 0xFF, 0xC1 };
    u32 i;
    if (a >= 0x8000) {
        if (a < 0xA000 || a >= 0xC000 || (c->chip != CHIP_NONE && !p->ram_on)) return;
        if (c->chip == CHIP_MBC2) c->ram[a & 0x1FF] = v & 15;
        else if (c->chip == CHIP_MBC3 && p->ram_bank >= 8) {
            if (c->clock && p->ram_bank < 13)
                *clock_at(c, 0, p->ram_bank - 8u) = *clock_at(c, 1, p->ram_bank - 8u) = v
                    & used[p->ram_bank - 8];
        } else if (c->ram_size) c->ram[(ram_bank(c, p) * 0x2000 + (a & 0x1FFF)) % c->ram_size] = v;
        return;
    }
    switch (c->chip) {
    case CHIP_MBC1:
        if (a < 0x2000) p->ram_on = (v & 15) == 10;
        else if (a < 0x4000) p->rom_bank = (v & 31) ? v & 31 : 1;
        else if (a < 0x6000) p->ram_bank = v & 3;
        else p->mode = v & 1;
        break;
    case CHIP_MBC2:
        if (a >= 0x4000) break;
        if (a & 0x100) p->rom_bank = (v & 15) ? v & 15 : 1;
        else p->ram_on = (v & 15) == 10;
        break;
    case CHIP_MBC3:
        if (a < 0x2000) p->ram_on = (v & 15) == 10;
        else if (a < 0x4000) p->rom_bank = (v & 127) ? v & 127 : 1;
        else if (a < 0x6000) p->ram_bank = v & 15;
        else {
            if (p->mode == 0 && v == 1 && c->clock)
                for (i = 0; i < 5; i++) *clock_at(c, 1, i) = *clock_at(c, 0, i);
            p->mode = v;
        }
        break;
    case CHIP_MBC5:
        if (a < 0x2000) p->ram_on = (v & 15) == 10;
        else if (a < 0x3000) p->rom_bank = (u16)((p->rom_bank & 0x100) | v);
        else if (a < 0x4000) p->rom_bank = (u16)((p->rom_bank & 0xFF) | (v & 1) << 8);
        /* bit 3 is the motor on some */
        else if (a < 0x6000) p->ram_bank = v & (c->data[0x147] >= 0x1C ? 7 : 15);
        break;
    }
}

/* ---- the pak: power at 8000h, the bank at A000h, status at B000h ---- */

/* The 32 bytes at an address of the pak. */
void gbpak_read(u32 port, u32 a, u8 *out) {
    GbPak *p = &g.gbpak[port];
    struct GbCart *c = &gb_cart[port];
    u32 i, v = 0;
    switch (a >> 12) {
    case 8: v = p->power ? 0x84 : 0; break;
    case 11:
        v = (p->power ? 0x80 : 0) | (c->size ? 0 : 0x40) | (u32)(p->reset & 3) << 2
            | (p->access && c->size ? 1 : 0);
        /* "Was reset" is seen once; then only whether it is running stays. */
        if (p->access) { if (p->reset == 3) p->reset = 2; }
        else if (p->reset) p->reset = p->reset == 2 ? 1 : 0;
        break;
    case 12: case 13: case 14: case 15:
        if (p->power && c->size) {
            for (i = 0; i < 32; i++)
                out[i] = cart_get(c, p, (u32)(p->bank & 3) << 14 | (a & 0x3FE0) | i);
            return;
        }
        break;
    }
    memset(out, (int)v, 32);
}

/* Writes to the pak. Its registers take the last byte of the 32. */
void gbpak_write(u32 port, u32 a, const u8 *in) {
    GbPak *p = &g.gbpak[port];
    struct GbCart *c = &gb_cart[port];
    u32 i, v = in[31];
    switch (a >> 12) {
    case 8:
        if (v == 0x84 && !p->power) {
            unplug_chip(port);
            p->power = 1;
            p->bank = 3;
        } else if (v == 0xFE) p->power = p->access = 0;
        break;
    case 10: if (p->power) p->bank = v > 3 ? 0 : (u8)v; break;
    case 11: if (p->power) { p->access = v & 1; if (p->access) p->reset = 3; } break;
    case 12: case 13: case 14: case 15:
        if (p->power && c->size)
            for (i = 0; i < 32; i++)
                cart_put(c, p, (u32)(p->bank & 3) << 14 | (a & 0x3FE0) | i, in[i]);
        break;
    }
}
