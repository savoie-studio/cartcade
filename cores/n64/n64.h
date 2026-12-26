/*
 * n64.h — the Nintendo 64 core for MULTI_EMU: shared definitions.
 *
 * Original code, written from public descriptions of the hardware.
 *
 * RDRAM and the cartridge ROM are kept as 32-bit words in the host's
 * (little-endian) order, so an aligned word is one load; a byte is at
 * address ^ 3 and a halfword at address ^ 2. The RSP's memories are kept
 * as big-endian bytes, which is what its vector loads want.
 *
 * Time is counted in cycles of the CPU's 93.75 MHz clock.
 */
#ifndef N64_H
#define N64_H

#include "../common/emu_core.h"
#include "../common/emu_common.h"

/* The clocks, in Hz, and the sizes of memory, picture and sound. */
#define N64_CLOCK      93750000u
#define N64_VI_NTSC    48681812u
#define N64_VI_PAL     49656530u
#define N64_VI_MPAL    48628316u
#define N64_RAM        0x800000u        /* 8 MiB: with the Expansion Pak */
#define N64_ROM_MAX    0x4000000u
#define N64_W          640u
#define N64_H_MAX      576u
#define N64_AUDIO_RATE 48000u
#define N64_AUDIO_MAX  4096u

/* MI interrupt bits */
#define INT_SP 1u
#define INT_SI 2u
#define INT_AI 4u
#define INT_VI 8u
#define INT_PI 16u
#define INT_DP 32u

/* What a controller port holds */
enum { PORT_EMPTY, PORT_BARE, PORT_PAK, PORT_RUMBLE, PORT_GAME_BOY };

/* Timed events */
enum { EV_VI, EV_FRAME, EV_COMPARE, EV_AI, EV_PI, EV_SI, EV_DP, EV_COUNT };
#define NEVER 0x7FFFFFFFFFFFFFFFll

/* One entry of the TLB, the table that maps the game's addresses to memory. */
typedef struct TlbEntry { u32 mask, lo0, lo1, hi; } TlbEntry;

/* A tile: how the RDP reads a texture from its texture memory. */
typedef struct Tile {
    u32 fmt, size, line, tmem, pal, cs, ms, mask_s, shift_s, ct, mt, mask_t, shift_t;
    u32 sl, tl, sh, th;
} Tile;

/* A Transfer Pak, and the chip in its Game Boy cartridge (n64_gbpak.c). */
typedef struct GbPak {
    u8 power, access, reset, bank;
    u8 ram_on, ram_bank, mode;
    u16 rom_bank;
} GbPak;

/* The whole machine. A save state is a copy of this and of n64_ninth. */
typedef struct N64 {
    /* ---- CPU ---- */
    s64 r[32];
    s64 hi, lo;
    u64 f[32];
    u32 pc, npc;
    u64 cp2;                    /* all there is of a coprocessor 2 */
    u32 cp0_last_top;           /* the upper word of the next */
    /* the last value sent to coprocessor 0, seen in registers that don't
     * exist */
    u32 cp0_last;
    u32 cp0_parity;
    u32 slot, branch;           /* the last branch's delay slot, and the branch */
    u32 fcr31;
    u32 llbit;
    u64 cp0_epc, cp0_error_epc, cp0_badvaddr, cp0_context, cp0_xcontext;
    u32 cp0_index, cp0_wired, cp0_lo0, cp0_lo1, cp0_pagemask, cp0_hi, cp0_compare;
    u32 cp0_status, cp0_cause, cp0_config, cp0_lladdr, cp0_watchlo, cp0_watchhi, cp0_taglo;
    u32 count_base;             /* Count = count_base + (now + count_half) / 2 */
    u32 count_half;
    s64 wired_at;               /* when Random last started over */
    TlbEntry tlb[32];
    u32 tlb_top[32], cp0_hi_top;    /* the upper words of the entries' hi, and of EntryHi */
    s64 now;                    /* time at the end of the running slice */
    s32 left;                   /* what is left of it, in 1/32 cycles */
    /* the lines held: physical address | 1, and | 2 if it must be written
     * back */
    u32 icache[512], dcache[512];
    s64 writes_end;             /* when the last write under way reaches memory, in 1/32 cycles */
    s64 ev[EV_COUNT];

    /* ---- MI, PI, RI, SI, RDRAM registers ---- */
    u32 mi_mode, mi_intr, mi_mask;
    u32 pi_dram, pi_cart, pi_rd, pi_wr, pi_status, pi_dom[8];
    /* the last word written to the cartridge, read back while the write
     * takes */
    u32 pi_latch, pi_latched;
    s64 pi_latch_end;
    u32 ri[8], rdram_reg[16];
    u32 si_dram, si_status;

    /* ---- VI ---- */
    u32 vi[14];
    s64 vi_start;               /* when the current field began */
    u32 vi_field;
    u32 vi_origin_shown;

    /* ---- AI ---- */
    u32 ai_dram, ai_len, ai_control, ai_dacrate, ai_bitrate;
    u32 ai_addr[2], ai_size[2], ai_count;
    u32 ai_carry;               /* the last buffer ended on an 8 KB boundary */
    s64 ai_began, ai_took;
    s64 ai_done;                /* output samples made since power on */
    s64 ai_frac;
    s16 ai_last[2];
    s16 ai_past[24][2];         /* the last samples played, the newest last */
    u32 ai_fed;                 /* how many of this buffer's are in it */

    /* ---- RSP ---- */
    u8  dmem[4096], imem[4096];
    u32 sr[32];
    u16 vr[32][8];
    u16 acch[8], accm[8], accl[8];
    u16 vco_c[8], vco_n[8], vcc_l[8], vcc_h[8], vce[8];
    u32 divin, divout, divdp;
    u32 sp_pc, sp_npc;
    u32 sp_mem, sp_dram;        /* as written: where the next transfer starts */
    u32 sp_mem_now, sp_dram_now;    /* where the last one stopped */
    /* its last eight bytes, plus 1 until the RSP, having started it, looks */
    u32 sp_mem_last;
    u32 sp_rdlen, sp_wrlen, sp_status, sp_sema;
    /* thirds of RSP cycles left over; below 0 while it waits for a transfer */
    s32 sp_credit;
    s64 sp_dma_next, sp_dma_end; /* when the last transfer asked for starts, and when it ends */

    /* ---- RDP ---- */
    u32 dp_start, dp_end, dp_cur, dp_status, dp_start_new, dp_valid;
    /* it has had commands since the last full sync: 1 in this field only, 2 before it too */
    u32 dp_open;
    s64 dp_busy;                /* when the work so far would be finished */
    u32 dp_cmd[44], dp_cmd_len;
    u32 som_hi, som_lo;
    u32 comb_hi, comb_lo;
    u32 col_fill, col_fog, col_blend, col_prim, col_env, prim_lodfrac, prim_minlev;
    u32 prim_z, prim_dz;
    s32 k0, k1, k2, k3, k4, k5;
    u32 key_c[3], key_s[3], key_w[3];
    u32 sc_xh, sc_yh, sc_xl, sc_yl, sc_field, sc_odd;
    u32 ti_fmt, ti_size, ti_width, ti_addr;
    u32 ci_fmt, ci_size, ci_width, ci_addr, zi_addr;
    Tile tile[8];
    u16 tmem[2048];
    u32 dp_noise;

    /* ---- PIF and cartridge save ---- */
    u8  pif_ram[64];
    u32 input[4];
    s8  stick[4][2];
    u32 rumble_on[4];           /* each port's Rumble Pak */
    s64 rumble_since[4], rumble_ran[4];     /* this frame */
    GbPak gbpak[4];             /* each port's Transfer Pak */
    u32 flash_mode, flash_off;
    u64 flash_status;
    u8  flash_page[128];
    u8  save[0x28000];          /* the cartridge's save, then the Controller Pak */

    u8  ram[N64_RAM];
} N64;

extern N64 g;
extern u8 n64_ninth[N64_RAM / 2];   /* RDRAM's ninth bits, two for each halfword */
extern u8 *rom;                 /* word-swapped */
extern u32 rom_size;
extern u32 cart_eeprom, cart_sram, cart_flash;
extern u8 n64_accessory[4];     /* what is plugged in at each port, a host setting */
extern s32 cpu_cost;            /* one instruction's time in 1/32 cycles: 32, less if overclocked */

/* RDRAM, by physical address. */
#define RAM32(a) (*(u32 *)(g.ram + (a)))
#define RAM16(a) (*(u16 *)(g.ram + ((a) ^ 2)))
#define RAM8(a)  (g.ram[(a) ^ 3])
/* A CPU or DMA write sets both ninth bits of a halfword to its lowest bit. */
#define NINTH16(a, v) (n64_ninth[(a) >> 1] = (u8)(((v) & 1) * 3))
#define NINTH32(a, v) (*(u16 *)(n64_ninth + ((a) >> 1)) = \
    (u16)((((v) >> 16 & 1) | ((v) & 1) << 8) * 3))
#define BSWAP32(x) __builtin_bswap32(x)
#define BSWAP16(x) __builtin_bswap16(x)


/* n64_cpu.c */
void cpu_reset(void);
void cpu_run(s32 cost);         /* until g.left runs out; one instruction's time in 1/32 cycles */
void cpu_tlb_rebuild(void);
void cpu_state_loaded(void);
u32  cpu_int_pending(void);
/* The time now, inside or outside a slice. */
static inline s64 time_now(void) { return g.now - (g.left >> 5); }
/* Ends the running slice early, so that events and interrupts are seen. */
static inline void end_slice(void) { if (g.left > 0) { g.now = time_now(); g.left = 0; } }

/* n64_mem.c */
void mem_reset(void);
u32  io_read(u32 addr);         /* physical, word aligned */
void io_write(u32 addr, u32 v);
extern u32 n64_whole_fields;   /* Donkey Kong 64: see command() in n64_rdp.c */
void mi_raise(u32 bits);
void mi_clear(u32 bits);
void set_event(u32 which, s64 when);
void run_event(u32 which);
void ai_sync(s64 when);
u32  vi_lines_half(void);
s64  vi_field_time(void);
extern s16 n64_audio[];
extern u32 n64_audio_frames;

/* n64_pif.c */
void cart_find_save(void);
u32  cart_save_size(void);
void pak_format(void);
u32  pif_run(void);             /* carries out the commands in PIF RAM; returns how long it takes */
void gbpak_read(u32 port, u32 a, u8 *out);      /* a controller's Transfer Pak: 32 bytes */
void gbpak_write(u32 port, u32 a, const u8 *in);
u32  cart_read(u32 addr);
void cart_write(u32 addr, u32 v);
void save_dma_read(u32 cart, u32 dram, u32 len);
void save_dma_write(u32 cart, u32 dram, u32 len);

/* n64_rsp.c */
void rsp_reset(void);
/* RSP cycles; returns those left, below 0 if it waits for a transfer */
s32  rsp_run(s32 cycles);
void rsp_imem_changed(void);
u32  sp_reg_read(u32 n);
void sp_reg_write(u32 n, u32 v);
u32  dp_reg_read(u32 n);
void dp_reg_write(u32 n, u32 v);

/* n64_rdp.c */
void rdp_reset(void);
void rdp_run(void);             /* carries out commands up to dp_end */
extern u32 rdp_one_by_one, rdp_fours;     /* for tests (n64_debug) */
void rdp_state_loaded(void);

/* n64_vi.c */
void vi_draw(void);
extern u32 n64_picture[];
extern u32 n64_height, n64_interlaced;

/* n64_fpu.c: the result's bits, and what goes in FCSR's cause field. */
enum {
    FP_INEXACT = 1, FP_UNDERFLOW = 2, FP_OVERFLOW = 4, FP_DIVIDE = 8, FP_INVALID = 16,
    FP_REFUSED = 32
};
/* add, subtract, multiply, divide, square root */
u32 fp_op32(u32 op, u32 a, u32 b, u32 fcr, u32 *cause);
u64 fp_op64(u32 op, u64 a, u64 b, u32 fcr, u32 *cause);
u64 fp_sign(u64 u, u32 wide, u32 negate, u32 *cause);
u64 fp_resize(u64 u, u32 to_wide, u32 fcr, u32 *cause);
u64 fp_from_int(s64 v, u32 wide, u32 fcr, u32 *cause);
s64 fp_to_int(u64 u, u32 wide, u32 to_long, u32 mode, u32 *cause);

#endif
