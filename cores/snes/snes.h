/*
 * snes.h — Super Nintendo core: shared state and internal API.
 *
 * Original code, written from public hardware documentation (see
 * docs/decisions/0001-snes-core.md). All machine state lives in one struct,
 * SNES, with no pointers in it, so a save state is a straight copy of it.
 * The ROM and the memory map derived from it are kept outside it.
 *
 * Whose findings and ideas a part rests on is said in that part; the list is
 * in docs/IDEAS.md and LICENSES.md.
 */
#ifndef SNES_CORE_H
#define SNES_CORE_H

#include "../common/emu_common.h"

#define SNES_W 512                  /* output width: every pixel is doubled */
#define SNES_H 239                  /* tallest picture (overscan on) */
#define SNES_MASTER_NTSC 21477272u
#define SNES_MASTER_PAL  21281370u
#define SNES_LINE 1364u             /* master cycles per line */
#define SNES_LINES_NTSC 262u
#define SNES_LINES_PAL  312u
#define SNES_APU_CLOCK 1024000u     /* sound CPU cycles per second */
#define SNES_AUDIO_RATE 32000u      /* one sample every 32 sound CPU cycles */
#define SNES_AUDIO_MAX 2400         /* stereo frames per video frame, with margin */
#define SNES_ROM_MAX (8u << 20)
#define SNES_SRAM_MAX 0x20000u

/* Points in a line, in master cycles. */
#define NMI_AT 2u                   /* V-Blank's flag and NMI, on its first line */
#define READ_EARLY 4u               /* a register is read this long before its cycle ends */
#define H_REFRESH 536u              /* DRAM refresh: the CPU stops for 40 cycles */
#define H_RENDER 1096u              /* dot 274: H-Blank starts */
/* Dot 128: the line is drawn from the registers as they are then. A write
 * during a line changes only the pixels after it on the console; taking
 * the middle keeps the error to under half a line either way, so a write
 * late in a line (an IRQ handler's split, say) waits for the next line. */
#define H_DRAW 512u
#define H_HDMA 1104u                /* HDMA transfers for the next line */
#define H_HDMA_INIT 16u             /* line 0: HDMA channels load their tables */

typedef struct Cpu {
    u16 a, x, y, sp, d, pc;
    u8 pb, db, p, e;                /* p: N V M X D I Z C; e: emulation mode */
    u8 waiting, stopped;            /* WAI, STP */
    u8 nmi_pending;                 /* an NMI edge waits for the instruction to end */
    u8 int_delay;                   /* bit 0: no interrupt after this instruction; bit 1:
                                     * IRQs go by the other state of the I flag */
} Cpu;

typedef struct Dma {
    u8 dmap, bbad, a1b, dasb, ntrl, unused;
    u16 a1t, das, a2a;
    u8 hdma_do, hdma_done;          /* transfer this line; finished for the frame */
    u8 dma_pos, dma_started;        /* a DMA paused at the end of a frame */
} Dma;

typedef struct Voice {
    u16 vol_env;                    /* envelope, 0..0x7FF */
    u16 brr_addr;                   /* next BRR block */
    u16 interp;                     /* position: 4.12 fixed point */
    u8 brr_offset;                  /* next byte pair within the block (1..8) */
    u8 env_mode;                    /* 0 release, 1 attack, 2 decay, 3 sustain */
    u8 kon_delay;                   /* samples left before a keyed-on voice starts */
    u8 buf_pos;                     /* next write in buf */
    u8 end_hit, pad;
    s16 buf[12];                    /* decoded samples, a ring of 12 */
    s32 out;                        /* last output, for pitch modulation */
} Voice;

typedef struct Apu {
    /* SPC700 */
    u16 pc; u8 a, x, y, sp, psw, sleeping;
    s32 cycles_ready;               /* reached but not yet run; below 0: run ahead */
    u8 port_in[4];                  /* written by the main CPU */
    u8 port_out[4];                 /* written by the sound CPU */
    u8 control, dsp_addr;
    u8 timer_target[3], timer_stage[3], timer_out[3];
    u8 pad0;
    u32 timer_tick;                 /* sound CPU cycles, for the timers */
    u32 sample_tick;                /* sound CPU cycles toward the next sample */
    /* S-DSP */
    u8 dsp[128];
    Voice v[8];
    u32 env_counter;
    u16 noise;
    u16 echo_pos;
    u16 echo_len;
    u8 fir_pos, kon_latch;
    s16 fir_l[8], fir_r[8];
    u8 every_other, koff_latch, pad1[2];
    u8 aram[0x10000];
} Apu;

/* Super FX (GSU): a row of 8 plotted pixels waiting to go to RAM. */
typedef struct FxRow {
    u16 place;                      /* 32 rows of tiles across: y * 32 + x / 8 */
    u8 drawn;                       /* a bit per plotted pixel, the leftmost in bit 7 */
    u8 color[8];                    /* by bit number, so the leftmost is the last */
    u8 pad;
} FxRow;

/* Super FX (GSU), the graphics CPU in some cartridges. */
typedef struct Fx {
    u16 r[16];                      /* R15 is the program counter */
    u8 z, cy, s, ov;                /* flags */
    u8 go, alt1, alt2, b;           /* running; prefix state */
    u8 irq, il, ih, r15mod;         /* SFR IRQ, IL, IH; R15 was written this instruction */
    u8 sreg, dreg, pipeline, rombuf;
    u8 pbr, rombr, rambr, bramr;
    u8 cfgr, scbr, scmr, colr;
    u8 por, clsr, pad[2];
    u16 cbr, ramaddr;
    s32 budget;                     /* master cycles it may still run */
    u8 cache[512];
    u8 valid[32];
    FxRow row[2];                   /* the one being plotted, the one before it */
} Fx;

/* SA-1: a second 65C816 at 10.7 MHz in some cartridges, with its own
 * 2 KiB I-RAM; its BW-RAM is g.sram. */
typedef struct Sa1 {
    Cpu cpu;
    s32 budget;                     /* master cycles it may still run */
    u8 iram[0x800];
    u8 ccnt, sie, scnt, cie;        /* control: SNES $2200, $2201; SA-1 $2209, $220A */
    u8 snes_irq, snes_chdma;        /* flags seen at $2300 */
    u8 sa1_irq, sa1_timer, sa1_dma, sa1_nmi;  /* flags seen at $2301 */
    u16 crv, cnv, civ, snv, siv;    /* vectors */
    u8 mmc[4];                      /* ROM blocks: CXB DXB EXB FXB */
    u8 bmaps, bmap, sbwe, cbwe, bwpa, siwp, ciwp, tmc;
    u16 hcnt, vcnt, th, tv;         /* timer match points; timer position */
    u32 tdiv;                       /* master cycles toward the next timer dot */
    u8 dcnt, cdma, bbf, cc_line;    /* DMA control; character conversion */
    u8 cc1_active, mcnt, overflow, vbd;
    u32 sda, dda;
    u16 dtc, ma, mb, pad;
    u8 brf[16];
    u64 mr;                         /* arithmetic result (40 bits) */
    u32 va, vbit;                   /* variable-length bit reader */
} Sa1;

/* DSP-1: a fixed-function math chip; its port state and the view it keeps
 * between commands (the projection set by command 02h, three attitude
 * matrices). */
typedef struct Dsp1 {
    u8 cmd, state;                  /* state: 0 wants a command, 1 inputs, 2 outputs */
    u8 in_n, in_i, out_n, out_i;    /* words wanted and taken; ready and read */
    u8 hi, latch;                   /* the next byte is a word's high byte; its low byte */
    s16 in[7], out[4];
    u16 dump_left, pad;
    s16 vs;                         /* command 0Ah's next line */
    s16 mat[3][3][3];               /* attitude matrices A, B, C */
    s16 pad2;
    /* the projection */
    double cx, cy, ez, gx, gy, gz, nx, ny, nz, les;
    double sin_aas, cos_aas, sin_azs, sin_azc, cos_azc, voffset, sec1, sec2;
} Dsp1;

/* The NEC uPD77C25 of the DSP-1 to DSP-4, when the user's firmware runs
 * on it (snes_necdsp.c). */
typedef struct Nec {
    u16 pc, rp, dp, sp;
    u16 stack[16];
    u16 a, b, tr, trb, k, l, m, n, sr, dr, si, so;
    u8 fa, fb, pad[2];              /* flags of A and B */
    u16 ram[256];
    u32 pending, frac;              /* master cycles not yet run; remainder */
} Nec;

/* S-DD1 (snes_sdd1.c): its registers and the decompressor of the DMA
 * transfer under way. */
typedef struct Sdd1 {
    u8 enable, start, bank[4];      /* $4800, $4801, $4804-$4807 */
    u8 active;                      /* the DMA under way is decompressed */
    u8 planes, contexts, plane;     /* kind of picture; the bitplane in turn */
    u8 bits, count, have_second, second;
    u8 run[8], miss[8];             /* the eight run decoders */
    u8 state[32], likely[32];       /* each context's probability state and likely bit */
    u16 before[8];                  /* the last bits of each bitplane */
    u32 src;
} Sdd1;

/* SPC7110 (snes_spc7110.c): its registers $4800-$483F and the decompressor. */
typedef struct Spc7110 {
    u8 reg[0x40];
    u8 mode, next_mode, corner, bits;   /* 2^mode bitplanes; see decode_row; input bits left */
    u8 pos, pad_sp[3];              /* the next byte in tile */
    u8 state[32], invert[32], order[16];    /* contexts; the colors by last use */
    u8 row[4], tile[32];            /* 8 pixels decoded ahead; the tile going out */
    u16 range, value;
    u32 src, next_src, out;         /* out: the last pixels */
} Spc7110;

/* A clock in the cartridge (snes_rtc.c). Its digits are in sram, after the
 * battery RAM. */
typedef struct Rtc {
    u8 step, index, command, data;
    u8 select, wrap, pad_rtc[2];
    u32 time;                       /* master cycles toward the next second */
} Rtc;

/* ST018 (snes_st018.c): an ARM processor. Its RAM is the last 16 KiB of
 * sram. */
typedef struct Arm {
    u32 r[16], cpsr;                /* R15: the next instruction, except during one */
    u32 spsr[6], bank[6][2], fiq[5];
    s32 budget, boot;               /* cycles it may still run; until it has started */
    u8 status, for_arm, for_snes, held;
} Arm;

/* Cx4 (Hitachi HG51B169): a processor that runs code from the game ROM,
 * with 3 KiB of RAM and 16 registers the CPU can reach. */
typedef struct Cx4 {
    u8 ram[0xC00];
    u8 io[0x40];                    /* ports $7F40-$7F7F as last written */
    u32 r[16];                      /* 24-bit registers, also at $7F80-$7FAF */
    u32 a, ext_dta, ext_ptr, rom_dta, ram_dta, ram_ptr;
    u64 mul;                        /* the last product, 48 bits */
    u16 prg_page, page;             /* the page a far jump goes to; the page running */
    u16 stack[8];                   /* return addresses: page << 8 | pc */
    u8 pc, sp, n, z, c, running, pad[2];
    u32 busy;                       /* master cycles until the chip is free */
} Cx4;

typedef struct SNES {
    Cpu cpu;
    u64 apu_frac;                   /* master cycles x APU clock not yet run */
    u32 master;                     /* master clock rate (NTSC or PAL) */
    u32 lines;                      /* lines per frame */
    u32 h, v;                       /* position in the frame: cycle in line, line */
    u32 field;
    u32 frame_done, cycles_run;
    u32 ev_last;                    /* position of the last event handled this line */
    u8 mdr;                         /* the CPU's data bus (open bus) */
    u8 fast_rom;                    /* MEMSEL */
    u8 nmitimen, wrio;
    u8 rdnmi, timeup;               /* $4210 bit 7, $4211 bit 7 */
    u8 auto_joy_busy, pad0;
    u16 htime, vtime;
    u16 wrmpya, wrdiv;
    u8 wrmpyb, pad1;
    u16 rddiv, rdmpy;               /* change bit by bit while the unit works: */
    u8 alu_mul, alu_div;            /* CPU cycles left of a multiply or divide */
    u8 line_phase;                  /* master cycles before this line, mod 8 */
    u8 pad_alu;
    u32 alu_shift;
    u32 dma_clocks;                 /* master cycles this DMA has taken */
    u32 oc_wait;                    /* frames until the overclock may start */
    u16 joy_auto[4];                /* $4218-$421F */
    u32 joy_shift[2];               /* the manual serial read ($4016, $4017) */
    u8 joy_latch, pad2[3];
    u32 auto_joy_end;               /* cycles_run when the auto read finishes */
    u32 keys[2];                    /* SNES pad bits for each port */
    u32 tap_shift[3];               /* pads 3 to 5 on a multitap, as joy_shift */
    s16 mouse_x, mouse_y;           /* how far the mouse moved since it was read */
    u8 mouse_speed, pad_mouse[3];   /* 0 to 2, set by the game */
    u8 mdma_en, hdma_en, pad3[2];
    Dma dma[8];
    u32 wram_addr;
    u8 wram[0x20000];
    u8 sram[SNES_SRAM_MAX];

    /* PPU registers */
    u8 inidisp, obsel, bgmode, mosaic;
    u8 bgsc[4], bgnba[2];
    u16 bghofs[4], bgvofs[4];
    u8 ofs_latch, m7_latch, bgh_latch, pad4;
    u8 vmain, m7sel;
    u16 vmaddr, vram_buf;
    s16 m7a, m7b, m7c, m7d, m7x, m7y, m7hofs, m7vofs;
    u8 cgadd_byte, cg_latch;        /* CGRAM byte address within the word, latch */
    u16 cgadd;
    u8 w12sel, w34sel, wobjsel, wbglog, wobjlog;
    u8 wh[4];
    u8 tm, ts, tmw, tsw, cgwsel, cgadsub, setini;
    u8 coldata[3];                  /* fixed color R, G, B */
    u16 oamadd, oam_addr;           /* reload value (with priority bit), current byte address */
    u8 oam_latch, stat77;
    u8 ppu_hv_latched, hlatch_flip, vlatch_flip, ppu1_mdr, ppu2_mdr, pad5;
    u16 hlatch, vlatch;
    u8 mosaic_line, pad6[3];
    u16 vram[0x8000];
    u16 cgram[256];
    u8 oam[544];

    Apu apu;
    Fx fx;
    Sa1 sa1;
    Dsp1 dsp;
    Cx4 cx4;
    Nec nec;
    Sdd1 sdd1;
    u8 latch, latch_set, latch_sum, pad7;   /* unlicensed boards: see cart_map_latch */
    Spc7110 spc;
    Rtc rtc;
    Arm arm;
} SNES;

extern SNES g;
extern u32 snes_framebuffer[SNES_W * SNES_H * 2];
extern u32 snes_interlaced;
extern u32 snes_frame_height;
extern s16 snes_audio[SNES_AUDIO_MAX * 2];
extern u32 snes_audio_frames;
extern u16 snes_channel_volume[8];

/* snes_mem.c: the bus, timing, DMA and I/O */
u32 rom_repeat(u32 off, u32 size);             /* where an offset lands in a ROM of this size */
u8   bus_read(u32 addr);
void bus_write(u32 addr, u8 v);
void bus_idle(void);                /* one internal CPU cycle */
void bus_skip(void);                /* to the next event: the CPU is waiting */
void bus_after_load(void);
extern u32 oc_pct;                  /* overclock: the CPU's speed in percent */
void oc_irq(void);
void oc_restart(void);
extern u32 gun_line, gun_dot;       /* where the Super Scope points */
extern u32 tap_on, tap_keys[3];     /* a multitap in port 2, and pads 3 to 5 */
extern u32 mouse_port, mouse_buttons;   /* 1 or 2, or 0 for no mouse */
void timing_reset(void);
void dma_resume(void);              /* a DMA that was paused when a frame ended */
u32  cpu_irq_line(void);
u32  bus_nmi_late(void);
u8   bus_peek(u32 addr);
u8  *bus_ram(u32 addr);              /* for cheats: RAM at an address, or 0 */
u32  bus_rom_offset(u32 addr);      /* for cheats: ROM offset, or ~0 */
void cart_map(const u8 *rom, u32 size, u32 map_mode, u32 sram_size);
void cart_map_dsp(u32 where, u32 with_ram, u32 chip);
void cart_map_cx4(void);
void cart_map_obc1(void);
void cart_map_sdd1(void);
void cart_map_latch(void);
void cart_map_st01x(void);
void cart_map_spc7110(u32 expanded);

/* snes_spc7110.c */
void spc_setup(const u8 *rom, u32 size);
u32  spc_cart(void);
void spc_reset(void);
u32  spc_rom_offset(u32 addr);
u8   spc_rom_read(u32 addr);
u32  spc_ram_on(void);
u8   spc_read(u32 reg);
void spc_write(u32 reg, u8 v);
u32  spc_state_ok(const Spc7110 *s);

/* snes_rtc.c */
enum { RTC_NONE, RTC_SHARP, RTC_EPSON };
#define RTC_BYTES 16u
void rtc_setup(u32 kind, u32 offset);
u32  rtc_kind(void);
void rtc_clock(u32 master_cycles);
void rtc_advance(u32 seconds);
extern u32 snes_clock_held;             /* the host keeps the clock (fast forward) */
u8   rtc_read(u32 reg);                 /* $2800-$2801 or $4840-$4842 */
void rtc_write(u32 reg, u8 v);
u32  rtc_state_ok(const Rtc *s);

/* snes_st018.c: runs the user's firmware */
#define ARM_FIRMWARE_BYTES 0x28000u     /* 128 KiB program, 32 KiB data */
#define ARM_PROGRAM_SUM 0xD028542Du
#define ARM_DATA_SUM 0x0B425EE7u
const char *arm_add_firmware(const u8 *p, u32 size);
u32  arm_ready(void);
void arm_setup(u32 on);
u32  arm_cart(void);
void arm_power(void);
void arm_clock(u32 master_cycles);
void arm_catch_up(void);
u8   arm_read(u32 addr);                /* $3800-$38FF */
void arm_write(u32 addr, u8 v);
u32  arm_state_ok(const Arm *s);

/* snes_sdd1.c */
void sdd1_setup(const u8 *rom, u32 size);
u32  sdd1_cart(void);
void sdd1_reset(void);
u32  sdd1_rom_offset(u32 addr);
u8   sdd1_rom_read(u32 addr);
u8   sdd1_read(u32 reg);
void sdd1_write(u32 reg, u8 v);
u32  sdd1_dma_start(u32 channel, u32 addr);
u8   sdd1_dma_byte(void);
void sdd1_dma_end(u32 channel);
u32  sdd1_state_ok(const Sdd1 *s);

/* snes_cpu.c */
void cpu_reset(void);
void cpu_step(void);
void cpu_nmi(void);

/* snes_ppu.c */
void ppu_reset(void);
u8   ppu_read(u32 reg);
void ppu_write(u32 reg, u8 v);
void ppu_render_line(u32 line);
void ppu_frame_start(void);
void ppu_vblank(void);
void ppu_latch_counters(void);

/* snes_apu.c: the sound CPU and the DSP */
void apu_reset(void);
void apu_run(u32 smp_cycles);
void apu_catch_up(void);
u8   apu_port_read(u32 i);
void apu_port_write(u32 i, u8 v);

/* snes_fx.c: the Super FX chip. fx_cart() is set at load (0: no chip). */
void fx_setup(const u8 *rom, u32 rom_size, u32 ram_size);
u32  fx_cart(void);
void fx_clock(u32 master_cycles);
u8   fx_read(u32 addr);             /* $3000-$32FF */
void fx_write(u32 addr, u8 v);
u8   fx_rom_vector(u32 addr);       /* what the CPU reads from ROM while the GSU has it */

/* snes_sa1.c: the SA-1 chip. sa1_cart() is set at load (0: no chip). */
void sa1_setup(const u8 *rom, u32 rom_size, u32 bwram_size);
u32  sa1_cart(void);
void sa1_reset(void);
void sa1_clock(u32 master_cycles);
u8   sa1_snes_read(u32 addr);       /* the main CPU's ROM, BW-RAM and $2200-$23FF, $3000-$37FF */
void sa1_snes_write(u32 addr, u8 v);
u32  sa1_snes_irq(void);
u8   sa1_read(u32 addr);            /* the SA-1 CPU's own bus */
void sa1_write(u32 addr, u8 v);
void sa1_idle(void);
u8  *sa1_ram(u32 addr);             /* for cheats, as the main CPU sees it */
u32  sa1_rom_offset(u32 addr);
u32  sa1_irq_line(void);
void sa1_cpu_step(void);            /* snes_cpu.c */

/* snes_dsp1.c: the DSP-1 without its firmware. `select` is the address bit
 * that picks the status register over the data register. */
void dsp1_setup(u32 select);
u8   dsp1_read(u32 addr);
void dsp1_write(u32 addr, u8 v);

/* snes_necdsp.c: the DSP chips' own processor, running the user's
 * firmware. A chip is its number in the list below, from 0. */
#define NEC_CHIPS 7                      /* DSP-1, 1B, 2, 3, 4, then ST010, ST011 */
#define NEC_WIDE 5                       /* from here on: the larger uPD96050 */
#define NEC_WIDE_BYTES 53248u            /* 48 KiB program, 4 KiB data, one file */
#define NEC_WIDE_RAM 4096u               /* kept by the cartridge's battery, in g.sram */
#define NEC_PROG_BYTES 6144u
#define NEC_DATA_BYTES 2048u
const char *nec_add_firmware(const u8 *p, u32 size);
u32  nec_has(u32 chip);
const char *nec_chip_name(u32 chip);
void nec_setup(u32 chip, u32 select);
u32  nec_active(void);
u32  nec_firmware_id(void);
void nec_clock(u32 n);
u8   nec_read(u32 addr);
void nec_write(u32 addr, u8 v);
u8   nec_ram_read(u32 addr);             /* ST010, ST011: the chip's RAM on the console's bus */
void nec_ram_write(u32 addr, u8 v);
u32  nec_state_ok(const Nec *n);

/* snes_cx4.c: the Cx4 */
void cx4_setup(const u8 *rom, u32 size);
u8   cx4_read(u32 addr);
void cx4_write(u32 addr, u8 v);
void cx4_clock(u32 n);
void cx4_set_table(const u8 *b);
u32 cx4_table_id(void);

#endif
