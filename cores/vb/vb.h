/*
 * vb.h — shared definitions for the Virtual Boy core.
 *
 * Time is counted in processor cycles (20 MHz). A frame of the core is one
 * display frame of the console, 20 ms, in which the picture for the left
 * eye is shown and then the one for the right. Every time in the machine
 * struct counts from the start of the current frame.
 */
#ifndef VB_CORE_H
#define VB_CORE_H

#include "../common/emu_common.h"

#define VB_CLOCK 20000000
#define VB_FRAME 400000                 /* cycles in a display frame, 20 ms */
#define VB_MS (VB_CLOCK / 1000)
#define VB_W 384                        /* one eye's picture */
#define VB_H 224
#define VB_RATE 41700                   /* sound samples a second */
#define VB_SAMPLES 834                  /* in a frame */
#define VB_NEVER 0x7FFFFFFF             /* a time that doesn't come */

/* ---- The processor, an NEC V810 with Nintendo's additions ---- */

enum {                                  /* bits of the status word */
    PSW_Z = 1, PSW_S = 2, PSW_OV = 4, PSW_CY = 8,
    PSW_FPR = 0x10, PSW_FUD = 0x20, PSW_FOV = 0x40, PSW_FZD = 0x80, PSW_FIV = 0x100,
    PSW_FRO = 0x200, PSW_ID = 0x1000, PSW_AE = 0x2000, PSW_EP = 0x4000, PSW_NP = 0x8000
};

typedef struct VbCpu {
    u32 r[32];
    u32 pc, psw;
    u32 eipc, eipsw, fepc, fepsw, ecr, adtre, sr29, sr31;
    u32 cache_on;
    u32 cache[128];                     /* a block's address; bits 0, 1: which half is held */
    u8 halted;                          /* waiting for an interrupt */
    u8 dead;                            /* stopped until reset, by a third exception in a row */
    u8 loads, stores;                   /* how many of either came just before */
} VbCpu;

/* ---- The picture chip (VIP) ---- */

typedef struct VbVip {
    u16 intpnd, intenb;
    u16 dpctrl;                         /* LOCK, SYNCE, RE and DISP as written */
    u16 brta, brtb, brtc, rest;
    u16 frmcyc;
    u16 xpen, sbcmp;
    u16 spt[4], gplt[4], jplt[4];
    u16 bkcol, bkcol_used;              /* a new color is used from the second row on */
    u16 step;                           /* the next of the frame's fixed events */
    u16 busy_eye;                       /* 1 left, 2 right: being shown now */
    u16 wait;                           /* display frames until the next game frame */
    u16 buffer;                         /* the one being drawn, or drawn last */
    u16 drawing, row;                   /* the row of 8 lines being drawn */
    u16 overtime;
    s32 row_start, row_end;             /* times */
} VbVip;

/* ---- The sound chip (VSU) ---- */

typedef struct VbChannel {
    u8 on;
    u8 interval;                        /* the register with the length */
    u8 left, right;
    u8 ev0, ev1;                        /* envelope registers */
    u8 wave;
    u8 env, pos, sample;
    u16 freq, freq_now;
    s32 wait, env_wait, stop_wait;      /* cycles until each next happens */
} VbChannel;

typedef struct VbVsu {
    VbChannel ch[6];
    u8 wave[5][32];
    s8 mod[32];
    u8 sweep;
    u8 mod_pos, mod_done;
    u16 mod_next;                       /* the pitch from the next step on */
    s32 mod_wait;
    u32 noise;
    u32 made;                           /* samples so far in this frame */
    s32 level[2];                       /* the output's average, which the console removes */
} VbVsu;

/* ---- The whole machine. No pointers. ---- */

typedef struct VB {
    s32 now;
    VbCpu cpu;
    VbVip vip;
    VbVsu vsu;
    /* timer */
    s32 tick_at;                        /* the next 20 us tick */
    u16 tim_count, tim_reload;
    u8 tim_ctrl, tim_zero, tim_irq, tim_tick;
    /* controller */
    s32 pad_at;                         /* when the reading under way is done */
    u16 pad, pad_read;                  /* the buttons, and what the last reading got */
    u8 pad_ctrl, pad_clocks;
    /* link port, with nothing connected */
    s32 link_at;
    u8 link_ctrl, link_signal, link_out, link_in, link_irq;
    u8 waits;                           /* WCR */
    u8 vram[0x40000];
    u8 wram[0x10000];
    u8 save[0x4000];
} VB;

extern VB vb;
extern const u8 *vb_rom;
extern u32 vb_rom_mask;

/* How far the processor may run before something else happens. Setting it to
 * 0 makes the main loop look again at once. */
extern s32 vb_until;

/* vb_mem.c */
u32 vb_read8(u32 a);
u32 vb_read16(u32 a);
u32 vb_read32(u32 a);
void vb_write8(u32 a, u32 v);
void vb_write16(u32 a, u32 v);
void vb_write32(u32 a, u32 v);
extern u8 vb_wait[8];
void vb_wait_table(void);
void vb_timer_tick(void);
void vb_pad_done(void);
void vb_link_done(void);

/* vb_cpu.c */
extern u32 vb_speed, vb_speed_rest;
void vb_cpu_reset(void);
void vb_cpu_run(void);
void vb_cpu_interrupt(u32 level);

/* vb_vip.c */
extern u8 vb_eye[2][VB_W * VB_H];
void vb_vip_reset(void);
u32 vb_vip_read(u32 a);
void vb_vip_write(u32 a, u32 v);
s32 vb_vip_next(void);
void vb_vip_event(void);

/* vb_vsu.c */
extern s16 vb_audio[VB_SAMPLES * 2];
extern u16 vb_volume[6];
void vb_vsu_reset(void);
void vb_vsu_write(u32 a, u32 v);
void vb_vsu_sync(s32 time);

static inline u32 get16(const u8 *p) { return p[0] | (u32)p[1] << 8; }
static inline void put16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
/* The lowest `bits` bits of a number, as a signed value. */
static inline s32 sign(u32 v, u32 bits) { return (s32)(v << (32 - bits)) >> (32 - bits); }

#endif
