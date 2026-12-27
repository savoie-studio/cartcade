/*
 * pm.h — shared definitions for the Pokémon Mini core.
 *
 * Time is counted in processor cycles (4 MHz). A frame of the core is one
 * round of the picture chip's counter, 72 a second. Every time in the
 * machine struct counts from the start of the current frame.
 */
#ifndef PM_CORE_H
#define PM_CORE_H

#include "../common/emu_common.h"
#include "../common/emu_sound.h"

#define PM_CLOCK 4000000
#define PM_TICK 856                     /* cycles for each step of the counter */
#define PM_FRAME (65 * PM_TICK)
#define PM_W 96
#define PM_H 64
#define PM_RATE 48000                   /* sound samples a second */
#define PM_SAMPLES 670                  /* the most in a frame */
#define PM_EEPROM 8192
#define PM_SAVE (PM_EEPROM + 8)         /* and the clock (pm_mem.c) */
#define PM_NEVER 0x7FFFFFFF             /* a time that doesn't come */

/* ---- The processor, a Seiko Epson S1C88 ---- */

enum {                                  /* bits of the status register SC */
    SC_Z = 1, SC_C = 2, SC_V = 4, SC_N = 8,
    SC_D = 0x10,                        /* decimal sums */
    SC_U = 0x20,                        /* sums on the low 4 bits alone */
    SC_LEVEL = 0xC0                     /* only interrupts above this level get in */
};
enum { BA, HL, IX, IY };                /* places in r */

typedef struct PmCpu {
    u16 r[4];
    u16 pc, sp;
    u8 sc, br;
    u8 cb, nb;                          /* the code bank, and the one from the next jump on */
    u8 ep, xp, yp;                      /* banks for HL and plain addresses, IX and IY */
    u8 halted, stopped;
    u8 hold;                            /* no interrupt before the next instruction */
    u8 dead;                            /* locked up: divided by zero */
} PmCpu;

/* ---- The timers ---- */

/* A whole timer, or two of 8 bits: the low half first in each list. */
typedef struct PmTimer {
    u32 wait[2];                        /* until the next step, in 128ths of a cycle */
    u16 count, preset, pivot;
    u8 scale, source, control[2];
} PmTimer;

/* ---- The screen and its controller, an SED1565 ---- */

typedef struct PmLcd {
    u8 ram[9][132];
    u8 page, column, start, contrast;
    u8 reversed, all_on, inverted, on, upside_down;
    u8 rewriting, column_kept;          /* reading doesn't move on */
    u8 contrast_next;                   /* the next byte is the contrast */
    u8 past[3][PM_H / 8 * PM_W];        /* the last pictures, newest first */
    u8 gray[PM_H / 8 * PM_W];           /* 1 for dots that flicker to look gray */
    u16 level[PM_W * PM_H];             /* how dark each dot is now (pm_video.c) */
} PmLcd;

/* ---- The serial EEPROM ---- */

typedef struct PmSerial {
    u8 clock, data;                     /* the lines as the console drives them */
    u8 answer;                          /* the data line as the chip does */
    u8 stage, bits, shift;
    u16 at;
} PmSerial;

/* ---- Asleep: only the power button wakes it ---- */
enum { PM_AWAKE, PM_SUSPENDED, PM_OFF };

/* ---- The whole machine: a save state is a copy of it ---- */

typedef struct PM {
    s32 now;
    PmCpu cpu;
    u8 ram[0x1000];
    u8 save[PM_SAVE];
    u8 bus;                             /* the last byte read */
    u8 system[3], battery;              /* registers 0x00 to 0x02, and 0x10 */
    u8 other[16];                       /* ones with no known use */
    u8 priority[3], enabled[4], active[4];
    u8 asleep;                          /* PM_..., without a BIOS file only */
    u8 keys;                            /* 1 for those that are down */
    u8 shaken;
    u8 io_out, io_data;
    PmSerial serial;
    s32 motor_since;                    /* or PM_NEVER: it is off */
    /* clocks */
    s32 timers_at;                      /* the timers are worked out up to here */
    PmTimer timer[3];
    u8 clock256_on, clock256;
    u32 wait256;                        /* cycles until its next step */
    u8 seconds_on;
    u32 wait_second;
    /* the picture chip */
    u8 mode, rate, step, copying;
    u8 map_y, map_x;                    /* as written */
    u8 map_y_used, map_x_used;
    u32 map_at, sprites_at;
    s32 stall_end;                      /* the processor waits until then */
    PmLcd lcd;
    /* sound */
    u8 mute, volume;
    EmuSound sound;
} PM;

extern PM pm;
extern const u8 *pm_rom;
extern u32 pm_rom_mask;
extern u8 pm_bios[0x1000];
extern u32 pm_has_bios;
extern s32 pm_until;                    /* the processor runs up to here */
extern u32 pm_irq_level;                /* the highest level that is waiting */
extern u32 pm_speed, pm_speed_rest;     /* overclock, percent; what is left over */

/* pm_cpu.c */
void pm_cpu_reset(void);
void pm_cpu_run(void);                  /* until pm_until */
void pm_cpu_interrupt(u32 number, u32 level);
/* pm_mem.c */
u8 pm_read(u32 address);
void pm_write(u32 address, u32 value);
u8 pm_peek(u32 address);                /* memory only, for the picture chip */
void pm_raise(u32 number);              /* an interrupt's cause has come */
void pm_irq_update(void);
u32 pm_irq_waiting(void);               /* the number of the first in line */
extern s32 pm_motor_time;               /* cycles it ran in this frame */
u32 pm_seconds(void);
void pm_set_seconds(u32 value);
/* pm_time.c */
void pm_time_sync(void);                /* the timers and the sound up to now */
s32 pm_time_next(void);                 /* when one of them has to be looked at */
void pm_timer_control(u32 timer, u32 half, u32 value);
void pm_timer_scale(u32 timer, u32 value);
/* pm_video.c */
s32 pm_video_next(void);
void pm_video_event(void);
void pm_frame_over(void);
void pm_lcd_command(u32 value);
void pm_lcd_write(u32 value);
u8 pm_lcd_read(void);
void pm_lcd_reset(void);
void pm_scroll(void);
void pm_show(void);
extern u8 pm_screen[PM_W * PM_H * 4];
/* pm_bios.c */
void pm_boot(void);
void pm_bios_call(u32 number);
/* pm_core.c */
extern u32 pm_clock_held;               /* the host keeps the time of day */
extern u32 pm_volume;
extern s16 pm_audio[PM_SAMPLES * 2];
extern u32 pm_audio_frames;

#endif
