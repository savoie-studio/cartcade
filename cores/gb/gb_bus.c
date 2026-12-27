/*
 * gb_bus.c — memory map, cartridge chips (MBC1, MBC2, MBC3 + clock, MBC5 and
 * HuC1; the others are in gb_chips.c), timer, OAM DMA, Color HDMA, link port,
 * joypad and the M-cycle clock.
 *
 * What it knows of the hardware comes from Pan Docs and from the Mooneye test
 * programs, which are named where they settled something.
 */
#include "gb.h"

/* ---- The M-cycle clock ---------------------------------------------- */

/* The divider bit whose fall counts TIMA up, by TAC's speed. */
static const u16 timer_bits[4] = { 1u << 9, 1u << 3, 1u << 5, 1u << 7 };

static int timer_signal(void) {
    return (g.tac & 4) && (g.div & timer_bits[g.tac & 3]);
}

/* The sound chip's frame sequencer steps on a falling edge of DIV bit 4
 * (bit 5 in double speed); div counts CPU clocks, so that is bit 12 or 13. */
static u16 apu_div_bit(void) { return g.double_speed ? (1u << 13) : (1u << 12); }

static void tima_increment(void) {
    if (++g.tima == 0) g.tima_state = 1;   /* reads 00 for one M-cycle, then reloads */
}

/* Writing DIV clears the divider, and that can itself be a fall. */
static void set_div(u16 value) {
    int old_timer = timer_signal();
    int old_apu = (g.div & apu_div_bit()) != 0;
    g.div = value;
    if (old_timer && !timer_signal()) tima_increment();
    if (old_apu && !(g.div & apu_div_bit())) apu_div_event();
}

static void rtc_tick(u32 dots);

/* OAM DMA: 160 bytes, one an M-cycle. */
static void dma_copy_byte(void) {
    u16 src = (u16)(g.dma_src + g.dma_index);
    /* DMA reads from $E000 and above see work RAM. */
    if (src >= 0xE000) src = (u16)(src - 0x2000);
    g.dma_byte = bus_read(src);
    g.oam[g.dma_index++] = g.dma_byte;
}

/* A write to $FF46 at M-cycle 0 leaves OAM open in M-cycle 1 (a running
 * copy continues); the new copy blocks OAM and moves its first byte in
 * M-cycle 2, and its last in M-cycle 161. */
static void dma_tick(void) {
    if (g.dma_active) {
        if (g.dma_index >= 0xA0) g.dma_active = 0;
        else dma_copy_byte();
    }
    if (g.dma_delay && --g.dma_delay == 0) {
        g.dma_src = (u16)(g.dma_reg << 8);
        g.dma_index = 0;
        g.dma_active = 1;
        dma_copy_byte();
    }
}

/* The link port's internal clock comes from the divider: a bit shifts on
 * each falling edge of divider bit 8 (8192 Hz), or bit 3 in the Color's
 * fast mode (262144 Hz). Its tap runs one M-cycle ahead of DIV's own
 * (mooneye serial/boot_sclk_align, with DIV fixed by boot_div). */
static void serial_tick(u16 old_div) {
    u16 bit, before = (u16)(old_div + 4), now = (u16)(g.div + 4);
    if ((g.sc & 0x81) != 0x81 || link_waiting()) return;    /* only our own clock's runs */
    bit = (g.cgb && (g.sc & 2)) ? (1u << 3) : (1u << 8);
    if (!(before & bit) || (now & bit)) return;
    g.sb = (u8)(g.sb << 1 | 1);                  /* nothing connected: shifts in 1s */
    if (++g.serial_bits >= 8) {
        if (link_wait()) return;                 /* the other console's byte comes now */
        g.serial_bits = 0;
        g.sc &= 0x7F;
        g.iflag |= INT_SERIAL;
    }
}

static int tac_write = -1;   /* a TAC value written during the current M-cycle */

static void apply_tac(u8 val) {
    int old = timer_signal();
    g.tac = val & 7;
    if (old && !timer_signal()) tima_increment();
}

/* One M-cycle, in two parts: the CPU-clocked parts (timer, DMA, link
 * port), then the dot-clocked parts (picture, sound, cartridge clock). */
static void tick_cpu_side(void) {
    int old_timer, old_apu;
    u16 old_div;

    if (g.tima_state == 1) {
        g.tima = g.tma;
        g.iflag |= INT_TIMER;
        g.tima_state = 2;
    } else if (g.tima_state == 2) g.tima_state = 0;

    /* A TAC write lands after the reload step but before this M-cycle's
       count (mooneye timer/rapid_toggle). */
    if (tac_write >= 0) { apply_tac((u8)tac_write); tac_write = -1; }

    old_timer = timer_signal();
    old_apu = (g.div & apu_div_bit()) != 0;
    old_div = g.div;
    g.div = (u16)(g.div + 4);
    if (old_timer && !timer_signal()) tima_increment();
    if (old_apu && !(g.div & apu_div_bit())) apu_div_event();

    dma_tick();
    serial_tick(old_div);
}

/* Time for the parts that only add dots up. */
static void dots_pass(u32 dots) {
    apu_owed += dots;
    if (g.has_rtc) rtc_tick(dots);
    if (g.mbc >= MBC_7) chip_tick(dots);
    if (g.rumble_on) g.rumble_dots += dots;
    g.frame_dots += dots;
}

static void tick_dot_side(void) {
    u32 dots = g.double_speed ? 2 : 4;
    ppu_tick(dots);
    dots_pass(dots);
}

/* Overclock (emu_set_overclock): extra M-cycles of CPU time are added as
 * each frame's line 0 begins, after V-Blank, with the timer, link port,
 * picture, sound and clock chip paused; oc_left is what remains. OAM DMA
 * keeps running: while it runs the CPU sees its bytes on the bus, so a
 * DMA started then must still end on time. Always 0 between frames, as a
 * frame ends at V-Blank. */
u32 oc_left, oc_percent = 100;

/* In most M-cycles nothing happens but counting. `quiet` is how many of those
 * are certain to come next, and `owed` how many have passed uncounted.
 * time_settle counts them; everything that uses what they count (the
 * divider, the picture's position, the clocks) or changes what comes next
 * calls it first. Both are 0 between frames, so states needn't hold them. */
static u32 quiet, owed;

/* M-cycles before the one in which a divider bit next falls. */
static u32 before_fall(u32 div, u32 bit) { return (bit * 2 - (div & (bit * 2 - 1)) + 3) / 4 - 1; }

/* The M-cycles from here in which nothing happens: up to the nearest of the
 * timer, the sound's steps, the link port, the picture, the frame's end and
 * the end of this console's turn when two are linked. */
static u32 count_quiet(void) {
    u32 n, dots = g.double_speed ? 2 : 4, k;
    if (oc_left || g.dma_active || g.dma_delay || g.tima_state || tac_write >= 0) return 0;
    n = before_fall(g.div, apu_div_bit());
    if ((g.tac & 4) && (k = before_fall(g.div, timer_bits[g.tac & 3])) < n) n = k;
    if ((g.sc & 0x81) == 0x81
        && (k = before_fall(g.div + 4u, (g.cgb && (g.sc & 2)) ? 1u << 3 : 1u << 8)) < n)
        n = k;
    k = ppu_quiet_dots() / dots;
    if (k < n) n = k;
    /* A frame can end by its length (emu_run_frame). */
    k = g.frame_dots < GB_DOTS_PER_FRAME ? GB_DOTS_PER_FRAME : 2 * GB_DOTS_PER_FRAME;
    k = g.frame_dots < k ? (k - g.frame_dots - 1) / dots : 0;
    if (k < n) n = k;
    if (link_on && (k = link_dots_left() / dots) < n) n = k;
    return n;
}

/* Counts the M-cycles owed, so the divider, picture and clocks are up to
 * date. */
void time_settle(void) {
    u32 n = owed, dots = n * (g.double_speed ? 2 : 4);
    quiet = owed = 0;
    if (!n) return;
    g.div = (u16)(g.div + n * 4);
    if (g.lcdc & 0x80) g.dot = (u16)(g.dot + dots);
    dots_pass(dots);
}

/* The dots passed but not counted yet. */
u32 time_owed(void) { return owed * (g.double_speed ? 2 : 4); }

/* An M-cycle in which something may happen, all of it worked out. */
static void tick_busy(void) {
    time_settle();
    if (oc_left) {
        oc_left--;
        dma_tick();
        return;
    }
    tick_cpu_side();
    tick_dot_side();
    quiet = count_quiet();
}

/* The CPU's step in time; cpu_sleep skips all the quiet ones at once. */
static inline void tick(void) {
    if (quiet) { quiet--; owed++; }
    else tick_busy();
}

void cpu_idle(void) { tick(); }

void cpu_sleep(void) {
    if (quiet) { owed += quiet; quiet = 0; }
    else tick_busy();
}

/* While OAM DMA runs it owns the bus it reads from: the CPU then sees the
 * byte being copied there, and OAM is unreadable. The buses are 0, the
 * cartridge's, and 1, video memory's. The Color console has a third for work
 * RAM, so a DMA from work RAM doesn't block ROM reads there (Wizardry, Snow
 * White and others run code from ROM during DMA). */
static int dma_bus(u16 addr) {
    if (addr >= 0x8000 && addr < 0xA000) return 1;
    if (gm.hw && addr >= 0xC000) return 2;
    return 0;
}
static int dma_conflict(u16 addr) {
    if (!g.dma_active || addr >= 0xFF00) return 0;
    if (addr >= 0xFE00) return 2;
    return dma_bus(addr) == dma_bus(g.dma_src) ? 1 : 0;
}

/* Video memory and OAM: the CPU reaches them before the picture processor
 * finishes the M-cycle (mooneye ppu/intr_2_mode0_timing,
 * intr_2_mode3_timing). */
static int video_memory(u16 addr) {
    return (addr >= 0x8000 && addr < 0xA000) || (addr >= 0xFE00 && addr < 0xFEA0);
}
/* and so for reads of its registers. */
static int video_register(u16 addr) {
    return (addr >= 0xFF40 && addr <= 0xFF4B) || (addr >= 0xFF68 && addr <= 0xFF6B);
}

static u8 read_now(u16 addr) {
    int c = dma_conflict(addr);
    return c == 2 ? 0xFF : c == 1 ? g.dma_byte : bus_read(addr);
}

u8 cpu_read(u16 addr) {
    if (addr >= 0xFF00 && addr < 0xFF80) time_settle();
    if (!quiet && (video_memory(addr) || video_register(addr))) {
        u8 v;
        time_settle();
        tick_cpu_side();
        v = read_now(addr);
        tick_dot_side();
        return v;
    }
    tick();
    return read_now(addr);
}

void cpu_write(u16 addr, u8 val) {
    if (addr >= 0xFF00) {                /* a register can change what comes next */
        time_settle();
        if (addr == 0xFF07) {
            tac_write = val;
            tick();
            return;
        }
        tick();
        bus_write(addr, val);
        quiet = 0;
        return;
    }
    if (!quiet && video_memory(addr)) {
        time_settle();
        tick_cpu_side();
        if (!dma_conflict(addr)) bus_write(addr, val);
        tick_dot_side();
        return;
    }
    tick();
    if (!dma_conflict(addr)) bus_write(addr, val);
}

/* ---- Cartridge -------------------------------------------------------- */

/* The MBC3 clock registers live just after cartridge RAM, in the 48-byte
 * layout most emulators use for .sav files: five registers and five latched
 * copies as 32-bit little-endian words, then an 8-byte timestamp (0:
 * unknown). */
static u8 *rtc_slot(int latched, int i) {
    return &g.cart_ram[g.cart_ram_size + (u32)(latched ? 20 : 0) + (u32)i * 4];
}
static u8 rtc_get(int latched, int i) { return *rtc_slot(latched, i); }

/* Sets one of the clock's registers and clears the spare bytes kept with it. */
static void rtc_set(int latched, int i, u8 v) {
    u8 *p = rtc_slot(latched, i);
    p[0] = v;
    p[1] = 0;
    p[2] = 0;
    p[3] = 0;
}

/* The clock's next second. Bit 7 of its last register says the days ran
 * over. */
static void rtc_second(void) {
    u8 s, m, h, dh;
    u16 d;
    s = rtc_get(0, 0); m = rtc_get(0, 1); h = rtc_get(0, 2);
    dh = rtc_get(0, 4);
    d = (u16)(rtc_get(0, 3) | (dh & 1) << 8);
    /* Counters roll over at their bit width, not at 60, if set out of range. */
    s = (u8)((s + 1) & 0x3F);
    if (s == 60) {
        s = 0;
        m = (u8)((m + 1) & 0x3F);
        if (m == 60) {
            m = 0;
            h = (u8)((h + 1) & 0x1F);
            if (h == 24) {
                h = 0;
                if (++d > 0x1FF) { d = 0; dh |= 0x80; }
            }
        }
    }
    rtc_set(0, 0, s); rtc_set(0, 1, m); rtc_set(0, 2, h);
    rtc_set(0, 3, (u8)d);
    rtc_set(0, 4, (u8)((dh & 0xC0) | (d >> 8)));
}

u32 gb_clock_held;

static void rtc_tick(u32 dots) {
    if (gb_clock_held || (rtc_get(0, 4) & 0x40)) return;            /* or halted */
    g.rtc_dots += dots;
    if (g.rtc_dots < GB_CLOCK) return;
    g.rtc_dots -= GB_CLOCK;
    rtc_second();
}

/* The seconds that passed while the game wasn't running. A halted clock
 * stands still; more than 511 days set the carry flag, as on the chip. */
u32 gb_advance_clock(u32 seconds) {
    u32 t, days;
    u8 dh;
    if (g.mbc == MBC_HUC3 || g.mbc == MBC_TAMA5) { chip_advance_clock(seconds); return 2; }
    if (!g.has_rtc) return 0;
    if (rtc_get(0, 4) & 0x40) return 1;
    /* Impossible times (a game can set 61 seconds) count on in their own
     * way. */
    while (seconds && (rtc_get(0, 0) > 59 || rtc_get(0, 1) > 59 || rtc_get(0, 2) > 23)) {
        rtc_second();
        seconds--;
    }
    if (!seconds) return 1;
    t = rtc_get(0, 0) + rtc_get(0, 1) * 60u + rtc_get(0, 2) * 3600u + seconds % 86400;
    dh = rtc_get(0, 4);
    days = (rtc_get(0, 3) | (dh & 1u) << 8) + seconds / 86400 + t / 86400;
    t %= 86400;
    if (days > 511) dh |= 0x80;
    rtc_set(0, 0, (u8)(t % 60)); rtc_set(0, 1, (u8)(t / 60 % 60)); rtc_set(0, 2, (u8)(t / 3600));
    rtc_set(0, 3, (u8)days);
    rtc_set(0, 4, (u8)((dh & 0xC0) | (days >> 8 & 1)));
    return 1;
}

static const u8 rtc_masks[5] = { 0x3F, 0x3F, 0x1F, 0xFF, 0xC1 };

/* The registers as the cartridge has them at power-on. */
void cart_reset(void) {
    g.ram_enable = 0;
    g.ram_bank = 0;
    g.mbc1_mode = 0;
    g.bank_hi = 0;
    g.rom_bank = 1;
    g.rtc_latch_prev = 0xFF;
    rom_map_clear();
    if (g.mbc >= MBC_7) chip_reset();
}

/* The banks at $0000 and $4000, once a read has found them; 0: not known. */
static const u8 *rom_map[2];
void rom_map_clear(void) { rom_map[0] = rom_map[1] = 0; }

static u8 rom_at(u32 half, u32 bank, u32 offset) {
    u32 at = (bank % gb_rom_banks) * 0x4000u;
    if (at + 0x4000 <= gb_rom_size) rom_map[half] = gb_rom + at;
    return at + offset < gb_rom_size ? gb_rom[at + offset] : 0xFF;
}

/* Chips with a clock, a camera or a motor go by the time. */
static int cart_timed(void) { return g.has_rtc || g.has_rumble || g.mbc >= MBC_7; }

/* What the cartridge shows at $0000-$7FFF and $A000-$BFFF. */
static u8 cart_read(u16 addr) {
    if (addr < 0x4000) {
        u32 bank = g.rom0_bank;
        if (g.mbc == MBC_1 && g.mbc1_mode) bank = (u32)g.bank_hi << (g.mbc1_multicart ? 4 : 5);
        return rom_at(0, bank, addr);
    }
    if (addr < 0x8000) {
        u32 bank = g.rom_bank;
        if (g.mbc == MBC_6) return chip_read(addr);
        if (g.mbc == MBC_1) {
            /* Multicart boards wire only 4 of the 5 low bank bits. */
            if (g.mbc1_multicart) bank = (u32)g.bank_hi << 4 | (g.rom_bank & 0x0F);
            else bank = (u32)g.bank_hi << 5 | (g.rom_bank & 0x1F);
        }
        return rom_at(1, bank, addr - 0x4000u);
    }
    /* $A000-$BFFF */
    if (cart_timed()) time_settle();
    if (g.mbc >= MBC_7) return chip_read(addr);
    if (g.mbc == MBC_NONE) {
        u32 i = addr - 0xA000u;
        return i < g.cart_ram_size ? g.cart_ram[i] : 0xFF;
    }
    if (g.mbc == MBC_HUC1) {
        /* Infrared mode: bit 0 is the light sensor; 0 is "no light seen". */
        if (g.mbc1_mode) return 0xC0;
        if (!g.cart_ram_size) return 0xFF;
        return g.cart_ram[(g.ram_bank * 0x2000u + (addr - 0xA000u)) % g.cart_ram_size];
    }
    if (!g.ram_enable) return 0xFF;
    switch (g.mbc) {
    case MBC_2:
        return (u8)(0xF0 | g.cart_ram[addr & 0x1FF]);
    case MBC_3:
        if (g.ram_bank >= 0x08 && g.ram_bank <= 0x0C) {
            if (!g.has_rtc) return 0xFF;
            return rtc_get(1, g.ram_bank - 8);          /* unused bits read 0 (rtc3test) */
        }
        /* fall through */
    default: {
        u32 bank = g.ram_bank;
        u32 i;
        if (g.mbc == MBC_1) bank = g.mbc1_mode ? g.bank_hi : 0;
        if (!g.cart_ram_size) return 0xFF;
        i = (bank * 0x2000u + (addr - 0xA000u)) % g.cart_ram_size;
        return g.cart_ram[i];
    }
    }
}

/* Writes: the cartridge's RAM or clock, or, below $8000, the chip's
 * registers. */
static void cart_write(u16 addr, u8 val) {
    if (cart_timed()) time_settle();
    if (addr < 0x8000 || g.mbc >= MBC_7) rom_map_clear();
    if (g.mbc >= MBC_7) { chip_write(addr, val); return; }
    if (addr >= 0xA000) {
        if (g.mbc == MBC_NONE) {
            u32 i = addr - 0xA000u;
            if (i < g.cart_ram_size) g.cart_ram[i] = val;
            return;
        }
        if (g.mbc == MBC_HUC1) {
            if (g.mbc1_mode) return;                    /* the infrared LED: not emulated */
            if (g.cart_ram_size)
                g.cart_ram[(g.ram_bank * 0x2000u + (addr - 0xA000u)) % g.cart_ram_size] = val;
            return;
        }
        if (!g.ram_enable) return;
        if (g.mbc == MBC_2) { g.cart_ram[addr & 0x1FF] = (u8)(val & 0x0F); return; }
        if (g.mbc == MBC_3 && g.ram_bank >= 0x08 && g.ram_bank <= 0x0C) {
            int r = g.ram_bank - 8;
            if (!g.has_rtc) return;
            val &= rtc_masks[r];
            rtc_set(0, r, val);
            rtc_set(1, r, val);
            if (r == 0) g.rtc_dots = 0;
            return;
        }
        if (g.cart_ram_size) {
            u32 bank = g.ram_bank;
            if (g.mbc == MBC_1) bank = g.mbc1_mode ? g.bank_hi : 0;
            g.cart_ram[(bank * 0x2000u + (addr - 0xA000u)) % g.cart_ram_size] = val;
        }
        return;
    }
    switch (g.mbc) {
    case MBC_1:
        if (addr < 0x2000) g.ram_enable = (val & 0x0F) == 0x0A;
        else if (addr < 0x4000) { g.rom_bank = (u16)(val & 0x1F); if (!g.rom_bank) g.rom_bank = 1; }
        else if (addr < 0x6000) g.bank_hi = val & 3;
        else g.mbc1_mode = val & 1;
        break;
    case MBC_2:
        if (addr < 0x4000) {
            if (addr & 0x100) { g.rom_bank = (u16)(val & 0x0F); if (!g.rom_bank) g.rom_bank = 1; }
            else g.ram_enable = (val & 0x0F) == 0x0A;
        }
        break;
    case MBC_3:
        if (addr < 0x2000) g.ram_enable = (val & 0x0F) == 0x0A;
        else if (addr < 0x4000) {
            g.rom_bank = (u16)(val & (gb_rom_banks > 128 ? 0xFF : 0x7F));
            if (!g.rom_bank) g.rom_bank = 1;
        }
        else if (addr < 0x6000) g.ram_bank = val & 0x0F;
        else {
            if (g.rtc_latch_prev == 0 && val == 1 && g.has_rtc) {
                int i;
                for (i = 0; i < 5; i++) rtc_set(1, i, rtc_get(0, i));
            }
            g.rtc_latch_prev = val;
        }
        break;
    case MBC_HUC1:
        /* No RAM enable: $0E switches $A000-$BFFF to the infrared port, any
         * other value back to RAM (as mGBA and SameBoy). */
        if (addr < 0x2000) g.mbc1_mode = val == 0x0E;
        else if (addr < 0x4000) g.rom_bank = (u16)(val & 0x3F);
        else if (addr < 0x6000) g.ram_bank = val & 0x03;
        break;
    case MBC_5:
        if (addr < 0x2000) g.ram_enable = (val & 0x0F) == 0x0A;
        else if (addr < 0x3000) g.rom_bank = (u16)((g.rom_bank & 0x100) | val);
        else if (addr < 0x4000) g.rom_bank = (u16)((g.rom_bank & 0xFF) | (val & 1) << 8);
        else if (addr < 0x6000) {
            g.ram_bank = val & 0x0F;
            /* bit 3 is the motor */
            if (g.has_rumble) { g.ram_bank &= 7; g.rumble_on = val >> 3 & 1; }
        }
        break;
    default:
        break;
    }
}

/* ---- Joypad ----------------------------------------------------------- */

/* The four lines of the joypad port: 0 where a button of the chosen row is
 * down. */
static u8 joyp_lines(void) {
    u8 lines = 0x0F;
    /* neither row selected: which controller this is */
    if (gm.sgb && sgb.players > 1) {
        u32 b = sgb_players_buttons[sgb.player];
        if ((g.joyp & 0x30) == 0x30) return (u8)(0x0F - sgb.player);
        if (!(g.joyp & 0x10)) lines &= (u8)~(b >> 4 & 0x0F);
        if (!(g.joyp & 0x20)) lines &= (u8)~(b & 0x0F);
        return lines;
    }
    if (!(g.joyp & 0x10)) lines &= (u8)~(g.buttons >> 4 & 0x0F);   /* directions */
    if (!(g.joyp & 0x20)) lines &= (u8)~(g.buttons & 0x0F);        /* buttons */
    return lines;
}

/* pressed bits: 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down */
void gb_set_buttons(u8 pressed) {
    u8 before = joyp_lines();
    g.buttons = pressed;
    if (before & (u8)~joyp_lines()) g.iflag |= INT_JOYPAD;   /* a line went low */
}

/* ---- HDMA (Color only) ------------------------------------------------ */

/* 16 bytes to video memory, while the CPU waits. */
static void hdma_block(void) {
    int i;
    for (i = 0; i < 16; i++) {
        u8 v = bus_read(g.hdma_src);
        g.vram[(u32)g.vram_bank * 0x2000u + (g.hdma_dst & 0x1FFF)] = v;
        g.hdma_src++;
        g.hdma_dst = (u16)(0x8000 | ((g.hdma_dst + 1) & 0x1FFF));
    }
    for (i = 0; i < (g.double_speed ? 16 : 8); i++) tick();
    if (g.hdma_len-- == 0) { g.hdma_len = 0x7F; g.hdma_hblank = 0; }
}

/* A transfer in H-Blank moves one block a line. */
void hdma_service(void) {
    if (!g.hdma_request) return;
    g.hdma_request = 0;
    if (g.hdma_hblank) hdma_block();
}

/* ---- I/O registers ---------------------------------------------------- */

static u8 io_read(u16 addr) {
    u8 r = (u8)addr;
    time_settle();                  /* Color HDMA can read these too */
    if (r >= 0x10 && r <= 0x3F) return apu_read(addr);
    if (r == 0x46) return g.dma_reg;
    if ((r >= 0x40 && r <= 0x4B) || (r >= 0x68 && r <= 0x6C)) return ppu_read(addr);
    switch (r) {
    case 0x00: return (u8)(0xC0 | (g.joyp & 0x30) | joyp_lines());
    case 0x01: return g.sb;
    case 0x02: return (u8)(g.sc | (g.cgb ? 0x7C : 0x7E));
    case 0x04: return (u8)(g.div >> 8);
    case 0x05: return g.tima;
    case 0x06: return g.tma;
    case 0x07: return (u8)(g.tac | 0xF8);
    case 0x0F: return (u8)(g.iflag | 0xE0);
    }
    if (gm.hw && !g.cgb) {         /* these stay in compatibility mode */
        switch (r) {
        case 0x4F: return 0xFE;
        case 0x72: return g.undoc[0];
        case 0x73: return g.undoc[1];
        case 0x75: return (u8)(0x8F | g.undoc[3]);
        case 0x76: case 0x77: return 0x00;
        }
    }
    if (g.cgb) {
        switch (r) {
        case 0x4D: return (u8)(0x7E | (g.double_speed ? 0x80 : 0) | (g.key1 & 1));
        case 0x4F: return (u8)(0xFE | g.vram_bank);
        case 0x55: return (u8)((g.hdma_hblank ? 0 : 0x80) | g.hdma_len);
        case 0x70: return (u8)(0xF8 | g.wram_bank);
        case 0x72: return g.undoc[0];
        case 0x73: return g.undoc[1];
        case 0x74: return g.undoc[2];
        case 0x75: return (u8)(0x8F | g.undoc[3]);
        case 0x76: case 0x77: return 0x00;
        }
    }
    return 0xFF;
}

/* The hardware registers, $FF00-$FF7F, as the game writes them. */
static void io_write(u16 addr, u8 val) {
    u8 r = (u8)addr;
    if (r >= 0x10 && r <= 0x3F) { apu_write(addr, val); return; }
    if ((r >= 0x40 && r <= 0x4B && r != 0x46) || (r >= 0x68 && r <= 0x6C)) {
        ppu_write(addr, val);
        return;
    }
    switch (r) {
    case 0x00: {
        u8 before = joyp_lines();
        if (gm.sgb) sgb_joypad_write(g.joyp >> 4 & 3, val >> 4 & 3);
        g.joyp = val & 0x30;
        if (before & (u8)~joyp_lines()) g.iflag |= INT_JOYPAD;
        return;
    }
    case 0x01: g.sb = val; return;
    case 0x02:
        g.sc = (u8)(val & (g.cgb ? 0x83 : 0x81));
        if ((val & 0x81) == 0x81) {
            g.serial_bits = 0;
            link_begin();
            /* for test tools */
            if (gb_serial_len < sizeof gb_serial_log) gb_serial_log[gb_serial_len++] = g.sb;
        }
        return;
    case 0x04: set_div(0); return;
    case 0x05:
        if (g.tima_state == 2) return;            /* the reload cycle wins */
        if (g.tima_state == 1) g.tima_state = 0;  /* a write cancels a pending reload */
        g.tima = val;
        return;
    case 0x06:
        g.tma = val;
        if (g.tima_state == 2) g.tima = val;
        return;
    case 0x07: apply_tac(val); return;
    case 0x0F: g.iflag = val & 0x1F; return;
    case 0x46:
        /* One M-cycle with OAM still open, then the copy starts. */
        g.dma_reg = val;
        g.dma_delay = 2;
        return;
    case 0x50: if (gm.boot && (val & 1)) gb_boot_done(); return;
    }
    if (!gm.hw) return;
    switch (r) {
    case 0x72: g.undoc[0] = val; return;
    case 0x73: g.undoc[1] = val; return;
    case 0x75: g.undoc[3] = val & 0x70; return;
    }
    if (!g.cgb) return;
    switch (r) {
    case 0x4D: g.key1 = (u8)((g.key1 & 0x80) | (val & 1)); return;
    case 0x4F: g.vram_bank = val & 1; return;
    /* The source and destination registers write straight into the
       transfer's address counters, which advance as blocks are copied. A
       game can start another transfer that continues where the last one
       stopped by writing only FF55 (Shrek - Fairy Tale Freakdown). */
    case 0x51: g.hdma_src = (u16)((g.hdma_src & 0x00FF) | val << 8); return;
    case 0x52: g.hdma_src = (u16)((g.hdma_src & 0xFF00) | (val & 0xF0)); return;
    case 0x53: g.hdma_dst = (u16)(0x8000 | ((val & 0x1F) << 8) | (g.hdma_dst & 0x00FF)); return;
    case 0x54: g.hdma_dst = (u16)((g.hdma_dst & 0xFF00) | (val & 0xF0)); return;
    case 0x55:
        if (g.hdma_hblank && !(val & 0x80)) {     /* stop an H-Blank transfer */
            g.hdma_hblank = 0;
            return;
        }
        g.hdma_len = val & 0x7F;
        if (val & 0x80) {
            g.hdma_hblank = 1;
            /* With the LCD off, or already in H-Blank, one block goes now. */
            if (!(g.lcdc & 0x80) || g.mode == 0) hdma_block();
        } else {
            g.hdma_hblank = 0;
            do hdma_block(); while (g.hdma_len != 0x7F);    /* $7F to start with is all 2 KB */
        }
        return;
    case 0x70: g.wram_bank = val & 7; return;
    case 0x74: g.undoc[2] = val; return;
    default: emu_note("io-write-ignored", addr); return;
    }
}

/* ---- Address map ------------------------------------------------------ */

/* $C000 is always bank 0; $D000 the chosen one on a Color. */
static u32 wram_index(u16 addr) {
    u32 off = addr & 0x0FFF;
    if ((addr & 0x1000) == 0) return off;
    return (u32)((g.cgb && g.wram_bank) ? g.wram_bank : 1) * 0x1000u + off;
}

/* The whole address space, with no time passing. */
u8 bus_read(u16 addr) {
    /* The boot ROM leaves a gap where the cartridge's header shows through. */
    if (gm.boot && addr < gb_boot_size && (addr < 0x100 || addr >= 0x200)) return gb_boot[addr];
    if (addr < 0x8000) {
        const u8 *bank = rom_map[addr >> 14];
        return bank ? bank[addr & 0x3FFF] : cart_read(addr);
    }
    if (addr < 0xA000) {
        if (ppu_vram_blocked()) return 0xFF;
        return g.vram[(u32)g.vram_bank * 0x2000u + (addr & 0x1FFF)];
    }
    if (addr < 0xC000) return cart_read(addr);
    if (addr < 0xFE00) return g.wram[wram_index(addr)];
    if (addr < 0xFEA0) return (ppu_oam_blocked() || g.dma_active) ? 0xFF : g.oam[addr - 0xFE00];
    if (addr < 0xFF00) return 0x00;
    if (addr < 0xFF80) return io_read(addr);
    if (addr < 0xFFFF) return g.hram[addr - 0xFF80];
    return g.ie;
}

/* What the CPU or a transfer writes, sent to where it belongs. */
void bus_write(u16 addr, u8 val) {
    if (addr < 0x8000) { cart_write(addr, val); return; }
    if (addr < 0xA000) {
        if (!ppu_vram_write_blocked()) g.vram[(u32)g.vram_bank * 0x2000u + (addr & 0x1FFF)] = val;
        return;
    }
    if (addr < 0xC000) { cart_write(addr, val); return; }
    if (addr < 0xFE00) { g.wram[wram_index(addr)] = val; return; }
    if (addr < 0xFEA0) {
        if (!ppu_oam_write_blocked() && !g.dma_active) g.oam[addr - 0xFE00] = val;
        return;
    }
    if (addr < 0xFF00) return;
    if (addr < 0xFF80) { io_write(addr, val); return; }
    if (addr < 0xFFFF) { g.hram[addr - 0xFF80] = val; return; }
    g.ie = val;
}

/* Register values the boot ROM leaves behind (no boot ROM is run). */
void gb_reset_io(void) {
    g.joyp = gm.hw ? 0x30 : 0x00;  /* the monochrome boot ROM leaves both rows selected */
    g.sb = 0; g.sc = 0; g.serial_bits = 0;
    link_reset();
    /* mooneye boot_div; the Advance's boot ROM takes one M-cycle longer. */
    g.div = !gm.hw ? 0xABC8 : (u16)((g.cgb ? 0x1EA0 : 0x2674) + (gm.hw == HW_AGB ? 4 : 0));
    g.tima = 0;
    g.tma = 0;
    g.tac = 0;
    g.tima_state = 0;
    g.iflag = 0x01;
    g.ie = 0;
    g.wram_bank = 1; g.vram_bank = 0;
    g.double_speed = 0; g.key1 = 0;
    g.dma_reg = 0xFF;
    g.dma_active = 0;
    g.dma_delay = 0;
    g.dma_index = 0;
    g.dma_src = 0;
    g.hdma_src = 0;
    g.hdma_dst = 0x8000;
    g.hdma_len = 0x7F;
    g.hdma_hblank = 0;
    g.hdma_request = 0;
    g.hdma_src = 0xFFF0; g.hdma_dst = 0x9FF0;
    memset(g.undoc, 0, sizeof g.undoc);
    if (gm.boot) { g.div = 4; g.iflag = 0; }   /* 4: then boot_div passes after the real boot ROM */
}

/* The boot ROM's last instruction switches it off and runs on into the
 * cartridge at $0100. Color hardware then locks its extra features if the
 * game is a monochrome one. */
void gb_boot_done(void) {
    gm.boot = 0;
    gm.boot_crc = 0;
    if (gm.hw && !(gb_header[0x143] & 0x80)) {
        g.cgb = 0;
        g.opri = 1;
        g.vram_bank = 0;
        g.wram_bank = 1;
    }
    if (gm.boot_add_b) {           /* how the Advance's differs: games check B */
        g.b++;
        g.f = (u8)((g.f & 0x10) | (g.b ? 0 : 0x80) | ((g.b & 15) ? 0 : 0x20));
        gm.boot_add_b = 0;
    }
}
