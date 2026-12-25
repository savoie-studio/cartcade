/*
 * emu_sound.h — a sound chip's changing level, made into samples with no
 * false tones. A level can change far faster than the samples come, and
 * tones too high for them would come out as wrong, lower ones. So the level
 * is averaged over eighths of a sample (steps), and each sample is a
 * low-pass filter over the last 160 of them (tools/make_sound_filter.py).
 * Then the constant part is taken off, as by the capacitor on the way out.
 *
 * This is standard signal processing, in our own code. Many emulators add a
 * smoothed step for every change instead, as in Blargg's Blip Buffer; here
 * the cost hardly depends on the game.
 *
 * Everything is machine state: a core keeps an EmuSound in its saved struct.
 */
#ifndef EMU_SOUND_H
#define EMU_SOUND_H

#include "emu_common.h"
#include "sound_filter.h"

typedef struct EmuSound {
    u32 at;                         /* how far into the step, in clock x 8 x rate */
    u32 step, place, started;       /* steps since the last sample; the oldest of `past` */
    float sum[2];                   /* level x cycles in this step */
    float base[2];                  /* the constant part, followed slowly */
    float past[2][SOUND_TAPS];
} EmuSound;

/* Where the samples go: the core's buffer, emptied each frame. */
typedef struct EmuSoundOut { s16 *samples; u32 *frames, max; } EmuSoundOut;

/* A finished step's average level (emu_common.c). */
void emu_sound_step(EmuSound *s, float left, float right, EmuSoundOut out);

/* Adds n cycles at one level: `clock` cycles and `rate` samples a second. */
static inline void emu_sound_run(
    EmuSound *s, u32 n, float left, float right, u32 clock, u32 rate, EmuSoundOut out) {
    const u32 per_cycle = rate * SOUND_STEPS;
    while (n) {
        /* the step ends in the last of these */
        u32 whole = (clock - s->at + per_cycle - 1) / per_cycle;
        float over;
        if (n < whole) {
            s->at += n * per_cycle;
            s->sum[0] += left * (float)n;
            s->sum[1] += right * (float)n;
            return;
        }
        n -= whole;
        s->at += whole * per_cycle - clock;
        over = (float)s->at / (float)per_cycle;
        s->sum[0] += left * ((float)whole - over);
        s->sum[1] += right * ((float)whole - over);
        emu_sound_step(s, s->sum[0] * ((float)per_cycle / (float)clock),
            s->sum[1] * ((float)per_cycle / (float)clock), out);
        s->sum[0] = left * over;
        s->sum[1] = right * over;
    }
}

#endif
