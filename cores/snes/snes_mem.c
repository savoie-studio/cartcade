/*
 * snes_mem.c — the CPU's bus: the cartridge memory map, work RAM, the
 * CPU-side registers ($4016-$437F), DMA and HDMA, and the line timing.
 *
 * Original code. Time is counted in master clock cycles. Every CPU bus
 * access advances the clock by that access's cost (6, 8 or 12 cycles), and
 * the points in a line where something happens (DRAM refresh, drawing the
 * line, HDMA, timer IRQs, the next line) are handled as the clock passes
 * them, so a game sees them at the right access.
 */
#include "snes.h"

/* ------------------------------------------------------------ memory map */

/* The map in 8 KiB pages, built from the cartridge header at load. Each page
 * has a kind: nothing, ROM, battery RAM, work RAM, registers, or a chip's.
 * P_FXROM and P_FXRAM are Super FX cartridge ROM and RAM, which the CPU can't
 * reach while the GSU runs and has them (SCMR RON, RAN). */
enum {
    P_OPEN, P_ROM, P_SRAM, P_WRAM, P_IO, P_FXROM, P_FXRAM, P_SA1, P_DSP, P_CX4,
    P_OBC1, P_SDD1, P_NECRAM, P_LATCH, P_SPC, P_SPCRAM, P_SPCPORT
};
static u8 page_kind[2048];
static u32 nec_lle;                 /* a DSP runs the user's firmware */
static u32 clock_on_board, arm_on_board;    /* rtc_kind(), arm_cart() */
static u32 page_off[2048];
static const u8 *page_at[2048];     /* the bytes themselves, for ROM and work RAM */
static u32 chips;                   /* something on the board runs along with the clock */
static const u8 *rom;
static u32 rom_size;
static u32 sram_mask;            /* 0: no battery RAM */

/* Where the next event is (see schedule()); derived from g, so not saved. */
static u32 ev_pos, ev_kind;

/* Where an offset lands in a ROM that repeats. Boards join a ROM from chips
 * of power-of-two sizes, the largest first, and what is left after the
 * largest repeats to fill as much space again (a 3 MiB ROM: its last 1 MiB
 * is there twice). */
u32 rom_repeat(u32 off, u32 size) {
    u32 before = 0;
    while (off >= size) {
        u32 chip;
        if (!size) return 0;
        chip = 0x80000000u >> __builtin_clz(size);
        if (chip == size) return before + (off & (size - 1));
        off &= chip * 2 - 1;
        if (off >= chip) {
            off -= chip;
            size -= chip;
            before += chip;
        }
    }
    return before + off;
}
static u32 rom_mirror(u32 off) { return rom_repeat(off, rom_size); }

/* Points one 8 KiB page of the map at something: `kind` says what, `off` where
 * in it. */
static void set_page(u32 p, u32 kind, u32 off) {
    page_kind[p] = (u8)kind;
    page_off[p] = off;
    page_at[p] = kind == P_ROM ? rom + off : kind == P_WRAM ? g.wram + off : 0;
}

/* A Cx4 on the board: its RAM, ports and registers at $6000-$7FFF in
 * banks $00-$3F and $80-$BF. */
void cart_map_cx4(void) {
    u32 p;
    for (p = 0; p < 2048; p++) {
        u32 b = (p >> 3) & 0x7F, a = (p & 7) << 13;
        if (b < 0x40 && a == 0x6000) set_page(p, P_CX4, 0);
    }
    chips = 1;
}

/* An OBC1 on the board (Metal Combat): it sits in front of the 8 KiB
 * battery RAM at $6000-$7FFF in banks $00-$3F and $80-$BF, and its
 * registers $7FF0-$7FF6 reach the entries of a sprite table in that RAM
 * (as bsnes). Its settings are the RAM bytes at $1FF5 and $1FF6, so the
 * game save and save states already hold them. */
void cart_map_obc1(void) {
    u32 p;
    for (p = 0; p < 2048; p++) {
        u32 b = (p >> 3) & 0x7F, a = (p & 7) << 13;
        if (b < 0x40 && a == 0x6000) set_page(p, P_OBC1, 0);
    }
}

/* Where the chip's sprite table starts, and the entry its registers reach. */
static u32 obc1_base(void) { return (g.sram[0x1FF5] & 1) ? 0x1800 : 0x1C00; }
static u32 obc1_index(void) { return g.sram[0x1FF6] & 0x7F; }

/* $7FF0-$7FF3 are the chosen entry's four bytes, $7FF4 its byte in the table's
 * last part; the rest reads as RAM. */
static u8 obc1_read(u32 addr) {
    u32 a = addr & 0x1FFF;
    if (a >= 0x1FF0 && a <= 0x1FF3)
        return g.sram[(obc1_base() + (obc1_index() << 2) + (a & 3)) & 0x1FFF];
    if (a == 0x1FF4) return g.sram[(obc1_base() + (obc1_index() >> 2) + 0x200) & 0x1FFF];
    return g.sram[a];
}

/* The same registers written. */
static void obc1_write(u32 addr, u8 v) {
    u32 a = addr & 0x1FFF;
    if (a >= 0x1FF0 && a <= 0x1FF3) {
        g.sram[(obc1_base() + (obc1_index() << 2) + (a & 3)) & 0x1FFF] = v;
        return;
    }
    if (a == 0x1FF4) {                  /* two bits of the entry's extra byte */
        u32 i = (obc1_base() + (obc1_index() >> 2) + 0x200) & 0x1FFF,
            shift = (g.sram[0x1FF6] & 3) << 1;
        g.sram[i] = (u8)((g.sram[i] & ~(3u << shift)) | (u32)(v & 3) << shift);
        return;
    }
    g.sram[a] = v;
}

/* A DSP chip on the board, where its two registers sit: 1 HiROM boards
 * ($00-$1F:$6000-$7FFF), 2 LoROM boards up to 1 MiB ($30-$3F:$8000-$FFFF,
 * or $20-$3F with battery RAM on the board), 3 larger LoROM boards
 * ($60-$6F:$0000-$7FFF); mirrored in the upper banks. `chip` is the
 * firmware to run (see snes_necdsp.c); without it, the DSP-1's commands are
 * computed in snes_dsp1.c. */
void cart_map_dsp(u32 where, u32 with_ram, u32 chip) {
    u32 p, lo = with_ram ? 0x20 : 0x30;
    for (p = 0; p < 2048; p++) {
        u32 b = (p >> 3) & 0x7F, a = (p & 7) << 13;
        if (where == 4) break;                          /* ST010, ST011: see cart_map_st01x */
        if ((where == 1 && b < 0x20 && a >= 0x6000 && a < 0x8000) ||
            (where == 2 && b >= lo && b < 0x40 && a >= 0x8000) ||
            (where == 3 && b >= 0x60 && b < 0x70 && a < 0x8000))
            set_page(p, P_DSP, 0);
    }
    dsp1_setup(where == 1 ? 0x1000 : 0x4000);
    nec_setup(chip, where == 4 ? 1 : where == 1 ? 0x1000 : 0x4000);
    nec_lle = nec_active();
    chips |= nec_lle;
}

/* An S-DD1 on the board: its banked ROM at $C0-$FF. */
void cart_map_sdd1(void) {
    u32 p;
    for (p = 0xC0 << 3; p < 2048; p++) set_page(p, P_SDD1, 0);
}

/* An SPC7110 on the board: its ROM where a HiROM board has one, its 8 KiB of
 * RAM at $6000-$7FFF (it can switch that off), the decompressed bytes in all
 * of bank $50, and a 7 MiB file's last 1 MiB at $40-$4F. */
void cart_map_spc7110(u32 expanded) {
    u32 p;
    for (p = 0; p < 2048; p++) {
        u32 bank = p >> 3, b = bank & 0x7F, a = (p & 7) << 13;
        if (b < 0x40 && a < 0x6000) continue;
        if (bank == 0x7E || bank == 0x7F) continue;
        if (bank >= 0xC0 || (b < 0x40 && a >= 0x8000)) set_page(p, P_SPC, 0);
        else if (b < 0x40) set_page(p, P_SPCRAM, 0);
        else if (bank == 0x50 || bank == 0x58) set_page(p, P_SPCPORT, 0);
        else set_page(p, expanded && bank < 0x50 ? P_SPC : P_OPEN, 0);
    }
}

/* An ST010 or ST011 on the board: its registers in banks $60-$67, its RAM in
 * $68-$6F. Call after cart_map_dsp, which picks the firmware. */
void cart_map_st01x(void) {
    u32 p;
    for (p = 0; p < 2048; p++) {
        u32 b = (p >> 3) & 0x7F, a = (p & 7) << 13;
        if (b >= 0x60 && b < 0x70 && a < 0x8000) set_page(p, b < 0x68 ? P_DSP : P_NECRAM, 0);
    }
}

/* The unlicensed games without a header: their boards answer at $80-$9F, at
 * every address the console leaves to them. One kind gives back the last byte
 * written with its bits in another order (Pokemon Gold & Silver, Digimon
 * Adventure). The other (Street Fighter EX Plus Alpha) does a sum: address
 * bits 8-10 of a write are 0 to start over, 2-5 to set a bit of a number, 6
 * or 7 to set a bit of the function; a read with 1 there gives the number
 * less one (a guess: the game asks but ignores it), doubled, or halved. The
 * games go wrong without these answers, which were worked out from what each
 * game does with them. Until the first write those banks read as ROM, for a
 * header-less game on a plain board. */
static u32 latch_board;
static u32 latch_io(u32 addr) {               /* the console has nothing at these I/O addresses */
    u32 a = addr & 0xFFFF;
    return latch_board && (addr >> 21) == 4 && ((a >= 0x4018 && a < 0x4200) || a >= 0x4380);
}

/* Pirate boards with a latch: $8000 on in banks $80-$9F answers with what
 * was written there. */
void cart_map_latch(void) {
    u32 p;
    for (p = 0x80 << 3; p < 0xA0 << 3; p++)
        if ((p & 7) >= 3) {
            page_kind[p] = P_LATCH;
            page_at[p] = 0;
        }
    latch_board = 1;
    /* Digimon Adventure has 8 KiB of RAM at $6000-$7FFF. */
    for (p = 0; p < 0x40 << 3; p++) if ((p & 7) == 3) set_page(p, P_SRAM, 0);
}
/* What the unlicensed boards answer: the sum, or the last byte mixed up. */
static u8 latch_read(u32 addr) {
    /* the written bit each read bit shows */
    static const u8 from[8] = { 5, 4, 3, 2, 1, 7, 6, 0 };
    u32 i, v = 0;
    if (!g.latch_set) return addr & 0x8000 ? rom[page_off[addr >> 13] + (addr & 0x1FFF)] : g.mdr;
    if ((addr >> 8 & 7) == 1) {
        u32 n = g.latch_sum & 15;
        switch (g.latch_sum >> 4) {
        case 1: return (u8)(n - 1);
        case 2: return (u8)(n << 1);
        case 3: return (u8)(n >> 1);
        default: return (u8)n;
        }
    }
    for (i = 0; i < 8; i++) v |= (g.latch >> from[i] & 1u) << i;
    return (u8)v;
}

/* Keeps the byte, and a bit that stands for the address, for latch_read. */
static void latch_write(u32 addr, u8 v) {
    u32 what = addr >> 8 & 7;
    g.latch = v;
    g.latch_set = 1;
    if (!what) g.latch_sum = 0;
    else if (what > 1) g.latch_sum |= (u8)(1u << (what - 2));
}

/* map_mode: 0 LoROM, 1 HiROM, 2 ExHiROM, 3 Super FX, 4 SA-1 (its ROM and
 * BW-RAM go through snes_sa1.c, whose mapper can change). sram_size: a power of
 * two, or 0 (for the Super FX, the size of the GSU's RAM). */
void cart_map(const u8 *r, u32 size, u32 map_mode, u32 sram_size) {
    u32 p;
    clock_on_board = rtc_kind();
    arm_on_board = arm_cart();
    chips = fx_cart() | sa1_cart() | arm_on_board;
    rom = r;
    rom_size = size;
    sram_mask = sram_size ? sram_size - 1 : 0;
    for (p = 0; p < 2048; p++) {
        u32 bank = p >> 3, a = (p & 7) << 13, b = bank & 0x7F;
        set_page(p, P_OPEN, 0);
        if (bank == 0x7E || bank == 0x7F) { set_page(p, P_WRAM, ((bank & 1) << 16) | a); continue; }
        if (map_mode == 4) {
            if (b < 0x40 && a < 0x2000) set_page(p, P_WRAM, a);
            else if (b < 0x40 && a < 0x6000) set_page(p, P_IO, 0);
            else if (b < 0x40 || bank >= 0xC0 || (bank & 0xF0) == 0x40) set_page(p, P_SA1, 0);
            continue;
        }
        if (map_mode == 3) {
            if (b < 0x40 && a < 0x8000) {
                if (a < 0x2000) set_page(p, P_WRAM, a);
                else if (a < 0x6000) set_page(p, P_IO, 0);
                else set_page(p, P_FXRAM, 0);
            } else if (b < 0x40) set_page(p, P_FXROM, rom_mirror((b << 15) | (a & 0x7FFF)));
            else if (b < 0x60) set_page(p, P_FXROM, rom_mirror(((b & 0x1F) << 16) | a));
            else if (b == 0x70 || b == 0x71) set_page(p, P_FXRAM, ((b & 1) << 16) | a);
            continue;
        }
        if (b < 0x40 && a < 0x8000) {
            if (a < 0x2000) set_page(p, P_WRAM, a);
            else if (a < 0x6000) set_page(p, P_IO, 0);
            else if (map_mode && sram_size && (b & 0x20))
                set_page(p, P_SRAM, ((b & 0x1F) << 13) | (a - 0x6000));
            continue;
        }
        if (map_mode == 0) {
            if (sram_size && (b & 0x70) == 0x70 && a < 0x8000)
                set_page(p, P_SRAM, ((b & 0x0F) << 15) | a);
            else
                set_page(p, P_ROM, rom_mirror((b << 15) | (a & 0x7FFF)));
        } else if (map_mode == 1) {
            set_page(p, P_ROM, rom_mirror(((b & 0x3F) << 16) | a));
        } else {
            u32 hi = bank & 0x80 ? 0 : 0x400000;
            set_page(p, P_ROM, rom_mirror(hi | ((b & 0x3F) << 16) | a));
        }
    }
}

/* ------------------------------------------------------------ timing */

/* The first line of V-Blank, which overscan (SETINI bit 2) moves down. */
static u32 vblank_line(void) { return (g.setini & 4) ? 240 : 225; }

/* What can happen in a line. At the same place they happen in this order. */
enum { EV_HDMA_INIT, EV_IRQ, EV_REFRESH, EV_RENDER, EV_HDMA, EV_GUN, EV_LINE };

/* The Super Scope in port 2 (see snes_core.c): where it points, in picture
 * pixels (256 wide), or gun_line 0 when it points off the picture. Set from
 * the host's input before each frame. Its light sensor sees the beam pass
 * that point and pulses the port's I/O line, which latches the H and V
 * counters as a $4201 write would, if $4201 bit 7 lets it (as bsnes: dot
 * x + 24 of the line that draws picture row y). */
u32 gun_line, gun_dot;
static u32 gun_pos(void) { return gun_line && g.v == gun_line ? gun_dot * 4u : ~0u; }

/* ---- What is in the controller ports. Each is read bit by bit, highest
 * first; $4200 can have the console read the first 16 itself. ---- */
u32 tap_on, tap_keys[3];
u32 mouse_port, mouse_buttons;

/* A movement as the mouse sends it: a sign and 7 bits, half as far again at
 * speed 1 and twice as far at speed 2. */
static u32 mouse_move(s16 *moved) {
    s32 d = *moved, n = (d < 0 ? -d : d) * (2 + g.mouse_speed) / 2;
    *moved = 0;
    return (d < 0 ? 0x80u : 0) | (n > 127 ? 127u : (u32)n);
}

/* The mouse's 32 bits: 8 zeros, right and left button, speed, 0001, then how
 * far it moved down (up with the sign) and right (left with it). */
static u32 mouse_word(void) {
    u32 v = 0x00010000u | (u32)g.mouse_speed << 20;
    if (mouse_buttons & 1) v |= 0x00400000u;
    if (mouse_buttons & 2) v |= 0x00800000u;
    v |= mouse_move(&g.mouse_y) << 8;
    return v | mouse_move(&g.mouse_x);
}

/* The latch line takes in what every device has to say. After its bits a
 * device reads as ones. */
static void joy_take(void) {
    u32 i;
    for (i = 0; i < 2; i++)
        g.joy_shift[i] = mouse_port == i + 1 ? mouse_word() : g.keys[i] << 16 | 0xFFFF;
    for (i = 0; i < 3; i++) g.tap_shift[i] = tap_keys[i] << 16 | 0xFFFF;
}

static u32 next_bits(u32 *shift, u32 n) {
    u32 v = *shift >> (32 - n);
    *shift = *shift << n | ((1u << n) - 1);
    return v;
}

/* The console reads the ports itself as V-Blank starts. */
static void auto_joy_read(void) {
    joy_take();
    g.joy_auto[0] = (u16)next_bits(&g.joy_shift[0], 16);
    g.joy_auto[2] = g.joy_auto[3] = 0;
    if (tap_on && !(g.wrio & 0x80)) {
        g.joy_auto[1] = (u16)next_bits(&g.tap_shift[1], 16);
        g.joy_auto[3] = (u16)next_bits(&g.tap_shift[2], 16);
        return;
    }
    g.joy_auto[1] = (u16)next_bits(&g.joy_shift[1], 16);
    if (tap_on) g.joy_auto[3] = (u16)next_bits(&g.tap_shift[0], 16);
}

/* A line is 1364 master cycles, except that an NTSC console drops 4 from line
 * 240 of every other frame when not interlaced, and a PAL one adds 4 to line
 * 311 of an interlaced second field. */
static u32 line_len(void) {
    if (g.field && g.lines == SNES_LINES_NTSC && g.v == 240 && !(g.setini & 1))
        return SNES_LINE - 4;
    if (g.field && g.lines == SNES_LINES_PAL && g.v == 311 && (g.setini & 1)) return SNES_LINE + 4;
    return SNES_LINE;
}

/* Where in this line the H/V timer asks for its IRQ, or ~0 for nowhere. */
static u32 irq_pos(void) {
    u32 mode = (g.nmitimen >> 4) & 3, pos;
    if (!mode) return ~0u;
    if (mode & 2 && g.v != g.vtime) return ~0u;           /* V or HV: only on line VTIME */
    pos = mode & 1 ? g.htime * 4u + 14u : 10u;            /* H: at dot HTIME; V: line start */
    return pos < SNES_LINE ? pos : ~0u;
}

/* Where in this line an event comes, or ~0 for not in this line. */
static u32 event_pos(u32 kind) {
    switch (kind) {
    case EV_HDMA_INIT: return g.v == 0 ? H_HDMA_INIT : ~0u;
    case EV_IRQ:       return irq_pos();
    case EV_REFRESH:   return H_REFRESH;
    case EV_RENDER:    return g.v >= 1 && g.v < vblank_line() ? H_DRAW : ~0u;
    case EV_HDMA:      return g.v < vblank_line() && g.hdma_en ? H_HDMA : ~0u;
    case EV_GUN:       return gun_pos();
    default:           return line_len();
    }
}

/* Finds the next event at or after g.ev_last (an event key: position * 8 +
 * kind), so each event in a line fires once, in order. */
static void schedule(void) {
    u32 k, best = ~0u;
    for (k = 0; k <= EV_LINE; k++) {
        u32 pos = event_pos(k), key;
        if (pos == ~0u) continue;
        key = pos * 8 + k;
        if (key >= g.ev_last && key < best) best = key;
    }
    ev_pos = best / 8;
    ev_kind = best & 7;
}

/* After a register write that moves an event: events up to now have run. */
static void reschedule(void) {
    u32 now = (g.h + 1) * 8;
    if (g.ev_last < now) g.ev_last = now;
    schedule();
}

static void tick(u32 n);
static u32 oc_frac, oc_hold;       /* see oc_pct */
static void hdma_init(void);
static void hdma_line(void);

/* A line ends. The next one may start a new frame, or V-Blank with its NMI and
 * the automatic reading of the pads. */
static void new_line(void) {
    u32 len = line_len();
    if (clock_on_board) rtc_clock(len);
    if (arm_on_board) arm_catch_up();
    g.h -= len;
    g.line_phase = (u8)((g.line_phase + len) & 7);
    g.v++;
    g.ev_last = 0;
    /* interlaced: field 0 has a line more */
    if (g.v >= g.lines + ((g.setini & 1) && !g.field)) {
        g.v = 0;
        g.field ^= 1;
        g.rdnmi = 0;
        ppu_frame_start();
    }
    if (g.v == vblank_line()) {
        g.rdnmi = 0x80;
        if (g.nmitimen & 0x80) g.cpu.nmi_pending = 1;
        ppu_vblank();
        snes_frame_height = g.v - 1;
        g.frame_done = 1;
        if (g.nmitimen & 1) auto_joy_read();
    }
}

/* The next event is found before this one runs: a handler that takes time
 * (HDMA) moves the clock on, and later events must fire during it. */
static void handle_event(void) {
    u32 kind = ev_kind;
    g.ev_last = ev_pos * 8 + kind + 1;
    schedule();
    switch (kind) {
    case EV_HDMA_INIT: hdma_init(); break;
    case EV_IRQ: g.timeup = 0x80; break;
    case EV_REFRESH:
        g.h += 40;
        g.cycles_run += 40;
        g.apu_frac += 40ull * SNES_APU_CLOCK;
        break;
    case EV_RENDER: ppu_render_line(g.v); break;
    case EV_HDMA: hdma_line(); break;
    case EV_GUN: if (g.wrio & 0x80) ppu_latch_counters(); break;
    default: new_line(); break;
    }
    schedule();
}

/* Overclock (see emu_set_overclock): the CPU's own reads, writes and
 * internal cycles take oc_pct percent less master time, so it runs that
 * much faster while the picture, sound chip, timers, DMA and cartridge
 * chips keep their speed (as bsnes and Snes9x overclock). oc_frac keeps
 * the remainder. Games time their talk with the sound chip, which runs its
 * own program, by the CPU: Super Metroid gives up waiting for it after a
 * count of loops, and Lord of the Rings's music upload writes the next byte
 * before the sound chip has read the last and hangs. So the CPU runs at
 * its own speed from a read or write of the sound chip's ports until 32
 * lines after the last one (oc_hold, master cycles left); an IRQ handler
 * likewise (oc_irq). Reading the V-Blank, interrupt and beam-position
 * registers ($4210-$4212, $2137, $213C-$213F) does the same for 256 master
 * cycles: such loops only wait for the picture, so they lose nothing, and
 * games count them to tell the console (Nigel Mansell's World Championship
 * Racing counts loops through a V-Blank, takes a high count for the wrong
 * console, and stops). Both are cleared as each frame starts (oc_restart), so
 * they never need saving. (Pausing everything but the CPU for the extra time,
 * Mesen's way on the NES, broke more games.) */
u32 oc_pct = 100;
void oc_restart(void) { oc_frac = oc_hold = 0; }

/* The main CPU takes an IRQ: its handler runs at normal speed for 2 lines.
 * IRQs are how games time changes partway down the picture: Super Mario
 * World's status bar IRQ writes the BG3 scroll and mode after line 37 is
 * drawn (dot 249 on); run faster, the scroll writes straddled the line's
 * draw at dot 128 and it showed half the new scroll. */
void oc_irq(void) { if (oc_pct > 100 && oc_hold < 2 * SNES_LINE) oc_hold = 2 * SNES_LINE; }

/* length of the CPU cycle being run, for DMA; set before each use */
static u32 cpu_cycle;

/* The cartridge's own processors run for the time that passed. */
static void chips_tick(u32 n) {
    if (g.fx.go) fx_clock(n);
    if (sa1_cart()) sa1_clock(n);
    if (arm_on_board) arm_clock(n);
    if (g.cx4.busy) cx4_clock(n);
    if (nec_lle) nec_clock(n);
}

/* Time passes: n master cycles, with the events on the way. */
static void tick(u32 n) {
    if (chips) chips_tick(n);
    g.h += n;
    g.cycles_run += n;
    g.apu_frac += (u64)n * SNES_APU_CLOCK;
    while (g.h >= ev_pos) handle_event();
}

/* Power on: the beam is at the top left. */
void timing_reset(void) {
    g.h = 0;
    g.v = 0;
    g.line_phase = 0;
    g.ev_last = 0;
    schedule();
}

/* Runs the clock to the next event (at least one internal cycle): the CPU
 * is waiting (WAI) or stopped. */
void bus_skip(void) {
    u32 n = ev_pos > g.h ? ev_pos - g.h : 6;
    if (g.fx.go && n > 64) n = 64;                /* the GSU may stop and interrupt */
    cpu_cycle = 6;
    tick(n < 6 ? 6 : n);
}

/* Whether V-Blank's NMI came after the instruction's last cycle began: the CPU
 * looks for interrupts just before that cycle, so it runs one more
 * instruction first. Football Fury waits for V-Blank by reading $4210, which
 * its NMI handler clears, and gets on only through this. */
u32 bus_nmi_late(void) { return g.v == vblank_line() && g.h < NMI_AT + cpu_cycle; }

/* Called after a save state is loaded: the event position isn't saved. */
void bus_after_load(void) { schedule(); }

/* Whether the H/V timer or a cartridge chip asks the main CPU for an IRQ. */
u32 cpu_irq_line(void) {
    return (g.timeup && (g.nmitimen & 0x30)) || g.fx.irq || (sa1_cart() && sa1_snes_irq());
}

/* ------------------------------------------------------------ I/O */

/* Auto joypad reading takes about 4224 cycles from dot 32.5 of the first
 * V-Blank line. */
static u32 auto_joy_busy(void) {
    u32 vb = vblank_line(), t;
    if (!(g.nmitimen & 1) || g.v < vb || g.v > vb + 3) return 0;
    t = (g.v - vb) * SNES_LINE + g.h;
    return t >= 130 && t < 130 + 4224;
}

/* The next button of a pad, for games that read $4016 and $4017 themselves.
 * A multitap in port 2 gives two pads at once, 2 and 3 or, with $4201 bit 7
 * low, 4 and 5; while the latch is held it says it is there. A mouse read
 * then changes its speed. */
static u8 joy_serial(u32 port) {
    if (g.joy_latch) {
        if (port && tap_on) return 2;
        if (mouse_port == port + 1) {
            g.mouse_speed = (u8)((g.mouse_speed + 1) % 3);
            g.joy_shift[port] = (g.joy_shift[port] & ~0x00300000u) | (u32)g.mouse_speed << 20;
        }
        return (u8)(g.joy_shift[port] >> 31);
    }
    if (port && tap_on) {
        u32 low = !(g.wrio & 0x80);
        u32 one = next_bits(low ? &g.tap_shift[1] : &g.joy_shift[1], 1);
        return (u8)(one | next_bits(&g.tap_shift[low ? 2 : 0], 1) << 1);
    }
    return (u8)next_bits(&g.joy_shift[port], 1);
}

/* DMA's eight transfer modes: which B bus registers the bytes go to in turn, as
 * offsets, and how many bytes make a unit (HDMA moves one a line). */
static const u8 dma_pattern[8][4] = {
    {0,0,0,0}, {0,1,0,1}, {0,0,0,0}, {0,0,1,1}, {0,1,2,3}, {0,1,0,1}, {0,0,0,0}, {0,0,1,1},
};
static const u8 dma_unit[8] = { 1, 2, 2, 4, 4, 4, 2, 4 };

/* A channel's registers, $43x0-$43xF. */
static u8 dma_reg_read(u32 a) {
    Dma *d = &g.dma[(a >> 4) & 7];
    switch (a & 0xF) {
    case 0: return d->dmap;
    case 1: return d->bbad;
    case 2: return (u8)d->a1t;
    case 3: return (u8)(d->a1t >> 8);
    case 4: return d->a1b;
    case 5: return (u8)d->das;
    case 6: return (u8)(d->das >> 8);
    case 7: return d->dasb;
    case 8: return (u8)d->a2a;
    case 9: return (u8)(d->a2a >> 8);
    case 10: return d->ntrl;
    case 11: case 15: return d->unused;
    default: return g.mdr;
    }
}

/* A channel's settings, $43x0-$43xA. */
static void dma_reg_write(u32 a, u8 v) {
    Dma *d = &g.dma[(a >> 4) & 7];
    switch (a & 0xF) {
    case 0: d->dmap = v; break;
    case 1: d->bbad = v; break;
    case 2: d->a1t = (u16)((d->a1t & 0xFF00) | v); break;
    case 3: d->a1t = (u16)((d->a1t & 0x00FF) | v << 8); break;
    case 4: d->a1b = v; break;
    case 5: d->das = (u16)((d->das & 0xFF00) | v); break;
    case 6: d->das = (u16)((d->das & 0x00FF) | v << 8); break;
    case 7: d->dasb = v; break;
    case 8: d->a2a = (u16)((d->a2a & 0xFF00) | v); break;
    case 9: d->a2a = (u16)((d->a2a & 0x00FF) | v << 8); break;
    case 10: d->ntrl = v; break;
    case 11: case 15: d->unused = v; break;
    default: break;
    }
}

/* Whether the cartridge's clock answers at this address. */
static u32 rtc_at(u32 a) {
    return clock_on_board == RTC_SHARP ? a == 0x2800 || a == 0x2801 : a >= 0x4840 && a < 0x4843;
}

/* Reads a register, $2000-$5FFF. Bits nothing drives show the last byte on the
 * data bus (g.mdr, "open bus"). */
static u8 io_read(u32 a) {
    if (a >= 0x2100 && a < 0x2140) return ppu_read(a);
    if (a >= 0x3000 && a < 0x3300 && fx_cart()) return fx_read(a);
    if (((a >= 0x2200 && a < 0x2400) || (a >= 0x3000 && a < 0x3800)) && sa1_cart())
        return sa1_snes_read(a);
    if (a >= 0x2140 && a < 0x2180) {
        if (oc_pct > 100) oc_hold = 32 * SNES_LINE;
        return apu_port_read(a & 3);
    }
    if (a == 0x2180) {
        u8 v = g.wram[g.wram_addr];
        g.wram_addr = (g.wram_addr + 1) & 0x1FFFF;
        return v;
    }
    if (a == 0x4016) return (u8)((g.mdr & 0xFC) | joy_serial(0));
    if (a == 0x4017) return (u8)((g.mdr & 0xE0) | 0x1C | joy_serial(1));
    if (a >= 0x4300 && a < 0x4380) return dma_reg_read(a);
    if (a >= 0x4800 && a < 0x4808 && sdd1_cart()) return sdd1_read(a);
    if (a >= 0x4800 && a < 0x4840 && spc_cart()) return spc_read(a);
    if (clock_on_board && rtc_at(a)) return rtc_read(a);
    if (a >= 0x3800 && a < 0x3900 && arm_on_board) return arm_read(a);
    switch (a) {
    case 0x4210: { /* RDNMI */
        u8 v = (u8)((g.mdr & 0x70) | 2);
        if (g.v == vblank_line() && g.h < NMI_AT + READ_EARLY) return v;
        v |= g.rdnmi;
        g.rdnmi = 0;
        return v;
    }
    case 0x4211: { /* TIMEUP */
        u8 v = (u8)(g.timeup | (g.mdr & 0x7F));
        g.timeup = 0;
        return v;
    }
    case 0x4212: {                                                   /* HVBJOY */
        u8 v = (u8)(g.mdr & 0x3E);
        if (g.v >= vblank_line()) v |= 0x80;
        if (g.h < 4 || g.h >= H_RENDER) v |= 0x40;
        if (auto_joy_busy()) v |= 1;
        return v;
    }
    case 0x4213: return g.wrio;                                      /* RDIO */
    case 0x4214: return (u8)g.rddiv;                                 /* RDDIV */
    case 0x4215: return (u8)(g.rddiv >> 8);
    case 0x4216: return (u8)g.rdmpy;                                 /* RDMPY */
    case 0x4217: return (u8)(g.rdmpy >> 8);
    default:
        if (a >= 0x4218 && a < 0x4220) return (u8)(g.joy_auto[(a - 0x4218) >> 1] >> ((a & 1) * 8));
        return g.mdr;
    }
}

static void dma_run(u8 channels);

/* Writes a register, $2000-$5FFF. */
static void io_write(u32 a, u8 v) {
    if (a >= 0x2100 && a < 0x2140) { ppu_write(a, v); return; }
    if (a >= 0x3000 && a < 0x3300 && fx_cart()) { fx_write(a, v); return; }
    if (((a >= 0x2200 && a < 0x2400) || (a >= 0x3000 && a < 0x3800)) && sa1_cart()) {
        sa1_snes_write(a, v);
        return;
    }
    if (a >= 0x2140 && a < 0x2180) {
        if (oc_pct > 100) oc_hold = 32 * SNES_LINE;
        apu_port_write(a & 3, v);
        return;
    }
    if (a >= 0x4300 && a < 0x4380) { dma_reg_write(a, v); return; }
    if (a >= 0x4800 && a < 0x4808 && sdd1_cart()) { sdd1_write(a, v); return; }
    if (a >= 0x4800 && a < 0x4840 && spc_cart()) { spc_write(a, v); return; }
    if (clock_on_board && rtc_at(a)) { rtc_write(a, v); return; }
    if (a >= 0x3800 && a < 0x3900 && arm_on_board) { arm_write(a, v); return; }
    switch (a) {
    case 0x2180: /* WMDATA */
        g.wram[g.wram_addr] = v;
        g.wram_addr = (g.wram_addr + 1) & 0x1FFFF;
        break;
    case 0x2181: g.wram_addr = (g.wram_addr & 0x1FF00) | v; break;   /* WMADD */
    case 0x2182: g.wram_addr = (g.wram_addr & 0x100FF) | (u32)v << 8; break;
    case 0x2183: g.wram_addr = (g.wram_addr & 0x0FFFF) | (u32)(v & 1) << 16; break;
    case 0x4016: {
        u32 latch = v & 1;
        if (latch) joy_take();
        g.joy_latch = (u8)latch;
        break;
    }
    case 0x4200:                                                     /* NMITIMEN */
        /* The write is in the instruction's last cycle, after the CPU has
         * looked for interrupts: one it raises waits for the next
         * instruction. */
        if (!(g.nmitimen & 0x80) && (v & 0x80) && g.rdnmi) g.cpu.nmi_pending = 1;
        g.cpu.int_delay = 1;
        g.nmitimen = v;
        if (!(v & 0x30)) g.timeup = 0;
        reschedule();
        break;
    case 0x4201:                                                     /* WRIO */
        if ((g.wrio & 0x80) && !(v & 0x80)) ppu_latch_counters();
        g.wrio = v;
        break;
    case 0x4202: g.wrmpya = v; break;                                /* WRMPYA */
    case 0x4203:
        /* ignored while the unit is busy, but it clears the result */
        g.rdmpy = 0;
        if (g.alu_mul || g.alu_div) break;
        g.wrmpyb = v;
        g.rddiv = (u16)(v << 8 | (g.wrmpya & 0xFF));
        g.alu_shift = v;
        g.alu_mul = 8;
        break;
    case 0x4204: g.wrdiv = (u16)((g.wrdiv & 0xFF00) | v); break;     /* WRDIV */
    case 0x4205: g.wrdiv = (u16)((g.wrdiv & 0x00FF) | v << 8); break;
    case 0x4206:                                                     /* WRDIVB: starts a division */
        g.rdmpy = g.wrdiv;
        if (g.alu_mul || g.alu_div) break;
        g.alu_shift = (u32)v << 16;
        g.alu_div = 16;
        break;
    case 0x4207: g.htime = (u16)((g.htime & 0x100) | v); reschedule(); break; /* HTIME */
    case 0x4208: g.htime = (u16)((g.htime & 0xFF) | (v & 1) << 8); reschedule(); break;
    case 0x4209: g.vtime = (u16)((g.vtime & 0x100) | v); reschedule(); break; /* VTIME */
    case 0x420A: g.vtime = (u16)((g.vtime & 0xFF) | (v & 1) << 8); reschedule(); break;
    case 0x420B:                                                     /* MDMAEN */
        /* The DMA runs after the CPU has looked for interrupts in this
         * instruction, so one raised during it waits for the next one. */
        dma_run(v);
        if (v) g.cpu.int_delay = 1;
        break;
    case 0x420C: g.hdma_en = v; reschedule(); break;                 /* HDMAEN */
    case 0x420D: g.fast_rom = v & 1; break;                          /* MEMSEL */
    default: emu_note("io-write-ignored", a); break;
    }
}

/* The A bus without timing: DMA and the CPU both use it. */
static u8 a_read_other(u32 addr) {
    u32 p = addr >> 13;
    switch (page_kind[p]) {
    case P_SRAM: return g.sram[(page_off[p] + (addr & 0x1FFF)) & sram_mask];
    case P_IO:   return latch_io(addr) ? latch_read(addr) : io_read(addr & 0xFFFF);
    case P_FXROM:
        if (g.fx.go && (g.fx.scmr & 0x10)) return fx_rom_vector(addr);
        return rom[page_off[p] + (addr & 0x1FFF)];
    case P_SA1:  return sa1_snes_read(addr);
    case P_DSP:  return nec_lle ? nec_read(addr) : dsp1_read(addr);
    case P_CX4:  return cx4_read(addr);
    case P_OBC1: return obc1_read(addr);
    case P_SDD1: return sdd1_rom_read(addr);
    case P_NECRAM: return nec_ram_read(addr);
    case P_LATCH: return latch_read(addr);
    case P_SPC:  return spc_rom_read(addr);
    case P_SPCRAM: return spc_ram_on() ? g.sram[addr & 0x1FFF] : 0;
    case P_SPCPORT: return spc_read((addr >> 16) == 0x50 ? 0x4800 : 0x4808);
    case P_FXRAM:
        if (g.fx.go && (g.fx.scmr & 0x08)) return g.mdr;
        return g.sram[(page_off[p] + (addr & 0x1FFF)) & sram_mask];
    default:     return g.mdr;
    }
}

/* ROM and work RAM are read straight; everything else goes by its kind. */
static u8 a_read(u32 addr) {
    const u8 *at = page_at[addr >> 13];
    return at ? at[addr & 0x1FFF] : a_read_other(addr);
}

/* A write on the A bus: the cartridge, the work RAM or the CPU's registers. */
static void a_write(u32 addr, u8 v) {
    u32 p = addr >> 13;
    switch (page_kind[p]) {
    case P_SRAM: g.sram[(page_off[p] + (addr & 0x1FFF)) & sram_mask] = v; break;
    case P_WRAM: g.wram[page_off[p] + (addr & 0x1FFF)] = v; break;
    case P_SA1:  sa1_snes_write(addr, v); break;
    case P_DSP:  if (nec_lle) nec_write(addr, v); else dsp1_write(addr, v); break;
    case P_CX4:  cx4_write(addr, v); break;
    case P_OBC1: obc1_write(addr, v); break;
    case P_NECRAM: nec_ram_write(addr, v); break;
    case P_LATCH: latch_write(addr, v); break;
    case P_SPCRAM: if (spc_ram_on()) g.sram[addr & 0x1FFF] = v; break;
    case P_FXRAM:
        if (!(g.fx.go && (g.fx.scmr & 0x08)))
            g.sram[(page_off[p] + (addr & 0x1FFF)) & sram_mask] = v;
        break;
    case P_IO:   if (latch_io(addr)) latch_write(addr, v); else io_write(addr & 0xFFFF, v); break;
    default: break;
    }
}

/* The multiply/divide unit does one bit per CPU cycle: 8 for a multiply, 16
 * for a divide. The result registers show the unfinished work (as bsnes). */
static void alu_step(void) {
    if (g.alu_mul) {
        g.alu_mul--;
        if (g.rddiv & 1) g.rdmpy = (u16)(g.rdmpy + g.alu_shift);
        g.rddiv >>= 1;
        g.alu_shift <<= 1;
    } else {
        g.alu_div--;
        g.rddiv = (u16)(g.rddiv << 1);
        g.alu_shift >>= 1;
        if (g.rdmpy >= g.alu_shift) { g.rdmpy = (u16)(g.rdmpy - g.alu_shift); g.rddiv |= 1; }
    }
}

/* Time spent by the CPU itself, which overclocking makes shorter. */
static void cpu_tick(u32 n) {
    cpu_cycle = n;
    if (oc_hold) {
        oc_hold = n >= oc_hold ? 0 : oc_hold - n;
        tick(n);
        return;
    }
    if (oc_pct > 100) {
        oc_frac += n * 100;
        n = oc_frac / oc_pct;
        oc_frac -= n * oc_pct;
        if (!n) return;
    }
    tick(n);
}

/* What a CPU access costs: ROM 8 cycles (6 in the upper banks with FastROM on),
 * work RAM 8, the pads' registers 12, other registers 6. */
static u32 access_cycles(u32 addr) {
    u32 a = addr & 0xFFFF;
    if (addr & 0x408000) return (addr & 0x800000) && g.fast_rom ? 6 : 8;
    if (a < 0x2000) return 8;
    if (a < 0x4000) return 6;
    if (a < 0x4200) return 12;
    if (a < 0x6000) return 6;
    return 8;
}

/* The main CPU reads a byte. The first part keeps loops that wait for the
 * picture at normal speed when overclocked (see oc_pct). */
u8 bus_read(u32 addr) {
    u8 v;
    if (oc_pct > 100 && !(addr & 0x400000)) {
        u32 a = addr & 0xFFFF;
        if ((a >= 0x4210 && a <= 0x4212) || a == 0x2137 || (a >= 0x213C && a <= 0x213F))
            if (oc_hold < 256) oc_hold = 256;
    }
    cpu_tick(access_cycles(addr));
    v = a_read(addr);
    g.mdr = v;
    if (g.alu_mul | g.alu_div) alu_step();
    return v;
}

void bus_write(u32 addr, u8 v) {
    cpu_tick(access_cycles(addr));
    g.mdr = v;
    a_write(addr, v);
    if (g.alu_mul | g.alu_div) alu_step();
}

void bus_idle(void) { cpu_tick(6); if (g.alu_mul | g.alu_div) alu_step(); }

/* For tests: reads without timing or side effects on the clock. */
u8 bus_peek(u32 addr) {
    u32 p = addr >> 13;
    if (page_kind[p] == P_IO || page_kind[p] == P_SPCPORT) return 0;
    return a_read(addr);
}

/* ------------------------------------------------------------ cheats */

/* The byte a CPU address reads, for cheats (see emu_common.h): RAM, or 0. */
u8 *bus_ram(u32 addr) {
    u32 p = (addr & 0xFFFFFF) >> 13, off = page_off[p] + (addr & 0x1FFF);
    switch (page_kind[p]) {
    case P_WRAM: return &g.wram[off];
    case P_SRAM: case P_FXRAM: return sram_mask ? &g.sram[off & sram_mask] : 0;
    case P_OBC1: case P_SPCRAM: return &g.sram[addr & 0x1FFF];
    case P_NECRAM: return &g.sram[addr & (NEC_WIDE_RAM - 1)];
    case P_SA1:  return sa1_ram(addr & 0xFFFFFF);
    case P_IO:   return sa1_cart() ? sa1_ram(addr & 0xFFFFFF) : 0;
    default:     return 0;
    }
}

/* Where in the ROM a CPU address reads, or ~0 if it isn't ROM. */
u32 bus_rom_offset(u32 addr) {
    u32 p = (addr & 0xFFFFFF) >> 13;
    if (page_kind[p] == P_ROM || page_kind[p] == P_FXROM) return page_off[p] + (addr & 0x1FFF);
    if (page_kind[p] == P_SA1) return sa1_rom_offset(addr & 0xFFFFFF);
    if (page_kind[p] == P_SPC) return spc_rom_offset(addr & 0xFFFFFF);
    if (page_kind[p] == P_SDD1) return sdd1_rom_offset(addr & 0xFFFFFF);
    return ~0u;
}

/* ------------------------------------------------------------ DMA */

/* The B bus ($2100-$21FF). DMA from the A bus to A-bus registers
 * ($2100-$21FF, $4300-$437F) doesn't work on the console; it reads open bus. */
static u8 b_read(u32 reg) {
    if (reg >= 0x2100 && reg < 0x2200) return io_read(reg);
    return g.mdr;
}

static void b_write(u32 reg, u8 v) {
    if (reg >= 0x2100 && reg < 0x2200) io_write(reg, v);
}

/* A bus addresses DMA can't use: the registers on the B bus and its own. */
static int dma_bad_a(u32 addr) {
    u32 a = addr & 0xFFFF;
    return !(addr & 0x400000)
        && ((a & 0xFF00) == 0x2100 || (a >= 0x4300 && a < 0x4380) || a == 0x420B || a == 0x420C);
}

static u32 in_hdma;                 /* HDMA can cut into a decompressed DMA */

/* One byte, in the direction DMAP bit 7 gives. An S-DD1 can put its own
 * decompressed byte in place of the one read. */
static void dma_byte(Dma *d, u32 aaddr, u32 breg) {
    if (d->dmap & 0x80) {
        u8 v = b_read(breg);
        if (!dma_bad_a(aaddr)) a_write(aaddr, v);
    } else {
        u8 v = g.sdd1.active && !in_hdma ? sdd1_dma_byte()
            : dma_bad_a(aaddr) ? g.mdr
            : a_read(aaddr);
        b_write(breg, v);
    }
}

/* DMA works in steps of 8 master cycles on a grid of 8, and the CPU goes on
 * after a whole number of its own cycles: so a transfer waits 1 to 8 cycles
 * to start and 1 cycle to a whole CPU cycle to end (as bsnes). */
static void dma_tick(u32 n) { g.dma_clocks += n; tick(n); }
static void dma_align(void) { g.dma_clocks = 0; dma_tick(8 - ((g.line_phase + g.h) & 7)); }
static void dma_leave(u32 cycle) { cpu_cycle = cycle; tick(cycle - g.dma_clocks % cycle); }

/* A transfer can outlast the frame: it stops when V-Blank starts, so the
 * frame ends there, and goes on at the next frame's first step (see
 * dma_resume). Its progress is all in the registers and g.mdma_en. */
void dma_resume(void) {
    while (g.mdma_en) {
        u32 ch = 0, left;
        Dma *d;
        while (!(g.mdma_en & (1u << ch))) ch++;
        d = &g.dma[ch];
        if (!d->dma_started) {
            dma_tick(8);
            d->dma_started = 1;
            d->dma_pos = 0;
            g.sdd1.active = (u8)sdd1_dma_start(ch, (u32)d->a1b << 16 | d->a1t);
        }
        do {
            dma_byte(d, (u32)d->a1b << 16 | d->a1t,
                     0x2100 | (u8)(d->bbad + dma_pattern[d->dmap & 7][d->dma_pos & 3]));
            if (!(d->dmap & 8)) d->a1t = (u16)(d->a1t + ((d->dmap & 0x10) ? -1 : 1));
            d->dma_pos++;
            d->das--;
            left = d->das;
            dma_tick(8);
            /* HDMA took the channel: the transfer ends */
            if (!(g.mdma_en & (1u << ch))) break;
            if (left && g.frame_done) return;
        } while (left);
        d->dma_started = 0;
        if (g.sdd1.active) sdd1_dma_end(ch);
        g.mdma_en &= (u8)~(1u << ch);
        if (g.mdma_en && g.frame_done) return;
    }
    dma_leave(access_cycles((u32)g.cpu.pb << 16 | g.cpu.pc));
}

/* A write to $420B: the DMA of these channels, one after another. */
static void dma_run(u8 channels) {
    u32 ch;
    g.mdma_en = channels;
    if (!channels) return;
    for (ch = 0; ch < 8; ch++) g.dma[ch].dma_started = 0;
    dma_align();
    dma_tick(8);
    dma_resume();
}

/* The next byte of a channel's HDMA table. */
static u8 hdma_table_byte(Dma *d) {
    u8 v = a_read((u32)d->a1b << 16 | d->a2a);
    d->a2a++;
    return v;
}

/* Every active channel reads its next table byte each line (8 cycles); when
 * its line count has run out, that byte is the next count, and for indirect
 * mode the data's address follows. */
static void hdma_load(Dma *d) {
    dma_tick(8);
    if (d->ntrl & 0x7F) return;
    d->ntrl = hdma_table_byte(d);
    d->hdma_done = !d->ntrl;
    d->hdma_do = !!d->ntrl;
    if (d->dmap & 0x40) {
        u8 lo = hdma_table_byte(d);
        u8 hi = hdma_table_byte(d);
        d->das = (u16)(lo | hi << 8);
        dma_tick(16);
    }
}

/* HDMA stops the CPU, or cuts into a DMA (which is on the grid already). */
static u32 hdma_enter(void) {
    u32 cycle = cpu_cycle;
    if (!g.mdma_en) dma_align();
    dma_tick(8);
    return cycle;
}

/* Before the first line: each channel goes back to the start of its table. HDMA
 * takes a channel away from a DMA that is using it. */
static void hdma_init(void) {
    u32 ch, cycle, dma = g.mdma_en;
    for (ch = 0; ch < 8; ch++) g.dma[ch].hdma_done = g.dma[ch].hdma_do = 0;
    if (!g.hdma_en) return;
    cycle = hdma_enter();
    for (ch = 0; ch < 8; ch++) {
        Dma *d = &g.dma[ch];
        if (!(g.hdma_en & (1u << ch))) continue;
        g.mdma_en &= (u8)~(1u << ch);
        d->a2a = d->a1t;
        d->ntrl = 0;
        hdma_load(d);
    }
    if (!dma) dma_leave(cycle);
}

/* All channels' transfers come first, then all their tables. */
static void hdma_line(void) {
    u32 ch, active = 0, cycle, dma = g.mdma_en;
    for (ch = 0; ch < 8; ch++)
        if ((g.hdma_en & (1u << ch)) && !g.dma[ch].hdma_done) active |= 1u << ch;
    if (!active) return;
    cycle = hdma_enter();
    for (ch = 0; ch < 8; ch++) {
        Dma *d = &g.dma[ch];
        u32 i, n = dma_unit[d->dmap & 7];
        if (!(active & (1u << ch))) continue;
        g.mdma_en &= (u8)~(1u << ch);
        if (!d->hdma_do) continue;
        for (i = 0; i < n; i++) {
            u32 addr;
            if (d->dmap & 0x40) { addr = (u32)d->dasb << 16 | d->das; d->das++; }
            else { addr = (u32)d->a1b << 16 | d->a2a; d->a2a++; }
            in_hdma = 1;
            dma_byte(d, addr, 0x2100 | (u8)(d->bbad + dma_pattern[d->dmap & 7][i]));
            in_hdma = 0;
            dma_tick(8);
        }
    }
    for (ch = 0; ch < 8; ch++) {
        Dma *d = &g.dma[ch];
        if (!(active & (1u << ch))) continue;
        d->ntrl--;
        d->hdma_do = d->ntrl & 0x80;
        hdma_load(d);
    }
    if (!dma) dma_leave(cycle);
}
