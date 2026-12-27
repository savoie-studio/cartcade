/*
 * gw.h — the parts of the Game & Watch core: one of Sharp's 4-bit chips
 * (gw_cpu.c) and the picture (gw_picture.c), joined in gw_core.c.
 */
#ifndef GW_H
#define GW_H

#include "../common/emu_common.h"
#include "../common/emu_sound.h"

enum { SM5A, SM510, SM511, SM512 };     /* the kinds of chip */

#define GW_CLOCK 32768                  /* the watch crystal, in Hz */
#define GW_FRAME 546                    /* its ticks in a frame: 60.01 frames a second */
#define GW_RATE 48000
#define GW_SOUND_PARTS 16               /* of a tick: emu_sound.h wants a clock above 384 kHz */
#define GW_SAMPLES 804                  /* the most in one frame */

/* The segments of the screen. On an SM5A a number is output x 8 + pin x 2 +
 * common; on the others group (a, b, bs, c) x 64 + pin x 4 + common. */
#define GW_SEGMENTS 256
#define GW_SEG_FULL 640                 /* a segment's level when it is fully dark */

/* The machine: everything here is in save states. */
typedef struct GW {
    u16 pc, stack[2];
    u8 acc, carry, bl, bm;              /* the registers; bm and bl point into ram */
    u8 op, high_ram, skip, halted;      /* the last instruction; SBM's effect */
    u8 wait;                            /* crystal ticks until the next instruction */
    u8 clock_div;                       /* crystal ticks for each cycle: 2 or 4 */
    u16 divider;                        /* 15 bits, counting the crystal */
    u8 second;                          /* a second has passed */
    u8 r;                               /* the output for sound */
    u8 w, s;                            /* the shifter, and the lines that read buttons */
    u8 l, x, y, bp, bleeder;            /* the screen's extra segments and switches */
    u8 out[9], out_next[9];             /* the SM5A's screen outputs, and the next ones */
    u8 mx, cb, in_sub;                  /* the SM5A's flags */
    u8 melody_on, melody_end, melody_at, melody_step, melody_phase, melody_count;
    u8 ram[128];                        /* 4 bits in each */
    u16 level[GW_SEGMENTS];             /* how dark each segment is, 0 to GW_SEG_FULL */
    u8 sound_level;
    EmuSound sound;
} GW;

extern GW gw;
extern u8 gw_program[4096], gw_melody[256];
extern u32 gw_chip;

/* The buttons, asked by the chip (gw_core.c). */
u32 gw_read_k(void);
u32 gw_read_ba(void);
u32 gw_read_b(void);

void gw_cpu_reset(void);
void gw_cpu_tick(void);                 /* one tick of the crystal */
u32 gw_segment_on(u32 number);          /* what the chip sends to a segment now */

/* The picture. */
#define GW_MAX_WIDTH 1600
#define GW_MAX_HEIGHT 1200
#define GW_PICTURE_MAX (160u << 20)
extern u32 gw_width, gw_height;
extern u8 *gw_screen;
s32 gw_picture_start(void);             /* memory, and the plain picture */
u8 *gw_picture_buffer(u32 size);
s32 gw_picture_load(u32 size);
void gw_picture_draw(u32 (*pressed)(u32 port, u32 mask));

#endif
