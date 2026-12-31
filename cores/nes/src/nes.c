/*
 * The NES: CPU, picture, sound and cartridge boards. It began as NES_EMU's
 * core (see ../README.md).
 */

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
void emu_note(const char *kind, u32 detail); /* cores/common: notes for test tools */
typedef signed char s8;
typedef short s16;
typedef int s32;
typedef unsigned long long u64;

#define EXPORT __attribute__((used, visibility("default")))
/* The 6502's status flags, as they lie in P. B and U exist only in pushed
 * copies. */
#define FLAG_C 0x01
#define FLAG_Z 0x02
#define FLAG_I 0x04
#define FLAG_D 0x08
#define FLAG_B 0x10
#define FLAG_U 0x20
#define FLAG_V 0x40
#define FLAG_N 0x80

#define SCREEN_W       256
#define SCREEN_H       240
#define AUDIO_SAMPLES  1024
#define CPU_CLOCK_NTSC 1789772
#define CPU_CLOCK_PAL  1662607
#define SAMPLE_RATE    44100
#define PRG_BANK_SIZE  0x4000
#define PRG_BANKS      32

/* No ROM is embedded: caller supplies an iNES file through this buffer.
   Sized for the largest file an iNES header (without NES 2.0's extended
   size bytes, which are refused) can describe: 16 + 255*16 KiB + 255*8 KiB. */
#define ROM_CAPACITY (16u + 255u * 0x4000u + 255u * 0x2000u)
static u8 rom_input[ROM_CAPACITY];
/* What the header says: sizes in 16 KiB program and 8 KiB picture banks, the
 * board's number, and the nametable mirroring (0 horizontal, 1 vertical, 2 and
 * 3 one screen, 4 four screens). */
static u32 rom_len, prg_banks, chr_banks;
static u16 mapper_id;                  /* the iNES mapper number: mapper_write names them */
static u8 mirror_mode, chr_bank, is_chr_ram, bus_conflict;
/* 0=fixed NES 2.0 board, 1=BF9097, 2=ambiguous iNES heuristic. */
static u8 mapper71_mirror_decode;
/* Boards added to NES_EMU's. mmc3_variant: 0 plain MMC3, 3 = MC-ACC
   (NES 2.0 mapper 4 submapper 3), 12 = SL-5020B, 37 = PAL-ZZ, 47 = NES-QJ,
   115 = SFC-02B, 118 = TxSROM, 119 = TQROM, 268 = SMD133 (all run as
   mapper 4).
   mmc1_serom: NES 2.0 MMC1 submapper 5, 32 KiB unbanked PRG.
   mapper34_nina: mapper 34 NINA-001 rather than BNROM.
   chr_ram_1k: CHR RAM size in KiB (8 unless the board has more). */
static u16 mmc3_variant, chr_ram_1k;
static u8 mmc3_acc_prescaler, mmc1_serom, mapper34_nina;
/* Racermate (168): IRQ hold/acknowledge bit, battery CHR RAM protect, M2
 * counter. */
static u8 rc168_hold, rc168_protect;
/* Bandai LZ93D50 (159, 153), run internally as mapper 16 with registers at
   $8000-$FFFF and a latched IRQ counter. fcg_eeprom: 0 none, 1 = X24C01
   (mapper 159, 128 bytes). */
static u8 fcg_eeprom, fcg_chr[8], fcg_irq_enabled;
/* fcg_board: 0; 16 (FCG-1/2 and unknown mapper 16 boards: registers at
   $6000-$7FFF too, which set the counter directly); or 153 (Famicom Jump II:
   256 KiB outer PRG bank from the CHR registers' bit 0, 8 KiB WRAM enabled by
   $800D bit 5, 8 KiB unbanked CHR RAM). */
static u16 fcg_board;
static u8 fcg_direct; /* FCG-1/2 for certain (submapper 4): nothing at $8000 */
static u8 fcg_ram_en;
/* Jaleco SS88006 (18): 8 KiB PRG banks and 1 KiB CHR banks written as
   nibble pairs, WRAM control ($9002), and a down-counting CPU-cycle IRQ whose
   width (4, 8, 12 or 16 bits) is set by the control register. */
static u8 ss_prg[3], ss_chr[8], ss_ram, ss_irq_ctrl;
static u16 ss_reload, ss_counter;
/* Sunsoft-4 (68): four 2 KiB CHR banks, a 16 KiB PRG bank with WRAM enable,
   and nametables that can come from CHR ROM (s4_nt, $E000 bit 4). */
static u8 s4_chr[4], s4_nt[2], s4_ctrl, s4_prg;
/* SL-5020B (12, mmc3_variant 12): an MMC3A clone plus a register at $4100
   (mask $E100) whose bits 0 and 4 are CHR A18 for pattern tables $0000 and
   $1000; reading it gives the language bit (M12_LANG). */
static u8 m12_outer;
/* Caltron 6-in-1 (41): outer register latched from the address of a write to
   $6000-$67FF (PRG bank, inner-select enable, outer CHR, mirroring); the inner
   CHR bank (chr_bank) is written at $8000-$FFFF only while bit 2 is set. */
static u8 m41_outer;
/* Rumble Station (46): outer register at $6000-$7FFF (CHR bits 7-4, PRG bits
   3-0, in 64 KiB units), inner at $8000-$FFFF (CHR bits 6-4, PRG bit 0). */
static u8 m46_regs[2];
/* 158 (Tengen 800037): RAMBO-1 whose CHR A17 drives CIRAM A10, as TLSROM. */
static u8 rambo_tls;
/* 156 (Daou DIS23C01): eight 10-bit 1 KiB CHR banks, 16 KiB PRG, mirroring. */
static u16 m156_chr[8];
static u8 m156_prg;
/* 144 (Death Race): Color Dreams where only ROM D0 wins bus conflicts. */
/* 105 (NES-EVENT): MMC1 with two PRG chips, a lock until $A000 bit 4 goes
   0 then 1, and a 30-bit CPU-cycle timer IRQ. */
static u8 m105_state;
static u32 m105_counter;
#define M105_DIP 4 /* timer = (8 + DIP) * 2^25 cycles; 4 is about 6:15 */
/* 173 (Idea-Tek): the TXC 05-00002-010 latch/adder chip at $4100-$4103. */
static u8 m173_p, m173_r, m173_s, m173_inv, m173_inc, m173_out;
/* 253 (Waixing VRC4e clone): CHR registers holding 4 or 5 select 1 KiB of
   CHR RAM unless locked ($C8/$88 written to the first CHR register). */
static u8 m253_prg[2], m253_vlock;
/* 47 (NES-QJ) and 37 (PAL-ZZ): MMC3 with a register at $6000 that picks the
 * game's block of the ROMs. */
static u8 m47_block;
/* Boards that hold several games, or one put on such a board: the registers
 * that pick the game's part of the ROMs. 115 has two of them at $6000, 268 six
 * at $6000, and 446 (which copies other boards; here the Irem H3001) seven at
 * $5000. The H3001 keeps its PRG banks in m253_prg, CHR banks in vrc4_chr,
 * bit 7 of $9000 in vrc4_ctrl and its down counter in fcg_counter. */
static u8 outer_regs[7];
#define M12_LANG 0 /* 0 = English, 1 = Chinese (real carts are wired to Chinese) */
static u16 fcg_counter, fcg_latch;
/* AVE D1012 (234): registers at $FF80 and $FFE8, set by reads as well as
 * writes. */
static u8 m234_regs[2];
/* Camerica Quattro (232): the 64 KiB block, one of four games. On the
   Aladdin Deck Enhancer (submapper 1) its two bits are the other way round. */
static u8 m232_block, m232_aladdin;
/* Active Enterprises (228): the last $8000-$FFFF write's address (m228_addr)
   selects PRG and mirroring; four 4-bit RAM cells sit at $4020-$5FFF. */
static u16 m228_addr;
static u8 m228_ram[4];
/* 389 (Caltron 9-in-1): the low address byte of the last write to each of
   its three registers. mmc3_a001: the last $A001 write (47's block register
   write enable). 529 (T-230, VRC4e clone): 16 KiB PRG bank and eight 1 KiB
   CHR banks (vrc4_chr, also used by 253); the IRQ uses the VRC6 IRQ state. */
static u16 vrc4_chr[8];
static u8 m389_regs[3], mmc3_a001, m529_prg;
/* Boards of Japanese games that share the variables above. board_sub is the
   NES 2.0 submapper, where it tells two boards apart (95 for Namco's 3425,
   which runs as 206). prg_ram_mask: the RAM's size less 1, or 0 for none.
   Both are fixed at load.
   chr_off: the board has cut off the CHR chip (185, 93). For a 185 whose
   header doesn't say which value turns it on, the $2007 reads until it is on.
   vrc4_ctrl: the VRC4's $9002, or the VRC2's one-bit memory at $6000.
   s3_*: the Sunsoft-3's (67) counter, and its control register with bit 0 set
   when the next $C800 write is the low half. */
static u8 board_sub;
static u16 prg_ram_mask = 0x1fff;
static u8 chr_off, vrc4_ctrl, s3_ctrl;
static u16 s3_counter;
/* X24C01 serial EEPROM (159): data, I2C line levels, transfer mode, bit
 * count (rising SCL edges in the current byte), shift register, address,
 * output bit, master ACK and the mode to enter after the ACK clock. */
static u8 ee_data[128], ee_scl, ee_sda, ee_mode, ee_k, ee_shift, ee_addr, ee_out, ee_ack, ee_next;
static u16 rc168_counter;
static const u8 *chr_rom;
/* Mapper state; IRQ output is level-sensitive until acknowledged. */
static u8 mmc1_shift, mmc1_control, mmc1_chr0, mmc1_chr1, mmc1_prg;
/* Approximate current PPU A12, used for MMC1 repurposed CHR lines. */
static u8 mmc1_a12, cpu_data_bus;
static u8 mmc3_select, mmc3_regs[8], mmc3_latch, mmc3_counter, mmc3_reload, mmc3_enabled;
static u8 mmc6_mode, mmc6_protect;
/* N163: external battery RAM followed by internal battery-backed chip RAM. */
static u8 n163_save[0x2080], n163_banks[12], n163_prg[3], n163_addr, n163_control;
static u8 n163_irq_enable, n163_audio_cycle, n163_audio_channel;
static u16 n163_irq_counter;
static s32 n163_audio_sample;
#define N163_CHIP (&n163_save[0x2000])
/* How loud the N163 is beside the console's own sound, which a resistor on the
 * board sets: about 12, 16.5 or 19 dB more (NES 2.0 submappers 3 to 5). */
static float n163_level = 0.0025f;
/* RAMBO-1 has distinct IRQ counter and three PRG/eight CHR windows. */
static u8 rambo_regs[16], rambo_mode, rambo_prescaler, rambo_delay, rambo_low;
static u8 fme_regs[16], fme_select, mapper_irq;
/* MMC2 and MMC4: two CHR banks for each pattern table, chosen by a latch that
 * fetching tile $FD or $FE flips. */
static u8 mmc2_chr[4], mmc2_latch[2];
/* MMC5: bank sizes and banks, nametable sources, 1 KiB of its own RAM, a split
 * screen, a scanline interrupt and a multiplier. */
static u8 mmc5_prg_mode, mmc5_chr_mode, mmc5_prg[5], mmc5_nt, mmc5_exmode, mmc5_fill, mmc5_fillattr,
    mmc5_prot1, mmc5_prot2;
static u16 mmc5_chr[12];
static u8 mmc5_split_ctrl, mmc5_split_scroll, mmc5_split_bank;
static u8 mmc5_upper, mmc5_lastchr, mmc5_chr_context, mmc5_exram[1024], mmc5_irq_target,
    mmc5_irq_enable, mmc5_irq_pending, mmc5_inframe, mmc5_mult[2];
/* VRC6: banks, an interrupt counter, and two pulses and a sawtooth. */
static u8 vrc6_chr[8], vrc6_prg16, vrc6_prg8, vrc6_b003;
static u8 vrc6_irq_latch, vrc6_irq_counter, vrc6_irq_control;
static s32 vrc6_irq_prescaler;
static u8 vrc6_sound[3][3], vrc6_audio_control, vrc6_phase[3], vrc6_saw_acc;
static u16 vrc6_timer[3];
/* VRC7a (NES 2.0 mapper 85 submapper 2) has three 8K PRG banks,
   eight 1K CHR banks, an independent IRQ and YM2413-derived FM audio. */
static u8 vrc7_prg[3], vrc7_chr[8], vrc7_ctrl, vrc7_addr, vrc7_div;
static u8 vrc7_irq_latch, vrc7_irq_counter, vrc7_irq_control;
static s32 vrc7_irq_prescaler, vrc7_audio_sample;
static u16 fme_counter;
static void mapper_cpu_tick(void);
static u8 chr_read(u16 addr);
static u32 chr_offset(u16 addr);
#include "opcode_tables.h"

/* The program and picture data inside rom_input, set when a game is loaded. */
static const u8 *prg_rom = rom_input + 16;

/* ------------------------------------------------------------------ */
/* Globals                                                            */
/* ------------------------------------------------------------------ */

/* Game Genie codes. Reads of a cartridge address give value where
   the ROM has compare (-1: any). The host's setting, not machine state. */
#define ROM_CHEATS_MAX 256
static struct {
    u16 addr;
    u8 value;
    s16 compare;
} rom_cheats[ROM_CHEATS_MAX];
static u32 rom_cheat_count;
static u8 cpu_ram[0x0800];
static u8 prg_ram[0x2000];
/* Explicit NES 2.0 only: 1 = SOROM (8K volatile + 8K NVRAM),
   2 = SXROM (32K RAM). Legacy carts retain their existing 8K save layout. */
static u8 mmc1_ram_mode, mmc1_banked_ram[0x8000];
static u8 mmc5_ram[0x10000];
/* 0: legacy nonbattery superset; 1: EKROM; 2: ETROM; 3: EWROM. */
static u8 mmc5_ram_config;
static u32 mmc5_save_size;
static u8 chr_ram[0x10000];
/* The CHR RAM in use: chr_ram, or for a board with more a buffer of its own
 * (nes_core.c makes it). */
static u8 *chr_mem = chr_ram;
static u8 vram[0x1000];
static u8 palette_ram[0x20];
static u8 oam[0x100];
static u32 framebuffer[SCREEN_W * SCREEN_H];
/* The part of the current line drawn before a mid-line change
 * (raster_flush_prefix). */
static u32 raster_prefix[SCREEN_W], raster_scratch[SCREEN_W];
static u16 raster_prefix_len, raster_origin_x;
/* The patterns of a line's sprites, read during the line before: kept when
 * something changes after that (sprite_keep). One for odd lines, one for even.
 * count: how many of the eight are kept. */
static struct {
    s32 line;
    u8 count, height, lo[8], hi[8];
} spr_kept[2];
static u8 left_blank; /* the game last hid the left 8 dots for both, in this picture */
static s16 audio_buf[AUDIO_SAMPLES];

static u16 pc;
static u8 a, x, y, sp, p;
/* Interrupts as the CPU sees them. It looks one cycle before an instruction
 * ends, so the lines are sampled every cycle and a snapshot for each cycle is
 * kept. */
static u8 nmi_pending, irq_pending;
static u8 nmi_sampled, nmi_ready, nmi_poll_snap[16];
static u8 irq_sampled, irq_ready, irq_poll_snap[16];
/* The CPU cycles of the instruction being run, and a trace of them for
 * tests. */
static u8 bus_active, bus_opcode;
static u8 mmc1_last_valid;
static u64 mmc1_last_bus_cycle;
static u32 bus_slots, bus_overruns, bus_trace_len;
static u8 bus_flat_mode, bus_flat_nmi_inject;
static u8 bus_flat_memory[65536];
static u32 bus_trace[16]; /* bits 0..15 address, 16..23 data, 24 write */
/* Instruction-boundary approximation of the I flag at IRQ poll time. */
static u8 irq_poll_i;
static u8 prg_bank;
/* Where each 8 KiB of $8000-$FFFF is in the ROM, worked out again after a bank
 * write. */
static u32 prg_map[4];
static u8 prg_map_ok;
/* Sprite DMA ($4014): its page, and the cycles it holds the CPU. */
static u8 dma_pending, dma_page;
static u32 dma_stall_cycles, dma_last_cycles;
static u64 cpu_cycles;
/* Overclock (nes_set_overclock), an idea from the Mesen emulator: oc_extra
 * CPU cycles are added on the idle line after the picture (240), before
 * V-Blank, with the picture, sound and cartridge counters paused (its "extra
 * scanlines before NMI"). oc_left is what remains. The time is used up
 * before the frame ends at V-Blank, so it is 0 between frames (see oc_cycle
 * for what still runs). Inside V-Blank instead, the flag stays set all that
 * time, and a game that rewrites $2000 then gets a second NMI (Burai Fighter
 * crashes); on the pre-render line rendering has begun. */
static u32 oc_left, oc_extra;
#define OVERCLOCK_FROM 600 /* frames after power-on, see emu_set_overclock */
/* The European (PAL) console: a slower CPU with 3.2 PPU dots to its cycle,
 * 312 lines with no odd-frame skip, and sound timing of its own. Set before
 * nes_init; region_choice is 0 as the header says, 1 NTSC, 2 PAL. */
static u8 pal, region_choice;
static s32 pre_line = 261; /* the pre-render line, a frame's last */
static u8 pal_dots;        /* CPU cycles since the last extra dot */
static void ppu_tick(u32 cycles);
static void region_dot(void) {
    if (pal && ++pal_dots >= 5) {
        pal_dots = 0;
        ppu_tick(1);
    }
}
EXPORT void nes_set_overclock(u32 extra_cycles) { oc_extra = extra_cycles; }
static u32 unknown_opcodes;

/* PPU */
/* The PPU's scroll registers, as in Loopy's notes on NESdev: v the current
 * address, t the one being set, x the fine scroll and w the write toggle. */
static u16 v, t, scanline_start_v;
static u8 fine_x, write_latch;
static u8 ppuctrl, ppumask, oam_addr;
/* $2007 reads come a read late, through a buffer. ppu_io_latch is what the
 * PPU's data lines last held, which fades bit by bit. */
static u8 ppu_data_buf, ppu_data_buf_pending, ppu_data_buf_delay, ppu_io_latch;
static u64 ppu_total_dots, ppu_io_expiry[8];
/* MMC3's scanline counter watches PPU address line A12: how long it has been
 * low, its level, and which sprites' tables raise it. */
static u8 mmc3_low_m2, mmc3_a12, mmc3_spr_bits, mmc3_spr_valid, mmc3_prerender_bits;
/* Nominal 0.6 s representative decay; real bits vary with
 * device/temperature. */
#define PPU_IO_DECAY_DOTS 3221591u
static u8 vblank_flag, sprite0_hit, sprite_overflow, suppress_vblank;
/* The search for the next line's sprites, for what $2002 and $2004 show of it.
   The drawing finds them for itself. */
static u8 eval_n, eval_m, eval_count, eval_data, eval_done;
static u16 eval_dot; /* the next dot of the search to run */
static u16 ppu_next; /* dots of this line before it do nothing (ppu_plan) */
static u8 bg_pattern_base_hi, spr_pattern_base_hi, sprite_size_16;
static u8 vram_increment;
static s32 scanline, ppu_cycle;
static u32 frame_count;
static u8 frame_odd, odd_skip_armed;
/* Counters for test tools. */
static u32 ppu_data_writes, ppu_addr_writes, ppu_ctrl_writes, ppu_scroll_writes;

/* Input */
static u8 controller_state, controller_shift, controller2_state, controller2_shift,
    controller2_connected, controller_strobe;
/* A Four Score's 24 bits for each port, and the paddle's turn; both are read
 * out bit by bit. */
static u32 four_shift[2];
static u8 paddle_shift;
/* What the host plugs in, and what it does this frame (nes_set_gun and the
 * others below). */
static u8 four_score, four_pads[2], gun_on, gun_trigger, paddle_on, paddle_turn, paddle_fire;
static s32 gun_x, gun_y;

/* APU */
typedef struct Pulse {
    u8 reg[4];
    u16 period, timer;
    u8 seq, duty, vol, env_div, env_vol, env_start;
    u8 len, halt, const_vol, enable;
    u8 sweep_div, sweep_reload;
} Pulse;

typedef struct Triangle {
    u8 reg[4];
    u16 period, timer;
    u8 seq, linear_counter, linear_reload, linear_control;
    u8 len, halt, enable;
} Triangle;

typedef struct Noise {
    u8 reg[4];
    u16 period, timer, shift;
    u8 mode, vol, env_div, env_vol, env_start;
    u8 len, halt, const_vol, enable;
} Noise;

static Pulse pulse1, pulse2, mmc5_pulse[2];
static u8 mmc5_pcm_control, mmc5_pcm_level, mmc5_pcm_irq;
static u16 mmc5_audio_frame;
static Triangle triangle;
static Noise noise;
/* The sample channel: registers, the read position, a one-byte buffer, the bits
 * being played, and the DMA that refills it. */
static u8 dmc_enable, dmc_irq, dmc_level, dmc_control, dmc_addr_reg, dmc_len_reg;
static u16 dmc_address, dmc_remaining, dmc_timer;
static u8 dmc_buffer, dmc_buffer_full, dmc_shift, dmc_bits, dmc_silence;
static u8 dmc_request, dmc_delay, dmc_stage;
static u8 apu_half_cycle, apu_irq_inhibit;
/* Sound on its way out (see sound_step). */
#include "../../common/sound_filter.h"
static float sound_sum, sound_in, sound_out, sound_past[SOUND_TAPS];
static u8 sound_phase, sound_at, sound_primed;
static float sound_level;
static u8 sound_changed; /* worked out again when anything it is made of changes */
static const u16 dmc_periods[2][16] = {
    { 428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54 },
    { 398, 354, 316, 298, 276, 236, 210, 198, 176, 148, 132, 118, 98, 78, 66, 50 } /* PAL */
};
static u16 apu_frame_cycles;
static u8 apu_frame_reset_delay, apu_frame_new_mode;
static u8 apu_frame_mode, apu_frame_irq;
static u64 apu_sample_acc;
static u32 apu_sample_idx;

/* How long a note lasts, in half frames, for each value of its 5-bit field. */
static const u8 length_table[32] = {10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14,
    12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};
static const u16 noise_periods[2][16] = {
    { 4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068 },
    { 4, 8, 14, 30, 60, 88, 118, 148, 188, 236, 354, 472, 708, 944, 1890, 3778 } /* PAL */
};
/* The frame counter's steps, in CPU cycles: quarters 1 to 3, the end of the
   4-step sequence and of the 5-step one. */
static const u16 frame_steps[2][5] = { { 7457, 14913, 22371, 29829, 37281 },
                                       { 8313, 16627, 24939, 33253, 41565 } };
static const u8 duty_table[4][8] = { { 0, 1, 0, 0, 0, 0, 0, 0 },
                                     { 0, 1, 1, 0, 0, 0, 0, 0 },
                                     { 0, 1, 1, 1, 1, 0, 0, 0 },
                                     { 1, 0, 0, 1, 1, 1, 1, 1 } };
/* The triangle's 32 levels. */
static const u8 tri_seq[32] = { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5,  4,  3,  2,  1,  0,
                                0,  1,  2,  3,  4,  5,  6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
/* The colors, worked out from the video signal (tools/make_nes_palette.py). */
#include "palette.h"

/* ------------------------------------------------------------------ */
/* Forward declarations                                               */
/* ------------------------------------------------------------------ */
static u8 cpu_read(u16 addr);
static u8 cpu_read_raw(u16 addr);
static u8 cpu_read_value(u16 addr);
static void cpu_write(u16 addr, u8 val);
static u16 cpu_read16(u16 addr);
static u8 ppu_read_register(u8 reg);
static void ppu_write_register(u8 reg, u8 val);
static u8 apu_read_status(void);
static void apu_write(u16 addr, u8 val);
static void apu_clock(void);
static void apu_catch_up(void);
static void ppu_tick(u32 cycles);
static u32 cpu_step(void);
static void render_scanline(s32 y, u32 *row);
static void raster_flush_prefix(void);
static u8 ppu_vram_read(u16 addr);
static void ppu_vram_write(u16 addr, u8 val);
static u16 mirror_vram(u16 addr);

/* ------------------------------------------------------------------ */
/* Utilities                                                          */
/* ------------------------------------------------------------------ */
static void mem_zero(void *dst, u32 n) {
    u8 *d = (u8 *)dst;
    while (n--) *d++ = 0;
}
static void mem_copy(void *dst, const void *src, u32 n) {
    u8 *d = (u8 *)dst;
    const u8 *s = (const u8 *)src;
    while (n--) *d++ = *s++;
}
static void mem_set(void *dst, u8 val, u32 n) {
    u8 *d = (u8 *)dst;
    while (n--) *d++ = val;
}
/* The CPU's operations. Each sets the flags the 6502 does. */
static void set_zn(u8 val) {
    p = (p & ~(FLAG_N | FLAG_Z)) | (val & FLAG_N) | (val == 0 ? FLAG_Z : 0);
}
static void push8(u8 val) { cpu_write(0x0100 | sp--, val); }
static u8 pull8(void) { return cpu_read(0x0100 | ++sp); }
static void push16(u16 val) {
    push8((u8)(val >> 8));
    push8((u8)val);
}
static u16 pull16(void) {
    u8 lo = pull8();
    u8 hi = pull8();
    return lo | (hi << 8);
}

static u8 op_asl(u8 val) {
    p = (p & ~FLAG_C) | ((val >> 7) & FLAG_C);
    val <<= 1;
    set_zn(val);
    return val;
}
static u8 op_lsr(u8 val) {
    p = (p & ~FLAG_C) | (val & FLAG_C);
    val >>= 1;
    set_zn(val);
    return val;
}
static u8 op_rol(u8 val) {
    u8 c = p & FLAG_C;
    p = (p & ~FLAG_C) | ((val >> 7) & FLAG_C);
    val = (val << 1) | (c ? 1 : 0);
    set_zn(val);
    return val;
}
static u8 op_ror(u8 val) {
    u8 c = p & FLAG_C;
    p = (p & ~FLAG_C) | (val & FLAG_C);
    val = (val >> 1) | (c ? 0x80 : 0);
    set_zn(val);
    return val;
}
static u8 op_inc(u8 val) {
    val++;
    set_zn(val);
    return val;
}
static u8 op_dec(u8 val) {
    val--;
    set_zn(val);
    return val;
}

/* Subtracting is adding the value's complement. */
static void op_adc(u8 val) {
    u16 sum = (u16)a + val + (p & FLAG_C);
    p &= ~(FLAG_C | FLAG_V | FLAG_N | FLAG_Z);
    if (sum & 0x100) p |= FLAG_C;
    if (~(a ^ val) & (a ^ (u8)sum) & 0x80) p |= FLAG_V;
    a = (u8)sum;
    set_zn(a);
}
static void op_sbc(u8 val) { op_adc((u8)(val ^ 0xFF)); }
static void op_cmp(u8 reg, u8 val) {
    u16 d = (u16)reg - val;
    p = (p & ~FLAG_C) | (reg >= val ? FLAG_C : 0);
    set_zn((u8)d);
}
static void op_bit(u8 val) {
    p = (p & ~(FLAG_N | FLAG_V | FLAG_Z)) | (val & FLAG_N) | (val & FLAG_V ? FLAG_V : 0)
        | ((a & val) == 0 ? FLAG_Z : 0);
}

/* ------------------------------------------------------------------ */
/* APU                                                                */
/* ------------------------------------------------------------------ */
static void pulse_set_period(Pulse *q) { q->period = (u16)(((q->reg[3] & 0x07) << 8) | q->reg[2]); }
/* A length counter's halt flag and its reload take effect after the cycle's
 * sound clock, and the reload is lost if that clock found the counter
 * running. The writes wait here for the rest of their own cycle: nothing is
 * left between instructions. */
static u8 late_halt[4], late_len[4], late_was[4], late_halts, late_lens;
static u8 *const len_halts[4] = { &pulse1.halt, &pulse2.halt, &triangle.halt, &noise.halt };
static u8 *const len_counts[4] = { &pulse1.len, &pulse2.len, &triangle.len, &noise.len };
static void late_apply(void) {
    sound_changed = 1;
    for (u8 i = 0; i < 4; i++) {
        if (late_halts & (1u << i)) *len_halts[i] = late_halt[i];
        if ((late_lens & (1u << i)) && *len_counts[i] == late_was[i]) *len_counts[i] = late_len[i];
    }
    late_halts = late_lens = 0;
}
static void halt_write(u8 i, u8 on) {
    late_halt[i] = on;
    late_halts |= (u8)(1u << i);
}
static void len_write(u8 i, u8 val) {
    late_len[i] = length_table[(val >> 3) & 0x1F];
    late_was[i] = *len_counts[i];
    late_lens |= (u8)(1u << i);
}
/* Writes to a pulse channel: volume and duty, sweep, period, and the length
 * that starts a note. The MMC5's two pulses are the same but have no sweep, and
 * their length changes at once. */
static void pulse_write(Pulse *q, u8 idx, u8 val) {
    u8 mmc5 = q != &pulse1 && q != &pulse2;
    q->reg[idx & 3] = val;
    if (idx == 0) {
        q->duty = (val >> 6) & 3;
        if (mmc5)
            q->halt = (val >> 5) & 1;
        else
            halt_write(q == &pulse2, (val >> 5) & 1);
        q->const_vol = (val >> 4) & 1;
        q->vol = val & 0x0F;
    } else if (idx == 1) {
        q->sweep_reload = 1;
    } else if (idx == 2) {
        pulse_set_period(q);
    } else if (idx == 3) {
        pulse_set_period(q);
        if (q->enable) {
            if (mmc5)
                q->len = length_table[(val >> 3) & 0x1F];
            else
                len_write(q == &pulse2, val);
        }
        q->env_start = 1;
        q->seq = 0;
    }
}

/* The triangle's and the noise's registers, $4008-$400F. */
static void triangle_write(Triangle *q, u8 idx, u8 val) {
    q->reg[idx & 3] = val;
    if (idx == 0) {
        halt_write(2, (val >> 7) & 1);
        q->linear_reload = val & 0x7F;
    } else if (idx == 2) {
        q->period = (u16)(((q->reg[3] & 0x07) << 8) | q->reg[2]);
    } else if (idx == 3) {
        q->period = (u16)(((q->reg[3] & 0x07) << 8) | q->reg[2]);
        if (q->enable) len_write(2, val);
        q->linear_reload = q->reg[0] & 0x7F;
        q->linear_control = 1;
    }
}
static void noise_write(Noise *q, u8 idx, u8 val) {
    q->reg[idx & 3] = val;
    if (idx == 0) {
        halt_write(3, (val >> 5) & 1);
        q->const_vol = (val >> 4) & 1;
        q->vol = val & 0x0F;
    } else if (idx == 2) {
        q->mode = (val >> 7) & 1;
        q->period = noise_periods[pal][val & 0x0F];
    } else if (idx == 3) {
        if (q->enable) len_write(3, val);
        q->env_start = 1;
    }
}
/* Every quarter frame: the envelopes and the triangle's linear counter. */
static void apu_clock_quarter(void) {
    sound_changed = 1;
    Pulse *ps[2] = { &pulse1, &pulse2 };
    for (u8 i = 0; i < 2; i++) {
        Pulse *q = ps[i];
        if (q->env_start) {
            q->env_start = 0;
            q->env_vol = 15;
            q->env_div = q->vol + 1;
        } else if (--q->env_div == 0) {
            if (q->env_vol > 0)
                q->env_vol--;
            else if (q->halt)
                q->env_vol = 15;
            q->env_div = q->vol + 1;
        }
    }
    if (noise.env_start) {
        noise.env_start = 0;
        noise.env_vol = 15;
        noise.env_div = noise.vol + 1;
    } else if (--noise.env_div == 0) {
        if (noise.env_vol > 0)
            noise.env_vol--;
        else if (noise.halt)
            noise.env_vol = 15;
        noise.env_div = noise.vol + 1;
    }
    if (triangle.linear_control)
        triangle.linear_counter = triangle.linear_reload;
    else if (triangle.linear_counter > 0)
        triangle.linear_counter--;
    if (!triangle.halt) triangle.linear_control = 0;
}
/* The period a sweep is heading for. The first pulse subtracts one more. */
static s32 pulse_target(Pulse *q, u8 is_first) {
    u8 shift = q->reg[1] & 7;
    s32 change = q->period >> shift;
    return (q->reg[1] & 8) ? (s32)q->period - change - is_first : (s32)q->period + change;
}

/* Moves the pulse's pitch when the sweep's divider runs out. */
static void pulse_sweep(Pulse *q, u8 is_first) {
    u8 shift = q->reg[1] & 7;
    s32 target = pulse_target(q, is_first);
    if (!q->sweep_div && (q->reg[1] & 0x80) && shift && q->period >= 8 && target >= 0
        && target <= 0x7ff)
        q->period = (u16)target;
    if (!q->sweep_div || q->sweep_reload) {
        q->sweep_div = (q->reg[1] >> 4) & 7;
        q->sweep_reload = 0;
    } else
        q->sweep_div--;
}
/* Every half frame: the sweeps and the length counters. */
static void apu_clock_half(void) {
    sound_changed = 1;
    pulse_sweep(&pulse1, 1);
    pulse_sweep(&pulse2, 0);
    if (!pulse1.halt && pulse1.len > 0) pulse1.len--;
    if (!pulse2.halt && pulse2.len > 0) pulse2.len--;
    if (!triangle.halt && triangle.len > 0) triangle.len--;
    if (!noise.halt && noise.len > 0) noise.len--;
}
static void dmc_restart(void) {
    dmc_address = (u16)(0xc000u + ((u16)dmc_addr_reg << 6));
    dmc_remaining = (u16)(((u16)dmc_len_reg << 4) + 1);
}
/* A write to $4017 takes hold: the frame counter starts over. */
static void apu_frame_restart(void) {
    apu_frame_cycles = 0;
    apu_frame_mode = apu_frame_new_mode;
    if (apu_frame_mode) {
        apu_clock_quarter();
        apu_clock_half();
    }
}

/* Passes $4000-$4017 to the channel it belongs to. */
static void apu_write(u16 addr, u8 val) {
    if (addr <= 0x4003)
        pulse_write(&pulse1, (u8)(addr & 3), val);
    else if (addr <= 0x4007)
        pulse_write(&pulse2, (u8)(addr & 3), val);
    else if (addr <= 0x400B)
        triangle_write(&triangle, (u8)(addr & 3), val);
    else if (addr <= 0x400F)
        noise_write(&noise, (u8)(addr & 3), val);
    else if (addr == 0x4010) {
        dmc_control = val;
        if (!(val & 0x80)) dmc_irq = 0;
    } else if (addr == 0x4011)
        dmc_level = val & 0x7f;
    else if (addr == 0x4012)
        dmc_addr_reg = val;
    else if (addr == 0x4013)
        dmc_len_reg = val;
    else if (addr == 0x4015) {
        pulse1.enable = (val & 1) != 0;
        pulse2.enable = (val & 2) != 0;
        triangle.enable = (val & 4) != 0;
        noise.enable = (val & 8) != 0;
        dmc_enable = (val & 16) != 0;
        if (!dmc_enable) {
            dmc_remaining = 0;
            dmc_request = 0;
        } else if (!dmc_remaining) {
            dmc_restart();
            if (!dmc_buffer_full) {
                dmc_request = 1;
                dmc_delay = apu_half_cycle ? 4 : 3;
            }
        }
        dmc_irq = 0;
        if (!pulse1.enable) pulse1.len = 0;
        if (!pulse2.enable) pulse2.len = 0;
        if (!triangle.enable) triangle.len = 0;
        if (!noise.enable) noise.len = 0;
    } else if (addr == 0x4017) {
        /* the write before this one, due this cycle */
        if (apu_frame_reset_delay == 1) apu_frame_restart();
        apu_frame_new_mode = (val >> 7) & 1;
        apu_irq_inhibit = (val >> 6) & 1;
        if (apu_irq_inhibit) apu_frame_irq = 0;
        /* The frame-sequencer reset takes effect 3 or 4 CPU cycles later. */
        apu_frame_reset_delay = apu_half_cycle ? 5 : 4;
    }
    if (oc_left || !bus_active) late_apply(); /* no sound clock this cycle */
}
/* $4015: which channels still play, and both interrupts. Reading it clears the
 * frame interrupt. */
static u8 apu_read_status(void) {
    u8 r = cpu_data_bus & 0x20; /* nothing drives bit 5 */
    if (pulse1.len > 0) r |= 1;
    if (pulse2.len > 0) r |= 2;
    if (triangle.len > 0) r |= 4;
    if (noise.len > 0) r |= 8;
    if (dmc_remaining) r |= 16;
    if (dmc_irq) r |= 128;
    if (apu_frame_irq) r |= 64;
    apu_frame_irq = 0;
    return r;
}
/* A channel's level now, 0 to 15. A pulse is silent when its sweep would go out
 * of range. */
static s32 pulse_output(Pulse *q) {
    if (!q->enable || q->len == 0 || q->period < 8 || pulse_target(q, q == &pulse1) > 0x7ff)
        return 0;
    u8 vol = q->const_vol ? (q->reg[0] & 0x0F) : q->env_vol;
    return duty_table[q->duty][q->seq] ? vol : 0;
}
static s32 triangle_output(void) { return tri_seq[triangle.seq]; }
static s32 noise_output(void) {
    if (!noise.enable || noise.len == 0) return 0;
    u8 vol = noise.const_vol ? (noise.reg[0] & 0x0F) : noise.env_vol;
    return (noise.shift & 1) ? 0 : vol;
}
/* The VRC6's sound, once a CPU cycle. The sawtooth adds its rate at every
 * second step, 6 times, then starts again. */
static void vrc6_audio_tick(void) {
    if ((mapper_id != 24 && mapper_id != 26) || (vrc6_audio_control & 1)) return;
    for (u8 i = 0; i < 3; i++) {
        if (!(vrc6_sound[i][2] & 0x80)) continue;
        if (vrc6_timer[i]) {
            vrc6_timer[i]--;
            continue;
        }
        u16 period = (u16)(vrc6_sound[i][1] | ((vrc6_sound[i][2] & 15) << 8));
        if (vrc6_audio_control & 4)
            period >>= 8;
        else if (vrc6_audio_control & 2)
            period >>= 4;
        vrc6_timer[i] = period;
        sound_changed = 1;
        if (i < 2)
            vrc6_phase[i] = (vrc6_phase[i] + 1) & 15;
        else {
            if (++vrc6_phase[2] >= 14) {
                vrc6_phase[2] = 0;
                vrc6_saw_acc = 0;
            } else if (!(vrc6_phase[2] & 1))
                vrc6_saw_acc += vrc6_sound[2][0] & 63;
        }
    }
}

/* The VRC6's two pulses and its saw, added up. */
static s32 vrc6_audio_output(void) {
    if ((mapper_id != 24 && mapper_id != 26)) return 0;
    s32 value = 0;
    for (u8 i = 0; i < 2; i++)
        if (vrc6_sound[i][2] & 0x80) {
            u8 r = vrc6_sound[i][0];
            if ((r & 0x80) || vrc6_phase[i] <= ((r >> 4) & 7)) value += r & 15;
        }
    if (vrc6_sound[2][2] & 0x80) value += vrc6_saw_acc >> 3;
    return value;
}
/* The MMC5's sound: envelopes and lengths at a fixed 240 Hz, and the pulse
 * timers every other cycle. */
static void mmc5_audio_tick(void) {
    if (mapper_id != 5) return;
    if (++mmc5_audio_frame >= 7424) {
        mmc5_audio_frame = 0;
        sound_changed = 1;
        for (u8 i = 0; i < 2; i++) {
            Pulse *q = &mmc5_pulse[i];
            if (q->env_start) {
                q->env_start = 0;
                q->env_vol = 15;
                q->env_div = q->vol + 1;
            } else if (--q->env_div == 0) {
                if (q->env_vol)
                    q->env_vol--;
                else if (q->halt)
                    q->env_vol = 15;
                q->env_div = q->vol + 1;
            }
            if (!q->halt && q->len) q->len--;
        }
    }
    if (apu_half_cycle)
        for (u8 i = 0; i < 2; i++) {
            Pulse *q = &mmc5_pulse[i];
            if (q->timer)
                q->timer--;
            else {
                q->timer = q->period;
                q->seq = (q->seq + 1) & 7;
                sound_changed = 1;
            }
        }
}

/* The MMC5's two pulses, added up. */
static s32 mmc5_audio_output(void) {
    if (mapper_id != 5) return 0;
    s32 out = 0;
    for (u8 i = 0; i < 2; i++) {
        Pulse *q = &mmc5_pulse[i];
        if (q->enable && q->len && duty_table[q->duty][q->seq])
            out += q->const_vol ? q->vol : q->env_vol;
    }
    return out;
}
/* The MMC5's raw sample level. Writing 0 doesn't change it, but raises its
 * interrupt. */
static void mmc5_pcm_write(u8 value) {
    apu_catch_up();
    sound_changed = 1;
    if (value) {
        mmc5_pcm_level = value;
        mmc5_pcm_irq = 0;
    } else
        mmc5_pcm_irq = 1;
}
/* The Namco 163 plays one of its 1 to 8 wavetable channels every 15 cycles.
 * Their registers and waves share its 128 bytes of RAM: 18 bits of frequency,
 * 24 of phase, a length, the wave's place and a volume. */
static void n163_audio_tick(void) {
    if (mapper_id != 19 || (n163_prg[0] & 0x40)) {
        if (n163_audio_sample) sound_changed = 1;
        n163_audio_sample = 0;
        return;
    }
    if (++n163_audio_cycle < 15) return;
    n163_audio_cycle = 0;
    sound_changed = 1;
    u8 *w = N163_CHIP, channels = ((w[0x7f] >> 4) & 7) + 1;
    if (n163_audio_channel >= 8 || n163_audio_channel < 8 - channels) n163_audio_channel = 7;
    u8 base = 0x40 + 8 * n163_audio_channel;
    u32 phase = w[base + 1] | ((u32)w[base + 3] << 8) | ((u32)w[base + 5] << 16);
    u32 freq = w[base] | ((u32)w[base + 2] << 8) | ((u32)(w[base + 4] & 3) << 16);
    u32 length = 256 - (w[base + 4] & 0xfc);
    phase = (phase + freq) % (length << 16);
    w[base + 1] = (u8)phase;
    w[base + 3] = (u8)(phase >> 8);
    w[base + 5] = (u8)(phase >> 16);
    u8 addr = (u8)((phase >> 16) + w[base + 6]), sample = (w[addr >> 1] >> ((addr & 1) * 4)) & 15;
    n163_audio_sample = ((s32)sample - 8) * (w[base + 7] & 15);
    if (n163_audio_channel == 8 - channels)
        n163_audio_channel = 7;
    else
        n163_audio_channel--;
}
#include "vrc7_sound.h"
/* The VRC7's chip makes a sample every 36 CPU cycles. */
static void vrc7_audio_reset(void) {
    vrc7_sound_reset();
    vrc7_div = 0;
    vrc7_audio_sample = 0;
}

/* The VRC7 makes one sample every 36 CPU cycles. */
static void vrc7_audio_tick(void) {
    if (mapper_id != 85 || (vrc7_ctrl & 0x40)) return;
    if (++vrc7_div == 36) {
        vrc7_div = 0;
        vrc7_audio_sample = vrc7_sound_sample();
        sound_changed = 1;
    }
}
#include "sunsoft5b_sound.h"
#include "famicom_disk_sound.h"
/* Per-channel volume for audio filters (a host setting, not
   machine state). 1.0 = normal; at 1.0 every product is exact, so output is
   bit-identical to the unscaled mixer. Order: Pulse 1, Pulse 2, Triangle,
   Noise, DMC, Cartridge (expansion audio). */
#define NES_AUDIO_CHANNELS 6
static float chan_vol[NES_AUDIO_CHANNELS] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
/* The level of all channels together, in sample units, before any filter. */
static float sound_mix(void) {
    s32 p1 = pulse_output(&pulse1);
    s32 p2 = pulse_output(&pulse2);
    s32 t = triangle_output();
    s32 n = noise_output();
    /* The console's two DACs aren't linear: these are the formulas of the
       NESdev wiki's "APU Mixer" page. */
    float pulse_in = (float)p1 * chan_vol[0] + (float)p2 * chan_vol[1];
    float pulse = pulse_in > 0.0f ? 95.88f / (8128.0f / pulse_in + 100.0f) : 0.0f;
    float tnd_input = (float)t * chan_vol[2] / 8227.0f + (float)n * chan_vol[3] / 12241.0f
                      + (float)dmc_level * chan_vol[4] / 22638.0f;
    float tnd = tnd_input ? 159.79f / (1.0f / tnd_input + 100.0f) : 0.0f;
    /* MMC5 pulse pair is approximately equal in level to the internal pulse
       pair and inverted. Use the same nonlinear DAC curve for the pair;
       analog mixing and the PCM path remain approximate. */
    s32 m5 = mmc5_audio_output();
    float m5pulse = m5 ? 95.88f / (8128.0f / (float)m5 + 100.0f) : 0.0f;
    float ev = chan_vol[5];
    return (pulse + tnd + (float)vrc6_audio_output() * 0.0045f * ev
               + (float)n163_audio_sample * n163_level * ev
               + (mapper_id == 85 ? (float)vrc7_audio_sample * 0.000018f * ev : 0.0f) + s5b_out * ev
               + (mapper_id == 20 ? fds_level * ev : 0.0f)
               - m5pulse * ev - (mapper_id == 5 ? (float)mmc5_pcm_level * 0.0004f * ev : 0.0f))
        * 30000.0f;
}
/* A finished step: the average level over an eighth of a sample's time. A
 * high-pass takes the constant part off, as the console's does, and after
 * every eighth step the low-pass makes a sample of the last 160. */
static void sound_step(float level) {
    if (!sound_primed) {
        sound_primed = 1;
        sound_in = level;
    }
    sound_out = level - sound_in + sound_out * 0.9983961f; /* 0.98724 a sample: about 90 Hz */
    sound_in = level;
    sound_past[sound_at] = sound_out;
    sound_at = (u8)(sound_at + 1 == SOUND_TAPS ? 0 : sound_at + 1);
    if (++sound_phase < SOUND_STEPS) return;
    sound_phase = 0;
    if (apu_sample_idx >= AUDIO_SAMPLES) return;
    float sum = 0.0f;
    u32 old = sound_at, young = sound_at ? sound_at - 1u : SOUND_TAPS - 1u;
    for (u32 i = 0; i < SOUND_TAPS / 2; i++) {
        sum += sound_filter[i] * (sound_past[old] + sound_past[young]);
        old = old + 1 == SOUND_TAPS ? 0 : old + 1;
        young = young ? young - 1 : SOUND_TAPS - 1;
    }
    if (sum > 32767.0f) sum = 32767.0f;
    if (sum < -32768.0f) sum = -32768.0f;
    audio_buf[apu_sample_idx++] = (s16)(sum < 0.0f ? sum - 0.5f : sum + 0.5f);
}
/* Some CPU cycles at one level: each counts for its share of the step, or of
 * two where a step ends inside it. */
static void sound_run(u32 cycles) {
    const u32 clock = pal ? CPU_CLOCK_PAL : CPU_CLOCK_NTSC, rate = SAMPLE_RATE * SOUND_STEPS;
    if (sound_changed) {
        sound_changed = 0;
        sound_level = sound_mix();
    }
    while (cycles) {
        u32 at = (u32)apu_sample_acc * SOUND_STEPS, end = (sound_phase + 1u) * clock,
            left = at < end ? end - at : 0; /* what this step still takes */
        if (left > cycles * rate) {
            apu_sample_acc += (u64)cycles * SAMPLE_RATE;
            sound_sum += sound_level * (float)cycles;
            return;
        }
        u32 whole = left ? (left + rate - 1) / rate : 1; /* the step ends in the last of these */
        float over = (float)(at + whole * rate - end) / (float)rate;
        if (over > 1.0f) over = 1.0f; /* only after loading a state from before the steps */
        apu_sample_acc += (u64)whole * SAMPLE_RATE;
        if (sound_phase == SOUND_STEPS - 1) apu_sample_acc -= clock;
        sound_step(
            (sound_sum + sound_level * ((float)whole - over)) * ((float)rate / (float)clock));
        sound_sum = sound_level * over;
        cycles -= whole;
    }
}
/* The noise: a 15-bit register whose new bit comes from bits 0 and 1, or 0 and
 * 6 for the metallic mode. */
static void noise_shift(void) {
    u16 bit = (noise.shift & 1) ^ ((noise.shift >> (noise.mode ? 6 : 1)) & 1);
    noise.shift = (u16)(noise.shift >> 1 | bit << 14);
}
/* One CPU cycle of the sound chip: the frame counter, the sample channel's DMA,
 * every timer, then the mix. */
static void apu_tick(void) {
    const u16 *step = frame_steps[pal];
    {
        if (apu_frame_reset_delay && --apu_frame_reset_delay == 0) apu_frame_restart();
        apu_frame_cycles++;
        if (apu_frame_mode == 0) {
            if (apu_frame_cycles == step[0])
                apu_clock_quarter();
            else if (apu_frame_cycles == step[1]) {
                apu_clock_quarter();
                apu_clock_half();
            } else if (apu_frame_cycles == step[2])
                apu_clock_quarter();
            if (apu_frame_cycles >= step[3] - 1 && apu_frame_cycles <= step[3] + 1
                && !apu_irq_inhibit)
                apu_frame_irq = 1;
            if (apu_frame_cycles == step[3]) {
                apu_clock_quarter();
                apu_clock_half();
            }
            if (apu_frame_cycles > step[3]) apu_frame_cycles = 0;
        } else {
            if (apu_frame_cycles == step[0])
                apu_clock_quarter();
            else if (apu_frame_cycles == step[1]) {
                apu_clock_quarter();
                apu_clock_half();
            } else if (apu_frame_cycles == step[2])
                apu_clock_quarter();
            else if (apu_frame_cycles == step[4]) {
                apu_clock_quarter();
                apu_clock_half();
            } else if (apu_frame_cycles > step[4])
                apu_frame_cycles = 0;
        }
        /* After the frame counter's clock, this cycle's length writes take
         * hold. */
        if (late_halts | late_lens) late_apply();

        apu_half_cycle ^= 1;
        /* The pulse timers run at half the CPU's rate, the others at all of
         * it. */
        if (apu_half_cycle) {
            if (pulse1.timer > 0)
                pulse1.timer--;
            else {
                pulse1.timer = pulse1.period;
                pulse1.seq = (pulse1.seq + 1) & 7;
                sound_changed = 1;
            }
            if (pulse2.timer > 0)
                pulse2.timer--;
            else {
                pulse2.timer = pulse2.period;
                pulse2.seq = (pulse2.seq + 1) & 7;
                sound_changed = 1;
            }
        }
        if (triangle.timer > 0)
            triangle.timer--;
        else {
            triangle.timer = triangle.period;
            if (triangle.len && triangle.linear_counter) {
                triangle.seq = (triangle.seq + 1) & 31;
                sound_changed = 1;
            }
        }
        if (noise.timer > 0)
            noise.timer--;
        else {
            noise.timer = noise.period ? noise.period - 1 : 0;
            noise_shift();
            sound_changed = 1;
        }

        /* The sample channel: each bit moves the level by 2, and after eight
         * the next byte comes from the buffer, whose refill is asked for. */
        if (dmc_request && dmc_delay) dmc_delay--;
        if (dmc_timer)
            dmc_timer--;
        else {
            dmc_timer = dmc_periods[pal][dmc_control & 15] - 1;
            if (!dmc_silence) {
                sound_changed = 1;
                if (dmc_shift & 1) {
                    if (dmc_level <= 125) dmc_level += 2;
                } else {
                    if (dmc_level >= 2) dmc_level -= 2;
                }
            }
            dmc_shift >>= 1;
            if (--dmc_bits == 0) {
                dmc_bits = 8;
                if (dmc_buffer_full) {
                    dmc_shift = dmc_buffer;
                    dmc_buffer_full = 0;
                    dmc_silence = 0;
                    if (dmc_remaining && !dmc_request && !dmc_stage) {
                        dmc_request = 1;
                        dmc_delay = apu_half_cycle ? 1 : 0;
                    }
                } else
                    dmc_silence = 1;
            }
        }
        vrc6_audio_tick();
        mmc5_audio_tick();
        n163_audio_tick();
        vrc7_audio_tick();
        s5b_tick();
        if (mapper_id == 20) fds_sound_tick();
        sound_run(1);
    }
}

/* Most cycles only count the timers down. apu_plan finds how many of those
 * come before the next one that can be heard or that does more, and they are
 * owed, then paid all at once: before that cycle, and before anything looks
 * at the sound chip. A silent channel's timer may run out many times over
 * meanwhile. Nothing is owed between frames. Cartridge sound runs every
 * cycle, but for the MMC5's while it is silent. */
static u8 pulse_silent(Pulse *q) {
    return !(q->const_vol ? (q->reg[0] & 15) : q->env_vol) || !q->enable || !q->len || q->period < 8
           || pulse_target(q, q == &pulse1) > 0x7ff;
}
/* Runs a timer for n ticks and returns how often it ran out. */
static u32 timer_run(u16 *timer, u32 period, u32 n) {
    if (n <= *timer) {
        *timer = (u16)(*timer - n);
        return 0;
    }
    n -= *timer + 1u;
    *timer = (u16)(period - n % (period + 1));
    return 1 + n / (period + 1);
}
static u32 apu_quiet, apu_owed;
/* The cycles that can be owed from here: the nearest audible timer, or the
 * frame counter's next step. */
static u32 apu_plan(void) {
    const u16 *step = frame_steps[pal];
    u32 n, k, first = apu_half_cycle ? 1 : 0; /* the pulse timers count every other cycle */
    if ((mapper_id == 5
            && ((mmc5_pulse[0].enable && mmc5_pulse[0].len)
                || (mmc5_pulse[1].enable && mmc5_pulse[1].len)))
        || mapper_id == 19 || mapper_id == 20 || mapper_id == 24 || mapper_id == 26
        || mapper_id == 85 || s5b_on)
        return 0;
    if (apu_frame_reset_delay || (dmc_request && dmc_delay) || (late_halts | late_lens)) return 0;
    n = dmc_timer;
    if (!pulse_silent(&pulse1) && (k = first + 2u * pulse1.timer) < n) n = k;
    if (!pulse_silent(&pulse2) && (k = first + 2u * pulse2.timer) < n) n = k;
    if (triangle.len && triangle.linear_counter && triangle.timer < n) n = triangle.timer;
    if (noise.enable && noise.len && noise.timer < n) n = noise.timer;
    if (mapper_id == 5 && (k = 7423u - mmc5_audio_frame) < n) n = k;
    for (k = 0; k < 3 && apu_frame_cycles >= step[k]; k++);
    k = k < 3 ? step[k] : apu_frame_mode ? step[4] : step[3] - 1u;
    if (apu_frame_cycles + 1u >= k) return 0;
    k -= apu_frame_cycles + 1u;
    return k < n ? k : n;
}
/* Pays the owed cycles. */
static void apu_catch_up(void) {
    u32 n = apu_owed, halves = (n + (apu_half_cycle ? 0 : 1)) / 2;
    apu_quiet = 0;
    if (!n) return;
    apu_owed = 0;
    apu_frame_cycles = (u16)(apu_frame_cycles + n);
    apu_half_cycle ^= n & 1;
    dmc_timer = (u16)(dmc_timer - n);
    pulse1.seq = (pulse1.seq + timer_run(&pulse1.timer, pulse1.period, halves)) & 7;
    pulse2.seq = (pulse2.seq + timer_run(&pulse2.timer, pulse2.period, halves)) & 7;
    timer_run(&triangle.timer, triangle.period, n);
    for (u32 k = timer_run(&noise.timer, noise.period ? noise.period - 1u : 0, n); k; k--)
        noise_shift();
    if (mapper_id == 5) {
        mmc5_audio_frame = (u16)(mmc5_audio_frame + n);
        for (u32 i = 0; i < 2; i++)
            mmc5_pulse[i].seq = (mmc5_pulse[i].seq
                                 + timer_run(&mmc5_pulse[i].timer, mmc5_pulse[i].period, halves))
                                & 7;
    }
    sound_run(n);
}

/* One CPU cycle of sound. In the quiet ones, where nothing happens, only a
 * count is kept. */
static void apu_clock(void) {
    if (apu_quiet) {
        apu_quiet--;
        apu_owed++;
        return;
    }
    apu_catch_up();
    apu_tick();
    apu_quiet = apu_plan();
}

/* ------------------------------------------------------------------ */
/* PPU VRAM                                                           */
/* ------------------------------------------------------------------ */
/* Which of the 2 KiB (4 with four screens) of nametable memory an address
 * reaches, by the board's mirroring. TxSROM and the 158 board take it from a
 * CHR bank's top bit. */
static u16 mirror_vram(u16 addr) {
    u16 a = addr & 0x0FFF;
    if (mmc3_variant == 118) {
        /* TxSROM: CIRAM A10 is bit 7 of the CHR register that would map
           the same 1K slot of pattern table $0000. */
        u8 q = (u8)((a >> 10) ^ ((mmc3_select & 0x80) ? 4 : 0));
        u8 r = q < 2 ? mmc3_regs[0] : q < 4 ? mmc3_regs[1] : mmc3_regs[q - 2];
        return (u16)((r & 0x80) ? 0x400 : 0) | (a & 0x3ff);
    }
    if (mapper_id == 64 && rambo_tls) {
        u8 q = (u8)((a >> 10) ^ ((mmc3_select & 0x80) ? 4 : 0)), r;
        if (q >= 4)
            r = rambo_regs[q - 2];
        else if (mmc3_select & 0x20)
            r = rambo_regs[q == 0 ? 0 : q == 1 ? 8 : q == 2 ? 1 : 9];
        else
            r = rambo_regs[q >> 1];
        return (u16)((r & 0x80) ? 0x400 : 0) | (a & 0x3ff);
    }
    if (board_sub == 95) /* Namco 3425: bit 5 of the 2 KiB CHR banks */
        return (u16)((mmc3_regs[(a >> 11) & 1] & 0x20) << 5) | (a & 0x3ff);
    if (mirror_mode == 4) return a;
    if (mirror_mode == 2) return a & 0x3ff;
    if (mirror_mode == 3) return (a & 0x3ff) | 0x400;
    if (mirror_mode == 1) return a & 0x7ff;
    return (a & 0x3ff) | ((a >> 1) & 0x400);
}
/* Palette entries 0, 4, 8 and 12 of the sprites are those of the background. */
static u8 palette_fix(u8 idx) {
    if ((idx & 0x10) && ((idx & 0x03) == 0)) idx &= ~0x10;
    return idx & 0x1F;
}
static u8 ppu_palette_read(u8 idx) { return palette_ram[palette_fix(idx)]; }
static void ppu_palette_write(u8 idx, u8 val) {
    u8 fixed = palette_fix(idx);
    palette_ram[fixed] = val;
    /* The four sprite backdrop entries mirror the BG backdrop entries. */
    if ((idx & 0x03) == 0) palette_ram[fixed | 0x10] = val;
}
/* The PPU's address space: patterns, nametables, palette. The N163, MMC5 and
 * Sunsoft-4 have nametables of their own. */
static u8 ppu_vram_read(u16 addr) {
    addr &= 0x3FFF;
    if (addr < 0x2000) return chr_read(addr);
    if (addr < 0x3F00) {
        if (mapper_id == 19) {
            u16 x = (addr - 0x2000) & 0xfff;
            u8 bank = n163_banks[8 + (x >> 10)];
            return bank >= 0xe0 ? vram[((bank & 1) << 10) | (x & 0x3ff)]
                : chr_rom[((u32)bank % (chr_banks * 8)) * 1024 + (x & 0x3ff)];
        }
        if (mapper_id == 5) {
            u16 x = (addr - 0x2000) & 0xfff;
            u8 m = (mmc5_nt >> ((x >> 10) * 2)) & 3;
            if (m < 2) return vram[(m << 10) | (x & 0x3ff)];
            if (m == 2) return mmc5_exmode < 2 ? mmc5_exram[x & 0x3ff] : 0;
            return (x & 0x3ff) < 0x3c0 ? mmc5_fill : (u8)(mmc5_fillattr * 0x55);
        }
        if (mapper_id == 68 && (s4_ctrl & 0x10)) /* ROM nametables: D7 of the bank is always 1 */
            return chr_rom[((u32)(s4_nt[(mirror_vram(addr) >> 10) & 1] | 0x80) % (chr_banks * 8))
                    * 1024
                + (addr & 0x3ff)];
        return vram[mirror_vram(addr)];
    }
    return ppu_palette_read((u8)(addr & 0x1F));
}
static void ppu_vram_write(u16 addr, u8 val) {
    addr &= 0x3FFF;
    if (addr < 0x2000) {
        if (mapper_id == 19) {
            u8 bank = n163_banks[addr >> 10];
            u8 disable = (n163_prg[1] >> ((addr & 0x1000) ? 7 : 6)) & 1;
            if (bank >= 0xe0 && !disable) vram[((bank & 1) << 10) | (addr & 0x3ff)] = val;
        } else if (is_chr_ram) {
            u32 o = chr_offset(addr);
            if (!chr_off && !(mapper_id == 168 && rc168_protect && o >= 0x8000)
                && !(mapper_id == 446 && (outer_regs[5] & 4)))
                chr_mem[o] = val;
        } else if (mmc3_variant == 119 || mapper_id == 253) {
            u32 o = chr_offset(addr);
            if (o & 0x80000000u) chr_ram[o & 0x1fff] = val;
        }
    } else if (addr < 0x3F00) {
        if (mapper_id == 19) {
            u16 x = (addr - 0x2000) & 0xfff;
            u8 bank = n163_banks[8 + (x >> 10)];
            if (bank >= 0xe0) vram[((bank & 1) << 10) | (x & 0x3ff)] = val;
        } else if (mapper_id == 5) {
            u16 x = (addr - 0x2000) & 0xfff;
            u8 m = (mmc5_nt >> ((x >> 10) * 2)) & 3;
            if (m < 2)
                vram[(m << 10) | (x & 0x3ff)] = val;
            else if (m == 2 && mmc5_exmode < 2)
                mmc5_exram[x & 0x3ff] = val;
        } else if (mapper_id == 68 && (s4_ctrl & 0x10))
            ;
        else
            vram[mirror_vram(addr)] = val;
    } else
        ppu_palette_write((u8)(addr & 0x1F), val);
}

/* ------------------------------------------------------------------ */
/* PPU registers                                                      */
/* ------------------------------------------------------------------ */
/* What the PPU's data lines last held, each bit fading after about 0.6
 * seconds. */
static void ppu_latch_decay(void) {
    for (u8 i = 0; i < 8; i++)
        if ((ppu_io_latch & (1u << i)) && ppu_total_dots >= ppu_io_expiry[i])
            ppu_io_latch &= (u8) ~(1u << i);
}
static void ppu_latch_refresh(u8 value, u8 mask) {
    ppu_io_latch = (u8)((ppu_io_latch & ~mask) | (value & mask));
    for (u8 i = 0; i < 8; i++)
        if (mask & (1u << i)) ppu_io_expiry[i] = ppu_total_dots + PPU_IO_DECAY_DOTS;
}
static void mmc3_manual_addr(u16 addr);
static void mmc1_ppu_addr(u16 addr) {
    if (mapper_id == 1) mmc1_a12 = (addr & 0x1000) != 0;
}
/* The PPU's A12 at the last dot: while drawing it follows the fetches, of
   background tiles and, at the end of a line, of the next line's sprites;
   otherwise it stays as the last register access left it. */
static u8 mmc1_a12_now(void) {
    s32 line = scanline, dot = ppu_cycle - 1;
    if (dot < 0) {
        dot = 340;
        line = line ? line - 1 : pre_line;
    }
    if (!(ppumask & 0x18) || (line >= 240 && line != pre_line)) return mmc1_a12;
    if (dot < 1 || dot > 336 || ((dot - 1) & 7) < 4) return 0;
    if (dot <= 256 || dot > 320) return bg_pattern_base_hi;
    if (!sprite_size_16) return spr_pattern_base_hi;
    u16 target = line == pre_line ? 0 : (u16)line + 1;
    u8 wanted = (u8)((dot - 257) >> 3), found = 0;
    for (u8 i = 0; i < 64; i++)
        if (target > oam[i * 4] && target <= (u16)oam[i * 4] + 16 && found++ == wanted)
            return oam[i * 4 + 1] & 1;
    return 1;
}
/* In 8K CHR mode, output lines always come from CHR0. In 4K mode,
   PPU A12 chooses between the two CHR registers. */
static u8 mmc1_chr_lines(void) {
    return ((mmc1_control & 0x10) && mmc1_a12_now()) ? mmc1_chr1 : mmc1_chr0;
}
/* SNROM takes its RAM's enable from a CHR line it has no other use for; SOROM
 * and SXROM take the RAM bank from them. */
static u8 mmc1_ram_disabled(void) {
    return (mmc1_prg & 0x10)
           || (!mmc1_ram_mode && is_chr_ram && prg_banks <= 16 && (mmc1_chr_lines() & 0x10));
}
static u32 mmc1_ram_offset(u16 addr) {
    u8 lines = mmc1_chr_lines();
    /* SOROM D3 -> bank; SXROM D3 -> A14, D2 -> A13. */
    u8 bank = mmc1_ram_mode == 1 ? ((lines >> 3) & 1) : ((lines >> 2) & 3);
    return ((u32)bank << 13) | (addr & 0x1fff);
}
static void increment_y(void);
static u8 ppu_drawing(void) { return (ppumask & 0x18) && (scanline < 240 || scanline == pre_line); }
/* What $2004 shows while the picture is drawn: the sprite search's own
 * reads, then the line's sprites as they are fetched. */
static u8 oam_drawing_read(void) {
    u8 found = 0, height = sprite_size_16 ? 16 : 8, slot, byte;
    if (scanline == pre_line && ppu_cycle < 257) return oam[oam_addr];
    if (ppu_cycle >= 1 && ppu_cycle <= 64) return 0xff;
    if (ppu_cycle >= 65 && ppu_cycle <= 256) return eval_data;
    slot = (ppu_cycle >= 257 && ppu_cycle <= 320) ? (u8)((ppu_cycle - 257) >> 3) : 0;
    byte = (ppu_cycle >= 257 && ppu_cycle <= 320) ? (u8)((ppu_cycle - 257) & 7) : 0;
    if (byte > 3) byte = 3;
    if (scanline < 240)
        for (u8 i = 0; i < 64; i++)
            if (scanline >= oam[i * 4] && scanline < oam[i * 4] + height && found++ == slot)
                return oam[i * 4 + byte];
    return 0xff;
}
/* A $2007 access while drawing moves the address the way the drawing does. */
static void ppu_data_step(void) {
    if (!ppu_drawing()) {
        v = (u16)(v + vram_increment);
        return;
    }
    if ((v & 0x1f) == 0x1f)
        v = (u16)((v & ~0x1f) ^ 0x0400);
    else
        v++;
    increment_y();
}
static void sprite_search(void);
/* A CPU read of $2000-$2007. Reading $2002 as V-Blank starts hides that
 * V-Blank. */
static u8 ppu_read_register(u8 reg) {
    ppu_latch_decay();
    if (reg == 2 || reg == 4) sprite_search();
    ppu_next = 0;
    switch (reg) {
        case 2: {
            if (scanline == 241 && ppu_cycle == 1) suppress_vblank = 1;
            u8 r = (vblank_flag ? 0x80 : 0) | (sprite0_hit ? 0x40 : 0)
                | (sprite_overflow ? 0x20 : 0) | (ppu_io_latch & 0x1f);
            vblank_flag = 0;
            write_latch = 0;
            ppu_latch_refresh(r, 0xe0);
            return r;
        }
        case 4: {
            u8 value = ppu_drawing() ? oam_drawing_read() : oam[oam_addr];
            if (!ppu_drawing() && (oam_addr & 3) == 2) value &= (u8)~0x1c;
            ppu_latch_refresh(value, 0xff);
            return value;
        }
        case 7: {
            u8 ret;
            u8 palette_read = (v & 0x3fff) >= 0x3f00;
            if (!palette_read) {
                ret = ppu_data_buf;
                ppu_data_buf_pending = ppu_vram_read(v);
                ppu_data_buf_delay = 4;
            } else {
                ret = (ppu_vram_read(v) & ((ppumask & 1) ? 0x30 : 0x3f)) | (ppu_io_latch & 0xc0);
                ppu_data_buf_pending = ppu_vram_read(v - 0x1000);
                ppu_data_buf_delay = 4;
            }
            if (chr_off && mapper_id == 185 && !board_sub) chr_off--;
            ppu_data_step();
            mmc3_manual_addr(v);
            mmc1_ppu_addr(v);
            ppu_latch_refresh(ret, palette_read ? 0x3f : 0xff);
            return ret;
        }
        default: return ppu_io_latch;
    }
}
/* The PPU's address line A12 as MMC3 sees it. Its rise clocks the scanline
   counter, once it has been low for three CPU cycles. */
static void mmc3_manual_addr(u16 addr) {
    if (mapper_id == 64) {
        mmc3_a12 = (addr & 0x1000) != 0;
        return;
    }
    if (mapper_id != 4) return;
    u8 high = (addr & 0x1000) != 0;
    if (mmc3_variant == 3) {
        /* MC-ACC: no A12 filter; a divide-by-8 prescaler on falling edges
           clocks the counter on the first of every eight. */
        if (!high && mmc3_a12 && ++mmc3_acc_prescaler == 1) {
            if (!mmc3_counter || mmc3_reload) {
                mmc3_counter = mmc3_latch;
                mmc3_reload = 0;
            } else
                mmc3_counter--;
            if (!mmc3_counter && mmc3_enabled) mapper_irq = 1;
        }
        if (mmc3_acc_prescaler == 8) mmc3_acc_prescaler = 0;
        mmc3_a12 = high;
        return;
    }
    if (high && !mmc3_a12 && mmc3_low_m2 >= 3) {
        u8 was = mmc3_counter, forced = mmc3_reload;
        if (!mmc3_counter || mmc3_reload) {
            mmc3_counter = mmc3_latch;
            mmc3_reload = 0;
        } else
            mmc3_counter--;
        /* MMC3A (SL-5020B, SMD133) and MMC6: a counter reloaded with 0 by
         * itself doesn't fire. */
        if (!mmc3_counter && mmc3_enabled
            && ((mmc3_variant != 12 && mmc3_variant != 268 && !mmc6_mode) || was || forced))
            mapper_irq = 1;
    }
    mmc3_a12 = high;
    if (high) mmc3_low_m2 = 0;
}
/* RAMBO-1's counter; its interrupt comes a few cycles after it reaches 0. */
static void rambo_irq_clock(void) {
    if (mmc3_reload) {
        mmc3_counter = mmc3_latch ? (mmc3_latch | 1) : 0;
        mmc3_reload = 0;
    } else if (!mmc3_counter)
        mmc3_counter = mmc3_latch;
    else
        mmc3_counter--;
    if (!mmc3_counter && mmc3_enabled) rambo_delay = 4;
}
/* Once a CPU cycle, for the boards whose counters need it: VRC7, N163, MMC3's
 * filter and RAMBO-1. */
static void mmc3_m2_fall(void) {
    if (mapper_id == 85 && (vrc7_irq_control & 2)) {
        u8 clock = (vrc7_irq_control & 4) != 0;
        if (!clock) {
            vrc7_irq_prescaler -= 3;
            if (vrc7_irq_prescaler <= 0) {
                vrc7_irq_prescaler += 341;
                clock = 1;
            }
        }
        if (clock) {
            if (vrc7_irq_counter == 255) {
                vrc7_irq_counter = vrc7_irq_latch;
                mapper_irq = 1;
            } else
                vrc7_irq_counter++;
        }
    }
    if (mapper_id == 19 && n163_irq_enable && n163_irq_counter < 0x7fff) {
        if (++n163_irq_counter == 0x7fff) mapper_irq = 1;
    }
    if (mapper_id == 4 && !mmc3_a12 && mmc3_low_m2 < 3)
        mmc3_low_m2++;
    else if (mapper_id == 64) {
        if (rambo_delay && !--rambo_delay && mmc3_enabled) mapper_irq = 1;
        if (rambo_mode) {
            if (++rambo_prescaler == 4) {
                rambo_prescaler = 0;
                rambo_irq_clock();
            }
        } else if (!mmc3_a12) {
            if (rambo_low < 16) rambo_low++;
        } else {
            if (rambo_low >= 16) rambo_irq_clock();
            rambo_low = 0;
        }
    }
}
/* A CPU write to $2000-$2007. What changes the picture first draws the line up
 * to here (raster_flush_prefix). */
static void ppu_write_register(u8 reg, u8 val) {
    ppu_latch_decay();
    ppu_latch_refresh(val, 0xff);
    sprite_search();
    ppu_next = 0;
    if (reg == 0)
        ppu_ctrl_writes++;
    else if (reg == 5)
        ppu_scroll_writes++;
    else if (reg == 6)
        ppu_addr_writes++;
    else if (reg == 7)
        ppu_data_writes++;
    switch (reg) {
        case 0: {
            if (val != ppuctrl) raster_flush_prefix();
            ppuctrl = val;
            t = (u16)((t & 0x73FF) | ((val & 3) << 10));
            vram_increment = (val & 4) ? 32 : 1;
            spr_pattern_base_hi = (val & 8) ? 1 : 0;
            bg_pattern_base_hi = (val & 16) ? 1 : 0;
            sprite_size_16 = (val & 32) ? 1 : 0;
            /* MMC5 8x8 mode uses set A and resets the last-set latch. */
            if (mapper_id == 5 && !sprite_size_16) mmc5_lastchr = 0;
            break;
        }
        case 1:
            if (val != ppumask) raster_flush_prefix();
            /* Outside rendering the PPU exposes v on its address bus. */
            if ((ppumask & 0x18) && !(val & 0x18)) mmc3_manual_addr(v);
            mmc1_ppu_addr(v);
            ppumask = val;
            break;
        case 3: oam_addr = val; break;
        case 4:
            /* While drawing, a write is lost and only moves the address. */
            if (ppu_drawing())
                oam_addr = (u8)(oam_addr + 4);
            else
                oam[oam_addr++] = val;
            break;
        case 5:
            if (!write_latch) {
                if (fine_x != (val & 7)) raster_flush_prefix();
                fine_x = val & 7;
                t = (u16)((t & ~0x001F) | (val >> 3));
                write_latch = 1;
            } else {
                t = (u16)((t & ~0x73E0) | ((val & 7) << 12) | ((val >> 3) << 5));
                write_latch = 0;
            }
            break;
        case 6:
            if (!write_latch) {
                t = (u16)((t & 0x00FF) | ((val & 0x3F) << 8));
                write_latch = 1;
            } else {
                t = (u16)((t & 0x7F00) | val);
                if (scanline >= 0 && scanline < 240 && ppu_cycle >= 1 && ppu_cycle <= 256
                    && (ppumask & 0x18)) {
                    raster_flush_prefix();
                    raster_origin_x = (u16)(ppu_cycle - 1);
                    scanline_start_v = t;
                }
                v = t;
                mmc3_manual_addr(v);
                mmc1_ppu_addr(v);
                write_latch = 0;
            }
            break;
        case 7:
            ppu_vram_write(v, val);
            ppu_data_step();
            mmc3_manual_addr(v);
            mmc1_ppu_addr(v);
            break;
        default: break;
    }
}

/* ------------------------------------------------------------------ */
/* PPU rendering                                                      */
/* ------------------------------------------------------------------ */
/* One line down. The coarse and fine Y in the address are one line number, 0
 * to 255. After 239, the picture's last, comes the other nametable; numbers
 * from 240 up lie in the attribute table and only wrap. */
static void increment_y(void) {
    u32 line = ((v >> 2 & 0xF8) | (v >> 12 & 7)) + 1;
    if (line == SCREEN_H) {
        line = 0;
        v ^= 0x0800;
    }
    v = (u16)((v & 0x8C1F) | (line & 0xF8) << 2 | (line & 7) << 12);
}
/* The SMD133 (268): its registers replace address lines of the MMC3's banks,
 * for 8 KiB of PRG and 1 KiB of CHR. $6000: bits 0-2 PRG A17-A19, bit 3 CHR
 * A17, bits 4-5 PRG A23-A24 and, with CHR ROM, CHR A18-A19; bit 6 takes PRG
 * A17 from here and bit 7 CHR A17. $6001: bits 2-4 PRG A21, A22 and A20; bit 7
 * takes PRG A18 from here, and bits 5 and 6 leave A20 and A19 to the MMC3.
 * $6003 bit 4 leaves the smaller banks to the registers too: $6002 for CHR,
 * $6003 bits 1-3 for PRG A14-A16, 32 KiB at once with $6001 bit 1. */
static u32 m268_chr(u32 bank, u32 slot) {
    u8 low = outer_regs[2] & 15 & ~((outer_regs[2] >> 3) & 14);
    if (outer_regs[3] & 0x10) bank = (bank & 0x80) | (u32)low << 3 | slot;
    if (outer_regs[0] & 0x80) bank = (bank & 0x7f) | (u32)(outer_regs[0] & 8) << 4;
    return bank | (is_chr_ram ? 0 : (u32)(outer_regs[0] & 0x30) << 4);
}
static u32 m268_prg(u32 bank, u32 slot) {
    u8 r0 = outer_regs[0], r1 = outer_regs[1];
    u32 mmc3 = 0x0f | (r0 & 0x40 ? 0 : 0x10) | (r1 & 0x80 ? 0 : 0x20) | (r1 & 0x40)
        | (u32)(r1 & 0x20) << 2;
    u32 own = (u32)(r0 & 7) << 4 | (u32)(r1 & 0x10) << 3 | (u32)(r1 & 4) << 6
        | (u32)(r1 & 8) << 6 | (u32)(r0 & 0x30) << 6;
    if (outer_regs[3] & 0x10) {
        u32 small = outer_regs[3] & 14;
        small = r1 & 2 ? (small & 12) | slot : small | (slot & 1);
        bank = (bank & ~15u) | small;
    }
    return (bank & mmc3) | (own & ~mmc3);
}
/* Whether 446 is set to copy the H3001. Until then it is a UNROM, for the
 * program that starts the game. */
static u8 m446_h3001(void) { return (outer_regs[0] & 31) == 1; }

/* Where a pattern-table address is in the CHR chip, each board with its own
 * banks. Bit 31 set means the CHR RAM that some boards have beside the ROM. */
static u32 chr_offset(u16 addr) {
    u32 bank = 0, slot = (addr & 0x1fff) >> 10;
    if (mapper_id == 1) { /* MMC1 */
        u32 b4 = (mmc1_control & 0x10) ? ((addr & 0x1000) ? mmc1_chr1 : mmc1_chr0)
            : ((mmc1_chr0 & 0x1e) + ((addr >> 12) & 1));
        bank = b4 * 4 + (slot & 3);
    } else if (mapper_id == 4) { /* MMC3 and its kin */
        u8 q = (u8)(slot ^ ((mmc3_select & 0x80) ? 4 : 0));
        if (q < 2)
            bank = (mmc3_regs[0] & 0xfe) + q;
        else if (q < 4)
            bank = (mmc3_regs[1] & 0xfe) + (q & 1);
        else
            bank = mmc3_regs[q - 2];
        if (mmc3_variant == 119) {
            /* TQROM: bit 6 selects the 8 KiB CHR RAM instead of CHR ROM. */
            if (bank & 0x40) return 0x80000000u | ((bank & 7) * 1024 + (addr & 0x3ff));
            bank &= 0x3f;
        } else if (mmc3_variant == 47)
            bank = (bank & 127) | ((u32)m47_block << 7);
        else if (mmc3_variant == 37)
            bank = (bank & 127) | ((u32)(m47_block >> 2) << 7);
        else if (mmc3_variant == 12)
            bank |= (u32)((m12_outer >> ((addr & 0x1000) ? 4 : 0)) & 1) << 8;
        else if (mmc3_variant == 115)
            bank |= (u32)(outer_regs[1] & 1) << 8;
        else if (mmc3_variant == 268)
            bank = m268_chr(bank, slot);
    } else if (mapper_id == 446) {
        static const u8 inner[4] = { 0xff, 0xff, 0x7f, 0x1f };
        bank = m446_h3001() ? vrc4_chr[slot] : slot;
        bank = (bank & inner[(outer_regs[4] >> 4) & 3]) | (u32)(outer_regs[6] & 31) << 3;
    } else if (mapper_id == 529 || mapper_id == 23 || mapper_id == 25) { /* T-230, VRC2, VRC4 */
        bank = vrc4_chr[slot];
    } else if (mapper_id == 18 || mapper_id == 210) { /* Jaleco SS88006, Namco 175 and 340 */
        bank = ss_chr[slot];
    } else if (mapper_id == 68 || mapper_id == 67) { /* Sunsoft-4 and 3 */
        bank = (u32)s4_chr[slot >> 1] * 2 + (slot & 1);
    } else if (mapper_id == 156) { /* Daou */
        bank = m156_chr[slot];
    } else if (mapper_id == 173) { /* Idea-Tek */
        bank = (u32)((m173_out & 1) | ((~m173_inv & 1) << 1)) * 8 + slot;
    } else if (mapper_id == 253) { /* Waixing */
        u8 lo = (u8)vrc4_chr[slot];
        if ((lo == 4 || lo == 5) && !m253_vlock)
            return 0x80000000u | ((u32)(lo & 1) * 1024 + (addr & 0x3ff));
        bank = vrc4_chr[slot];
    } else if (mapper_id == 46) { /* Rumble Station */
        bank = (((u32)(m46_regs[0] >> 4) << 3) | ((m46_regs[1] >> 4) & 7u)) * 8 + slot;
    } else if (mapper_id == 41) { /* Caltron 6-in-1 */
        bank = ((u32)((m41_outer >> 3) & 3) * 4 + (chr_bank & 3)) * 8 + slot;
    } else if (mapper_id == 13) { /* CPROM */
        /* CPROM: $0000 is fixed to the first 4 KiB of CHR RAM, $1000
         * switchable. */
        bank = slot < 4 ? slot : (u32)(chr_bank & 3) * 4 + (slot & 3);
    } else if (mapper_id == 85) { /* VRC7 */
        bank = vrc7_chr[slot];
    } else if (mapper_id == 19) { /* Namco 163 */
        bank = n163_banks[slot];
    } else if (mapper_id == 64) { /* RAMBO-1 */
        u8 q = (u8)(slot ^ ((mmc3_select & 0x80) ? 4 : 0));
        if (q >= 4)
            bank = rambo_regs[q - 2];
        else if (mmc3_select & 0x20)
            bank = rambo_regs[q == 0 ? 0 : q == 1 ? 8 : q == 2 ? 1 : 9];
        else
            bank = (rambo_regs[q >> 1] & 0xfe) + (q & 1);
    } else if (mapper_id == 76) { /* NAMCOT-3446 */
        bank = (u32)(mmc3_regs[2 + (slot >> 1)] & 0x3f) * 2 + (slot & 1);
    } else if (mapper_id == 16) { /* Bandai FCG */
        bank = fcg_board == 153 ? slot : fcg_chr[slot];
    } else if (mapper_id == 206) { /* Namco 108 */
        if (slot < 4)
            bank = (mmc3_regs[slot >> 1] & 0x3e) + (slot & 1);
        else
            bank = mmc3_regs[slot - 2] & 0x3f;
    } else if (mapper_id == 168) { /* Racermate */
        bank = slot < 4 ? slot : (u32)(chr_bank & 15) * 4 + (slot & 3);
    } else if ((mapper_id == 34 && mapper34_nina) || mapper_id == 75 || mapper_id == 184) {
        /* NINA-001, VRC1, Sunsoft-1: two 4 KiB banks */
        bank = (u32)(mmc3_regs[slot >> 2] & 31) * 4 + (slot & 3);
    } else if (mapper_id == 9 || mapper_id == 10) { /* MMC2, MMC4 */
        u8 half = (addr >> 12) & 1;
        bank = (u32)mmc2_chr[half * 2 + mmc2_latch[half]] * 4 + (slot & 3);
    } else if (mapper_id == 5) { /* MMC5 */
        u8 use_b = sprite_size_16
            && (mmc5_chr_context == 1 || (mmc5_chr_context == 0 && mmc5_lastchr));
        u8 span = 1u << (3 - (mmc5_chr_mode & 3));
        u8 i = (slot & ~(span - 1)) + (span - 1);
        if (use_b) i = 8 + (i & 3);
        bank = (mmc5_chr[i] & ~(span - 1)) + (slot & (span - 1));
    } else if ((mapper_id == 24 || mapper_id == 26)) /* VRC6 */
        bank = vrc6_chr[slot];
    else if (mapper_id == 69) /* Sunsoft FME-7, 5B */
        bank = fme_regs[slot];
    else
        bank = (u32)chr_bank * 8 + slot;
    u32 total = is_chr_ram ? chr_ram_1k : chr_banks * 8;
    return (bank % total) * 1024 + (addr & 0x3ff);
}
/* A pattern byte for the PPU. MMC2 and MMC4 watch these reads. */
static u8 chr_read(u16 addr) {
    if (mapper_id == 19) {
        u8 bank = n163_banks[(addr & 0x1fff) >> 10],
           disable = (n163_prg[1] >> ((addr & 0x1000) ? 7 : 6)) & 1;
        if (bank >= 0xe0 && !disable) return vram[((bank & 1) << 10) | (addr & 0x3ff)];
    }
    if (chr_off) return (u8)addr; /* nothing answers: the address's low byte stays on the lines */
    u32 o = chr_offset(addr);
    u8 result = is_chr_ram ? chr_mem[o] : (o & 0x80000000u) ? chr_ram[o & 0x1fff] : chr_rom[o];
    /* protected battery RAM: open bus */
    if (mapper_id == 168 && rc168_protect && o >= 0x8000) result = 0;
    /* Latch changes after the triggering byte, affecting subsequent reads. */
    if (mapper_id == 9 || mapper_id == 10) {
        u16 a = addr & 0x1fff, key = a & 0x1ff8;
        if ((mapper_id == 10 || a == 0x0fd8 || a == 0x0fe8) && (key == 0x0fd8 || key == 0x0fe8))
            mmc2_latch[0] = (key == 0x0fe8);
        if (key == 0x1fd8 || key == 0x1fe8) mmc2_latch[1] = (key == 0x1fe8);
    }
    return result;
}

/* The color as it is with the tint bits of $2001. The tables hold what the
   console's video signal gives for each. Drawn by the line, not by the dot. */
static u32 fb_color(u8 idx) {
    u32 tint = ppumask >> 5;
    if (pal)
        tint = (tint & 4) | (tint & 1) << 1
               | (tint & 2) >> 1; /* the PAL PPU has red and green the other way round */
    return nes_palette[pal ? 1 : 0][tint << 6 | (idx & 0x3f)];
}

/* Where a row of a sprite is in the pattern tables. */
static u16 sprite_pattern(u8 tile, u8 attr, u8 row) {
    u16 base = spr_pattern_base_hi ? 0x1000 : 0;
    if (attr & 0x80) row = (sprite_size_16 ? 15 : 7) - row;
    if (sprite_size_16) {
        base = (tile & 1) ? 0x1000 : 0;
        tile &= 0xfe;
        if (row >= 8) {
            tile++;
            row -= 8;
        }
    }
    return (u16)(base + tile * 16 + row);
}
/* Draws a whole line as the registers are now: the background's 33 tiles, then
 * the first eight sprites on it. Mid-line changes are handled by
 * raster_flush_prefix. */
static void render_scanline(s32 sy, u32 *row) {
    u8 bg_color[SCREEN_W];
    for (u32 i = 0; i < SCREEN_W; i++) bg_color[i] = 0;

    u16 sv = scanline_start_v;
    u16 coarse_x = sv & 0x001F;
    u16 coarse_y = (sv >> 5) & 0x001F;
    u16 fine_y = (sv >> 12) & 7;
    u16 nt_vertical = sv & 0x0800;
    u16 nt_horizontal = sv & 0x0400;
    u16 bg_base = bg_pattern_base_hi ? 0x1000 : 0x0000;
    u8 bg_enable = (ppumask & 0x08) != 0;
    u8 bg_left = (ppumask & 0x02) != 0;

    u32 rgb[32]; /* the palette as it is now */
    for (u8 i = 0; i < 32; i++)
        rgb[i] = fb_color(ppu_palette_read(i) & ((ppumask & 0x01) ? 0x30 : 0x3f));

    mmc5_chr_context = 1;
    for (u16 tile_col = 0; tile_col < 33; tile_col++) {
        u16 raw_cx = coarse_x + tile_col;
        u16 cx = raw_cx & 0x1F;
        u16 hbit = nt_horizontal ^ ((raw_cx & 0x20) ? 0x0400 : 0);
        u16 nt_addr = 0x2000 | nt_vertical | hbit | (coarse_y << 5) | cx;
        u16 attr_addr = 0x23C0 | (nt_addr & 0x0C00) | ((coarse_y & 0x1C) << 1) | ((cx & 0x1C) >> 2);
        u8 tile = ppu_vram_read(nt_addr);
        u8 attr = ppu_vram_read(attr_addr);
        u8 shift = (u8)(((coarse_y & 2) << 1) | (cx & 2));
        u8 pal = (attr >> shift) & 3;
        u16 py = fine_y;
        u8 split = 0, ext = 0;
        u32 bg_bank = 0;
        /* MMC5: a split screen with tiles from its own RAM, or (mode 1) a bank
         * and palette for every tile. */
        if (mapper_id == 5 && (ppumask & 0x18) && mmc5_exmode < 2) {
            u8 threshold = mmc5_split_ctrl & 31;
            split = (mmc5_split_ctrl & 0x80)
                    && ((mmc5_split_ctrl & 0x40) ? tile_col >= threshold : tile_col < threshold);
            if (split) {
                u16 y = (sy + mmc5_split_scroll) % 240, tx = tile_col & 31, ty = y >> 3;
                tile = mmc5_exram[(ty << 5) | tx];
                attr = mmc5_exram[0x3c0 + ((ty >> 2) << 3) + (tx >> 2)];
                pal = (attr >> (((ty & 2) << 1) | (tx & 2))) & 3;
                py = y & 7;
                bg_bank = mmc5_split_bank;
            } else if (mmc5_exmode == 1) {
                u8 ex = mmc5_exram[nt_addr & 0x3ff];
                pal = ex >> 6;
                bg_bank = ((u16)mmc5_upper << 6) | (ex & 63);
                ext = 1;
            }
        }
        u16 pat = (u16)(bg_base + tile * 16 + py);
        /* When rendering is off the real PPU does not fetch background
         * patterns, so do not clock MMC2/MMC4 latches for this
         * bookkeeping-only row. */
        u8 lo = 0, hi = 0;
        if (ppumask & 0x18) {
            if ((split || ext) && !is_chr_ram) {
                u32 off = ((bg_bank * 4096) + (pat & 0xfff)) % (chr_banks * 8192);
                lo = chr_rom[off];
                hi = chr_rom[(off + 8) % (chr_banks * 8192)];
            } else {
                lo = chr_read(pat);
                hi = chr_read((u16)(pat + 8));
            }
        }

        for (u8 px = 0; px < 8; px++) {
            s32 sx = (s32)raster_origin_x + (s32)tile_col * 8 + px - fine_x;
            if (sx < 0 || sx >= SCREEN_W) continue;
            u8 col = bg_enable ? (u8)(((lo >> (7 - px)) & 1) | (((hi >> (7 - px)) & 1) << 1)) : 0;
            if (sx < 8 && !bg_left) col = 0;
            bg_color[sx] = col;
            u8 pal_idx = col == 0 ? 0 : (u8)(pal * 4 + col);
            row[sx] = rgb[pal_idx];
        }
    }

    mmc5_chr_context = 2;
    if (ppumask & 0x10) {
        u8 spr_left = (ppumask & 0x04) != 0;
        u8 kept = spr_kept[sy & 1].line == sy ? spr_kept[sy & 1].count : 0;
        u8 spr_height = kept ? spr_kept[sy & 1].height : sprite_size_16 ? 16 : 8;
        u8 on_line = 0;
        u8 sprite_pixel_taken[SCREEN_W];
        for (u32 i = 0; i < SCREEN_W; i++) sprite_pixel_taken[i] = 0;
        for (u8 s = 0; s < 64; s++) {
            u8 oy = oam[s * 4 + 0];
            u8 tile = oam[s * 4 + 1];
            u8 attr = oam[s * 4 + 2];
            u8 ox = oam[s * 4 + 3];
            s32 row_in_sprite = sy - (s32)oy - 1;
            if (row_in_sprite < 0 || row_in_sprite >= spr_height) continue;
            on_line++;
            if (on_line > 8) break;
            u8 lo, hi;
            if (on_line <= kept) {
                lo = spr_kept[sy & 1].lo[on_line - 1];
                hi = spr_kept[sy & 1].hi[on_line - 1];
            } else {
                u16 pat = sprite_pattern(tile, attr, (u8)row_in_sprite);
                lo = chr_read(pat);
                hi = chr_read((u16)(pat + 8));
            }
            u8 spr_pal = (attr & 3) << 2;
            for (u8 px = 0; px < 8; px++) {
                s32 sx = (s32)ox + px;
                if (sx < 0 || sx >= SCREEN_W) continue;
                u8 bit = (attr & 0x40) ? px : (7 - px);
                u8 col = (u8)(((lo >> bit) & 1) | (((hi >> bit) & 1) << 1));
                if (col == 0) continue;
                if (sx < 8 && !spr_left) continue;
                /* The first opaque OAM pixel wins, even if hidden behind
                 * background. */
                if (sprite_pixel_taken[sx]) continue;
                sprite_pixel_taken[sx] = 1;
                if ((attr & 0x20) && bg_color[sx] != 0) continue;
                u8 pal_idx = (u8)(0x10 | spr_pal | col);
                row[sx] = rgb[pal_idx];
            }
        }
    }
    /* Left 8 dots a game blanks for both would show the backdrop color, a
       strip most televisions hid: black is calmer beside the picture. Where
       the picture is off for a moment, such as above a status bar, the strip
       goes on as it was. */
    if (ppumask & 0x18) left_blank = !(ppumask & 0x06);
    if (left_blank)
        for (u32 i = 0; i < 8; i++) row[i] = 0xFF000000u;
    mmc5_chr_context = 0;
}

/* Called before a change to the pattern banks or tables: keeps the sprite
 * patterns the console has already read. It reads a line's sprites at dots 257
 * to 320 of the line before, eight dots each. The MMC2 and MMC4 change banks as
 * patterns are read, so theirs are left to render_scanline. */
static void sprite_keep(void) {
    s32 line = ppu_cycle <= 256 ? scanline : scanline + 1;
    u8 end = (ppu_cycle <= 256 || ppu_cycle > 320) ? 8 : (u8)((ppu_cycle - 257) >> 3);
    u8 height = sprite_size_16 ? 16 : 8, found = 0, context = mmc5_chr_context;
    u8 k = line & 1, from = spr_kept[k].line == line ? spr_kept[k].count : 0;
    if (line < 1 || line >= 240 || !(ppumask & 0x18) || from >= end) return;
    if (mapper_id == 9 || mapper_id == 10) return;
    if (!from) {
        spr_kept[k].line = line;
        spr_kept[k].height = height;
    }
    mmc5_chr_context = 2;
    for (u8 i = 0; i < 64 && found < end; i++) {
        s32 row = line - (s32)oam[i * 4] - 1;
        if (row < 0 || row >= height) continue;
        if (found >= from) {
            u16 pat = sprite_pattern(oam[i * 4 + 1], oam[i * 4 + 2], (u8)row);
            spr_kept[k].lo[found] = chr_read(pat);
            spr_kept[k].hi[found] = chr_read((u16)(pat + 8));
        }
        found++;
    }
    mmc5_chr_context = context;
    spr_kept[k].count = end;
}
/* Called before a change that shows on the line being drawn: keeps the pixels
 * drawn so far as they were. Drawing here must leave no trace, so the latches
 * it would move are put back. */
static void raster_flush_prefix(void) {
    if (scanline < 0 || scanline >= 240) return;
    sprite_keep();
    if (ppu_cycle < 2 || ppu_cycle > 340) return;
    u16 end = (u16)(ppu_cycle > 256 ? 256 : ppu_cycle - 1);
    if (end <= raster_prefix_len) return;
    u8 l0 = mmc2_latch[0], l1 = mmc2_latch[1], overflow = sprite_overflow,
       context = mmc5_chr_context;
    render_scanline(scanline, raster_scratch);
    mmc2_latch[0] = l0;
    mmc2_latch[1] = l1;
    sprite_overflow = overflow;
    mmc5_chr_context = context;
    for (u16 i = raster_prefix_len; i < end; i++) raster_prefix[i] = raster_scratch[i];
    raster_prefix_len = end;
}
/* chr_read without moving the MMC2's latches. */
static u8 chr_peek_render(u16 addr) {
    if (mapper_id == 19) {
        u8 bank = n163_banks[(addr & 0x1fff) >> 10],
           disable = (n163_prg[1] >> ((addr & 0x1000) ? 7 : 6)) & 1;
        if (bank >= 0xe0 && !disable) return vram[((bank & 1) << 10) | (addr & 0x3ff)];
    }
    if (chr_off) return (u8)addr;
    u32 o = chr_offset(addr);
    if (mapper_id == 168 && rc168_protect && o >= 0x8000) return 0;
    return is_chr_ram ? chr_mem[o] : (o & 0x80000000u) ? chr_ram[o & 0x1fff] : chr_rom[o];
}
/* Sprite 0 hits where a pixel of it meets one of the background's. The pictures
 * are drawn by the line, so this looks at the one dot for itself. */
static void sprite0_hit_dot(void) {
    if (sprite0_hit || scanline >= 240 || ppu_cycle < 1 || ppu_cycle > 255
        || (ppumask & 0x18) != 0x18)
        return;
    u16 x = ppu_cycle - 1;
    s32 sy = scanline - (s32)oam[0] - 1;
    if (sy < 0 || sy >= (sprite_size_16 ? 16 : 8) || x < oam[3] || x >= oam[3] + 8) return;
    if (x < 8 && (ppumask & 6) != 6) return;
    u8 attr = oam[2], lo, hi;
    u8 sb = (attr & 0x40) ? (x - oam[3]) : (7 - (x - oam[3]));
    mmc5_chr_context = 2;
    if (spr_kept[scanline & 1].line == scanline && spr_kept[scanline & 1].count) {
        lo = spr_kept[scanline & 1].lo[0];
        hi = spr_kept[scanline & 1].hi[0];
    } else {
        u16 sp = sprite_pattern(oam[1], attr, (u8)sy);
        lo = chr_peek_render(sp);
        hi = chr_peek_render(sp + 8);
    }
    u8 scol = ((lo >> sb) & 1) | (((hi >> sb) & 1) << 1);
    if (!scol) {
        mmc5_chr_context = 0;
        return;
    }
    if (x < raster_origin_x) {
        mmc5_chr_context = 0;
        return;
    }
    u16 local_x = x - raster_origin_x;
    u16 sv = scanline_start_v, tile_col = (local_x + fine_x) >> 3, raw_cx = (sv & 31) + tile_col;
    u16 cx = raw_cx & 31,
        nt = 0x2000 | (sv & 0x0800) | ((sv & 0x0400) ^ ((raw_cx & 32) ? 0x0400 : 0))
        | (((sv >> 5) & 31) << 5) | cx;
    u8 tile = ppu_vram_read(nt);
    u16 py = (sv >> 12) & 7;
    u8 split = 0, ext = 0;
    u32 bank = 0;
    if (mapper_id == 5 && mmc5_exmode < 2) {
        u8 threshold = mmc5_split_ctrl & 31;
        split = (mmc5_split_ctrl & 0x80)
                && ((mmc5_split_ctrl & 0x40) ? tile_col >= threshold : tile_col < threshold);
        if (split) {
            u16 y = (scanline + mmc5_split_scroll) % 240;
            tile = mmc5_exram[((y >> 3) << 5) | (tile_col & 31)];
            py = y & 7;
            bank = mmc5_split_bank;
        } else if (mmc5_exmode == 1) {
            u8 ex = mmc5_exram[nt & 0x3ff];
            bank = ((u16)mmc5_upper << 6) | (ex & 63);
            ext = 1;
        }
    }
    u16 bp = (bg_pattern_base_hi ? 0x1000 : 0) + tile * 16 + py;
    mmc5_chr_context = 1;
    if ((split || ext) && !is_chr_ram) {
        u32 off = (bank * 4096 + (bp & 0xfff)) % (chr_banks * 8192);
        lo = chr_rom[off];
        hi = chr_rom[(off + 8) % (chr_banks * 8192)];
    } else {
        lo = chr_peek_render(bp);
        hi = chr_peek_render(bp + 8);
    }
    mmc5_chr_context = 0;
    u8 bit = 7 - ((local_x + fine_x) & 7);
    if (((lo | hi) >> bit) & 1) sprite0_hit = 1;
}

/* The search for the next line's sprites, dots 65 to 256. Only what $2002
 * and $2004 show of it matters, so it is caught up when one is read, before
 * anything it depends on changes, and at the end of the line. */
static void sprite_search_dot(u32 dot) {
    if (dot & 1) {
        eval_data = oam[((u16)eval_n << 2) | eval_m];
        return;
    }
    if (eval_count < 8 && eval_m) {
        if (++eval_m == 4) {
            eval_m = 0;
            eval_count++;
            if (++eval_n >= 64) eval_done = 1;
        }
        return;
    }
    u8 hit = scanline >= eval_data && scanline < (s32)eval_data + (sprite_size_16 ? 16 : 8);
    if (eval_count < 8) {
        if (hit) {
            eval_m = 1;
            return;
        }
    } else {
        if (hit) {
            sprite_overflow = 1;
            eval_done = 1;
            return;
        }
        eval_m = (eval_m + 1) & 3; /* the console's bug: it looks at the wrong bytes from here */
    }
    if (++eval_n >= 64) eval_done = 1;
}
static void sprite_search(void) {
    if (scanline < 0 || scanline >= 240) return;
    u32 end = ppu_cycle > 257 ? 257 : (u32)ppu_cycle, dot = eval_dot;
    if (dot >= end) return;
    eval_dot = (u16)end;
    if (!(ppumask & 0x18) || eval_done || end <= 65) return;
    if (dot <= 65 && end == 257) {
        /* The whole line at once: fewer than nine sprites on it can't
         * overflow. */
        u32 on = 0, height = sprite_size_16 ? 16 : 8;
        for (u32 i = 0; i < 64; i++) on += (u32)(scanline - (s32)oam[i * 4]) < height;
        if (on < 8) {
            eval_done = 1;
            return;
        }
    }
    for (dot = dot < 65 ? 65 : dot; dot < end && !eval_done; dot++) sprite_search_dot(dot);
}
/* The next dot of this line, from ppu_cycle on, that does more than pass. */
static u16 ppu_plan(void) {
    s32 c = ppu_cycle, next = 340;
    u8 drawing = ppu_drawing();
    if (c <= 1) return (u16)c;
    if (c <= 257) next = 257;
    if (drawing) {
        if (c <= 256) next = 256;
        if ((mapper_id == 4 || mapper_id == 64) && c <= 339) {
            /* The pattern address can change at dots 1, 5, 9... and 339. While
               it is low, tiles and sprites of the low table leave it so. */
            s32 m = c;
            if (!mmc3_a12) {
                if (m <= 256 && !bg_pattern_base_hi) m = 257;
                if (m >= 257 && m <= 320 && !sprite_size_16 && !spr_pattern_base_hi) m = 321;
                if (m >= 321 && (m > 336 || !bg_pattern_base_hi)) m = 341;
            }
            s32 step = ((m + 2) & ~3) + 1;
            if (m <= 339 && step > 339) step = 339;
            if (step < next) next = step;
        }
    }
    if (scanline == pre_line) {
        if (c <= 304 && next > 304) next = 304;
        if (c <= 339 && next > 338) next = c > 338 ? c : 338;
    }
    if (!sprite0_hit && scanline < 240 && (ppumask & 0x18) == 0x18
        && (u32)(scanline - (s32)oam[0] - 1) < 16u) {
        s32 first = oam[3] + 1;
        if (c < first + 8) {
            if (first < c) first = c;
            if (first < next) next = first;
        }
    }
    return (u16)next;
}
/* The PPU's clock, a dot at a time: 341 dots a line, 262 lines a frame (312 on
 * PAL). Dots before ppu_next have nothing to do. */
static void ppu_tick(u32 cycles) {
    while (cycles--) {
        ppu_total_dots++;
        if (ppu_data_buf_delay && --ppu_data_buf_delay == 0) ppu_data_buf = ppu_data_buf_pending;
        if (ppu_cycle < ppu_next) {
            ppu_cycle++;
            continue;
        }
        sprite0_hit_dot();
        if (ppu_cycle == 1) {
            eval_n = eval_m = eval_count = eval_data = eval_done = 0;
            eval_dot = 2;
        }
        if (ppu_cycle == 257) sprite_search();
        if (scanline == 241 && ppu_cycle == 1) {
            vblank_flag = !suppress_vblank;
            suppress_vblank = 0;
            frame_count++; /* a frame ends as V-Blank starts */
        }
        if (scanline == 240 && ppu_cycle == 1 && frame_count >= OVERCLOCK_FROM) oc_left = oc_extra;
        if (scanline == pre_line && ppu_cycle == 1) {
            vblank_flag = 0;
            sprite0_hit = 0;
            sprite_overflow = 0;
        }
        if (mapper_id == 5 && ppu_cycle == 1) {
            if (scanline == 0 && (ppumask & 0x18)) mmc5_inframe = 1;
            if (scanline == 240) mmc5_inframe = 0;
            if (scanline >= 0 && scanline < 240 && (ppumask & 0x18) && mmc5_irq_target
                && scanline == mmc5_irq_target) {
                mmc5_irq_pending = 1;
                if (mmc5_irq_enable) mapper_irq = 1;
            }
        }
        /* Which table each of the next line's sprites reads is worked out
         * once a line. */
        if ((mapper_id == 4 || mapper_id == 64) && ppu_cycle == 0) mmc3_spr_valid = 0;
        /* A12 through the line: each tile and sprite reads its pattern in
         * the last four of its eight dots. */
        if ((mapper_id == 4 || mapper_id == 64) && (ppumask & 0x18)
            && (scanline < 240 || scanline == pre_line)) {
            if (ppu_cycle == 0 && scanline < 240 && !(scanline == 0 && odd_skip_armed)) {
                /* Idle dot exposes the next background tile's pattern
                 * address. */
                mmc3_manual_addr(bg_pattern_base_hi ? 0x1000 : 0);
            } else if ((ppu_cycle >= 1 && ppu_cycle <= 256)
                || (ppu_cycle >= 321 && ppu_cycle <= 336)) {
                u8 a12 = (((ppu_cycle - 1) & 7) >= 4) && bg_pattern_base_hi;
                mmc3_manual_addr(a12 ? 0x1000 : 0);
            } else if (ppu_cycle >= 257 && ppu_cycle <= 320) {
                u8 high = spr_pattern_base_hi;
                if ((sprite_size_16 || scanline == 239) && !mmc3_spr_valid) {
                    if (scanline == pre_line)
                        mmc3_spr_bits = mmc3_prerender_bits;
                    else {
                        u16 target = (u16)scanline + 1, height = sprite_size_16 ? 16 : 8;
                        u8 found = 0;
                        mmc3_spr_bits = 0xff;
                        for (u8 i = 0; i < 64 && found < 8; i++) {
                            u8 y = oam[i * 4];
                            if (target > y && target <= (u16)y + height) {
                                if (!(oam[i * 4 + 1] & 1)) mmc3_spr_bits &= (u8) ~(1u << found);
                                found++;
                            }
                        }
                        if (scanline == 239) mmc3_prerender_bits = mmc3_spr_bits;
                    }
                    mmc3_spr_valid = 1;
                }
                if (sprite_size_16) high = (mmc3_spr_bits >> ((ppu_cycle - 257) >> 3)) & 1;
                mmc3_manual_addr((((ppu_cycle - 1) & 7) >= 4 && high) ? 0x1000 : 0);
            } else if (ppu_cycle == 337 || ppu_cycle == 339) mmc3_manual_addr(0);
        }
        if (mapper_id == 1 && scanline == 239 && ppu_cycle == 340 && (ppumask & 0x18)) mmc1_a12 = 0;
        /* Scroll counters only advance while rendering is enabled. */
        if ((ppumask & 0x18) && (scanline < 240 || scanline == pre_line)) {
            if (ppu_cycle == 256) increment_y();
            if (ppu_cycle >= 257 && ppu_cycle <= 320) oam_addr = 0;
            if (ppu_cycle == 257) v = (u16)((v & ~0x041F) | (t & 0x041F));
        }
        if ((ppumask & 0x18) && scanline == pre_line && ppu_cycle == 304)
            v = (u16)((v & 0x041F) | (t & ~0x041F));

        /* NTSC PPU skips the final pre-render dot on odd rendered frames. */
        if (scanline == pre_line && ppu_cycle == 338)
            odd_skip_armed = !pal && frame_odd && (ppumask & 0x18);
        if (scanline == pre_line && ppu_cycle == 339 && odd_skip_armed) ppu_cycle++;
        ppu_cycle++;
        if (ppu_cycle >= 341) {
            ppu_cycle = 0;
            if (scanline < 240) {
                u32 *row = &framebuffer[scanline * SCREEN_W];
                render_scanline(scanline, row);
                for (u16 i = 0; i < raster_prefix_len; i++) row[i] = raster_prefix[i];
                spr_kept[scanline & 1].line = -1;
            }
            raster_prefix_len = 0;
            raster_origin_x = 0;
            scanline++;
            if (scanline > pre_line) {
                scanline = 0;
                frame_odd ^= 1;
            }
            /* Capture the scroll address for the scanline that is about to
             * start. Doing it here (rather than only at ppu_cycle==0)
             * survives the case where a CPU step carries us past the frame
             * boundary. */
            if (scanline < 240) scanline_start_v = v;
        }
        ppu_next = ppu_plan();
    }
}

/* ------------------------------------------------------------------ */
/* CPU memory map                                                     */
/* ------------------------------------------------------------------ */
/* Whether cartridge RAM is at an address of $6000-$7FFF. The VRC4 has its 2 KiB
 * in the first half, when it is turned on; more is on a circuit of its own. */
static u8 prg_ram_here(u16 addr) {
    if (prg_ram_mask == 0x7ff && (mapper_id == 23 || mapper_id == 25))
        return addr < 0x7000 && (vrc4_ctrl & 1);
    return prg_ram_mask != 0;
}
/* Where in the ROM the byte at an address of $8000-$FFFF is. */
static u32 prg_offset(u16 addr) {
    u32 offset, n8 = prg_banks * 2, slot = (addr - 0x8000) >> 13, bank = 0;
    if (mapper_id == 5) { /* MMC5 */
        u8 r, span;
        if (mmc5_prg_mode == 0) {
            r = mmc5_prg[4];
            span = 4;
        } else if (mmc5_prg_mode == 1) {
            r = mmc5_prg[slot < 2 ? 2 : 4];
            span = 2;
        } else if (mmc5_prg_mode == 2) {
            r = mmc5_prg[slot < 2 ? 2 : slot == 2 ? 3 : 4];
            span = slot < 2 ? 2 : 1;
        } else {
            r = mmc5_prg[slot + 1];
            span = 1;
        }
        bank = ((r & 0x7f) & ~(span - 1)) + (slot & (span - 1));
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 1 && mmc1_serom) { /* SEROM */
        offset = (u32)(addr - 0x8000);
    } else if (mapper_id == 1) { /* MMC1 */
        u8 mode = (mmc1_control >> 2) & 3;
        u32 b = mmc1_prg & 15;
        /* SUROM: CHR A16 selects the outer 256K for both PRG windows. */
        u32 outer = (prg_banks == 32 && chr_banks <= 1 && (mmc1_chr_lines() & 0x10)) ? 16 : 0;
        u32 inner_count = prg_banks > 16 ? 16 : prg_banks;
        if (mode < 2)
            bank = (b & 0x0e) + (addr >= 0xc000);
        else if (mode == 2)
            bank = addr < 0xc000 ? 0 : b;
        else
            bank = addr < 0xc000 ? b : inner_count - 1;
        bank = outer + (bank % inner_count);
        offset = (bank % prg_banks) * 0x4000 + (addr & 0x3fff);
    } else if (mapper_id == 4) { /* MMC3 and its kin */
        u32 last = mmc3_variant == 268 ? 0xff : n8 - 1; /* 268's outer banks set the size */
        if (slot == 3)
            bank = last;
        else if (slot == 1)
            bank = mmc3_regs[7];
        else if ((slot == 0) == !(mmc3_select & 0x40))
            bank = mmc3_regs[6];
        else
            bank = last - 1;
        if (mmc3_variant == 47) bank = (bank & 15) | ((u32)m47_block << 4);
        if (mmc3_variant == 37) {
            /* Bit 2 picks 128 KiB. Its upper half shows when bits 0 and 1 are
             * both set, or with bit 2 where the MMC3 asks for it. */
            u32 half = (m47_block >> 2) << 1;
            if ((m47_block & 3) == 3 || (half && (bank & 8))) half |= 1;
            bank = (bank & 7) | half << 3;
        }
        if (mmc3_variant == 115) {
            /* Bit 7 of $6000 takes the banks from here: 32 KiB with bit 5,
             * else 16 KiB twice. Bit 6 is PRG A18. */
            u32 own = (u32)(outer_regs[0] & 15) << 1;
            if (outer_regs[0] & 0x80)
                bank = outer_regs[0] & 0x20 ? (own & 0x1c) | slot : own | (slot & 1);
            bank = (bank & 31) | (u32)(outer_regs[0] & 0x40) >> 1;
        }
        if (mmc3_variant == 268) bank = m268_prg(bank, slot);
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 446) {
        if (!m446_h3001())
            bank = slot < 2 ? prg_bank * 2u + slot : 0xfc + slot;
        else if (slot & 1)
            bank = slot == 1 ? m253_prg[1] : 0xff;
        else                           /* $9000 bit 7 swaps these two */
            bank = (slot == 0) == !(vrc4_ctrl & 0x80) ? m253_prg[0] : 0xfe;
        /* $5003's set bits keep the copied board's out */
        bank = (bank & (u8)~outer_regs[3]) | outer_regs[1] | (u32)outer_regs[2] << 8;
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 156) { /* Daou */
        bank = addr < 0xc000 ? m156_prg : prg_banks - 1;
        offset = (bank % prg_banks) * 0x4000 + (addr & 0x3fff);
    } else if (mapper_id == 105) { /* NES-EVENT */
        if (m105_state < 2)
            offset = addr & 0x7fff;
        else if (!(mmc1_chr0 & 8))
            offset = ((u32)((mmc1_chr0 >> 1) & 3)) * 0x8000 + (addr & 0x7fff);
        else {
            u8 mode = (mmc1_control >> 2) & 3;
            u32 b = mmc1_prg & 7;
            if (mode < 2)
                bank = (b & 6) + (addr >= 0xc000);
            else if (mode == 2)
                bank = addr < 0xc000 ? 0 : b;
            else
                bank = addr < 0xc000 ? b : 7;
            offset = ((8 + bank) % prg_banks) * 0x4000 + (addr & 0x3fff);
        }
    } else if (mapper_id == 253 || mapper_id == 23 || mapper_id == 25) { /* Waixing, VRC2, VRC4 */
        if (slot & 1)
            bank = slot == 1 ? m253_prg[1] : n8 - 1;
        else /* bit 1 of the VRC4's $9002 swaps these two */
            bank = (slot == 0) == !(vrc4_ctrl & 2) ? m253_prg[0] : n8 - 2;
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 85 || mapper_id == 75) { /* VRC7, VRC1 */
        bank = slot == 3 ? n8 - 1 : (vrc7_prg[slot] & 0x3f);
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 19) { /* Namco 163 */
        bank = slot == 3 ? n8 - 1 : (n163_prg[slot] & 0x3f);
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 64) { /* RAMBO-1 */
        if (slot == 3)
            bank = n8 - 1;
        else if (slot == 1)
            bank = rambo_regs[7];
        else if ((slot == 0) == !(mmc3_select & 0x40))
            bank = rambo_regs[6];
        else
            bank = rambo_regs[15];
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 76) { /* NAMCOT-3446 */
        bank = slot < 2 ? mmc3_regs[6 + slot] : n8 - 4 + slot;
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 206) { /* Namco 108 */
        bank = slot < 2 ? (mmc3_regs[6 + slot] & 0x0f) : n8 - 4 + slot;
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if ((mapper_id == 24 || mapper_id == 26)) { /* VRC6 */
        if (addr < 0xc000)
            offset = ((u32)vrc6_prg16 % prg_banks) * 0x4000 + (addr & 0x3fff);
        else {
            bank = addr < 0xe000 ? vrc6_prg8 : n8 - 1;
            offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
        }
    } else if (mapper_id == 9) { /* MMC2 */
        bank = slot == 0 ? (prg_bank & 15) : n8 - 4 + slot;
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 10) { /* MMC4 */
        bank = addr < 0xc000 ? (prg_bank & 15) : prg_banks - 1;
        offset = (bank % prg_banks) * 0x4000 + (addr & 0x3fff);
    } else if (mapper_id == 69) { /* Sunsoft FME-7, 5B */
        bank = slot == 3 ? n8 - 1 : fme_regs[9 + slot];
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 389) { /* Caltron 9-in-1 */
        u32 outer = (m389_regs[0] >> 3) & 15u;
        if (m389_regs[1] & 2)
            /* UNROM-064 */
            bank = ((outer >> 1) << 2) | (addr >= 0xc000 ? 3u : ((m389_regs[2] >> 2) & 3u));
        else
            bank = outer * 2 + ((addr >> 14) & 1u); /* NROM-256 */
        offset = (bank % prg_banks) * 0x4000 + (addr & 0x3fff);
    } else if (mapper_id == 18 || mapper_id == 210) { /* Jaleco SS88006, Namco 175 and 340 */
        bank = slot == 3 ? n8 - 1 : ss_prg[slot];
        offset = (bank % n8) * 0x2000 + (addr & 0x1fff);
    } else if (mapper_id == 529) { /* T-230 */
        bank = addr < 0xc000 ? m529_prg : prg_banks - 1;
        offset = (bank % prg_banks) * 0x4000 + (addr & 0x3fff);
    } else if (mapper_id == 46) { /* Rumble Station */
        offset = (((((u32)(m46_regs[0] & 15) << 1) | (m46_regs[1] & 1u)) * 2u) % prg_banks) * 0x4000
                 + (addr & 0x7fff);
    } else if (mapper_id == 41) { /* Caltron 6-in-1 */
        offset = (((u32)(m41_outer & 7) * 2u) % prg_banks) * 0x4000 + (addr & 0x7fff);
    } else if (mapper_id == 68) { /* Sunsoft-4 */
        bank = addr < 0xc000 ? (u32)(s4_prg & 15) : prg_banks - 1;
        offset = (bank % prg_banks) * 0x4000 + (addr & 0x3fff);
    } else if (mapper_id == 228) { /* Active Enterprises */
        /* A12-A11 PRG chip (chip 3 is the third chip in the file; chip 2 is
           absent), A10-A7 32 KiB bank, A5 = 16 KiB mode, A6 = which half. */
        u32 page = (m228_addr >> 7) & 0x3f, a5 = (m228_addr >> 5) & 1;
        if ((page & 0x30) == 0x30) page -= 0x10;
        bank = (page << 1) + (((m228_addr >> 6) & 1) & a5);
        if (addr >= 0xc000) bank += a5 ^ 1;
        offset = (bank % prg_banks) * 0x4000 + (addr & 0x3fff);
    } else if (mapper_id == 7 || mapper_id == 11 || mapper_id == 66 || mapper_id == 34
        || mapper_id == 79 || mapper_id == 148 || mapper_id == 234 || mapper_id == 144
        || mapper_id == 173)
        offset = (((u32)prg_bank * 2u) % prg_banks) * 0x4000 + (addr - 0x8000);
    else if (mapper_id == 180) /* UNROM the other way round: the first bank is fixed */
        offset = (addr < 0xc000 ? 0 : (u32)prg_bank % prg_banks) * 0x4000 + (addr & 0x3fff);
    else if (mapper_id == 2 || mapper_id == 71 || mapper_id == 168 || mapper_id == 16
             || mapper_id == 67 || mapper_id == 78 || mapper_id == 93 || mapper_id == 152)
        offset = (addr < 0xc000 ? ((u32)prg_bank % prg_banks) : prg_banks - 1) * 0x4000
            + (addr & 0x3fff);
    else
        offset = ((u32)(addr - 0x8000)) % (prg_banks * 0x4000);
    if (mapper_id == 16 && fcg_board == 153)
        offset = (((u32)(fcg_chr[0] & 1) << 4 | (addr < 0xc000 ? (prg_bank & 15u) : 15u))
                     % prg_banks)
                * 0x4000
            + (addr & 0x3fff);
    if (mapper_id == 232) /* Camerica Quattro */
        offset = ((((u32)m232_block << 2) | (addr < 0xc000 ? (prg_bank & 3u) : 3u)) % prg_banks)
                * 0x4000
            + (addr & 0x3fff);
    return offset;
}
/* Reads go through a map of the four 8 KiB windows, worked out again after
   any write that could change it. SUROM's outer bank follows the PPU's
   address, so it is looked up every time. */
static u8 prg_read_raw(u16 addr) {
    if (!prg_map_ok) {
        for (u32 i = 0; i < 4; i++) prg_map[i] = prg_offset((u16)(0x8000 + i * 0x2000));
        prg_map_ok = 1;
    }
    if (mapper_id == 1 && prg_banks == 32) return prg_rom[prg_offset(addr)];
    return prg_rom[prg_map[(addr >> 13) & 3] + (addr & 0x1fff)];
}
enum { EE_IDLE, EE_WRITE, EE_READ, EE_C01_ADDRESS };
/* The X24C01 shifts bits LSB first and has no device-address byte. */
static u8 ee_byte_bit(u8 byte, u8 i) { return (byte >> i) & 1; }
static void ee_load_read_byte(void) {
    ee_shift = ee_data[ee_addr];
    ee_k = 0;
    ee_out = ee_byte_bit(ee_shift, 0);
}
/* Eight bits are in: the address and direction, or a byte to store. */
static void ee_take_byte(void) {
    u8 b = ee_shift, r = 0;
    for (u8 i = 0; i < 8; i++) r |= (u8)(((b >> i) & 1) << (7 - i)); /* undo MSB-first shifting */
    b = r;
    switch (ee_mode) {
        case EE_C01_ADDRESS:
            ee_addr = (u8)((b & 0x7f));
            ee_next = (b & 0x80) ? EE_READ : EE_WRITE;
            break;
        case EE_WRITE:
            ee_data[ee_addr & 0x7f] = b;
            ee_addr = (u8)((ee_addr & ~3) | ((ee_addr + 1) & 3));
            ee_next = EE_WRITE;
            break; /* 4-byte page */
    }
    ee_out = 0; /* ACK */
}
/* The two wires of the I2C bus. Data changing while the clock is high starts or
 * stops a transfer; otherwise bits move on the clock's edges. */
static void ee_lines(u8 scl, u8 sda) {
    if (ee_scl && scl && sda != ee_sda) {
        if (!sda) {
            ee_mode = EE_C01_ADDRESS;
            ee_k = 0;
            ee_shift = 0;
            ee_out = 1;
        } /* start */
        else {
            ee_mode = EE_IDLE;
            ee_out = 1;
        }                        /* stop */
    } else if (!ee_scl && scl) { /* rising edge: the bit on SDA is valid */
        if (ee_mode == EE_READ) {
            if (ee_k < 8)
                ee_k++;
            else if (ee_k == 8) {
                ee_ack = sda;
                ee_k = 9;
            }
        } else if (ee_mode != EE_IDLE) {
            if (ee_k < 8) {
                ee_shift = (u8)((ee_shift << 1) | sda);
                ee_k++;
            } else if (ee_k == 8)
                ee_k = 9;
        }
    } else if (ee_scl && !scl) { /* falling edge: the chip changes its output */
        if (ee_mode == EE_READ) {
            if (ee_k >= 1 && ee_k <= 7)
                ee_out = ee_byte_bit(ee_shift, ee_k);
            else if (ee_k == 8)
                ee_out = 1; /* release for the master's ACK */
            else if (ee_k == 9) {
                /* The address advances after every byte sent, ACKed or not,
                   so a later current-address read gets the next byte. */
                ee_addr = (u8)((ee_addr + 1) & 0x7f);
                if (ee_ack) {
                    ee_mode = EE_IDLE;
                    ee_out = 1;
                } else
                    ee_load_read_byte();
            }
        } else if (ee_mode != EE_IDLE) {
            if (ee_k == 8)
                ee_take_byte();
            else if (ee_k == 9) {
                ee_out = 1;
                ee_mode = ee_next;
                ee_k = 0;
                ee_shift = 0;
                if (ee_mode == EE_READ) ee_load_read_byte();
            }
        }
    }
    ee_scl = scl;
    ee_sda = sda;
}
/* Bandai's registers: eight CHR banks, the PRG bank, mirroring, the interrupt
 * counter, and the EEPROM's wires. */
static void fcg_write(u16 addr, u8 val, u8 latched) {
    u8 r = addr & 15;
    if (r < 8) {
        if (fcg_chr[r] != val) raster_flush_prefix();
        fcg_chr[r] = val;
    } else if (r == 8)
        prg_bank = val & 15;
    else if (r == 9) {
        u8 m = (val & 3) == 0 ? 1 : (val & 3) == 1 ? 0 : (val & 3);
        if (m != mirror_mode) raster_flush_prefix();
        mirror_mode = m;
    } else if (r == 10) {
        fcg_irq_enabled = val & 1;
        if (latched) fcg_counter = fcg_latch;
        mapper_irq = (fcg_irq_enabled && !fcg_counter) ? 1 : 0;
    } else if (r == 11) {
        if (latched)
            fcg_latch = (u16)((fcg_latch & 0xff00) | val);
        else
            fcg_counter = (u16)((fcg_counter & 0xff00) | val);
    } else if (r == 12) {
        if (latched)
            fcg_latch = (u16)((fcg_latch & 0x00ff) | (val << 8));
        else
            fcg_counter = (u16)((fcg_counter & 0x00ff) | (val << 8));
    } else if (r == 13 && fcg_board == 153)
        fcg_ram_en = (val >> 5) & 1;
    else if (r == 13 && latched && fcg_eeprom)
        /* bit 7 = master releases SDA */
        ee_lines((val >> 5) & 1, (val & 0x80) ? 1 : (val >> 6) & 1);
}
/* The outer register gives the high bits of both banks and the inner one the
   low bits. Its bit 6 moves one bit of each from outer to inner: 64 KiB games
   instead of 32 KiB ones. */
static void m234_sync(void) {
    u8 outer = m234_regs[0], inner = m234_regs[1], big = (outer >> 6) & 1;
    u8 c = (u8)(((outer & 15 & ~big) << 2) | ((inner >> 4) & (3 | big << 2)));
    raster_flush_prefix();
    prg_bank = (u8)((outer & 15 & ~big) | (inner & big));
    chr_bank = c;
    mirror_mode = (outer & 0x80) ? 0 : 1;
}
/* $FF80-$FF9F is the outer register, locked once its low six bits are set;
   $FFE8-$FFF8 the inner one. Reads latch the ROM byte that was read. */
static void m234_access(u16 addr, u8 val) {
    if (addr <= 0xff9f) {
        if (!(m234_regs[0] & 0x3f))
            m234_regs[0] = val;
        else
            return;
    } else if (addr >= 0xffe8 && addr <= 0xfff8)
        m234_regs[1] = val & 0x71;
    else
        return;
    m234_sync();
    prg_map_ok = 0;
}
static void set_mirror(u8 m) {
    if (m != mirror_mode) raster_flush_prefix();
    mirror_mode = m;
}
static void set_chr_bank(u8 bank) {
    if (bank != chr_bank) raster_flush_prefix();
    chr_bank = bank;
}
static void vrc6_chr_write(u8 i, u8 val) {
    if (vrc6_chr[i] != val) raster_flush_prefix();
    vrc6_chr[i] = val;
}
/* The VRC4e clones (529, and 253's interrupt registers). CHR banks come in two
 * halves. */
static void vrc4_write(u16 addr, u8 val) {
    u8 sub = (u8)((addr >> 2) & 3);
    u16 reg = addr & 0xf000;               /* VRC4e: A2 and A3 select the register */
    if ((addr & 0x8800) == 0x8800) return; /* the 93C56 EEPROM port; no EEPROM is fitted */
    if (reg == 0x9000) {
        if (sub < 2) set_mirror((val & 3) == 0 ? 1 : (val & 3) == 1 ? 0 : (val & 3) == 2 ? 2 : 3);
    } else if (reg == 0xa000)
        m529_prg = val & 0x1f; /* 16 KiB at $8000; $800x has no effect */
    else if (reg >= 0xb000 && reg <= 0xe000) {
        u8 i = (u8)(((reg - 0xb000) >> 12) * 2 + (sub >> 1));
        raster_flush_prefix();
        vrc4_chr[i] = (sub & 1) ? (u16)((vrc4_chr[i] & 0x0f) | ((val & 0x1f) << 4))
            : (u16)((vrc4_chr[i] & 0x1f0) | (val & 15));
    } else if (reg == 0xf000) {
        if (sub == 0)
            vrc6_irq_latch = (u8)((vrc6_irq_latch & 0xf0) | (val & 15));
        else if (sub == 1)
            vrc6_irq_latch = (u8)((vrc6_irq_latch & 0x0f) | (val << 4));
        else if (sub == 2) {
            vrc6_irq_control = val & 7;
            mapper_irq = 0;
            vrc6_irq_prescaler = 341;
            if (val & 2) vrc6_irq_counter = vrc6_irq_latch;
        } else {
            mapper_irq = 0;
            vrc6_irq_control = (u8)((vrc6_irq_control & ~2) | ((vrc6_irq_control & 1) << 1));
        }
    }
}
/* The VRC2 and VRC4. Boards join different address lines to the chip's two
 * register pins, so an address is first turned into the VRC4e's. */
static void vrc24_write(u16 addr, u8 val) {
    u16 pin0, pin1, reg = addr & 0xf000;
    u8 vrc2 = board_sub == 3, sub;
    if (mapper_id == 23) {
        pin0 = board_sub == 2 ? 4 : board_sub ? 1 : 5;    /* not named: both of its boards' */
        pin1 = board_sub == 2 ? 8 : board_sub ? 2 : 10;
    } else {
        pin0 = board_sub == 2 ? 8 : board_sub ? 2 : 10;
        pin1 = board_sub == 2 ? 4 : board_sub ? 1 : 5;
    }
    sub = (u8)(((addr & pin0) ? 1 : 0) | ((addr & pin1) ? 2 : 0));
    if (reg == 0x8000)
        m253_prg[0] = val & 0x1f;
    else if (reg == 0xa000)
        m253_prg[1] = val & 0x1f;
    else if (reg == 0x9000 && vrc2)
        set_mirror((val & 1) ? 0 : 1);
    else if (reg == 0x9000 && sub >= 2) {
        if (sub == 2) vrc4_ctrl = val & 3;
    } else if (!(reg == 0xf000 && vrc2)) { /* the VRC2 has no interrupt */
        if (vrc2 && (sub & 1)) val &= 15;
        vrc4_write((u16)(reg | sub << 2), val);
    }
}
/* The Irem H3001's registers, as 446 copies it. Its interrupt comes when the
 * counter, one down each CPU cycle, gets to 0, where it stops. */
static void h3001_write(u16 addr, u8 val) {
    u16 reg = addr & 0xf007;
    if (reg >= 0xb000 && reg <= 0xb007) {
        if (vrc4_chr[reg & 7] != val) raster_flush_prefix();
        vrc4_chr[reg & 7] = val;
        return;
    }
    if (reg >= 0x9003 && reg <= 0x9004) mapper_irq = 0;
    switch (reg) {
        case 0x8000: m253_prg[0] = val; break;
        case 0xa000: m253_prg[1] = val; break;
        case 0x9000: vrc4_ctrl = val & 0x80; break;
        case 0x9001: set_mirror((val & 0x40) ? 2 : (val & 0x80) ? 0 : 1); break;
        case 0x9003: fcg_irq_enabled = val >> 7; break;
        case 0x9004: fcg_counter = fcg_latch; break;
        case 0x9005: fcg_latch = (u16)((fcg_latch & 0xff) | val << 8); break;
        case 0x9006: fcg_latch = (u16)((fcg_latch & 0xff00) | val); break;
    }
}
/* A CPU write to $8000-$FFFF, where most boards have their registers. */
static void mapper_write(u16 addr, u8 val) {
    if (bus_conflict) val &= prg_read_raw(addr);
    if (mapper_id == 144) val = (u8)(prg_read_raw(addr) & (val | 1)); /* only ROM D0 wins */
    if (mapper_id == 1 || mapper_id == 105) { /* MMC1, NES-EVENT */
        /* MMC1 ignores bit-0 data on a consecutive write, but bit-7 reset
         * still wins. */
        u8 consecutive = 0;
        if (bus_active) {
            u64 now = cpu_cycles + dma_stall_cycles + bus_slots;
            consecutive = mmc1_last_valid && now == mmc1_last_bus_cycle + 1;
            mmc1_last_bus_cycle = now;
            mmc1_last_valid = 1;
        }
        if (val & 0x80) {
            mmc1_shift = 0x10;
            mmc1_control |= 0x0c;
            return;
        }
        if (consecutive) return;
        u8 complete = mmc1_shift & 1;
        mmc1_shift = (mmc1_shift >> 1) | ((val & 1) << 4);
        /* MMC1 takes one bit a write; the fifth names the register by its
         * address. */
        if (complete) {
            u8 data = mmc1_shift;
            if (addr < 0xe000) raster_flush_prefix();
            switch ((addr >> 13) & 3) {
                case 0:
                    mmc1_control = data;
                    mirror_mode = (data & 3) == 0 ? 2
                        : (data & 3) == 1 ? 3
                        : (data & 3) == 2 ? 1
                        : 0;
                    break;
                case 1:
                    mmc1_chr0 = data;
                    if (mapper_id == 105) {
                        if (m105_state == 0 && !(data & 0x10))
                            m105_state = 1;
                        else if (m105_state == 1 && (data & 0x10))
                            m105_state = 2;
                        if (data & 0x10) {
                            m105_counter = 0;
                            mapper_irq = 0;
                        }
                    }
                    break;
                case 2: mmc1_chr1 = data; break;
                case 3: mmc1_prg = data; break;
            }
            mmc1_shift = 0x10;
        }
    } else if (mapper_id == 4) { /* MMC3 and its kin */
        switch (addr & 0xe001) {
            case 0x8000:
                if ((mmc3_select ^ val) & 0x80) raster_flush_prefix();
                mmc3_select = val;
                if (mmc6_mode && !(val & 0x20)) mmc6_protect = 0;
                break;
            case 0x8001: {
                u8 i = mmc3_select & 7;
                if (i < 6 && mmc3_regs[i] != val) raster_flush_prefix();
                mmc3_regs[i] = val;
                break;
            }
            case 0xa000:
                if (mirror_mode != 4 && mmc3_variant != 118) set_mirror((val & 1) ? 0 : 1);
                break;
            case 0xa001:
                mmc3_a001 = val;
                if (mmc6_mode && (mmc3_select & 0x20)) mmc6_protect = val;
                break; /* MMC3 protection remains approximate. */
            case 0xc000:
                mmc3_latch = mmc3_variant == 534 ? (u8)(val ^ 0xff) : val;
                break; /* ING-022 inverts the latch */
            case 0xc001:
                mmc3_reload = 1;
                if (mmc3_variant == 3) mmc3_acc_prescaler = 0;
                break;
            case 0xe000:
                mmc3_enabled = 0;
                mapper_irq = 0;
                break;
            case 0xe001: mmc3_enabled = 1; break;
        }
    } else if (mapper_id == 85) { /* VRC7 */
        u16 reg = addr & 0xf010;
        if (addr >= 0xa000 && addr < 0xe000) {
            raster_flush_prefix();
            vrc7_chr[((addr >> 12) - 10) * 2 + ((addr >> 4) & 1)] = val;
        } else if ((addr & 0xf000) == 0x9000 && (addr & 0x10)) {
            if (!(vrc7_ctrl & 0x40)) {
                if (addr & 0x20)
                    vrc7_sound_write(vrc7_addr, val);
                else
                    vrc7_addr = val;
            }
        } else
            switch (reg) {
                case 0x8000: vrc7_prg[0] = val; break;
                case 0x8010: vrc7_prg[1] = val; break;
                case 0x9000: vrc7_prg[2] = val; break;
                case 0xe000:
                    raster_flush_prefix();
                    vrc7_ctrl = val;
                    mirror_mode = (val & 3) == 0 ? 1 : (val & 3) == 1 ? 0 : (val & 3) == 2 ? 2 : 3;
                    if (val & 0x40) vrc7_audio_reset();
                    break;
                case 0xe010: vrc7_irq_latch = val; break;
                case 0xf000:
                    vrc7_irq_control = val & 7;
                    mapper_irq = 0;
                    vrc7_irq_prescaler = 341;
                    if (val & 2) vrc7_irq_counter = vrc7_irq_latch;
                    break;
                case 0xf010:
                    mapper_irq = 0;
                    vrc7_irq_control = (vrc7_irq_control & ~2) | ((vrc7_irq_control & 1) << 1);
                    break;
            }
    } else if (mapper_id == 19) { /* Namco 163 */
        if (addr < 0xe000) {
            raster_flush_prefix();
            n163_banks[(addr - 0x8000) >> 11] = val;
        } else
            switch (addr & 0xf800) {
                case 0xe000: n163_prg[0] = val; break;
                case 0xe800:
                    raster_flush_prefix();
                    n163_prg[1] = val;
                    break;
                case 0xf000: n163_prg[2] = val; break;
                case 0xf800: n163_control = n163_addr = val; break;
            }
    } else if (mapper_id == 64) { /* RAMBO-1 */
        switch (addr & 0xe001) {
            case 0x8000:
                raster_flush_prefix();
                mmc3_select = val;
                break;
            case 0x8001:
                raster_flush_prefix();
                rambo_regs[mmc3_select & 15] = val;
                break;
            case 0xa000:
                if (!rambo_tls) {
                    raster_flush_prefix();
                    mirror_mode = (val & 1) ? 0 : 1;
                }
                break;
            case 0xc000: mmc3_latch = val; break;
            case 0xc001:
                rambo_mode = val & 1;
                rambo_prescaler = 0;
                rambo_low = 0;
                mmc3_counter = 0;
                mmc3_reload = 1;
                break;
            case 0xe000:
                mmc3_enabled = 0;
                mapper_irq = 0;
                rambo_delay = 0;
                break;
            case 0xe001: mmc3_enabled = 1; break;
        }
    } else if (mapper_id == 76) { /* NAMCOT-3446 */
        switch (addr & 0xe001) {
            case 0x8000: mmc3_select = val & 7; break;
            case 0x8001:
                if (mmc3_select < 2) break;
                raster_flush_prefix();
                mmc3_regs[mmc3_select] = val & 0x3f;
                break;
        }
    } else if (mapper_id == 206) { /* Namco 108 */
        /* Namco 108 family: only bank select and bank data, no IRQ or
         * mirroring. */
        switch (addr & 0xe001) {
            case 0x8000: mmc3_select = val & 7; break;
            case 0x8001:
                raster_flush_prefix();
                mmc3_regs[mmc3_select] = val & 0x3f;
                break;
        }
    } else if (mapper_id == 148) { /* Sachen SA-008-A */
        prg_bank = (val >> 3) & 1;
        set_chr_bank(val & 7);
    } else if (mapper_id == 234) { /* AVE D-1012 */
        m234_access(addr, val);
    } else if (mapper_id == 389) { /* Caltron 9-in-1 */
        u8 i = addr < 0x9000 ? 0 : addr < 0xa000 ? 1 : 2;
        m389_regs[i] = (u8)addr;
        u8 c = (u8)((((m389_regs[1] >> 3) & 7) << 2) | (m389_regs[2] & 3));
        if (c != chr_bank) raster_flush_prefix();
        chr_bank = c;
        set_mirror((m389_regs[0] & 1) ? 0 : 1);
    } else if (mapper_id == 529) { /* T-230 */
        vrc4_write(addr, val);
    } else if (mapper_id == 68) { /* Sunsoft-4 */
        u8 r = (u8)((addr >> 12) & 7);
        if (r < 4) {
            if (s4_chr[r] != val) raster_flush_prefix();
            s4_chr[r] = val;
        } else if (r < 6) {
            raster_flush_prefix();
            s4_nt[r - 4] = val;
        } else if (r == 6) {
            raster_flush_prefix();
            s4_ctrl = val;
            set_mirror((u8)((val & 3) == 0 ? 1 : (val & 3) == 1 ? 0 : (val & 3)));
        } else
            s4_prg = val;
    } else if (mapper_id == 18) { /* Jaleco SS88006 */
        /* Only A12-A14, A1-A0 and D3-D0 reach the chip. */
        u8 g = (u8)((addr >> 12) & 7), sub = (u8)(addr & 3), v = val & 15, hi = sub & 1;
        if (g < 2) {
            if (g == 1 && sub == 2)
                ss_ram = v & 3;
            else if (g == 0 || sub < 2) {
                u8 i = (u8)(g * 2 + (sub >> 1));
                ss_prg[i] = hi ? (u8)((ss_prg[i] & 0x0f) | ((v & 3) << 4))
                    : (u8)((ss_prg[i] & 0x30) | v);
            }
        } else if (g < 6) {
            u8 i = (u8)((g - 2) * 2 + (sub >> 1));
            raster_flush_prefix();
            ss_chr[i] = hi ? (u8)((ss_chr[i] & 0x0f) | (v << 4)) : (u8)((ss_chr[i] & 0xf0) | v);
        } else if (g == 6)
            ss_reload = (u16)((ss_reload & ~(0xfu << (sub * 4))) | ((u16)v << (sub * 4)));
        else if (sub == 0) {
            ss_counter = ss_reload;
            mapper_irq = 0;
        } else if (sub == 1) {
            ss_irq_ctrl = v;
            mapper_irq = 0;
        } else if (sub == 2)
            set_mirror(v & 3); /* 0 H, 1 V, 2 and 3 one-screen: the core's own numbering */
        /* sub 3: the optional uPD7755/7756 ADPCM chip isn't emulated. */
    } else if (mapper_id == 228) { /* Active Enterprises */
        u8 c = (u8)((val & 3) | ((addr & 0xf) << 2)), mm = (addr & 0x2000) ? 0 : 1;
        if (c != chr_bank || mm != mirror_mode) raster_flush_prefix();
        m228_addr = addr;
        chr_bank = c;
        mirror_mode = mm;
    } else if (mapper_id == 232) { /* Camerica Quattro */
        if (addr >= 0xc000)
            prg_bank = val & 3;
        else
            m232_block = m232_aladdin ? (u8)((val >> 4 & 1) | (val >> 2 & 2)) : (val >> 3) & 3;
    } else if (mapper_id == 16) { /* Bandai FCG */
        if (fcg_board != 16 || !fcg_direct) fcg_write(addr, val, 1);
    } else if (mapper_id == 168) { /* Racermate */
        if (addr < 0xc000) {
            prg_bank = (val >> 6) & 3;
            set_chr_bank(val & 15);
        } else {
            /* D2 high acknowledges the IRQ and holds the counter at 0;
               a 1->0 change also lifts the battery RAM protection. */
            u8 hold = (val >> 2) & 1;
            if (rc168_hold && !hold) rc168_protect = 0;
            rc168_hold = hold;
            if (hold) {
                rc168_counter = 0;
                mapper_irq = 0;
            }
        }
    } else if (mapper_id == 23 || mapper_id == 25) { /* VRC2, VRC4 */
        vrc24_write(addr, val);
    } else if (mapper_id == 67) { /* Sunsoft-3 */
        u8 i = (u8)((addr >> 12) & 7);
        if (!(addr & 0x800))
            mapper_irq = 0; /* these addresses only end the interrupt */
        else if (i < 4) {
            if (s4_chr[i] != val) raster_flush_prefix();
            s4_chr[i] = val;
        } else if (i == 4) {
            s3_counter = (s3_ctrl & 1) ? (u16)((s3_counter & 0xff00) | val)
                : (u16)((s3_counter & 0x00ff) | (val << 8));
            s3_ctrl ^= 1;
        } else if (i == 5)
            s3_ctrl = val & 0x10;
        else if (i == 6)
            set_mirror((u8)((val & 3) == 0 ? 1 : (val & 3) == 1 ? 0 : (val & 3)));
        else
            prg_bank = val & 15;
    } else if (mapper_id == 75) { /* VRC1 */
        u8 i = (u8)((addr >> 12) & 7);
        if (i == 0 || i == 2 || i == 4)
            vrc7_prg[i >> 1] = val & 15;
        else if (i == 1) {
            raster_flush_prefix();
            set_mirror((val & 1) ? 0 : 1);
            mmc3_regs[0] = (u8)((mmc3_regs[0] & 15) | ((val & 2) << 3));
            mmc3_regs[1] = (u8)((mmc3_regs[1] & 15) | ((val & 4) << 2));
        } else if (i >= 6) {
            raster_flush_prefix();
            mmc3_regs[i - 6] = (u8)((mmc3_regs[i - 6] & 16) | (val & 15));
        }
    } else if (mapper_id == 78) { /* Holy Diver, Cosmo Carrier */
        prg_bank = val & 7;
        set_chr_bank(val >> 4);
        set_mirror(board_sub == 1 ? ((val & 8) ? 3 : 2) : (val & 8) >> 3);
    } else if (mapper_id == 93) { /* Sunsoft-2 on the 3R board */
        prg_bank = (val >> 4) & 7;
        if (chr_off != !(val & 1)) raster_flush_prefix();
        chr_off = !(val & 1);
    } else if (mapper_id == 152) { /* Bandai, one screen */
        prg_bank = (val >> 4) & 7;
        set_chr_bank(val & 15);
        set_mirror((val & 0x80) ? 3 : 2);
    } else if (mapper_id == 180) { /* UNROM the other way round */
        prg_bank = val & 7;
    } else if (mapper_id == 185) { /* CNROM with a lock on the CHR chip */
        if (board_sub && chr_off != ((val & 3) != board_sub - 4)) {
            raster_flush_prefix();
            chr_off = (val & 3) != board_sub - 4;
        }
    } else if (mapper_id == 210) { /* Namco 175 and 340 */
        u8 i = (u8)((addr >> 11) & 15);
        if (i < 8) {
            if (ss_chr[i] != val) raster_flush_prefix();
            ss_chr[i] = val;
        } else if (i == 8 && board_sub == 1)
            ss_ram = (val & 1) ? 3 : 0; /* as the SS88006 has it: readable, writable */
        else if (i >= 12 && i < 15) {
            ss_prg[i - 12] = val & 0x3f;
            if (i == 12 && board_sub == 2) {
                u8 m = val >> 6;
                set_mirror(m == 0 ? 2 : m == 1 ? 1 : m == 2 ? 3 : 0);
            }
        }
    } else if (mapper_id == 34) { /* BNROM, NINA-001 */
        if (!mapper34_nina) prg_bank = val; /* BNROM; NINA-001 registers are at $7FFD-$7FFF */
    } else if ((mapper_id == 24 || mapper_id == 26)) { /* VRC6 */
        u16 r = addr & 0xf003;
        /* VRC6b (mapper 26) connects CPU A0/A1 to opposite register pins. */
        if (mapper_id == 26) r = (r & 0xfffc) | ((r & 1) << 1) | ((r & 2) >> 1);
        if ((r & 0xf000) == 0x8000)
            vrc6_prg16 = val & 15;
        else if ((r & 0xf000) == 0xc000)
            vrc6_prg8 = val & 31;
        else if ((r & 0xf000) == 0xd000)
            vrc6_chr_write(r & 3, val);
        else if ((r & 0xf000) == 0xe000)
            vrc6_chr_write(4 + (r & 3), val);
        else if (r == 0xb003) {
            raster_flush_prefix();
            vrc6_b003 = val;
            /* Commercial VRC6 carts use mode 0 and CIRAM nametables. */
            if (mirror_mode != 4) {
                u8 m = (val >> 2) & 3;
                mirror_mode = m == 0 ? 1 : m == 1 ? 0 : m == 2 ? 2 : 3;
            }
        } else if (r == 0xf000)
            vrc6_irq_latch = val;
        else if (r == 0xf001) {
            vrc6_irq_control = val & 7;
            mapper_irq = 0;
            vrc6_irq_prescaler = 341;
            if (val & 2) vrc6_irq_counter = vrc6_irq_latch;
        } else if (r == 0xf002) {
            mapper_irq = 0;
            vrc6_irq_control = (vrc6_irq_control & ~2) | ((vrc6_irq_control & 1) << 1);
        } else if (r == 0x9003)
            vrc6_audio_control = val & 7;
        else if ((r & 0xf000) == 0x9000 || (r & 0xf000) == 0xa000 || (r & 0xf000) == 0xb000) {
            u8 ch = (r >> 12) - 9, i = r & 3;
            if (i < 3) {
                vrc6_sound[ch][i] = val;
                if (i == 2 && !(val & 0x80)) {
                    vrc6_phase[ch] = 0;
                    if (ch == 2) vrc6_saw_acc = 0;
                }
            }
        }
    } else if (mapper_id == 9 || mapper_id == 10) { /* MMC2, MMC4 */
        if (addr >= 0xb000) raster_flush_prefix();
        switch (addr & 0xf000) {
            case 0xa000: prg_bank = val & 15; break;
            case 0xb000: mmc2_chr[0] = val & 31; break;
            case 0xc000: mmc2_chr[1] = val & 31; break;
            case 0xd000: mmc2_chr[2] = val & 31; break;
            case 0xe000: mmc2_chr[3] = val & 31; break;
            case 0xf000:
                if (mirror_mode != 4) mirror_mode = (val & 1) ? 0 : 1;
                break;
        }
    } else if (mapper_id == 69) { /* Sunsoft FME-7, 5B */
        if (addr < 0xa000)
            fme_select = val & 15;
        else if (addr < 0xc000) {
            /* The pattern banks and the mirroring show on the line being
             * drawn. */
            if ((fme_select < 8 || fme_select == 12) && fme_regs[fme_select] != val)
                raster_flush_prefix();
            fme_regs[fme_select] = val;
            if (fme_select == 12)
                mirror_mode = (val & 3) == 0 ? 1 : (val & 3) == 1 ? 0 : (val & 3) == 2 ? 2 : 3;
            else if (fme_select == 13)
                mapper_irq = 0;
            else if (fme_select == 14)
                fme_counter = (fme_counter & 0xff00) | val;
            else if (fme_select == 15)
                fme_counter = (fme_counter & 0x00ff) | ((u16)val << 8);
        } else if (addr < 0xe000)
            s5b_select = val; /* the 5B's sound; other boards don't write here */
        else {
            apu_catch_up();
            s5b_write(val);
        }
    } else if (mapper_id == 2) /* UxROM */
        prg_bank = val % prg_banks;
    else if (mapper_id == 71) { /* Camerica */
        if (addr >= 0xc000)
            prg_bank = val % prg_banks;
        else if ((mapper71_mirror_decode == 1 && addr < 0xa000)
                 || (mapper71_mirror_decode == 2 && addr >= 0x9000 && addr < 0xa000)) {
            u8 m = (val & 16) ? 3 : 2;
            if (m != mirror_mode) raster_flush_prefix();
            mirror_mode = m;
        }
    } else if (mapper_id == 3) /* CNROM */
        set_chr_bank((u8)(val % chr_banks));
    else if (mapper_id == 13) { /* CPROM */
        if ((val & 3) != chr_bank) raster_flush_prefix();
        chr_bank = val & 3;
    } else if (mapper_id == 46) { /* Rumble Station */
        raster_flush_prefix();
        m46_regs[1] = val;
    } else if (mapper_id == 144) { /* Death Race */
        prg_bank = val & 3;
        set_chr_bank((val >> 4) & 15);
    } else if (mapper_id == 173) { /* Idea-Tek */
        raster_flush_prefix();
        m173_out = m173_r & 3;
    } else if (mapper_id == 156) { /* Daou */
        if ((addr & 0xc000) == 0xc000) {
            u8 r = (u8)(addr & 0x1f);
            if (r < 0x10) {
                u8 i = (u8)((r & 3) | ((r & 8) >> 1));
                raster_flush_prefix();
                m156_chr[i] = (r & 4) ? (u16)((m156_chr[i] & 0xff) | ((val & 3) << 8))
                    : (u16)((m156_chr[i] & 0x300) | val);
            } else if (r == 0x10)
                m156_prg = val & 0x7f;
            else if (r == 0x14)
                set_mirror((val & 1) ? 0 : 1); /* 0: CIRAM A10 = PPU A10 */
        }
    } else if (mapper_id == 253) { /* Waixing */
        if (addr >= 0xb000 && addr <= 0xe00f) {
            u8 i = (u8)(((addr >> 12) - 0xb) * 2 + ((addr >> 3) & 1)), hi = (addr & 4) != 0;
            raster_flush_prefix();
            vrc4_chr[i] = hi ? (u16)((vrc4_chr[i] & 0x00f) | ((val & 0x1f) << 4))
                : (u16)((vrc4_chr[i] & 0x1f0) | (val & 15));
            if (i == 0) {
                u8 lo = (u8)vrc4_chr[0];
                if (lo == 0xc8)
                    m253_vlock = 0;
                else if (lo == 0x88)
                    m253_vlock = 1;
            }
        } else if ((addr & 0xf00c) == 0x8000)
            m253_prg[0] = val;
        else if ((addr & 0xf00c) == 0xa000)
            m253_prg[1] = val;
        else if ((addr & 0xf00c) == 0x9000)
            set_mirror((val & 3) == 0 ? 1 : (val & 3) == 1 ? 0 : (val & 3));
        else if ((addr & 0xf000) == 0xf000)
            vrc4_write(addr, val);
    } else if (mapper_id == 41) { /* Caltron 6-in-1 */
        if ((m41_outer & 4) && (val & 3) != chr_bank) {
            raster_flush_prefix();
            chr_bank = val & 3;
        }
    } else if (mapper_id == 7) { /* AxROM */
        prg_bank = val & 7;
        set_mirror((val & 16) ? 3 : 2);
    } else if (mapper_id == 446) {
        if (m446_h3001())
            h3001_write(addr, val);
        else
            prg_bank = val;
    } else if (mapper_id == 11) { /* Color Dreams */
        prg_bank = val & 3;
        set_chr_bank((val >> 4) & 15);
    } else if (mapper_id == 66) { /* GxROM */
        prg_bank = (val >> 4) & 3;
        set_chr_bank(val & 3);
    }
}
#include "famicom_disk.h"
/* The cartridge counters that count CPU cycles, at the start of each one. */
static u8 board_counts; /* this board counts CPU cycles; set at load */
static void mapper_cpu_tick(void) {
    u32 cycles = 1;
    if (oc_left || !board_counts) return;
    if (mapper_id == 20) {
        fds_tick();
        return;
    }
    if (mapper_id == 105 && m105_state && !(mmc1_chr0 & 0x10)) {
        u32 target = 0x20000000u | ((u32)M105_DIP << 25);
        if (m105_counter < target && m105_counter + cycles >= target) mapper_irq = 1;
        m105_counter += cycles;
    }
    if (mapper_id == 18 && (ss_irq_ctrl & 1))
        while (cycles--) {
            u16 mask = (ss_irq_ctrl & 8) ? 0x000f
                : (ss_irq_ctrl & 4) ? 0x00ff
                : (ss_irq_ctrl & 2) ? 0x0fff
                : 0xffff;
            u16 low = ss_counter & mask;
            if (!low) {
                low = mask;
                mapper_irq = 1;
            } else
                low--;
            ss_counter = (u16)((ss_counter & ~mask) | low);
        }
    if (mapper_id == 67 && (s3_ctrl & 0x10) && !s3_counter--) {
        mapper_irq = 1;
        s3_ctrl &= 1; /* it stops there */
    }
    if ((mapper_id == 24 || mapper_id == 26 || mapper_id == 529 || mapper_id == 253
         || mapper_id == 23 || mapper_id == 25)
        && (vrc6_irq_control & 2))
        while (cycles--) {
            u8 clock = (vrc6_irq_control & 4) != 0;
            if (!clock) {
                vrc6_irq_prescaler -= 3;
                if (vrc6_irq_prescaler <= 0) {
                    vrc6_irq_prescaler += 341;
                    clock = 1;
                }
            }
            if (clock) {
                if (vrc6_irq_counter == 255) {
                    vrc6_irq_counter = vrc6_irq_latch;
                    mapper_irq = 1;
                } else
                    vrc6_irq_counter++;
            }
        }
    if (mapper_id == 16 && fcg_irq_enabled) {
        /* An IRQ while the counter holds 0, checked before each M2
         * decrement. */
        if (fcg_counter < cycles) mapper_irq = 1;
        fcg_counter = (u16)(fcg_counter - cycles);
    }
    if (mapper_id == 446 && fcg_irq_enabled && fcg_counter && !--fcg_counter) mapper_irq = 1;
    if (mapper_id == 168 && !rc168_hold) {
        /* /IRQ follows the counter's 1024s bit: on for 1024 M2 cycles, off
         * for 1024. */
        rc168_counter = (u16)(rc168_counter + cycles);
        mapper_irq = (rc168_counter >> 10) & 1;
    }
    if (mapper_id == 69 && (fme_regs[13] & 0x80))
        while (cycles--) {
            if (fme_counter-- == 0 && (fme_regs[13] & 1)) mapper_irq = 1;
        }
}
/* MMC5 can show its RAM in $8000-$DFFF: bit 7 of a bank says ROM. */
static u8 mmc5_prg_is_ram(u16 addr) {
    u8 slot = (addr - 0x8000) >> 13, r;
    if (mmc5_prg_mode == 0 || slot == 3 || (mmc5_prg_mode == 1 && slot >= 2)) return 0;
    if (mmc5_prg_mode == 1 || (mmc5_prg_mode == 2 && slot < 2))
        r = mmc5_prg[2];
    else
        r = mmc5_prg[slot + 1];
    return !(r & 0x80);
}

/* Where in the cartridge's RAM an address points: $6000 has its own bank,
 * and $8000 on may hold RAM too. */
static u32 mmc5_ram_offset(u16 addr) {
    u8 bank, slot;
    if (addr < 0x8000)
        bank = mmc5_prg[0] & 7;
    else {
        slot = (addr - 0x8000) >> 13;
        if (mmc5_prg_mode == 1 || (mmc5_prg_mode == 2 && slot < 2))
            bank = (mmc5_prg[2] & 6) + (slot & 1);
        else
            bank = mmc5_prg[slot + 1] & 7;
    }
    if (mmc5_ram_config == 1 || mmc5_ram_config == 2) bank &= 4;
    return ((u32)bank << 13) | (addr & 0x1fff);
}
/* Whether the Zapper sees light: the beam passed a bright dot near where it
 * points within the last 19 to 26 lines, the longer the brighter. The picture
 * holds this frame's lines down to the last one finished. */
static u8 gun_sees(void) {
    if (scanline >= 240 || gun_x < 0 || gun_y < 0) return 0;
    for (s32 y = gun_y - 3; y <= gun_y + 3; y++) {
        s32 age = scanline - y;
        if (y < 0 || age < 1 || age > 26) continue;
        for (s32 x = gun_x - 3; x <= gun_x + 3; x++) {
            u32 dot, light;
            if (x < 0 || x >= SCREEN_W) continue;
            dot = framebuffer[y * SCREEN_W + x];
            light = ((dot & 255) * 77 + (dot >> 8 & 255) * 150 + (dot >> 16 & 255) * 29) >> 8;
            if (light >= 85 && age <= (light >= 224 ? 26 : light >= 160 ? 24 : 19)) return 1;
        }
    }
    return 0;
}
/* What the second port's other wires say: light missing and the trigger, or
 * the paddle's button and its turn, highest bit first and inverted. A pad's
 * buttons come on the first wire at the same time, as on the Famicom, where
 * such devices had a port of their own. */
static u8 port2_extras(void) {
    if (gun_on) return (u8)((gun_sees() ? 0 : 0x08) | (gun_trigger ? 0x10 : 0));
    if (paddle_on) {
        u8 bit = paddle_shift & 0x80 ? 0 : 0x10;
        paddle_shift = (u8)(paddle_shift << 1);
        return (u8)(bit | (paddle_fire ? 0x08 : 0));
    }
    return 0;
}
/* The strobe takes in every pad's buttons. With a Four Score, pads 3 and 4
 * follow 1 and 2, then a mark that says it is there. */
static void controllers_latch(void) {
    controller_shift = controller_state;
    controller2_shift = controller2_state;
    four_shift[0] = controller_state | (u32)four_pads[0] << 8 | 0xFF080000u;
    four_shift[1] = controller2_state | (u32)four_pads[1] << 8 | 0xFF040000u;
    paddle_shift = paddle_turn;
}
/* One button a read: A, B, Select, Start, up, down, left, right, then ones. */
static u8 controller_read(u8 port) {
    if (controller_strobe) controllers_latch();
    if (four_score) {
        u8 bit = four_shift[port] & 1;
        four_shift[port] = four_shift[port] >> 1 | 0x80000000u;
        return (u8)(bit | 0x40);
    }
    u8 *shift = port ? &controller2_shift : &controller_shift;
    u8 r = *shift & 1;
    if (port) r |= port2_extras();
    *shift = (u8)((*shift >> 1) | 0x80);
    return (u8)(r | 0x40); /* Upper open-bus bits remain approximate. */
}
/* What the CPU reads at an address, with whatever else the read sets off. */
static u8 cpu_read_value(u16 addr) {
    if (bus_flat_mode) return bus_flat_memory[addr];
    if (addr < 0x2000) return cpu_ram[addr & 0x07FF];
    if (addr < 0x4000) return ppu_read_register((u8)(addr & 7));
    if (addr <= 0x4017) {
        if (addr == 0x4015) {
            apu_catch_up();
            return apu_read_status();
        }
        if (addr == 0x4016) return controller_read(0);
        if (addr == 0x4017) return controller2_connected ? controller_read(1) : 0;
        return cpu_data_bus;
    }
    if (mapper_id == 20 && addr < 0x8000) {
        if (addr >= 0x6000) return mmc1_banked_ram[addr - 0x6000];
        if (addr >= 0x4030 && addr <= 0x4033) return fds_read(addr);
        if (addr >= 0x4040 && addr <= 0x4097) return fds_sound_read(addr, cpu_data_bus);
        return cpu_data_bus;
    }
    if (mapper_id == 19 && addr >= 0x4800 && addr < 0x6000) {
        if (addr < 0x5000) {
            u8 pos = n163_addr & 0x7f, value = N163_CHIP[pos];
            if ((n163_addr & 0x80) && pos < 0x7f) n163_addr++;
            return value;
        }
        if (addr < 0x5800) return (u8)n163_irq_counter;
        return (u8)(n163_irq_counter >> 8);
    }
    if (mapper_id == 228 && addr >= 0x4020 && addr < 0x6000)
        return (u8)((cpu_data_bus & 0xf0) | m228_ram[addr & 3]);
    if (mapper_id == 173 && (addr & 0xe100) == 0x4100)
        return (u8)((cpu_data_bus & 0xf0) | (((m173_s ^ m173_inv) & 1) << 3) | (m173_r & 7));
    if (mmc3_variant == 12 && (addr & 0xe100) == 0x4100)
        return (u8)((cpu_data_bus & 0xfe) | M12_LANG);
    if (mapper_id == 5 && addr >= 0x5000 && addr <= 0x5fff) {
        if (addr == 0x5010) {
            u8 x = (mmc5_pcm_irq && (mmc5_pcm_control & 0x80)) ? 0x80 : 0;
            mmc5_pcm_irq = 0;
            return x;
        }
        if (addr == 0x5015) return (mmc5_pulse[0].len ? 1 : 0) | (mmc5_pulse[1].len ? 2 : 0);
        if (addr == 0x5204) {
            u8 r = (mmc5_irq_pending ? 0x80 : 0) | (mmc5_inframe ? 0x40 : 0);
            mmc5_irq_pending = mapper_irq = 0;
            return r;
        }
        if (addr == 0x5205) return (u8)(mmc5_mult[0] * mmc5_mult[1]);
        if (addr == 0x5206) return (u8)((mmc5_mult[0] * mmc5_mult[1]) >> 8);
        if (addr >= 0x5c00 && mmc5_exmode >= 2) return mmc5_exram[addr & 1023];
        return 0;
    }
    if (addr >= 0x6000 && addr <= 0x7FFF) {
        if (!prg_ram_here(addr)) {
            /* Some games check that the VRC2's bit holds what they wrote. */
            u8 bit = (mapper_id == 23 || mapper_id == 25) && board_sub == 3 && addr < 0x7000;
            return bit ? (u8)((cpu_data_bus & 0xfe) | (vrc4_ctrl & 1)) : cpu_data_bus;
        }
        if (mapper_id == 19) return n163_save[addr & 0x1fff];
        /* the board's three solder pads, all open */
        if (mmc3_variant == 115 && (addr & 0xe003) == 0x6002) return cpu_data_bus & 0xf8;
        if (mapper_id == 76 || mapper_id == 64 || mapper_id == 206 || mapper_id == 446
            || mmc3_variant == 47 || mmc3_variant == 37 || mmc3_variant == 115
            || mmc3_variant == 268)
            return cpu_data_bus;
        if (mapper_id == 16 && fcg_board == 153)
            return fcg_ram_en ? prg_ram[addr - 0x6000] : cpu_data_bus;
        if (mapper_id == 16)
            return fcg_eeprom ? (u8)((ee_out << 4) | (cpu_data_bus & 0xef)) : cpu_data_bus;
        if (mmc6_mode) {
            if (addr < 0x7000 || !(mmc3_select & 0x20) || !(mmc6_protect & 0xa0))
                return cpu_data_bus;
            u8 read = (addr & 0x0200) ? (mmc6_protect & 0x80) : (mmc6_protect & 0x20);
            return read ? prg_ram[addr & 0x3ff] : 0;
        }
        if (mapper_id == 69) {
            u8 reg = fme_regs[8];
            if (!(reg & 0x40))
                return prg_rom[((u32)(reg & 0x3f) % (prg_banks * 2)) * 0x2000 + (addr & 0x1fff)];
            if (!(reg & 0x80)) return cpu_data_bus;
        }
        if (mapper_id == 5) {
            u32 off = mmc5_ram_offset(addr);
            return ((mmc5_ram_config == 1 || mmc5_ram_config == 3) && off >= 0x8000)
                ? 0
                : mmc5_ram[off];
        }
        if ((mapper_id == 24 || mapper_id == 26) && !(vrc6_b003 & 0x80)) return 0;
        if ((mapper_id == 18 || mapper_id == 210) && !(ss_ram & 1)) return cpu_data_bus;
        if (mapper_id == 68 && !(s4_prg & 0x10)) return cpu_data_bus;
        if (mapper_id == 1 && mmc1_ram_disabled()) return cpu_data_bus;
        if (mapper_id == 1 && mmc1_ram_mode) return mmc1_banked_ram[mmc1_ram_offset(addr)];
        return prg_ram[addr & prg_ram_mask];
    }
    if (addr >= 0x8000) {
        u32 mo = mapper_id == 5 ? mmc5_ram_offset(addr) : 0;
        u8 r = (mapper_id == 5 && mmc5_prg_is_ram(addr))
            ? (((mmc5_ram_config == 1 || mmc5_ram_config == 3) && mo >= 0x8000) ? 0 : mmc5_ram[mo])
            : mapper_id == 20 ? (addr < 0xE000 ? mmc1_banked_ram[addr - 0x6000]
                                               : fds_bios[addr & 0x1fff])
            : prg_read_raw(addr);
        for (u32 k = 0; k < rom_cheat_count; k++)
            if (rom_cheats[k].addr == addr
                && (rom_cheats[k].compare < 0 || rom_cheats[k].compare == r)) {
                r = rom_cheats[k].value;
                break;
            }
        if (mapper_id == 5 && addr < 0xc000 && (mmc5_pcm_control & 1)) mmc5_pcm_write(r);
        if (mapper_id == 234 && addr >= 0xff80) m234_access(addr, r);
        return r;
    }
    return cpu_data_bus; /* nothing there: the last byte on the bus */
}
/* $4015 is read inside the CPU and doesn't reach the bus. */
static u8 cpu_read_raw(u16 addr) {
    u8 result = cpu_read_value(addr);
    if (addr != 0x4015) cpu_data_bus = result;
    return result;
}
/* What a CPU write does: RAM, the PPU, the sound chip, then the boards'
 * registers and RAM below $8000. */
static void cpu_write_mapped(u16 addr, u8 val) {
    cpu_data_bus = val;
    if (bus_flat_mode) {
        bus_flat_memory[addr] = val;
        return;
    }
    if (addr < 0x2000) {
        cpu_ram[addr & 0x07FF] = val;
        return;
    }
    if (addr < 0x4000) {
        ppu_write_register((u8)(addr & 7), val);
        return;
    }
    if (addr <= 0x4017) {
        if (addr == 0x4014) {
            dma_page = val;
            dma_pending = 1;
            return;
        }
        if (addr == 0x4016) {
            u8 next = val & 1;
            if (next || controller_strobe) controllers_latch();
            controller_strobe = next;
            return;
        }
        apu_write(addr, val);
        return;
    }
    if (mapper_id == 20) {
        if (addr >= 0x6000 && addr < 0xE000)
            mmc1_banked_ram[addr - 0x6000] = val;
        else if (addr >= 0x4020 && addr <= 0x4026)
            fds_write(addr, val);
        else if (addr >= 0x4040 && addr <= 0x408A)
            fds_sound_write(addr, val);
        return;
    }
    if (mapper_id == 19 && addr >= 0x4800 && addr < 0x6000) {
        if (addr < 0x5000) {
            u8 pos = n163_addr & 0x7f;
            N163_CHIP[pos] = val;
            if ((n163_addr & 0x80) && pos < 0x7f) n163_addr++;
        } else if (addr < 0x5800) {
            n163_irq_counter = (n163_irq_counter & 0x7f00) | val;
            mapper_irq = 0;
        } else {
            n163_irq_counter = (n163_irq_counter & 0x00ff) | ((u16)(val & 0x7f) << 8);
            n163_irq_enable = val >> 7;
            mapper_irq = 0;
        }
        return;
    }
    if (mapper_id == 5 && addr >= 0x5000 && addr <= 0x5fff) {
        /* The registers the picture is drawn from. */
        if (addr == 0x5101 || (addr >= 0x5104 && addr <= 0x5107)
            || (addr >= 0x5120 && addr <= 0x5130) || (addr >= 0x5200 && addr <= 0x5202))
            raster_flush_prefix();
        if (addr >= 0x5000 && addr <= 0x5007) {
            u8 idx = addr & 3, ch = (addr >> 2) & 1;
            if (idx != 1) pulse_write(&mmc5_pulse[ch], idx, val);
        } else if (addr == 0x5010)
            mmc5_pcm_control = val & 0x81;
        else if (addr == 0x5011 && !(mmc5_pcm_control & 1))
            mmc5_pcm_write(val);
        else if (addr == 0x5015) {
            for (u8 i = 0; i < 2; i++) {
                mmc5_pulse[i].enable = (val >> i) & 1;
                if (!mmc5_pulse[i].enable) mmc5_pulse[i].len = 0;
            }
        } else if (addr == 0x5100)
            mmc5_prg_mode = val & 3;
        else if (addr == 0x5101)
            mmc5_chr_mode = val & 3;
        else if (addr == 0x5102)
            mmc5_prot1 = val & 3;
        else if (addr == 0x5103)
            mmc5_prot2 = val & 3;
        else if (addr == 0x5104)
            mmc5_exmode = val & 3;
        else if (addr == 0x5105)
            mmc5_nt = val;
        else if (addr == 0x5106)
            mmc5_fill = val;
        else if (addr == 0x5107)
            mmc5_fillattr = val & 3;
        else if (addr >= 0x5113 && addr <= 0x5117)
            mmc5_prg[addr - 0x5113] = val;
        else if (addr >= 0x5120 && addr <= 0x512b) {
            u8 i = addr - 0x5120;
            mmc5_chr[i] = ((u16)mmc5_upper << 8 | val) << (3 - mmc5_chr_mode);
            mmc5_lastchr = sprite_size_16 && i >= 8;
        } else if (addr == 0x5130)
            mmc5_upper = val & 3;
        else if (addr == 0x5200)
            mmc5_split_ctrl = val;
        else if (addr == 0x5201)
            mmc5_split_scroll = val;
        else if (addr == 0x5202)
            mmc5_split_bank = val;
        else if (addr == 0x5203)
            mmc5_irq_target = val;
        else if (addr == 0x5204) {
            mmc5_irq_enable = val & 0x80;
            mapper_irq = (mmc5_irq_pending && mmc5_irq_enable) ? 1 : 0;
        } else if (addr == 0x5205 || addr == 0x5206)
            mmc5_mult[addr - 0x5205] = val;
        else if (addr >= 0x5c00 && mmc5_exmode != 3)
            mmc5_exram[addr & 1023] = val;
        return;
    }
    if (mapper_id == 173 && (addr & 0xe100) == 0x4100) {
        switch (addr & 3) {
            case 0:
                m173_r = m173_inc ? (u8)((m173_r + 1) & 7) : m173_inv ? (u8)(~m173_p & 7) : m173_p;
                break;
            case 1:
                raster_flush_prefix();
                m173_inv = val & 1;
                break;
            case 2:
                m173_s = (val >> 3) & 1;
                m173_p = val & 7;
                break;
            case 3: m173_inc = val & 1; break;
        }
        return;
    }
    if ((mmc3_variant == 47 || mmc3_variant == 37) && addr >= 0x6000 && addr < 0x8000) {
        if ((mmc3_a001 & 0xc0) == 0x80) {
            raster_flush_prefix();
            m47_block = val & (mmc3_variant == 37 ? 7 : 1);
        }
        return;
    }
    if (mmc3_variant == 115 && addr >= 0x6000 && addr < 0x8000) {
        raster_flush_prefix();
        if (!(addr & 2)) outer_regs[addr & 1] = val;
        return;
    }
    if (mmc3_variant == 268 && addr >= 0x6000 && addr < 0x8000) {
        u8 i = addr & 7, locked = (outer_regs[3] & 0x90) == 0x80;
        if (addr >= 0x7000 || i > 5 || (locked && i != 2)) return;
        raster_flush_prefix();
        if (i == 2 && (outer_regs[2] & 0x80)) val = (outer_regs[2] & 0xf0) | (val & 15);
        outer_regs[i] = val;
        return;
    }
    if (mapper_id == 446 && addr >= 0x5000 && addr < 0x8000) {
        if (addr > 0x5006 || (outer_regs[0] & 0x80)) return;
        raster_flush_prefix();
        outer_regs[addr & 7] = val;
        if (addr == 0x5004 && !m446_h3001()) set_mirror(val & 1);
        return;
    }
    if (mapper_id == 46 && addr >= 0x6000 && addr < 0x8000) {
        raster_flush_prefix();
        m46_regs[0] = val;
        return;
    }
    if (mapper_id == 41 && addr >= 0x6000 && addr < 0x6800) {
        raster_flush_prefix();
        m41_outer = (u8)(addr & 0x3f);
        set_mirror((m41_outer & 0x20) ? 0 : 1);
        return;
    }
    if (mapper_id == 228 && addr >= 0x4020 && addr < 0x6000) {
        m228_ram[addr & 3] = val & 15;
        return;
    }
    if (mmc3_variant == 12 && (addr & 0xe100) == 0x4100) {
        if (m12_outer != val) raster_flush_prefix();
        m12_outer = val;
        return;
    }
    if (mapper_id == 16 && addr >= 0x6000 && addr <= 0x7fff) {
        if (fcg_board == 153 && fcg_ram_en)
            prg_ram[addr - 0x6000] = val;
        else if (fcg_board == 16)
            fcg_write(addr, val, 0);
        return;
    }
    if (mapper_id == 79 && (addr & 0xe100) == 0x4100) {
        prg_bank = (val >> 3) & 1;
        set_chr_bank(val & 7);
        return;
    }
    if (addr >= 0x6000 && addr <= 0x7FFF) {
        if (mapper_id == 34 && mapper34_nina && addr >= 0x7ffd) {
            if (addr == 0x7ffd)
                prg_bank = val & 1;
            else {
                raster_flush_prefix();
                mmc3_regs[addr - 0x7ffe] = val & 15;
            }
        }
        if (mapper_id == 87) { /* Jaleco, Konami: the bank's two bits are swapped */
            set_chr_bank((u8)((val & 1) << 1 | (val >> 1 & 1)));
            return;
        }
        if (mapper_id == 184) { /* Sunsoft-1: the second bank is always one of the upper four */
            raster_flush_prefix();
            mmc3_regs[0] = val & 7;
            mmc3_regs[1] = (val >> 4 & 3) | 4;
            return;
        }
        if (!prg_ram_here(addr)) {
            if ((mapper_id == 23 || mapper_id == 25) && board_sub == 3 && addr < 0x7000)
                vrc4_ctrl = val & 1;
            return;
        }
        if (mapper_id == 85 && !(vrc7_ctrl & 0x80)) return;
        if (mapper_id == 19) {
            if ((n163_control & 0xf0) == 0x40 && !(n163_control & (1 << ((addr - 0x6000) >> 11))))
                n163_save[addr & 0x1fff] = val;
            return;
        }
        if (mapper_id == 76 || mapper_id == 64 || mapper_id == 206) return;
        if (mmc6_mode) {
            if (addr < 0x7000 || !(mmc3_select & 0x20)) return;
            u8 mask = (addr & 0x0200) ? 0xc0 : 0x30;
            if ((mmc6_protect & mask) == mask) prg_ram[addr & 0x3ff] = val;
            return;
        }
        if (mapper_id == 5 && (mmc5_prot1 != 2 || mmc5_prot2 != 1)) return;
        if (mapper_id == 69 && ((fme_regs[8] & 0xc0) != 0xc0)) return;
        if ((mapper_id == 24 || mapper_id == 26) && !(vrc6_b003 & 0x80)) return;
        /* chip enable and write enable */
        if ((mapper_id == 18 || mapper_id == 210) && ss_ram != 3) return;
        if (mapper_id == 68 && !(s4_prg & 0x10)) return;
        if (mapper_id == 1 && mmc1_ram_disabled()) return;
        if (mapper_id == 1 && mmc1_ram_mode) {
            mmc1_banked_ram[mmc1_ram_offset(addr)] = val;
            return;
        }
        if (mapper_id == 5) {
            u32 off = mmc5_ram_offset(addr);
            if (!((mmc5_ram_config == 1 || mmc5_ram_config == 3) && off >= 0x8000))
                mmc5_ram[off] = val;
        } else
            prg_ram[addr & prg_ram_mask] = val;
        return;
    }
    if (addr >= 0x8000) {
        if (mapper_id == 5) {
            if (mmc5_prg_is_ram(addr) && mmc5_prot1 == 2 && mmc5_prot2 == 1) {
                u32 off = mmc5_ram_offset(addr);
                if (!((mmc5_ram_config == 1 || mmc5_ram_config == 3) && off >= 0x8000))
                    mmc5_ram[off] = val;
            }
        } else
            mapper_write(addr, val);
        return;
    }
}

/* A write itself, without its place in time. */
static void cpu_write_raw(u16 addr, u8 val) {
    if (addr >= 0x4000) apu_catch_up();
    cpu_write_mapped(addr, val);
    if (addr >= 0x4000) {
        sound_changed = 1;
        prg_map_ok = 0;
    }
}
/* Edge detector is sampled once per CPU cycle, after the first PPU dot.
 * nmi_sampled stores the previous sampled *asserted* level (physical NMI is
 * active low). */
static void nmi_clock(void) {
    u8 asserted = vblank_flag && (ppuctrl & 0x80);
    if (asserted && !nmi_sampled) nmi_pending = 1;
    nmi_sampled = asserted;
}
/* The interrupt line is held by the cartridge, the frame counter or the sample
 * channel. */
static void irq_clock(void) {
    irq_sampled = (irq_pending || mapper_irq || apu_frame_irq || dmc_irq
                   || (mapper_id == 5 && mmc5_pcm_irq && (mmc5_pcm_control & 0x80)))
                      ? 1
                      : 0;
}
/* One CPU cycle of overclock time: the picture, sound and cartridge stay
 * paused, but the CPU still samples its interrupt lines, and a $2007 read
 * still fills the read buffer (the PPU's three dots for it), or code that
 * copies data out of the PPU gets stale bytes (Burai Fighter copies code
 * into RAM so, and crashes running it). */
static void oc_cycle(void) {
    oc_left--;
    for (u32 i = 0; i < 3; i++)
        if (ppu_data_buf_delay && --ppu_data_buf_delay == 0) ppu_data_buf = ppu_data_buf_pending;
    irq_clock();
    nmi_clock();
}
/* A CPU cycle is three dots. Where in it each part is clocked decides what the
 * CPU sees of interrupts and flags. */
static void ppu_cpu_ticks(u32 cpu_ticks) {
    while (cpu_ticks--) {
        if (oc_left) {
            oc_cycle();
            continue;
        }
        ppu_tick(1);
        irq_clock();
        apu_clock();
        nmi_clock();
        ppu_tick(1);
        mmc3_m2_fall();
        ppu_tick(1);
        region_dot();
    }
}
/* The rest of the machine for one CPU cycle, after its read or write; also
 * keeps the interrupt lines as the CPU would see them in it (nmi_poll_snap). */
static void bus_clock(u16 addr, u8 val, u8 write) {
    if (!bus_active) return;
    if (bus_trace_len < 16)
        bus_trace[bus_trace_len++] = (u32)addr | ((u32)val << 16) | ((u32)write << 24);
    if (bus_slots < 16) {
        nmi_poll_snap[bus_slots] = nmi_pending;
        irq_poll_snap[bus_slots] = irq_sampled;
    }
    bus_slots++;
    if (oc_left) {
        oc_cycle();
        return;
    }
    if (ppu_cycle + 3 <= ppu_next && !ppu_data_buf_delay) {
        ppu_cycle += 3;
        ppu_total_dots += 3; /* three dots of nothing */
        irq_clock();
        apu_clock();
        nmi_clock();
        mmc3_m2_fall();
        region_dot();
        return;
    }
    ppu_tick(1);
    irq_clock();
    apu_clock();
    nmi_clock();
    ppu_tick(1);
    mmc3_m2_fall();
    ppu_tick(1);
    region_dot();
    if (bus_flat_mode && bus_flat_nmi_inject && bus_slots == bus_flat_nmi_inject) nmi_pending = 1;
}
/* The sample channel's DMA fetches a byte. */
static void dmc_get(void) {
    dmc_buffer = cpu_read_raw(dmc_address);
    dmc_buffer_full = 1;
    dmc_address = dmc_address == 0xffff ? 0x8000 : (u16)(dmc_address + 1);
    if (dmc_remaining && --dmc_remaining == 0) {
        if (dmc_control & 0x40)
            dmc_restart();
        else if (dmc_control & 0x80)
            dmc_irq = 1;
    }
    dmc_request = 0;
}

/* A cycle in which a transfer holds the CPU; the rest of the console goes
 * on. */
static void dma_tick(void) {
    mapper_cpu_tick();
    ppu_cpu_ticks(1);
    apu_catch_up();
    dma_stall_cycles++;
    dma_last_cycles++;
}
/* On NES-001, contiguous $4016/$4017 reads hold the controller clock
   asserted. Other CPU read side effects still occur on every held cycle. */
static void dma_dummy_read(u16 addr, u8 *joypad_held) {
    /* the PAL CPU doesn't disturb the controllers */
    if (pal && (addr == 0x4016 || addr == 0x4017)) return;
    if (addr == 0x4016 || (addr == 0x4017 && controller2_connected)) {
        if (!*joypad_held) cpu_read_raw(addr);
        *joypad_held = 1;
    } else {
        cpu_read_raw(addr);
        *joypad_held = 0;
    }
}
/* Sprite and sample DMA hold the CPU at its next read, which repeats meanwhile.
 * They share the cycles: reads on one half of the clock, sprite writes on the
 * other, and the sample's comes first. */
static void dma_halt(u16 halted_addr) {
    u8 oam_active = dma_pending, oam_data = 0, oam_has_data = 0, joypad_held = 0;
    u16 src = (u16)(dma_page << 8), index = 0;
    dma_pending = 0;
    dma_last_cycles = 0;
    apu_catch_up();
    /* First halted cycle overlaps both units when requested together. */
    if (dmc_request && !dmc_delay) {
        dmc_stage = 1;
        dmc_request = 0;
    }
    dma_dummy_read(halted_addr, &joypad_held);
    dma_tick();
    if (dmc_stage == 1) dmc_stage = 2;
    while (oam_active || dmc_stage || (dmc_request && !dmc_delay)) {
        if (!dmc_stage && dmc_request && !dmc_delay) {
            dmc_stage = 1;
            dmc_request = 0;
        }
        u8 get = apu_half_cycle ? 1 : 0;
        u8 did_dmc = 0, did_oam = 0;
        if (dmc_stage == 3 && get) {
            dmc_get();
            did_dmc = 1;
        } else if (oam_active && get && !oam_has_data) {
            oam_data = cpu_read_raw((u16)(src + index));
            oam_has_data = 1;
            did_oam = 1;
        } else if (oam_active && !get && oam_has_data) {
            cpu_data_bus = oam_data;
            ppu_write_register(4, oam_data);
            oam_has_data = 0;
            did_oam = 1;
            if (++index == 256) oam_active = 0;
        }
        if (!did_dmc && !did_oam)
            dma_dummy_read(halted_addr, &joypad_held);
        else
            joypad_held = 0;
        dma_tick();
        if (did_dmc) {
            dmc_stage = 0;
            /* If the output unit consumed this fetch on the same tick,
               keep the next reload request from being lost. */
            if (!dmc_buffer_full && dmc_remaining && !dmc_request) {
                dmc_request = 1;
                dmc_delay = apu_half_cycle ? 1 : 0;
            }
        } else if (dmc_stage == 1)
            dmc_stage = 2;
        else if (dmc_stage == 2)
            dmc_stage = 3;
    }
}
/* Every CPU cycle is a read or a write through these two. */
static u8 cpu_read(u16 addr) {
    if (bus_active && (dma_pending || (dmc_request && !dmc_delay))) dma_halt(addr);
    if (bus_active) mapper_cpu_tick();
    u8 val = cpu_read_raw(addr);
    bus_clock(addr, val, 0);
    return val;
}
static void cpu_write(u16 addr, u8 val) {
    if (bus_active) mapper_cpu_tick();
    cpu_write_raw(addr, val);
    bus_clock(addr, val, 1);
}
/* For tests that compare single instructions with recorded ones: the CPU
   alone, with 64 KiB of plain memory. */
EXPORT u32 nes_bus_flat_ptr(void) { return (u32)(unsigned long)bus_flat_memory; }
EXPORT void nes_bus_flat_begin(
    u32 start_pc, u32 reg_a, u32 reg_x, u32 reg_y, u32 reg_sp, u32 flags) {
    bus_flat_mode = 1;
    bus_flat_nmi_inject = 0;
    bus_active = 0;
    bus_slots = bus_overruns = bus_trace_len = 0;
    pc = (u16)start_pc;
    a = (u8)reg_a;
    x = (u8)reg_x;
    y = (u8)reg_y;
    sp = (u8)reg_sp;
    p = (u8)flags;
    nmi_pending = irq_pending = mapper_irq = apu_frame_irq = dmc_irq = 0;
    nmi_sampled = nmi_ready = irq_sampled = irq_ready = 0;
    irq_poll_i = p & FLAG_I;
    dma_pending = 0;
    cpu_cycles = 0;
    scanline = 0;
    ppu_cycle = 0;
    ppuctrl = ppumask = 0;
    vblank_flag = 0;
}
EXPORT void nes_bus_flat_inject_nmi(u32 slot) { bus_flat_nmi_inject = (u8)slot; }
EXPORT u32 nes_bus_trace_len(void) { return bus_trace_len; }
EXPORT u32 nes_bus_trace_at(u32 i) { return i < bus_trace_len ? bus_trace[i] : 0; }
EXPORT u32 nes_bus_overruns(void) { return bus_overruns; }
EXPORT u32 nes_dma_last_cycles(void) { return dma_last_cycles; }
/* Opcodes that always spend the extra cycle of indexing, not just when it
 * crosses a page: stores, and those that read, change and write. */
static u8 bus_index_always(void) {
    switch (bus_opcode) {
        case 0x9d:
        case 0x99:
        case 0x91:
        case 0x1e:
        case 0x3e:
        case 0x5e:
        case 0x7e:
        case 0xde:
        case 0xfe:
        case 0x13:
        case 0x1b:
        case 0x1f:
        case 0x33:
        case 0x3b:
        case 0x3f:
        case 0x53:
        case 0x5b:
        case 0x5f:
        case 0x73:
        case 0x7b:
        case 0x7f:
        case 0xd3:
        case 0xdb:
        case 0xdf:
        case 0xf3:
        case 0xfb:
        case 0xff:
        case 0x93:
        case 0x9b:
        case 0x9c:
        case 0x9e:
        case 0x9f: return 1;
        default: return 0;
    }
}
static u16 cpu_read16(u16 addr) {
    u8 lo = cpu_read(addr);
    u8 hi = cpu_read((u16)(addr + 1));
    return (u16)(lo | (hi << 8));
}

/* ------------------------------------------------------------------ */
/* CPU addressing                                                     */
/* ------------------------------------------------------------------ */
/* Each gives an instruction's address and makes the extra reads the 6502 does
 * on the way. */
static u8 fetch8(void) { return cpu_read(pc++); }
static u16 fetch16(void) {
    u8 lo = fetch8();
    u8 hi = fetch8();
    return (u16)(lo | (hi << 8));
}
static u16 addr_imm(void) {
    u16 a = pc;
    pc++;
    return a;
}
static u16 addr_zp(void) { return fetch8(); }
static u16 addr_zpx(void) {
    u8 z = fetch8();
    cpu_read(z);
    return (u8)(z + x);
}
static u16 addr_zpy(void) {
    u8 z = fetch8();
    cpu_read(z);
    return (u8)(z + y);
}
static u16 addr_abs(void) { return fetch16(); }
static u16 addr_abx(u8 *cross) {
    u16 b = fetch16();
    u16 a = (u16)(b + x);
    *cross = (b & 0xFF00) != (a & 0xFF00);
    if (*cross || bus_index_always()) cpu_read((u16)((b & 0xFF00) | (a & 0xFF)));
    return a;
}
static u16 addr_aby(u8 *cross) {
    u16 b = fetch16();
    u16 a = (u16)(b + y);
    *cross = (b & 0xFF00) != (a & 0xFF00);
    if (*cross || bus_index_always()) cpu_read((u16)((b & 0xFF00) | (a & 0xFF)));
    return a;
}
static u16 addr_indx(void) {
    u8 z = fetch8();
    cpu_read(z);
    u8 ptr = (u8)(z + x);
    u8 lo = cpu_read(ptr);
    u8 hi = cpu_read((u8)(ptr + 1));
    return (u16)(lo | ((u16)hi << 8));
}
static u16 addr_indy(u8 *cross) {
    u8 z = fetch8();
    u8 lo = cpu_read(z);
    u8 hi = cpu_read((u8)(z + 1));
    u16 b = (u16)(lo | ((u16)hi << 8));
    u16 a = (u16)(b + y);
    *cross = (b & 0xFF00) != (a & 0xFF00);
    if (*cross || bus_index_always()) cpu_read((u16)((b & 0xFF00) | (a & 0xFF)));
    return a;
}
/* JMP (addr): the 6502 doesn't carry into the high byte when the pointer is at
 * a page's end. */
static u16 addr_ind(void) {
    u16 ptr = fetch16();
    u8 lo = cpu_read(ptr);
    u8 hi = cpu_read((u16)((ptr & 0xFF00) | ((ptr + 1) & 0xFF)));
    return (u16)(lo | (hi << 8));
}

/* A branch taken costs a cycle, and one more into another page. */
static void branch(u8 cond, u32 *cycles) {
    s8 off = (s8)fetch8();
    if (cond) {
        u16 old = pc;
        cpu_read(pc);
        pc = (u16)(pc + off);
        *cycles += 1;
        if ((old & 0xFF00) != (pc & 0xFF00)) {
            cpu_read((old & 0xff00) | (pc & 0xff));
            *cycles += 1;
        }
    }
}
/* Read, change and write: the old value is written back first. */
#define RMW(addr, expr) \
    do { \
        u16 _a = (addr); \
        u8 _v = cpu_read(_a); \
        u8 _r = (expr); \
        cpu_write(_a, _v); \
        cpu_write(_a, _r); \
    } while (0)
#define LD(reg, addr) \
    do { \
        reg = cpu_read(addr); \
        set_zn(reg); \
    } while (0)
#define ST(val, addr) cpu_write(addr, val)
#define AND_OP(addr) \
    do { \
        a &= cpu_read(addr); \
        set_zn(a); \
    } while (0)
#define ORA_OP(addr) \
    do { \
        a |= cpu_read(addr); \
        set_zn(a); \
    } while (0)
#define EOR_OP(addr) \
    do { \
        a ^= cpu_read(addr); \
        set_zn(a); \
    } while (0)
#define ADC_OP(addr) op_adc(cpu_read(addr))
#define SBC_OP(addr) op_sbc(cpu_read(addr))
#define CMP_OP(addr) op_cmp(a, cpu_read(addr))
#define CPX_OP(addr) op_cmp(x, cpu_read(addr))
#define CPY_OP(addr) op_cmp(y, cpu_read(addr))
#define BIT_OP(addr) op_bit(cpu_read(addr))
#define ASL_OP(addr) RMW(addr, op_asl(_v))
#define LSR_OP(addr) RMW(addr, op_lsr(_v))
#define ROL_OP(addr) RMW(addr, op_rol(_v))
#define ROR_OP(addr) RMW(addr, op_ror(_v))
#define INC_OP(addr) RMW(addr, op_inc(_v))
#define DEC_OP(addr) RMW(addr, op_dec(_v))
/* Stable composite RMW opcodes: read, write old value, write new value,
   then apply the ALU operation to the new value. */
#define COMBO(addr, modify, action) \
    do { \
        u16 _a = (addr); \
        u8 _v = cpu_read(_a); \
        u8 _r = modify(_v); \
        cpu_write(_a, _v); \
        cpu_write(_a, _r); \
        action; \
    } while (0)
#define SLO(addr) COMBO(addr, op_asl, a |= _r; set_zn(a))
#define RLA(addr) COMBO(addr, op_rol, a &= _r; set_zn(a))
#define SRE(addr) COMBO(addr, op_lsr, a ^= _r; set_zn(a))
#define RRA(addr) COMBO(addr, op_ror, op_adc(_r))
#define DCP(addr) COMBO(addr, op_dec, op_cmp(a, _r))
#define ISC(addr) COMBO(addr, op_inc, op_sbc(_r))

/* IRQ/NMI entry performs real bus cycles. Vector selection can be hijacked
   by an NMI latched through cycle 4, before the status push. No interrupt
   polling takes place inside the entry sequence itself. */
static u32 interrupt_entry(u8 is_nmi) {
    bus_active = 1;
    bus_slots = 0;
    bus_trace_len = 0;
    bus_opcode = 0;
    dma_stall_cycles = 0;
    cpu_read(pc);
    cpu_read(pc);
    push16(pc);
    u16 vector = is_nmi ? 0xfffa : 0xfffe;
    if (!is_nmi && nmi_pending) {
        vector = 0xfffa;
        nmi_pending = 0;
    }
    push8((u8)((p & ~FLAG_B) | FLAG_U));
    p |= FLAG_I;
    irq_poll_i = FLAG_I;
    pc = cpu_read16(vector);
    if (bus_slots != 7) bus_overruns++;
    bus_active = 0;
    nmi_ready = irq_ready = 0;
    cpu_cycles += 7 + dma_stall_cycles;
    return 7 + dma_stall_cycles;
}
EXPORT void nes_bus_flat_irq(void) {
    if (bus_flat_mode) interrupt_entry(0);
}
/* Runs an instruction, or enters an interrupt, and returns its cycles. */
static u32 cpu_step(void) {
    if (nmi_ready) {
        nmi_ready = nmi_pending = 0;
        return interrupt_entry(1);
    }
    if (irq_ready) {
        irq_ready = 0;
        irq_pending = 0;
        return interrupt_entry(0);
    }

    bus_active = 1;
    bus_slots = 0;
    bus_trace_len = 0;
    bus_opcode = 0;
    dma_stall_cycles = 0;
    u8 old_i = p & FLAG_I;
    u8 op = fetch8();
    bus_opcode = op;
    u32 cycles = OPCODE_CYCLES[op];
    u8 cross = 0;

    switch (op) {
        /* ---- BRK / RTI / JSR / RTS / JMP ---- */
        case 0x00: { /* BRK */
            fetch8();
            push16(pc);
            /* NMI can hijack BRK vector selection after the PC is stacked. */
            u16 vector = 0xfffe;
            if (nmi_pending) {
                vector = 0xfffa;
                nmi_pending = 0;
            }
            push8((u8)(p | FLAG_B | FLAG_U));
            p |= FLAG_I;
            pc = cpu_read16(vector);
        } break;
        case 0x20: { /* JSR */
            u8 lo = fetch8();
            cpu_read(0x100 | sp);
            push16(pc);
            u8 hi = fetch8();
            pc = (u16)(lo | ((u16)hi << 8));
        } break;
        case 0x40: /* RTI */
            cpu_read(pc);
            cpu_read(0x100 | sp);
            p = (u8)((pull8() & ~FLAG_B) | FLAG_U);
            pc = pull16();
            break;
        case 0x4C: pc = fetch16(); break;
        case 0x6C: pc = addr_ind(); break;
        case 0x60: /* RTS */
            cpu_read(pc);
            cpu_read(0x100 | sp);
            pc = pull16();
            cpu_read(pc);
            pc++;
            break;

        /* ---- Stack / register ---- */
        case 0x08: /* PHP */
            cpu_read(pc);
            push8((u8)(p | FLAG_B | FLAG_U));
            break;
        case 0x28: /* PLP */
            cpu_read(pc);
            cpu_read(0x100 | sp);
            p = (u8)((pull8() & ~FLAG_B) | FLAG_U);
            break;
        case 0x48: /* PHA */
            cpu_read(pc);
            push8(a);
            break;
        case 0x68: /* PLA */
            cpu_read(pc);
            cpu_read(0x100 | sp);
            a = pull8();
            set_zn(a);
            break;
        case 0x18: p &= ~FLAG_C; break;
        case 0x38: p |= FLAG_C; break;
        case 0x58: p &= ~FLAG_I; break;
        case 0x78: p |= FLAG_I; break;
        case 0xB8: p &= ~FLAG_V; break;
        case 0xD8: p &= ~FLAG_D; break;
        case 0xF8: p |= FLAG_D; break;
        case 0x8A: /* TXA */
            a = x;
            set_zn(a);
            break;
        case 0x98: /* TYA */
            a = y;
            set_zn(a);
            break;
        case 0x9A: sp = x; break;
        case 0xA8: /* TAY */
            y = a;
            set_zn(y);
            break;
        case 0xAA: /* TAX */
            x = a;
            set_zn(x);
            break;
        case 0xBA: /* TSX */
            x = sp;
            set_zn(x);
            break;
        case 0xC8: /* INY */
            y++;
            set_zn(y);
            break;
        case 0xCA: /* DEX */
            x--;
            set_zn(x);
            break;
        case 0xE8: /* INX */
            x++;
            set_zn(x);
            break;
        case 0x88: /* DEY */
            y--;
            set_zn(y);
            break;

        /* ---- Branches ---- */
        case 0x10: branch(!(p & FLAG_N), &cycles); break;
        case 0x30: branch((p & FLAG_N) != 0, &cycles); break;
        case 0x50: branch(!(p & FLAG_V), &cycles); break;
        case 0x70: branch((p & FLAG_V) != 0, &cycles); break;
        case 0x90: branch(!(p & FLAG_C), &cycles); break;
        case 0xB0: branch((p & FLAG_C) != 0, &cycles); break;
        case 0xD0: branch(!(p & FLAG_Z), &cycles); break;
        case 0xF0: branch((p & FLAG_Z) != 0, &cycles); break;

        /* ---- Load / store ---- */
        case 0xA9: LD(a, addr_imm()); break;
        case 0xA5: LD(a, addr_zp()); break;
        case 0xB5: LD(a, addr_zpx()); break;
        case 0xAD: LD(a, addr_abs()); break;
        case 0xBD: /* LDA abs,X */
            LD(a, addr_abx(&cross));
            cycles += cross;
            break;
        case 0xB9: /* LDA abs,Y */
            LD(a, addr_aby(&cross));
            cycles += cross;
            break;
        case 0xA1: LD(a, addr_indx()); break;
        case 0xB1: /* LDA (zp),Y */
            LD(a, addr_indy(&cross));
            cycles += cross;
            break;

        case 0xA2: LD(x, addr_imm()); break;
        case 0xA6: LD(x, addr_zp()); break;
        case 0xB6: LD(x, addr_zpy()); break;
        case 0xAE: LD(x, addr_abs()); break;
        case 0xBE: /* LDX abs,Y */
            LD(x, addr_aby(&cross));
            cycles += cross;
            break;

        case 0xA0: LD(y, addr_imm()); break;
        case 0xA4: LD(y, addr_zp()); break;
        case 0xB4: LD(y, addr_zpx()); break;
        case 0xAC: LD(y, addr_abs()); break;
        case 0xBC: /* LDY abs,X */
            LD(y, addr_abx(&cross));
            cycles += cross;
            break;

        case 0x85: ST(a, addr_zp()); break;
        case 0x95: ST(a, addr_zpx()); break;
        case 0x8D: ST(a, addr_abs()); break;
        case 0x9D: ST(a, addr_abx(&cross)); break;
        case 0x99: ST(a, addr_aby(&cross)); break;
        case 0x81: ST(a, addr_indx()); break;
        case 0x91: ST(a, addr_indy(&cross)); break;
        case 0x86: ST(x, addr_zp()); break;
        case 0x96: ST(x, addr_zpy()); break;
        case 0x8E: ST(x, addr_abs()); break;
        case 0x84: ST(y, addr_zp()); break;
        case 0x94: ST(y, addr_zpx()); break;
        case 0x8C: ST(y, addr_abs()); break;

        /* ---- Logic / arithmetic ---- */
        case 0x29: AND_OP(addr_imm()); break;
        case 0x25: AND_OP(addr_zp()); break;
        case 0x35: AND_OP(addr_zpx()); break;
        case 0x2D: AND_OP(addr_abs()); break;
        case 0x3D: /* AND abs,X */
            AND_OP(addr_abx(&cross));
            cycles += cross;
            break;
        case 0x39: /* AND abs,Y */
            AND_OP(addr_aby(&cross));
            cycles += cross;
            break;
        case 0x21: AND_OP(addr_indx()); break;
        case 0x31: /* AND (zp),Y */
            AND_OP(addr_indy(&cross));
            cycles += cross;
            break;

        case 0x09: ORA_OP(addr_imm()); break;
        case 0x05: ORA_OP(addr_zp()); break;
        case 0x15: ORA_OP(addr_zpx()); break;
        case 0x0D: ORA_OP(addr_abs()); break;
        case 0x1D: /* ORA abs,X */
            ORA_OP(addr_abx(&cross));
            cycles += cross;
            break;
        case 0x19: /* ORA abs,Y */
            ORA_OP(addr_aby(&cross));
            cycles += cross;
            break;
        case 0x01: ORA_OP(addr_indx()); break;
        case 0x11: /* ORA (zp),Y */
            ORA_OP(addr_indy(&cross));
            cycles += cross;
            break;

        case 0x49: EOR_OP(addr_imm()); break;
        case 0x45: EOR_OP(addr_zp()); break;
        case 0x55: EOR_OP(addr_zpx()); break;
        case 0x4D: EOR_OP(addr_abs()); break;
        case 0x5D: /* EOR abs,X */
            EOR_OP(addr_abx(&cross));
            cycles += cross;
            break;
        case 0x59: /* EOR abs,Y */
            EOR_OP(addr_aby(&cross));
            cycles += cross;
            break;
        case 0x41: EOR_OP(addr_indx()); break;
        case 0x51: /* EOR (zp),Y */
            EOR_OP(addr_indy(&cross));
            cycles += cross;
            break;

        case 0x69: ADC_OP(addr_imm()); break;
        case 0x65: ADC_OP(addr_zp()); break;
        case 0x75: ADC_OP(addr_zpx()); break;
        case 0x6D: ADC_OP(addr_abs()); break;
        case 0x7D: /* ADC abs,X */
            ADC_OP(addr_abx(&cross));
            cycles += cross;
            break;
        case 0x79: /* ADC abs,Y */
            ADC_OP(addr_aby(&cross));
            cycles += cross;
            break;
        case 0x61: ADC_OP(addr_indx()); break;
        case 0x71: /* ADC (zp),Y */
            ADC_OP(addr_indy(&cross));
            cycles += cross;
            break;

        case 0xE9: SBC_OP(addr_imm()); break;
        case 0xE5: SBC_OP(addr_zp()); break;
        case 0xF5: SBC_OP(addr_zpx()); break;
        case 0xED: SBC_OP(addr_abs()); break;
        case 0xFD: /* SBC abs,X */
            SBC_OP(addr_abx(&cross));
            cycles += cross;
            break;
        case 0xF9: /* SBC abs,Y */
            SBC_OP(addr_aby(&cross));
            cycles += cross;
            break;
        case 0xE1: SBC_OP(addr_indx()); break;
        case 0xF1: /* SBC (zp),Y */
            SBC_OP(addr_indy(&cross));
            cycles += cross;
            break;

        case 0xC9: CMP_OP(addr_imm()); break;
        case 0xC5: CMP_OP(addr_zp()); break;
        case 0xD5: CMP_OP(addr_zpx()); break;
        case 0xCD: CMP_OP(addr_abs()); break;
        case 0xDD: /* CMP abs,X */
            CMP_OP(addr_abx(&cross));
            cycles += cross;
            break;
        case 0xD9: /* CMP abs,Y */
            CMP_OP(addr_aby(&cross));
            cycles += cross;
            break;
        case 0xC1: CMP_OP(addr_indx()); break;
        case 0xD1: /* CMP (zp),Y */
            CMP_OP(addr_indy(&cross));
            cycles += cross;
            break;
        case 0xE0: CPX_OP(addr_imm()); break;
        case 0xE4: CPX_OP(addr_zp()); break;
        case 0xEC: CPX_OP(addr_abs()); break;
        case 0xC0: CPY_OP(addr_imm()); break;
        case 0xC4: CPY_OP(addr_zp()); break;
        case 0xCC: CPY_OP(addr_abs()); break;
        case 0x24: BIT_OP(addr_zp()); break;
        case 0x2C: BIT_OP(addr_abs()); break;

        /* ---- Shifts / RMW ---- */
        case 0x0A: a = op_asl(a); break;
        case 0x06: ASL_OP(addr_zp()); break;
        case 0x16: ASL_OP(addr_zpx()); break;
        case 0x0E: ASL_OP(addr_abs()); break;
        case 0x1E: ASL_OP(addr_abx(&cross)); break;
        case 0x4A: a = op_lsr(a); break;
        case 0x46: LSR_OP(addr_zp()); break;
        case 0x56: LSR_OP(addr_zpx()); break;
        case 0x4E: LSR_OP(addr_abs()); break;
        case 0x5E: LSR_OP(addr_abx(&cross)); break;
        case 0x2A: a = op_rol(a); break;
        case 0x26: ROL_OP(addr_zp()); break;
        case 0x36: ROL_OP(addr_zpx()); break;
        case 0x2E: ROL_OP(addr_abs()); break;
        case 0x3E: ROL_OP(addr_abx(&cross)); break;
        case 0x6A: a = op_ror(a); break;
        case 0x66: ROR_OP(addr_zp()); break;
        case 0x76: ROR_OP(addr_zpx()); break;
        case 0x6E: ROR_OP(addr_abs()); break;
        case 0x7E: ROR_OP(addr_abx(&cross)); break;
        case 0xE6: INC_OP(addr_zp()); break;
        case 0xF6: INC_OP(addr_zpx()); break;
        case 0xEE: INC_OP(addr_abs()); break;
        case 0xFE: INC_OP(addr_abx(&cross)); break;
        case 0xC6: DEC_OP(addr_zp()); break;
        case 0xD6: DEC_OP(addr_zpx()); break;
        case 0xCE: DEC_OP(addr_abs()); break;
        case 0xDE: DEC_OP(addr_abx(&cross)); break;

        /* ---- Stable unofficial composite RMW instructions ---- */
        case 0x03: SLO(addr_indx()); break;
        case 0x07: SLO(addr_zp()); break;
        case 0x0F: SLO(addr_abs()); break;
        case 0x13: SLO(addr_indy(&cross)); break;
        case 0x17: SLO(addr_zpx()); break;
        case 0x1B: SLO(addr_aby(&cross)); break;
        case 0x1F: SLO(addr_abx(&cross)); break;
        case 0x23: RLA(addr_indx()); break;
        case 0x27: RLA(addr_zp()); break;
        case 0x2F: RLA(addr_abs()); break;
        case 0x33: RLA(addr_indy(&cross)); break;
        case 0x37: RLA(addr_zpx()); break;
        case 0x3B: RLA(addr_aby(&cross)); break;
        case 0x3F: RLA(addr_abx(&cross)); break;
        case 0x43: SRE(addr_indx()); break;
        case 0x47: SRE(addr_zp()); break;
        case 0x4F: SRE(addr_abs()); break;
        case 0x53: SRE(addr_indy(&cross)); break;
        case 0x57: SRE(addr_zpx()); break;
        case 0x5B: SRE(addr_aby(&cross)); break;
        case 0x5F: SRE(addr_abx(&cross)); break;
        case 0x63: RRA(addr_indx()); break;
        case 0x67: RRA(addr_zp()); break;
        case 0x6F: RRA(addr_abs()); break;
        case 0x73: RRA(addr_indy(&cross)); break;
        case 0x77: RRA(addr_zpx()); break;
        case 0x7B: RRA(addr_aby(&cross)); break;
        case 0x7F: RRA(addr_abx(&cross)); break;
        case 0xC3: DCP(addr_indx()); break;
        case 0xC7: DCP(addr_zp()); break;
        case 0xCF: DCP(addr_abs()); break;
        case 0xD3: DCP(addr_indy(&cross)); break;
        case 0xD7: DCP(addr_zpx()); break;
        case 0xDB: DCP(addr_aby(&cross)); break;
        case 0xDF: DCP(addr_abx(&cross)); break;
        case 0xE3: ISC(addr_indx()); break;
        case 0xE7: ISC(addr_zp()); break;
        case 0xEF: ISC(addr_abs()); break;
        case 0xF3: ISC(addr_indy(&cross)); break;
        case 0xF7: ISC(addr_zpx()); break;
        case 0xFB: ISC(addr_aby(&cross)); break;
        case 0xFF: ISC(addr_abx(&cross)); break;

        /* Stable unofficial load/store, immediate ALU and NOP operations. */
        case 0xA3: { /* LAX (zp,X) */
            u8 v = cpu_read(addr_indx());
            a = x = v;
            set_zn(v);
        } break;
        case 0xA7: { /* LAX zp */
            u8 v = cpu_read(addr_zp());
            a = x = v;
            set_zn(v);
        } break;
        case 0xAF: { /* LAX abs */
            u8 v = cpu_read(addr_abs());
            a = x = v;
            set_zn(v);
        } break;
        case 0xB3: { /* LAX (zp),Y */
            u8 v = cpu_read(addr_indy(&cross));
            a = x = v;
            set_zn(v);
            cycles += cross;
        } break;
        case 0xB7: { /* LAX zp,Y */
            u8 v = cpu_read(addr_zpy());
            a = x = v;
            set_zn(v);
        } break;
        case 0xBF: { /* LAX abs,Y */
            u8 v = cpu_read(addr_aby(&cross));
            a = x = v;
            set_zn(v);
            cycles += cross;
        } break;
        case 0x83: ST(a & x, addr_indx()); break;
        case 0x87: ST(a & x, addr_zp()); break;
        case 0x8F: ST(a & x, addr_abs()); break;
        case 0x97: ST(a & x, addr_zpy()); break;
        case 0x0B: /* ANC */
        case 0x2B:
            a &= cpu_read(addr_imm());
            set_zn(a);
            p = (p & ~FLAG_C) | ((a >> 7) & FLAG_C);
            break;
        case 0x4B: /* ALR */
            a &= cpu_read(addr_imm());
            a = op_lsr(a);
            cycles = 2;
            break;
        case 0x6B: /* ARR */
            a &= cpu_read(addr_imm());
            a = op_ror(a);
            p = (p & ~(FLAG_C | FLAG_V)) | ((a >> 6) & 1) | (((a ^ (a << 1)) & 0x40) ? FLAG_V : 0);
            cycles = 2;
            break;
        case 0xCB: { /* AXS */
            u8 v = cpu_read(addr_imm()), ax = a & x;
            x = (u8)(ax - v);
            p = (p & ~FLAG_C) | (ax >= v ? FLAG_C : 0);
            set_zn(x);
        } break;
        case 0xEB: SBC_OP(addr_imm()); break;

        /* Unstable unofficial stores (SHA/SHX/SHY/TAS): the value is ANDed with
           the base address's high byte + 1, and on a page cross that value also
           replaces the high byte of the address. LAS, ANE and LXA use the
           common "magic constant" of 0xEE / 0xFF as most emulators do. */
        case 0x93: { /* SHA (zp),Y */
            u8 z = fetch8();
            u8 lo = cpu_read(z), hi = cpu_read((u8)(z + 1));
            u16 b = (u16)(lo | (hi << 8)), t = (u16)(b + y);
            cpu_read((u16)((b & 0xFF00) | (t & 0xFF)));
            u8 v = (u8)(a & x & (hi + 1));
            if ((b ^ t) & 0xFF00) t = (u16)((t & 0xFF) | (v << 8));
            cpu_write(t, v);
        } break;
        case 0x9F: /* SHA abs,Y */
        case 0x9B: /* TAS abs,Y */
        case 0x9C: /* SHY abs,X */
        case 0x9E: { /* SHX abs,Y */
            u16 b = fetch16();
            u8 idx = op == 0x9C ? x : y;
            u16 t = (u16)(b + idx);
            cpu_read((u16)((b & 0xFF00) | (t & 0xFF)));
            u8 src = op == 0x9C ? y : op == 0x9E ? x : (u8)(a & x);
            if (op == 0x9B) sp = (u8)(a & x);
            u8 v = (u8)(src & ((b >> 8) + 1));
            if ((b ^ t) & 0xFF00) t = (u16)((t & 0xFF) | (v << 8));
            cpu_write(t, v);
        } break;
        case 0xBB: { /* LAS abs,Y */
            u8 v = (u8)(cpu_read(addr_aby(&cross)) & sp);
            a = x = sp = v;
            set_zn(v);
            cycles += cross;
        } break;
        case 0x8B: { /* ANE */
            u8 v = cpu_read(addr_imm());
            a = (u8)((a | 0xEE) & x & v);
            set_zn(a);
        } break;
        case 0xAB: { /* LXA */
            u8 v = cpu_read(addr_imm());
            a = x = v;
            set_zn(a);
        } break;
        case 0x1A:
        case 0x3A:
        case 0x5A:
        case 0x7A:
        case 0xDA:
        case 0xFA: cpu_read(pc); break;
        case 0x80:
        case 0x82:
        case 0x89:
        case 0xC2:
        case 0xE2: cpu_read(addr_imm()); break;
        case 0x04:
        case 0x44:
        case 0x64: cpu_read(addr_zp()); break;
        case 0x14:
        case 0x34:
        case 0x54:
        case 0x74:
        case 0xD4:
        case 0xF4: cpu_read(addr_zpx()); break;
        case 0x0C: cpu_read(addr_abs()); break;
        case 0x1C:
        case 0x3C:
        case 0x5C:
        case 0x7C:
        case 0xDC:
        case 0xFC:
            cpu_read(addr_abx(&cross));
            cycles += cross;
            break;

        /* ---- NOP ---- */
        case 0xEA: break;

        default:
            /* The few that stop a real 6502: passed over here. */
            unknown_opcodes++;
            emu_note("illegal-opcode", op);
            pc = (u16)(pc + (OPCODE_LEN[op] - 1));
            cycles = OPCODE_CYCLES[op];
            break;
    }

    /* Cycles the instruction didn't use the bus for are reads too. */
    while (bus_slots < cycles) cpu_read(pc);
    if (bus_slots > cycles) {
        bus_overruns++;
        cycles = bus_slots;
    }
    /* Interrupt line state sampled at the end of the penultimate CPU cycle.
       Taken branches poll before operand fetch, and again on page crossing. */
    if (op == 0x00) {
        nmi_ready = 0;
        irq_ready = 0;
    } else if ((op & 0x1f) == 0x10) {
        nmi_ready = nmi_poll_snap[1];
        irq_ready = irq_poll_snap[1];
        if (cycles == 4) {
            nmi_ready |= nmi_poll_snap[3];
            irq_ready |= irq_poll_snap[3];
        }
    } else {
        nmi_ready = nmi_poll_snap[cycles - 1];
        irq_ready = irq_poll_snap[cycles - 1];
    }
    if ((op == 0x58 || op == 0x78 || op == 0x28) ? old_i : (p & FLAG_I)) irq_ready = 0;
    bus_active = 0;
    cycles += dma_stall_cycles;
    irq_poll_i = (op == 0x58 || op == 0x78 || op == 0x28) ? old_i : (p & FLAG_I);
    cpu_cycles += cycles;
    return cycles;
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */
/* Power on. */
EXPORT void nes_init(void) {
    mem_set(cpu_ram, 0xFF, sizeof(cpu_ram));
    /* A power-on pattern often seen in Famicom consoles; a few games read
     * it. */
    cpu_ram[0x08] = 0xF7;
    cpu_ram[0x09] = 0xEF;
    cpu_ram[0x0A] = 0xDF;
    cpu_ram[0x0F] = 0xBF;
    mem_zero(prg_ram, sizeof(prg_ram));
    /* Famicom Jump II freezes if its WRAM powers on all zero (it does on
       hardware too, until a reset); start a new save filled with $FF. */
    if (fcg_board == 153) mem_set(prg_ram, 0xFF, sizeof(prg_ram));
    fcg_ram_en = 0;
    mem_zero(n163_save, sizeof(n163_save));
    mem_zero(n163_banks, sizeof(n163_banks));
    mem_zero(n163_prg, sizeof(n163_prg));
    n163_addr = n163_control = n163_irq_enable = n163_audio_cycle = 0;
    n163_audio_channel = 7;
    n163_irq_counter = 0;
    n163_audio_sample = 0;
    mem_zero(mmc1_banked_ram, sizeof(mmc1_banked_ram));
    mem_zero(mmc5_ram, sizeof(mmc5_ram));
    mem_zero(chr_ram, sizeof(chr_ram));
    mem_zero(vram, sizeof(vram));
    mem_zero(palette_ram, sizeof(palette_ram));
    mem_zero(oam, sizeof(oam));
    mem_zero(framebuffer, sizeof(framebuffer));
    mem_zero(audio_buf, sizeof(audio_buf));
    mem_zero(&pulse1, sizeof(pulse1));
    mem_zero(&pulse2, sizeof(pulse2));
    mem_zero(mmc5_pulse, sizeof(mmc5_pulse));
    mmc5_pcm_control = mmc5_pcm_level = mmc5_pcm_irq = 0;
    mmc5_audio_frame = 0;
    mem_zero(&triangle, sizeof(triangle));
    mem_zero(&noise, sizeof(noise));
    noise.shift = 1;

    a = x = y = 0;
    sp = 0xFD;
    p = FLAG_I | FLAG_U;
    bus_active = bus_opcode = 0;
    bus_slots = bus_overruns = bus_trace_len = 0;
    nmi_pending = irq_pending = 0;
    nmi_sampled = nmi_ready = irq_sampled = irq_ready = 0;
    irq_poll_i = FLAG_I;
    prg_bank = 0;
    chr_bank = 0;
    mmc1_shift = 0x10;
    mmc1_control = 0x0c;
    mmc1_chr0 = mmc1_chr1 = mmc1_prg = 0;
    mmc1_a12 = cpu_data_bus = 0;
    mmc1_last_valid = 0;
    mmc1_last_bus_cycle = 0;
    mmc3_select = mmc3_latch = mmc3_counter = mmc3_reload = mmc3_enabled = 0;
    mem_zero(mmc3_regs, sizeof(mmc3_regs));
    mmc6_protect = 0;
    mem_zero(rambo_regs, sizeof(rambo_regs));
    rambo_mode = rambo_prescaler = rambo_delay = rambo_low = 0;
    s5b_reset();
    fme_select = 0;
    fme_counter = 0;
    mapper_irq = 0;
    mem_zero(fme_regs, sizeof(fme_regs));
    mmc5_prg_mode = mmc5_chr_mode = 3;
    mem_zero(mmc5_prg, sizeof(mmc5_prg));
    mmc5_prg[4] = 0xff;
    mmc5_nt = mmc5_exmode = mmc5_fill = mmc5_fillattr = mmc5_upper = mmc5_lastchr =
        mmc5_chr_context = 0;
    mmc5_split_ctrl = mmc5_split_scroll = mmc5_split_bank = 0;
    mmc5_prot1 = mmc5_prot2 = 3;
    mmc5_irq_target = mmc5_irq_enable = mmc5_irq_pending = mmc5_inframe = 0;
    mem_zero(mmc5_chr, sizeof(mmc5_chr));
    mem_zero(mmc5_exram, sizeof(mmc5_exram));
    mem_zero(mmc5_mult, sizeof(mmc5_mult));
    mem_zero(mmc2_chr, sizeof(mmc2_chr));
    mmc2_latch[0] = mmc2_latch[1] = 1;
    mem_zero(vrc6_chr, sizeof(vrc6_chr));
    vrc6_prg16 = vrc6_prg8 = vrc6_b003 = 0;
    vrc6_irq_latch = vrc6_irq_counter = vrc6_irq_control = 0;
    vrc6_irq_prescaler = 341;
    mem_zero(vrc6_sound, sizeof(vrc6_sound));
    mem_zero(vrc6_timer, sizeof(vrc6_timer));
    mem_zero(vrc6_phase, sizeof(vrc6_phase));
    vrc6_saw_acc = vrc6_audio_control = 0;
    mem_zero(vrc7_prg, sizeof(vrc7_prg));
    mem_zero(vrc7_chr, sizeof(vrc7_chr));
    vrc7_ctrl = vrc7_addr = vrc7_div = 0;
    vrc7_irq_latch = vrc7_irq_counter = vrc7_irq_control = 0;
    vrc7_irq_prescaler = 341;
    vrc7_audio_sample = 0;
    if (mapper_id == 85) {
        vrc7_sound.vibrato = 0;
        vrc7_audio_reset();
    }
    if (mapper_id == 7) mirror_mode = 2;
    mmc3_acc_prescaler = 0;
    rc168_hold = 0;
    m228_addr = 0x8000;
    if (mapper_id == 228) mirror_mode = 1; /* as if $8000 were written with 0 */
    if (mapper_id == 20) fds_reset();
    mem_zero(m389_regs, sizeof(m389_regs));
    if (mapper_id == 389 || mapper_id == 41) mirror_mode = 1; /* registers cleared: vertical */
    mmc3_a001 = 0;
    mem_zero(ss_prg, sizeof(ss_prg));
    mem_zero(ss_chr, sizeof(ss_chr));
    ss_ram = ss_irq_ctrl = 0;
    ss_reload = ss_counter = 0;
    m12_outer = 0;
    m41_outer = 0;
    m46_regs[0] = m46_regs[1] = 0;
    mem_zero(m156_chr, sizeof(m156_chr));
    m156_prg = 0;
    if (mapper_id == 156) mirror_mode = 2; /* one-screen until $C014 */
    m105_state = 0;
    m105_counter = 0;
    if (mapper_id == 152 || (mapper_id == 78 && board_sub == 1)) mirror_mode = 2;
    chr_off = mapper_id != 185 ? 0 : board_sub ? board_sub != 4 : 2;
    vrc4_ctrl = s3_ctrl = 0;
    s3_counter = 0;
    m173_p = m173_r = m173_s = m173_inv = m173_inc = m173_out = 0;
    m253_prg[0] = m253_prg[1] = 0;
    m253_vlock = 0;
    m47_block = 0;
    mem_zero(outer_regs, sizeof(outer_regs));
    if (mapper_id == 446) m253_prg[1] = 1; /* H3001 games count on it */
    mem_zero(s4_chr, sizeof(s4_chr));
    mem_zero(s4_nt, sizeof(s4_nt));
    s4_ctrl = s4_prg = 0;
    m529_prg = 0;
    mem_zero(vrc4_chr, sizeof(vrc4_chr));
    m232_block = 0;
    mem_zero(m234_regs, sizeof(m234_regs));
    if (mapper_id == 234) m234_sync();
    mem_zero(fcg_chr, sizeof(fcg_chr));
    fcg_irq_enabled = 0;
    fcg_counter = fcg_latch = 0;
    ee_scl = ee_sda = ee_out = 1;
    ee_mode = EE_IDLE;
    ee_k = ee_shift = ee_addr = ee_ack = ee_next = 0;
    rc168_protect = 1;
    rc168_counter = 0;
    dma_pending = dma_page = 0;
    dma_stall_cycles = dma_last_cycles = 0;
    cpu_cycles = 0;
    unknown_opcodes = 0;

    v = t = scanline_start_v = 0;
    raster_prefix_len = raster_origin_x = 0;
    fine_x = write_latch = 0;
    ppuctrl = ppumask = oam_addr = 0;
    ppu_data_buf = ppu_data_buf_pending = ppu_data_buf_delay = ppu_io_latch = 0;
    ppu_total_dots = 0;
    mmc3_low_m2 = 0;
    mmc3_a12 = 0;
    mmc3_spr_valid = 0;
    mmc3_spr_bits = mmc3_prerender_bits = 0xff;
    mem_zero(ppu_io_expiry, sizeof(ppu_io_expiry));
    vblank_flag = sprite0_hit = sprite_overflow = suppress_vblank = 0;
    eval_n = eval_m = eval_count = eval_data = eval_done = 0;
    bg_pattern_base_hi = spr_pattern_base_hi = sprite_size_16 = 0;
    vram_increment = 1;
    /* Start in V-Blank, where a frame starts here. */
    scanline = 241;
    ppu_cycle = 2;
    pal_dots = 0;
    frame_count = 0;
    frame_odd = odd_skip_armed = 0;
    ppu_data_writes = ppu_addr_writes = ppu_ctrl_writes = ppu_scroll_writes = 0;

    controller_state = controller_shift = controller2_state = controller2_shift =
        controller2_connected = controller_strobe = 0;
    four_shift[0] = four_shift[1] = paddle_shift = 0;
    dmc_enable = dmc_irq = dmc_level = dmc_control = dmc_addr_reg = dmc_len_reg = 0;
    dmc_address = dmc_remaining = dmc_timer = 0;
    dmc_buffer = dmc_buffer_full = dmc_shift = 0;
    dmc_bits = 8;
    dmc_silence = 1;
    dmc_request = dmc_delay = dmc_stage = 0;
    apu_half_cycle = apu_irq_inhibit = 0;
    sound_sum = sound_in = sound_out = 0;
    sound_phase = sound_at = sound_primed = 0;
    mem_zero(sound_past, sizeof(sound_past));
    /* As if $4017 had been written 9 cycles before the first instruction. */
    apu_frame_cycles = 6;
    apu_frame_mode = 0;
    apu_frame_irq = 0;
    apu_frame_reset_delay = apu_frame_new_mode = 0;
    apu_sample_acc = 0;
    apu_sample_idx = 0;

    ppu_next = 0;
    eval_dot = 1;
    prg_map_ok = 0;
    sound_changed = 1;
    apu_quiet = apu_owed = 0;
    pc = cpu_read16(0xFFFC);
}

/* Reset does not erase powered CPU, cartridge, nametable or palette RAM.
   MMC5 ETROM can have volatile PRG RAM outside the battery-save view.
   Preserve backing bytes rather than just exported save or mapped windows.
   OAM is not preserved because its state on reset is unspecified; register,
   mapper and startup-timing behavior remain approximate. */
EXPORT void nes_soft_reset(void) {
    u8 cpu_before[sizeof(cpu_ram)];
    u8 cart_before[sizeof(mmc5_ram)];
    u8 chr_before[sizeof(chr_ram)];
    u8 nt_before[sizeof(vram)];
    u8 palette_before[sizeof(palette_ram)];
    u8 *cart = mapper_id == 19 ? n163_save
        : mapper_id == 5 ? mmc5_ram
        : (mapper_id == 20 || (mapper_id == 1 && mmc1_ram_mode)) ? mmc1_banked_ram
        : prg_ram;
    u32 cart_len = mapper_id == 19 ? sizeof(n163_save)
        : mapper_id == 5 ? sizeof(mmc5_ram)
        : (mapper_id == 20 || (mapper_id == 1 && mmc1_ram_mode)) ? sizeof(mmc1_banked_ram)
        : sizeof(prg_ram);
    mem_copy(cpu_before, cpu_ram, sizeof(cpu_before));
    mem_copy(cart_before, cart, cart_len);
    mem_copy(chr_before, chr_ram, sizeof(chr_before));
    mem_copy(nt_before, vram, sizeof(nt_before));
    mem_copy(palette_before, palette_ram, sizeof(palette_before));
    u8 keep_a = a, keep_x = x, keep_y = y, keep_p = p, keep_sp = sp;
    u8 keep_mode = apu_frame_new_mode, keep_inhibit = apu_irq_inhibit,
       keep_linear = triangle.reg[0], keep_halt = triangle.halt;
    nes_init();
    /* The CPU keeps its registers but for 3 off the stack pointer and
       interrupts off; $4017 gets its last value again, and the triangle
       channel's halt flag isn't touched. */
    a = keep_a;
    x = keep_x;
    y = keep_y;
    p = keep_p | FLAG_I;
    sp = (u8)(keep_sp - 3);
    irq_poll_i = FLAG_I;
    apu_frame_mode = apu_frame_new_mode = keep_mode;
    apu_irq_inhibit = keep_inhibit;
    triangle.reg[0] = keep_linear;
    triangle.halt = keep_halt;
    mem_copy(cpu_ram, cpu_before, sizeof(cpu_before));
    mem_copy(cart, cart_before, cart_len);
    mem_copy(chr_ram, chr_before, sizeof(chr_before));
    mem_copy(vram, nt_before, sizeof(nt_before));
    mem_copy(palette_ram, palette_before, sizeof(palette_before));
}

/* A frame, from V-Blank to V-Blank. */
EXPORT void nes_run_frame(void) {
    u32 start_frame = frame_count;
    apu_sample_idx = 0;
    /* A loaded state or a new volume may have changed what these stand for. */
    sound_changed = 1;
    ppu_next = 0;
    prg_map_ok = 0;
    apu_quiet = 0;
    left_blank = 0;
    u32 backdrop = fb_color(ppu_palette_read(0));
    for (u32 i = 0; i < SCREEN_W * SCREEN_H; i++) framebuffer[i] = backdrop;

    if (mapper_id == 20) {
        fds_frame();
        while (frame_count == start_frame) {
            if (pc == FDS_HOOK && fds_hook_ok) fds_choose_side();
            cpu_step();
        }
    }
    while (frame_count == start_frame) cpu_step();
    apu_catch_up();
}
EXPORT u32 nes_get_framebuffer_ptr(void) { return (u32)(u64)&framebuffer[0]; }
EXPORT u32 nes_get_audio_buffer_ptr(void) { return (u32)(u64)&audio_buf[0]; }
EXPORT u32 nes_get_audio_sample_count(void) { return apu_sample_idx; }
/* The memory the battery keeps, wherever the board has it. */
EXPORT u32 nes_get_prgram_ptr(void) {
    return (u32)(u64)(fcg_eeprom ? &ee_data[0]
        : mapper_id == 168 ? &chr_ram[0x8000]
        : mapper_id == 19 ? &n163_save[0]
        : mapper_id == 5 ? &mmc5_ram[0]
        : mapper_id == 1 && mmc1_ram_mode == 1 ? &mmc1_banked_ram[0x2000]
        : mapper_id == 1 && mmc1_ram_mode == 2 ? &mmc1_banked_ram[0]
        : &prg_ram[0]);
}

/* How many bytes of that are the save. */
EXPORT u32 nes_get_prgram_size(void) {
    return fcg_eeprom ? 128u
        : mapper_id == 168 ? 0x8000
        : mapper_id == 19 ? 0x2080
        : mmc6_mode ? 0x400
        : mapper_id == 5 ? (mmc5_save_size ? mmc5_save_size : 0x10000)
        : mapper_id == 1 && mmc1_ram_mode == 2 ? 0x8000
        : prg_ram_mask + 1u;
}
EXPORT void nes_set_input(u8 val) { controller_state = val; }
/* Bit 8 attaches a standard pad; D0..7 carry A,B,Select,Start,U,D,L,R. */
EXPORT void nes_set_input2(u32 val) {
    controller2_state = (u8)val;
    controller2_connected = (val & 0x100) != 0;
}
/* A Four Score, with the buttons of pads 3 and 4. */
EXPORT void nes_set_four(u32 on, u32 pad3, u32 pad4) {
    four_score = on != 0;
    four_pads[0] = (u8)pad3;
    four_pads[1] = (u8)pad4;
}
/* A Zapper in port 2: where it points (-1: away from the picture). */
EXPORT void nes_set_gun(u32 on, s32 x, s32 y, u32 trigger) {
    gun_on = on != 0;
    gun_x = x;
    gun_y = y;
    gun_trigger = trigger != 0;
}
/* Arkanoid's paddle in port 2: how far it is turned, as it reports it. */
EXPORT void nes_set_paddle(u32 on, u32 turn, u32 fire) {
    paddle_on = on != 0;
    paddle_turn = (u8)turn;
    paddle_fire = fire != 0;
}
/* What follows is for test tools. */
EXPORT u32 nes_get_unknown_opcode_count(void) { return unknown_opcodes; }
EXPORT u32 nes_get_frame_count(void) { return frame_count; }
EXPORT u16 nes_get_pc(void) { return pc; }
EXPORT u8 nes_get_prg_bank(void) { return prg_bank; }
EXPORT u8 nes_cpu_peek(u16 addr) { return cpu_read(addr); }
/* Developer test hook; writes through the emulated CPU bus. */
EXPORT void nes_cpu_poke(u16 addr, u8 val) { cpu_write(addr, val); }
EXPORT u8 nes_get_ppu_status(void) { return ppu_read_register(2); }
EXPORT u8 nes_get_sprite0_hit(void) { return sprite0_hit; }
EXPORT u32 nes_get_rom_ptr(void) { return (u32)(u64)&rom_input[0]; }
EXPORT u32 nes_get_rom_len(void) { return rom_len; }
EXPORT u8 nes_ppu_peek(u16 addr) { return ppu_vram_read(addr); }
EXPORT u8 nes_get_ppuctrl(void) { return ppuctrl; }
EXPORT u8 nes_get_ppumask(void) { return ppumask; }
EXPORT u16 nes_get_v(void) { return v; }
EXPORT u16 nes_get_t(void) { return t; }
EXPORT u8 nes_get_fine_x(void) { return fine_x; }
EXPORT s32 nes_get_scanline(void) { return scanline; }
EXPORT s32 nes_get_ppu_cycle(void) { return ppu_cycle; }
EXPORT u32 nes_get_cpu_ram_ptr(void) { return (u32)(u64)&cpu_ram[0]; }
EXPORT u8 nes_get_a(void) { return a; }
EXPORT u8 nes_get_x(void) { return x; }
EXPORT u8 nes_get_y(void) { return y; }
EXPORT u8 nes_get_sp(void) { return sp; }
EXPORT u8 nes_get_p(void) { return p; }
EXPORT u64 nes_get_cpu_cycles(void) { return cpu_cycles; }
EXPORT u16 nes_get_scanline_start_v(void) { return scanline_start_v; }
EXPORT u32 nes_get_chr_ram_ptr(void) { return (u32)(u64)&chr_ram[0]; }
EXPORT u32 nes_get_ppu_data_writes(void) { return ppu_data_writes; }
EXPORT u32 nes_get_ppu_addr_writes(void) { return ppu_addr_writes; }
EXPORT u32 nes_get_ppu_ctrl_writes(void) { return ppu_ctrl_writes; }
EXPORT u32 nes_get_ppu_scroll_writes(void) { return ppu_scroll_writes; }
EXPORT u16 nes_step(void) {
    cpu_step();
    return pc;
}
EXPORT u32 nes_get_vram_ptr(void) { return (u32)(u64)&vram[0]; }
EXPORT u32 nes_get_palette_ptr(void) { return (u32)(u64)&palette_ram[0]; }
EXPORT u32 nes_get_oam_ptr(void) { return (u32)(u64)&oam[0]; }

/* Only the NES 2.0 header says which console a game is for in a way that can
   be trusted; the host may know better from the file's name. */
EXPORT u32 nes_apply_region(void) {
    if (mapper_id == 20) { /* the disk system was only sold in Japan */
        pal = 0;
        pre_line = 261;
        return 0;
    }
    pal = region_choice ? region_choice == 2 : (rom_input[7] & 12) == 8 && (rom_input[12] & 3) == 1;
    pre_line = pal ? 311 : 261;
    return pal;
}

/* Starts a disk, whose sides become tracks. The adapter set fds_tracks. */
static u32 nes_load_disk(u32 len) {
    fds_sides = (len - fds_file_start) / FDS_SIDE;
    if (!fds_sides || fds_sides > FDS_SIDES_MAX) return 18;
    if (!fds_bios_ok) return 19;
    if (!fds_tracks) return 20;
    mapper_id = 20;
    nes_apply_region();
    prg_banks = 2;
    chr_ram_1k = 8;
    is_chr_ram = board_counts = 1;
    rom_len = len;
    for (u32 i = 0; i < fds_sides; i++)
        fds_make_track(i, rom_input + fds_file_start + i * FDS_SIDE);
    nes_init();
    return 0;
}

/* What the boards of Japanese games may have: 16 KiB program and 8 KiB picture
 * banks at most (0: picture RAM instead), and a bit for each submapper that is
 * known. Those without bit 0 come in kinds that only an NES 2.0 header names. */
typedef struct {
    u8 mapper, prg, chr, subs;
} BoardLimits;
static const BoardLimits board_limits[] = {
    { 23, 16, 64, 0x0f },  /* VRC4f, VRC4e, VRC2b */
    { 25, 16, 64, 0x0f },  /* VRC4b, VRC4d, VRC2c */
    { 67, 16, 16, 0x01 },  /* Sunsoft-3 */
    { 75, 8, 16, 0x01 },   /* VRC1 */
    { 78, 8, 16, 0x0a },   /* Cosmo Carrier, Holy Diver */
    { 87, 2, 4, 0x01 },
    { 93, 8, 0, 0x01 },    /* Sunsoft-2 on the 3R board */
    { 95, 8, 4, 0x01 },    /* Namco 3425 */
    { 152, 8, 16, 0x01 },
    { 180, 8, 0, 0x01 },
    { 184, 2, 4, 0x01 },   /* Sunsoft-1 */
    { 185, 2, 1, 0xf1 },   /* the value that turns the CHR chip on, plus 4 */
    { 210, 32, 32, 0x06 }, /* Namco 175 and 340 */
};
static const BoardLimits *find_board(void) {
    for (u32 i = 0; i < sizeof board_limits / sizeof board_limits[0]; i++)
        if (board_limits[i].mapper == mapper_id) return &board_limits[i];
    return 0;
}
/* Checks one of those boards against the header and sets it up. Returns 0, or
 * nes_load_rom's number for why not. */
static u32 load_board(const BoardLimits *board, u8 nes2, u8 submapper) {
    u8 battery = (rom_input[6] & 2) != 0, plain = nes2 ? rom_input[10] & 15 : 0,
       kept = nes2 ? rom_input[10] >> 4 : 0, size = plain | kept;
    u8 has_ram = mapper_id == 23 || mapper_id == 25 || (mapper_id == 210 && submapper == 1);
    if (rom_input[4] > board->prg || rom_input[5] > board->chr || (rom_input[6] & 8)
        || !rom_input[5] != !board->chr || (nes2 && rom_input[11] != (board->chr ? 0 : 7)))
        return 7;
    if ((plain && kept) || size > 7 || (nes2 && battery != (kept != 0))
        || (!has_ram && (size || battery)))
        return 7;
    prg_ram_mask = size ? (u16)((64u << size) - 1) : 0;
    if (has_ram && !nes2) prg_ram_mask = 0x1fff;
    board_sub = submapper;
    bus_conflict = mapper_id == 78 || mapper_id == 93 || mapper_id == 152 || mapper_id == 180
        || mapper_id == 185;
    if (mapper_id == 95) { /* a Namco 108 board that also picks the nametables */
        mapper_id = 206;
        board_sub = 95;
    }
    return 0;
}

/* An 8 KiB program chip appears twice in each 16 KiB, as on the cartridge. An
 * NES 2.0 header names that size as a power of two, with $34 and $0F. Stores
 * the program twice, as a plain 16 KiB game, and returns the new length. */
static u32 double_small_program(u32 len) {
    const u32 pictures = 16 + 0x2000;
    if (len < pictures || len + 0x2000 > ROM_CAPACITY) return len;
    for (u32 i = len; i-- > pictures;) rom_input[i + 0x2000] = rom_input[i];
    for (u32 i = 0; i < 0x2000; i++) rom_input[pictures + i] = rom_input[16 + i];
    rom_input[4] = 1;
    rom_input[9] = 0;
    return len + 0x2000;
}

/* Reads the header and starts the game. Returns 0, or a number for why not:
   a board or memory layout that isn't supported is refused rather than run
   wrong. */
EXPORT u32 nes_load_rom(u32 len) {
    if (len < 16 || len > ROM_CAPACITY) return 1;
    if (fds_is_disk(len)) return nes_load_disk(len);
    if (rom_input[0] != 'N' || rom_input[1] != 'E' || rom_input[2] != 'S' || rom_input[3] != 0x1a)
        return 2;
    u8 nes2 = (rom_input[7] & 12) == 8;
    if (nes2 && rom_input[9] == 0x0f && rom_input[4] == 0x34 && !(rom_input[6] & 0xf4)
        && rom_input[7] == 8 && !rom_input[8])
        len = double_small_program(len);
    if (nes2 && rom_input[9] != 0) return 3; /* extended ROM sizes not yet supported */
    if (rom_input[6] & 4) return 4;          /* trainer not supported */
    /* Old dumping tools left "DiskDude!" in the header, so its byte 7 means
     * nothing. */
    u8 diskdude = rom_input[7] == 'D' && rom_input[8] == 'i' && rom_input[9] == 's'
        && rom_input[10] == 'k' && rom_input[11] == 'D' && rom_input[12] == 'u'
        && rom_input[13] == 'd' && rom_input[14] == 'e' && rom_input[15] == '!';
    mapper_id = (u16)((rom_input[6] >> 4) | (diskdude ? 0 : (rom_input[7] & 0xf0))
                      | (nes2 ? (rom_input[8] & 15) << 8 : 0));
    u8 submapper = nes2 ? (rom_input[8] >> 4) : 0;
    const BoardLimits *board = find_board();
    if (board && !(board->subs >> submapper & 1)) return submapper ? 3 : 16;
    nes_apply_region();
    mmc6_mode = (mapper_id == 4 && nes2 && submapper == 1);
    if (submapper && !board
        && !(mmc6_mode || (mapper_id == 19 && submapper >= 3 && submapper <= 5)
            || (mapper_id == 446 && submapper == 3) || (mapper_id == 85 && submapper == 2)
            || ((mapper_id == 2 || mapper_id == 3 || mapper_id == 7 || mapper_id == 11)
                && submapper <= 2)
            || (mapper_id == 71 && submapper == 1) || (mapper_id == 1 && submapper == 5)
            || (mapper_id == 4 && submapper == 3) || (mapper_id == 34 && submapper <= 2)
            || (mapper_id == 16 && submapper == 4) || (mapper_id == 232 && submapper == 1)))
        return 3;
    mapper71_mirror_decode = mapper_id == 71 ? (nes2 ? (submapper == 1 ? 1 : 0) : 2) : 0;
    bus_conflict = (mapper_id == 66
        || (submapper == 2
            && (mapper_id == 2 || mapper_id == 3 || mapper_id == 7 || mapper_id == 11)));
    if (!board && mapper_id != 0 && mapper_id != 1 && mapper_id != 2 && mapper_id != 3
        && mapper_id != 4
        && mapper_id != 5 && mapper_id != 7 && mapper_id != 9 && mapper_id != 10 && mapper_id != 11
        && (mapper_id != 24 && mapper_id != 26) && mapper_id != 66 && mapper_id != 69
        && mapper_id != 71 && mapper_id != 76 && mapper_id != 64 && mapper_id != 19
        && mapper_id != 85 && mapper_id != 34 && mapper_id != 79 && mapper_id != 148
        && mapper_id != 118 && mapper_id != 159 && mapper_id != 168 && mapper_id != 206
        && mapper_id != 119 && mapper_id != 234 && mapper_id != 228 && mapper_id != 153
        && mapper_id != 18 && mapper_id != 68 && mapper_id != 12 && mapper_id != 13
        && mapper_id != 41 && mapper_id != 46 && mapper_id != 158 && mapper_id != 156
        && mapper_id != 144 && mapper_id != 105 && mapper_id != 173 && mapper_id != 253
        && mapper_id != 37 && mapper_id != 47 && mapper_id != 389 && mapper_id != 529
        && mapper_id != 16 && mapper_id != 232 && mapper_id != 115 && mapper_id != 268
        && mapper_id != 446)
        return 5;
    if (mapper_id == 446 && submapper != 3) return 3;
    /* The kinds of a board. Each stays 0 where it has no part. */
    mmc3_variant = (mapper_id == 4 && submapper == 3) ? 3 : 0;
    mmc1_serom = mapper_id == 1 && submapper == 5;
    mapper34_nina = 0;
    chr_ram_1k = 8;
    board_sub = 0;
    prg_ram_mask = 0x1fff;
    if (board) {
        u32 refused = load_board(board, nes2, submapper);
        if (refused) return refused;
    }
    if (mmc1_serom && rom_input[4] != 2) return 9;
    if (mapper_id == 118) {
        /* TxSROM: an MMC3 whose CHR registers also select nametables. */
        if (!rom_input[5] || (rom_input[6] & 8)) return 7;
        mapper_id = 4;
        mmc3_variant = 118;
    }
    rambo_tls = 0;
    if (mapper_id == 158) {
        mapper_id = 64;
        rambo_tls = 1;
    }
    if (mapper_id == 37 || mapper_id == 47) {
        /* PAL-ZZ, NES-QJ: up to 256 KiB each of PRG and CHR, no PRG RAM. */
        if (!rom_input[5] || rom_input[5] > 32 || rom_input[4] > 16 || (rom_input[6] & 0x0a)
            || (nes2 && (rom_input[10] || rom_input[11])))
            return 7;
        mmc3_variant = mapper_id;
        mapper_id = 4;
    }
    if (mapper_id == 115) {
        /* SFC-02B: up to 512 KiB each of PRG and CHR ROM; no PRG RAM. */
        if (!rom_input[5] || rom_input[5] > 64 || rom_input[4] > 32 || (rom_input[6] & 0x0a)
            || (nes2 && (rom_input[10] || rom_input[11])))
            return 7;
        mmc3_variant = 115;
        mapper_id = 4;
    }
    if (mapper_id == 268 || mapper_id == 446) {
        /* No PRG RAM. CHR RAM of 8 to 256 KiB; 268 may have ROM instead. */
        u8 size = rom_input[11];
        if ((rom_input[6] & 0x0a) || rom_input[10]
            || (rom_input[5] ? size || mapper_id == 446 || rom_input[5] > 128
                             : size < 7 || size > 12))
            return 7;
        if (size) chr_ram_1k = (u16)((64u << size) >> 10);
        if (mapper_id == 268) {
            mmc3_variant = 268;
            mapper_id = 4;
        }
    }
    {
        u8 battery = (rom_input[6] & 2) != 0, b10 = rom_input[10];
        u8 ram_ok = !nes2 || b10 == 0 || (!battery && b10 == 0x07) || (battery && b10 == 0x70);
        if (mapper_id == 156
            && (!rom_input[5] || rom_input[5] > 128 || rom_input[4] > 128 || (rom_input[6] & 8)
                || !ram_ok || (nes2 && rom_input[11])))
            return 7;
        if (mapper_id == 144
            && (!rom_input[5] || rom_input[5] > 16 || rom_input[4] > 8 || (rom_input[4] & 1)
                || (rom_input[6] & 0x0a) || (nes2 && (b10 || rom_input[11]))))
            return 7;
        if (mapper_id == 105
            && (rom_input[5] || rom_input[4] != 16 || (rom_input[6] & 0x0a)
                || (nes2 && (rom_input[11] != 0x07 || !(b10 == 0 || b10 == 0x07)))))
            return 7;
        if (mapper_id == 173
            && (!rom_input[5] || rom_input[5] > 4 || rom_input[4] > 2 || (rom_input[6] & 0x0a)
                || (nes2 && (b10 || rom_input[11]))))
            return 7;
        if (mapper_id == 253
            && (!rom_input[5] || rom_input[5] > 64 || rom_input[4] > 32 || (rom_input[6] & 8)
                || !ram_ok || (nes2 && rom_input[11] != 0x05)))
            return 7;
    }
    if (mapper_id == 12) {
        /* SL-5020B: MMC3A with 512 KiB CHR ROM; submapper 1 (FFE Magic Card
         * 4M) isn't supported. */
        if (!rom_input[5] || rom_input[5] > 64 || rom_input[4] > 32 || (rom_input[6] & 8)
            || (nes2 && (submapper || rom_input[11])))
            return 7;
        mapper_id = 4;
        mmc3_variant = 12;
    }
    if (mapper_id == 119) {
        /* TQROM: MMC3 with 64 KiB CHR ROM plus 8 KiB CHR RAM, no PRG RAM. */
        if (!rom_input[5] || rom_input[5] > 8 || rom_input[4] > 8 || (rom_input[6] & 0x0a))
            return 7;
        if (nes2 && (rom_input[10] || rom_input[11] != 0x07)) return 7;
        mapper_id = 4;
        mmc3_variant = 119;
    }
    if (mapper_id == 234
        && (!rom_input[5] || rom_input[4] > 32 || rom_input[5] > 64 || (rom_input[6] & 0x0a)
            || (nes2 && (rom_input[10] || rom_input[11]))))
        return 7;
    if (mapper_id == 234) bus_conflict = 1;
    if (mapper_id == 46
        && (!rom_input[5] || rom_input[5] > 128 || rom_input[4] > 64 || (rom_input[6] & 0x0a)
            || (nes2 && (rom_input[10] || rom_input[11]))))
        return 7;
    if (mapper_id == 41) {
        /* Caltron 6-in-1: up to 256 KiB PRG and 128 KiB CHR ROM, no PRG RAM. */
        if (!rom_input[5] || rom_input[5] > 16 || rom_input[4] > 16 || (rom_input[6] & 0x0a)
            || (nes2 && (rom_input[10] || rom_input[11])))
            return 7;
        bus_conflict = 1;
    }
    if (mapper_id == 13) {
        /* CPROM: 32 KiB PRG, 16 KiB CHR RAM, no PRG RAM, vertical mirroring,
         * bus conflicts. */
        if (rom_input[5] || rom_input[4] != 2 || (rom_input[6] & 0x0a)
            || (nes2 && (rom_input[10] || rom_input[11] != 0x08)))
            return 7;
        chr_ram_1k = 16;
        bus_conflict = 1;
    }
    { /* NES 2.0 boards, all checked against their documented maximums. */
        u8 battery = (rom_input[6] & 2) != 0, c = rom_input[11];
        /* SS88006: CHR ROM up to 256 KiB, PRG up to 512 KiB, optional 8 KiB
         * WRAM. */
        if (mapper_id == 18
            && (!rom_input[5] || rom_input[5] > 32 || rom_input[4] > 32 || (rom_input[6] & 8)
                || (nes2
                    && (rom_input[11]
                        || !(rom_input[10] == 0 || (!battery && rom_input[10] == 0x07)
                             || (battery && rom_input[10] == 0x70))))))
            return 7;
        /* Sunsoft-4: CHR ROM up to 256 KiB, PRG up to 256 KiB, optional 8
         * KiB WRAM. Nantettatte!! Baseball's option-ROM subcartridge isn't
         * supported. */
        if (mapper_id == 68
            && (!rom_input[5] || rom_input[5] > 32 || rom_input[4] > 16 || (rom_input[6] & 8)
                || (nes2 && submapper)
                || (nes2
                    && (rom_input[11]
                        || !(rom_input[10] == 0 || (!battery && rom_input[10] == 0x07)
                             || (battery && rom_input[10] == 0x70))))))
            return 7;
        if (mapper_id == 389
            && (!rom_input[5] || rom_input[5] > 32 || rom_input[4] > 32 || (rom_input[6] & 0x0a)
                || rom_input[10] || rom_input[11]))
            return 7;
        if (mapper_id == 529) {
            /* T-230: VRC4e clone with CHR RAM. The 93C56 EEPROM version
             * isn't supported. */
            if (rom_input[5] || !nes2 || c != 7 || rom_input[10] || (rom_input[6] & 0x0a)
                || rom_input[4] > 32)
                return 7;
        }
    }
    /* Active Enterprises: up to four 512 KiB PRG chips and 512 KiB CHR ROM,
     * no PRG RAM. */
    if (mapper_id == 228
        && (!rom_input[5] || rom_input[5] > 64 || rom_input[4] > 128 || (rom_input[6] & 0x0a)
            || (nes2 && (rom_input[10] || rom_input[11]))))
        return 7;
    if (mapper_id == 206
        && (rom_input[4] > 8 || rom_input[5] > 8 || !rom_input[5] || (rom_input[6] & 2)))
        return 7;
    if (mapper_id == 79
        && (rom_input[4] > 4 || !rom_input[5] || rom_input[5] > 8 || (rom_input[6] & 2)))
        return 7;
    if (mapper_id == 34) {
        mapper34_nina = submapper == 1 || (submapper == 0 && rom_input[5] > 1);
        if (mapper34_nina ? (rom_input[4] > 4 || !rom_input[5]) : rom_input[5] > 1) return 7;
        if (!mapper34_nina) bus_conflict = 1;
    }
    if (mapper_id == 148) {
        /* Sachen SA-008-A / Tengen 800008: mapper 79's register at
         * $8000-$FFFF. */
        if (rom_input[4] > 4 || !rom_input[5] || rom_input[5] > 8 || (rom_input[6] & 2)) return 7;
        bus_conflict = 1;
    }
    if (mapper_id == 232) {
        /* Up to 256 KiB PRG ROM and 8 KiB CHR RAM. */
        if (rom_input[5] || rom_input[4] > 16 || (rom_input[6] & 0x0a)) return 7;
        m232_aladdin = submapper == 1;
    }
    fcg_eeprom = 0;
    fcg_board = 0;
    fcg_direct = 0;
    if (mapper_id == 16) {
        /* No save memory: the boards with a 24C02 EEPROM aren't supported. */
        if (!rom_input[5] || rom_input[5] > 32 || rom_input[4] > 16 || (rom_input[6] & 8)) return 7;
        if ((rom_input[6] & 2) || (nes2 && (rom_input[10] || rom_input[11]))) return 17;
        fcg_board = 16;
        fcg_direct = submapper == 4;
    } else if (mapper_id == 153) {
        /* LZ93D50 with 8 KiB battery WRAM and 8 KiB unbanked CHR RAM. */
        if (rom_input[5] || rom_input[4] > 32 || (rom_input[6] & 8) || !(rom_input[6] & 2))
            return 7;
        if (nes2 && (rom_input[11] != 0x07 || rom_input[10] != 0x70)) return 7;
        fcg_board = 153;
        mapper_id = 16;
    } else if (mapper_id == 159) {
        /* LZ93D50 with a 128-byte X24C01 serial EEPROM (the battery bit). */
        u8 battery = (rom_input[6] & 2) != 0;
        if (!rom_input[5] || rom_input[4] > 16 || (rom_input[6] & 8)) return 7;
        if (nes2 && (rom_input[11] || (rom_input[10] & 0x0f))) return 17;
        if (!battery || (nes2 && rom_input[10] != 0x10)) return 17;
        mapper_id = 16;
        fcg_eeprom = 1;
        for (u32 i = 0; i < sizeof(ee_data); i++) ee_data[i] = 0xff; /* blank EEPROM */
    }
    if (mapper_id == 168) {
        /* Racermate: 64K CHR RAM, upper 32K battery-backed (NES 2.0 $99). */
        if (rom_input[5] || rom_input[4] != 4 || (rom_input[6] & 8)) return 7;
        if (nes2 && (rom_input[10] || rom_input[11] != 0x99)) return 7;
        chr_ram_1k = 64;
    }
    /* Of the battery layouts NES 2.0 can declare, only the known ones. */
    mmc5_ram_config = 0;
    mmc5_save_size = 0;
    if (mapper_id == 5
        && ((rom_input[6] & 2) || (nes2 && ((rom_input[10] & 0xf0) || (rom_input[11] & 0xf0))))) {
        if (nes2 && (!(rom_input[6] & 2) || (rom_input[11] & 0xf0))) return 8;
        u8 sizes = rom_input[10];
        /* A plain iNES header only says there is a battery: give the game all
           64 KiB the chip can address and keep all of it, which holds whatever
           arrangement its board had. */
        if (!nes2)
            ;
        else if (sizes == 0x70) {
            mmc5_ram_config = 1;
            mmc5_save_size = 0x2000;
        } else if (sizes == 0x77) {
            mmc5_ram_config = 2;
            mmc5_save_size = 0x2000;
        } else if (sizes == 0x90) {
            mmc5_ram_config = 3;
            mmc5_save_size = 0x8000;
        } else
            return 8;
    }
    /* The sizes, and the memory layouts that boards can declare. */
    prg_banks = rom_input[4];
    chr_banks = rom_input[5];
    if (!prg_banks || 16u + prg_banks * 0x4000u + chr_banks * 0x2000u > len) return 6;
    /* VRC6b has one 8 KiB RAM window in this implementation. Do not treat
       NES 2.0 mixed, differently sized, absent or CHR-backed memory as an
       8 KiB battery save. Legacy iNES retains the usual 8 KiB convention. */
    if (mapper_id == 26 && nes2) {
        u8 sizes = rom_input[10], battery = !!(rom_input[6] & 2);
        if (rom_input[11] || !((sizes == 0x07 && !battery) || (sizes == 0x70 && battery)))
            return 10;
    }
    if (mapper_id == 26 && (prg_banks > 16 || chr_banks > 32)) return 7;
    /* Only explicitly described MMC6 1 KiB RAM can use the MMC6 save path. */
    if (mmc6_mode
        && (rom_input[11]
            || !((rom_input[10] == 0x40 && (rom_input[6] & 2))
                 || (rom_input[10] == 0x04 && !(rom_input[6] & 2)))))
        return 11;
    /* NAMCOT-3446 has no cart RAM; don't mis-handle a declared save layout. */
    if (mapper_id == 76 && ((rom_input[6] & 2) || (nes2 && (rom_input[10] || rom_input[11]))))
        return 12;
    if (mapper_id == 76 && (!chr_banks || chr_banks > 16 || prg_banks > 16)) return 7;
    /* No RAM, battery or four-screen wiring on supported RAMBO-1. */
    if (mapper_id == 64 && ((rom_input[6] & 0x0a) || (nes2 && (rom_input[10] || rom_input[11]))))
        return 13;
    if (mapper_id == 64 && (!chr_banks || chr_banks > 32 || prg_banks > 16)) return 7;
    /* Only 8 KiB with a battery, or no RAM at all; the chip's own is extra. */
    if (mapper_id == 19
        && (!nes2 || submapper < 3 || rom_input[10] != ((rom_input[6] & 2) ? 0x70 : 0)
            || rom_input[11] || (rom_input[6] & 8)))
        return 14;
    if (mapper_id == 19 && !(rom_input[6] & 2)) prg_ram_mask = 0;
    n163_level = submapper == 5 ? 0.0054f : submapper == 4 ? 0.0042f : 0.0025f;
    if (mapper_id == 19 && (!chr_banks || chr_banks > 32 || prg_banks > 32)) return 7;
    /* Explicit VRC7a 8K battery or volatile PRG RAM, 8K volatile CHR RAM
       or CHR ROM only; do not silently accept other save geometries. */
    if (mapper_id == 85
        && (!nes2 || submapper != 2 || (rom_input[6] & 8)
            || !(((rom_input[6] & 2) && rom_input[10] == 0x70)
                 || (!(rom_input[6] & 2) && rom_input[10] == 0x07))
            || (chr_banks ? rom_input[11] != 0 : rom_input[11] != 0x07)))
        return 15;
    if (mapper_id == 85 && (prg_banks > 32 || chr_banks > 32)) return 7;
    /* Explicit NES 2.0 board geometries only: avoid guessing ambiguous legacy
       iNES layouts or misidentifying SZROM's different CHR-ROM wiring. */
    mmc1_ram_mode = 0;
    if (mapper_id == 1) {
        if (prg_banks > 32 || (prg_banks > 16 && (prg_banks != 32 || chr_banks > 1))) return 9;
        if (nes2) {
            u8 sizes = rom_input[10], v = sizes & 15, nv = sizes >> 4, cv = rom_input[11] & 15,
               cnv = rom_input[11] >> 4;
            u32 ram = (v ? (64u << v) : 0) + (nv ? (64u << nv) : 0);
            if ((cv && (64u << cv) > 0x2000) || cnv) return 9;
            if (ram > 0x2000) {
                if (chr_banks > 1) return 9;
                if (sizes == 0x77 && prg_banks <= 16)
                    mmc1_ram_mode = 1;
                else if (sizes == 0x90 || sizes == 0x09)
                    mmc1_ram_mode = 2;
                else
                    return 9;
            }
        }
    }
    if ((mapper_id == 3 || mapper_id == 9 || mapper_id == 10 || mapper_id == 11
         || (mapper_id == 24 || mapper_id == 26) || mapper_id == 66)
        && !chr_banks)
        return 7;
    if ((mapper_id == 9 && prg_banks < 2) || (mapper_id == 10 && prg_banks < 2)) return 7;
    if ((mapper_id == 7 || mapper_id == 11 || mapper_id == 66)
        && (prg_banks < 2 || (prg_banks & 1)))
        return 7;
    prg_rom = rom_input + 16;
    chr_rom = prg_rom + prg_banks * 0x4000;
    is_chr_ram = chr_banks == 0;
    mirror_mode = ((rom_input[6] & 8) && mapper_id != 9 && mapper_id != 10 && mapper_id != 30)
                      ? 4
                      : (rom_input[6] & 1);
    board_counts = mapper_id == 105 || mapper_id == 18 || mapper_id == 24 || mapper_id == 26
                   || mapper_id == 529 || mapper_id == 253 || mapper_id == 16 || mapper_id == 168
                   || mapper_id == 69 || mapper_id == 67 || mapper_id == 23 || mapper_id == 25
                   || mapper_id == 446;
    rom_len = len;
    nes_init();
    return 0;
}
EXPORT u32 nes_get_rom_capacity(void) { return ROM_CAPACITY; }

/* The mapper number, or the one of the variant found. */
EXPORT u32 nes_get_mapper(void) {
    return rambo_tls ? 158
        : (mmc3_variant >= 118 || mmc3_variant == 12 || mmc3_variant == 37 || mmc3_variant == 47
           || mmc3_variant == 115)
            ? mmc3_variant
        : fcg_board ? fcg_board
        : fcg_eeprom == 1 ? 159
        : board_sub == 95 ? 95
        : mapper_id;
}
EXPORT u8 nes_get_mapper_irq(void) { return mapper_irq; }
EXPORT u8 nes_debug_fme(u8 index) { return fme_regs[index & 15]; }
EXPORT u16 nes_debug_fme_counter(void) { return fme_counter; }
