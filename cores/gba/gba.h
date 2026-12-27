/*
 * gba.h — Game Boy Advance core: shared state and internal API.
 *
 * Original code. All machine state lives in one struct, GBA, with no
 * pointers in it, so a save state is a straight copy of it. The ROM and the
 * BIOS are kept outside it.
 */
#ifndef GBA_CORE_H
#define GBA_CORE_H

#include "../common/emu_common.h"
#include "../common/emu_sound.h"

#define GBA_W 240
#define GBA_H 160
#define GBA_CLOCK 16777216u
#define GBA_LINE_CYCLES 1232u
#define GBA_HDRAW_CYCLES 1006u           /* the H-Blank flag rises here */
#define GBA_LINES 228u
#define GBA_FRAME_CYCLES (GBA_LINE_CYCLES * GBA_LINES)   /* 280,896 */
#define GBA_AUDIO_RATE 48000u
#define GBA_AUDIO_MAX 2048               /* stereo frames per video frame, with margin */
#define GBA_ROM_MAX (32u << 20)
#define GBA_SAVE_MAX 0x20000u

/* Interrupt bits in IE and IF. */
#define IRQ_VBLANK 0x0001
#define IRQ_HBLANK 0x0002
#define IRQ_VCOUNT 0x0004
#define IRQ_TIMER0 0x0008
#define IRQ_SERIAL 0x0080
#define IRQ_DMA0   0x0100
#define IRQ_KEYPAD 0x1000

/* CPU modes (CPSR bits 0-4). */
#define MODE_USR 0x10
#define MODE_FIQ 0x11
#define MODE_IRQ 0x12
#define MODE_SVC 0x13
#define MODE_ABT 0x17
#define MODE_UND 0x1B
#define MODE_SYS 0x1F

/* Banked register sets: 0 user/system, 1 FIQ, 2 IRQ, 3 supervisor,
 * 4 abort, 5 undefined. */
enum { BANK_USR, BANK_FIQ, BANK_IRQ, BANK_SVC, BANK_ABT, BANK_UND, BANK_COUNT };

/* Save memory found on the cartridge. */
enum { SAVE_NONE, SAVE_SRAM, SAVE_FLASH64, SAVE_FLASH128, SAVE_EEPROM };

/* Clock bytes kept after a clock cartridge's save data (gba_gpio.c). */
#define GBA_RTC_BYTES 16
enum { GPIO_RTC = 1, GPIO_SOLAR = 2, GPIO_GYRO = 4, GPIO_RUMBLE = 8, GPIO_TILT = 16,
       GPIO_EREADER = 32 };

#define EREADER_STRIP_MAX 2912u         /* the bytes of a long strip of dots on a card */

typedef struct GBACpu {
    u32 r[16];              /* the visible registers; r[15] is the next fetch */
    u32 cpsr;
    u32 spsr[BANK_COUNT];   /* spsr[BANK_USR] is unused */
    u32 bank_r13[BANK_COUNT], bank_r14[BANK_COUNT];
    u32 fiq_r8_12[5], usr_r8_12[5];
    u32 halted;             /* 1: waiting for an interrupt */
    u32 intr_wait;          /* HLE IntrWait in progress: the flags it waits for, 0 if none */
    u32 last_bios_opcode;   /* what reads of the protected BIOS return */
    u32 pipe[2];            /* the next two opcodes, already fetched */
    u32 pipe_valid;         /* 0: the pipeline must refill before the next instruction */
    u32 irq_on;             /* interrupts were allowed at the last opcode fetch */
    u32 fetch_n;            /* the next opcode fetch is non-sequential (data was accessed since) */
} GBACpu;

typedef struct GBADma {
    u32 src, dst, count;    /* the running transfer's internal registers */
    u16 cnt;                /* DMAxCNT_H as last written */
    /* 0 not triggered; 1 waiting for the bus; more: cycles until then, plus
     * 1 */
    u8  pending;
    u8  running;            /* part of the block has been moved */
    u32 latch;              /* the last value read: written again when the source can't be read */
} GBADma;

typedef struct GBATimer {
    u16 counter, reload, cnt;
    u16 pad;
    u32 sub;                /* cycles counted toward the next tick */
    u32 hold;               /* cycles before a timer just started counts */
    u16 next_reload, next_cnt;  /* written, and taking effect */
    u32 written;            /* after one more cycle, if 1 */
} GBATimer;

typedef struct GBAApu {
    /* The channels of the Game Boy: two pulses (the first with a sweep), wave
     * (w_) and noise (n_) */
    struct {
        u8 enabled, duty, duty_pos, length_enable, vol, env_init, env_up, env_period, env_timer,
            dac;
        u16 length, freq;
        s32 timer;
    } sq[2];
    u8 sweep_period, sweep_negate, sweep_shift, sweep_timer, sweep_enabled;
    u16 sweep_shadow;
    u8 w_enabled, w_dac, w_length_enable, w_pos, w_sample, w_bank, w_dimension, w_vol;
    u16 w_length, w_freq;
    s32 w_timer;
    u8 wave_ram[32];        /* two banks of 16 bytes */
    u8 n_enabled, n_length_enable, n_vol, n_env_init, n_env_up, n_env_period, n_env_timer, n_dac;
    u8 n_shift, n_width7, n_divisor, pad0;
    u16 n_length, n_lfsr;
    s32 n_timer;
    u8 fs_step, pad1[3];
    u32 fs_cycles;          /* cycles toward the next 512 Hz frame-sequencer step */
    /* Direct Sound: samples a game streams through DMA */
    s8 fifo[2][32];
    u8 fifo_read[2], fifo_count[2];
    u8 fifo_skip[2];        /* the word being written found the FIFO full */
    s8 fifo_sample[2];
    u8 pad2[2];
    /* Output */
    EmuSound out;
} GBAApu;

typedef struct GBA {
    GBACpu cpu;

    u8 ewram[0x40000];
    u8 iwram[0x8000];
    u8 io[0x400];           /* raw I/O register bytes, for reads */
    u8 palette[0x400];
    u8 vram[0x18000];
    u8 oam[0x400];

    /* Interrupts, waiting and timing */
    u16 ie, if_, ime, waitcnt;
    u8  haltcnt, postflg;
    u8  pad0[2];
    u32 line_cycle;         /* cycle within the current line */
    u32 vcount;
    u32 frame_done;
    u32 cycles_run;         /* cycles in the current frame */
    u32 keys;               /* KEYINPUT bits, 1 = pressed */
    u32 clock;              /* cycles since power-on: the timers' prescalers count it */
    /* an enabled interrupt was pending in the last 8 cycles, bit 0 the
     * latest */
    u8  irq_hist, wake_hist;
    /* last on the bus: 0 an opcode, 1 open_value, 2 a small read at
     * open_value */
    u8  bus_last;
    u8  pf_count;           /* cartridge prefetch: halfwords ready, */
    u8  pf_ahead;           /* it has run while the CPU did something else */
    u16 if_next;            /* interrupt flags that show in IF a cycle from now */
    u32 pf_left;            /* cycles left of the one being fetched (0: none), */
    u32 pf_head;            /* and the address of the first (0: off) */
    u32 open_value;

    GBADma dma[4];
    GBATimer timer[4];

    /* Affine background reference points, latched at V-Blank and on writes */
    s32 bg_ref_x[2], bg_ref_y[2];

    GBAApu apu;

    /* Cartridge save memory */
    u32 save_type;
    u8  save[GBA_SAVE_MAX + GBA_RTC_BYTES];     /* the game's data, then the clock (gba_gpio.c) */
    u32 flash_state;        /* command sequence position */
    u32 flash_mode;         /* 0 read, 1 ID, 2 erase armed, 3 write next byte, 4 bank select next */
    u32 flash_bank;
    u8 lock_seen[5], lock_open, lock_mode, lock_set;   /* a Vast Fame cartridge's save lock */
    u32 eeprom_bits;        /* EEPROM address width: 6 (512 bytes) or 14 (8 KiB); 0 until known */
    u32 eeprom_state, eeprom_count, eeprom_addr;
    u64 eeprom_buffer;
    u32 eeprom_read_pos;    /* bit position while a read is answered */

    /* Cartridge port (gba_gpio.c) */
    u32 gpio_features;      /* GPIO_*: what the cartridge has */
    u32 gpio_data, gpio_dir, gpio_ctrl;
    u32 rtc_step;           /* 0, 1: waiting for a transfer to start; 2: transferring */
    u32 rtc_bits, rtc_bits_read, rtc_cmd, rtc_active, rtc_index, rtc_count;
    u32 rtc_cycles;         /* toward the next second */
    u32 solar_count, solar_edge;
    u32 gyro_sample, gyro_edge;
    u32 tilt_x, tilt_y, tilt_armed;
    u32 rumble_cycles;      /* the motor's time on in this frame */

    /* The e-Reader's camera (gba_ereader.c) */
    u8  er_ctrl[2], er_light[2], er_limits[48];
    u32 er_plain, er_reset; /* registers that only remember */
    u8  er_camera[128];     /* the camera's settings, over a serial line: */
    u8  er_sio_mode, er_sio_bit, er_sio_byte, er_sio_index;
    u32 er_line, er_cycles; /* the line being filmed, and how far it is */
    u8  er_strip[EREADER_STRIP_MAX];
    u32 er_strip_size;      /* 0: no card */
    u32 er_wait;            /* pictures until the card moves */
    s32 er_x;               /* the camera's left edge, in its dots along the strip */
    u32 er_whole;           /* the last card was seen to its end */
} GBA;

extern GBA g;
/* The picture: output, not machine state, so save states don't carry it.
 * Every line is redrawn every frame. */
extern u8 gba_framebuffer[GBA_W * GBA_H * 4];
extern const u8 *gba_rom;
extern u32 gba_rom_size, gba_rom_mask;
/* a Vast Fame cartridge; a program that prints on a development cartridge */
extern u32 cart_locked, cart_prints;
extern u8 gba_bios[0x4000];
extern u32 gba_bios_real;      /* 1: a BIOS file is loaded; 0: the built-in replacement */
extern s16 gba_audio[GBA_AUDIO_MAX * 2];
extern u32 gba_audio_frames;
extern u16 gba_channel_volume[6];

/* gba_cpu.c */
void cpu_reset(u32 skip_bios);
void cpu_step(void);                 /* runs one instruction (or idles) */
void cpu_set_mode(u32 mode);
void cpu_repeat_instruction(void);   /* the built-in BIOS runs the SWI again */
void cpu_branch(u32 addr);           /* the built-in BIOS jumps (ARM state) */

/* gba_mem.c */
u32  mem_read32(u32 addr);
u32  mem_read16(u32 addr);
u32  mem_read8(u32 addr);
void mem_write32(u32 addr, u32 v);
void mem_write16(u32 addr, u32 v);
void mem_write8(u32 addr, u32 v);
/* The CPU's use of the bus: these take the access's time (and DMA's, if one
 * is waiting), then do it. */
u32  bus_read(u32 addr, u32 width, u32 seq);
void bus_write(u32 addr, u32 v, u32 width, u32 seq);
void bus_fetch(u32 addr, u32 width, u32 seq);   /* an opcode's time only */
void bus_idle(u32 n);                /* internal cycles */
void time_sync(void);                /* brings the hardware up to the CPU */
void time_plan(void);
u32  time_due(void);
void wait_table(void);               /* the access times WAITCNT asks for */
void loop_back(u32 at);              /* the CPU jumped back a little: is it waiting? */
extern u32 loop_seen;                /* something happened that it can't be waiting through */
void bus_sleep(void);                /* the CPU sleeps: on to the next event */
void cpu_halt(void);
u32  cpu_awake(void);                /* an enabled interrupt ends a halt */
/* an interrupt has reached the CPU (more: that many cycles ago) */
u32  cpu_irq_line(u32 more);
extern u32 oc_percent, oc_frac;
extern u32 bios_running;             /* 1 while the built-in BIOS does a call */
void io_reset(void);
void dma_trigger(u32 timing);        /* 1 V-Blank, 2 H-Blank */
void dma_fifo_request(u32 fifo);
void irq_raise(u32 bits);
void keypad_check(void);
void cart_detect(void);
void save_detect(void);

/* gba_ppu.c */
void ppu_reset(u32 from_bios);
void ppu_run(u32 cycles);
void ppu_before_write(u32 off, u32 v);
u32  ppu_next_event(void);

/* gba_apu.c */
void apu_reset(void);
void apu_sync(void);                 /* brings the sound up to date */
extern u32 apu_owed;                 /* cycles it hasn't run yet */
void apu_io_write(u32 addr, u32 value);
void apu_timer_overflow(u32 timer);
u32  apu_io_read(u32 addr);

/* gba_link.c */
u32  link_horizon(u32 most);
u32  link_read(u32 off, u32 v);
u32  link_write(u32 off, u32 v);
void link_reset(void);

/* gba_core.c: the parts of a frame, for emu_run_frame and emu_link_run */
void gba_frame_begin(void);
u32  gba_frame_over(void);
void gba_frame_end(void);

/* gba_bios.c */
void bios_hle_init(void);
void bios_hle_swi(u32 number);

static inline u16 io16(u32 off) { return (u16)(g.io[off] | g.io[off + 1] << 8); }
static inline u32 io32(u32 off) { return (u32)io16(off) | (u32)io16(off + 2) << 16; }

/* gba_gpio.c */
u32 gpio_cart_features(const u8 *rom, u32 size);
void gpio_run(u32 cycles);
extern u32 gba_clock_held;              /* the host keeps the clock (fast forward) */
u32  gpio_advance_clock(u32 seconds);   /* 0 if the cartridge has no clock */
u32 gpio_readable(u32 addr);
u32 gpio_read16(u32 addr);
u32 gpio_write16(u32 addr, u32 v);
u32  tilt_read(u32 addr);
void tilt_write(u32 addr, u32 v);
extern u32 gba_light;
extern s32 gba_tilt_x, gba_tilt_y, gba_spin;

/* gba_ereader.c */
void ereader_reset(void);
void ereader_run(u32 cycles);
u32  ereader_horizon(u32 most);
u32  ereader_read16(u32 addr);
void ereader_write16(u32 addr, u32 v);
u32  ereader_owns(u32 addr);
u32  ereader_read8(u32 addr);
void ereader_write8(u32 addr, u32 v);
u32 save_data_size(void);            /* gba_mem.c: without the clock's bytes */

#endif
