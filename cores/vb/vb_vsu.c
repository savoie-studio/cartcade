/*
 * vb_vsu.c — the sound chip (VSU): four wave channels, a fifth that can
 * also bend its pitch, and noise.
 *
 * It is brought up to date whenever the game writes to it and at the end of
 * each frame, one sample (41,700 a second) at a time.
 */
#include "vb.h"

s16 vb_audio[VB_SAMPLES * 2];
u16 vb_volume[6] = { 256, 256, 256, 256, 256, 256 };

/* Cycles of the slower clocks: how long a note lasts, the envelope, and the
 * two speeds of the pitch changes. */
#define LENGTH_CLOCK 76800
#define ENVELOPE_CLOCK 307200
#define PITCH_CLOCK 19200

void vb_vsu_reset(void) { memset(&vb.vsu, 0, sizeof vb.vsu); }

/* Cycles between two samples of a channel. */
static s32 period(u32 i) {
    return (s32)(2048 - vb.vsu.ch[i].freq_now) * (i == 5 ? 40 : 4);
}

/* ---- Channel 5's pitch ---- */

enum { PITCH_ON = 0x40, PITCH_REPEAT = 0x20, PITCH_TABLE = 0x10 };

static s32 pitch_period(void) {
    u32 s = vb.vsu.sweep;
    return (s32)(s >> 4 & 7) * PITCH_CLOCK * (s & 0x80 ? 8 : 1);
}

/* Works out the pitch for the next step. A slide past the highest one stops
 * the channel at once, even while slides are off. */
static void pitch_plan(void) {
    VbVsu *v = &vb.vsu;
    VbChannel *c = &v->ch[4];
    u32 next = c->freq_now, by = next >> (v->sweep & 7);
    if (c->ev1 & PITCH_TABLE) {
        if (!v->mod_done) next = (c->freq + (u32)v->mod[v->mod_pos]) & 0x7FF;
    } else {
        next = v->sweep & 8 ? next + by : next - by;
        if (next > 2047) {
            c->on = 0;
            return;
        }
    }
    v->mod_next = (u16)next;
}

static void pitch_step(void) {
    VbVsu *v = &vb.vsu;
    VbChannel *c = &v->ch[4];
    c->freq_now = v->mod_next;
    if (c->ev1 & PITCH_TABLE && ++v->mod_pos == 32) {
        v->mod_pos = 0;
        if (!(c->ev1 & PITCH_REPEAT)) v->mod_done = 1;
    }
    pitch_plan();
}

/* ---- One channel ---- */

/* A step of the noise: a shift register, fed from two of its bits. */
static void noise_step(void) {
    static const u8 taps[8] = { 14, 10, 13, 4, 8, 6, 9, 11 };
    u32 n = vb.vsu.noise, bit = ~(n >> 7 ^ n >> taps[vb.vsu.ch[5].ev1 >> 4 & 7]) & 1;
    vb.vsu.noise = (n << 1 | bit) & 0x7FFF;
    vb.vsu.ch[5].sample = bit ? 63 : 0;
}

static void envelope_step(VbChannel *c) {
    if (!(c->ev1 & 1)) return;
    if (c->ev0 & 8 ? c->env < 15 : c->env > 0) c->env = (u8)(c->ev0 & 8 ? c->env + 1 : c->env - 1);
    else if (c->ev1 & 2) c->env = c->ev0 >> 4;
}

/* Moves a sounding channel on. */
static void advance(u32 i, s32 cycles) {
    VbChannel *c = &vb.vsu.ch[i];
    c->wait -= cycles;
    if (c->wait <= 0) {
        s32 p = period(i);
        u32 steps = (u32)(-c->wait / p) + 1;
        c->wait += (s32)steps * p;
        if (i == 5) while (steps--) noise_step();
        else c->pos = (c->pos + steps) & 31;
    }
    if (c->interval & 0x20 && (c->stop_wait -= cycles) <= 0) c->on = 0;
    if ((c->env_wait -= cycles) <= 0) {
        c->env_wait += ((c->ev0 & 7) + 1) * ENVELOPE_CLOCK;
        envelope_step(c);
    }
    if (i == 4 && c->ev1 & PITCH_ON && pitch_period() && (vb.vsu.mod_wait -= cycles) <= 0) {
        vb.vsu.mod_wait += pitch_period();
        pitch_step();
    }
}

/* A channel's output on one side, before the volume setting. */
static u32 loudness(const VbChannel *c, u32 side) {
    u32 v = side ? c->right : c->left;
    return v && c->env ? (v * c->env >> 3) + 1 : 0;
}

/* ---- The mix ---- */

/* Makes samples up to a time in the frame. The console's output goes
 * through a capacitor, which takes away the steady part. */
void vb_vsu_sync(s32 time) {
    VbVsu *v = &vb.vsu;
    while (v->made < VB_SAMPLES) {
        s32 at = (s32)(v->made * (VB_FRAME / 2) / (VB_SAMPLES / 2));
        s32 after = (s32)((v->made + 1) * (VB_FRAME / 2) / (VB_SAMPLES / 2));
        u32 sum[2] = { 0, 0 }, i, side;
        if (at > time) return;
        for (i = 0; i < 6; i++) {
            VbChannel *c = &v->ch[i];
            if (!c->on) continue;
            if (i < 5) c->sample = c->wave < 5 ? v->wave[c->wave][c->pos] : 0;
            for (side = 0; side < 2; side++)
                sum[side] += c->sample * loudness(c, side) * vb_volume[i];
            advance(i, after - at);
        }
        for (side = 0; side < 2; side++) {
            s32 out = (s32)(sum[side] >> 12) * 256, heard = out - v->level[side];
            v->level[side] += heard / 918;
            heard = heard * 3 / 16;
            vb_audio[v->made * 2 + side] =
                (s16)(heard > 32767 ? 32767 : heard < -32768 ? -32768 : heard);
        }
        v->made++;
    }
}

/* ---- Registers ---- */

/* The register that starts a channel puts everything about it back to its
 * beginning. */
static void start(u32 i, u32 v) {
    VbChannel *c = &vb.vsu.ch[i];
    c->interval = (u8)v;
    c->on = v >> 7 & 1;
    c->pos = 0;
    c->wait = period(i);
    c->env_wait = ((c->ev0 & 7) + 1) * ENVELOPE_CLOCK;
    c->stop_wait = (s32)((v & 31) + 1) * LENGTH_CLOCK;
    if (i == 4) {
        vb.vsu.mod_pos = vb.vsu.mod_done = 0;
        vb.vsu.mod_wait = pitch_period();
        pitch_plan();
    }
    if (i == 5) {
        vb.vsu.noise = 0;
        c->sample = 0;
    }
}

static void channel_write(u32 i, u32 which, u32 v) {
    VbChannel *c = &vb.vsu.ch[i];
    switch (which) {
    case 0: start(i, v); break;
    case 1:
        c->left = v >> 4 & 15;
        c->right = v & 15;
        break;
    case 2:
        c->freq = (u16)((c->freq & 0x700) | v);
        c->freq_now = (u16)((c->freq_now & 0x700) | v);
        break;
    case 3:
        c->freq = (u16)((c->freq & 0xFF) | (v & 7) << 8);
        c->freq_now = (u16)((c->freq_now & 0xFF) | (v & 7) << 8);
        break;
    case 4:
        c->ev0 = (u8)v;
        c->env = v >> 4 & 15;
        break;
    case 5:
        c->ev1 = (u8)v;
        if (i == 5) vb.vsu.noise = 0;
        break;
    case 6: c->wave = v & 15; break;
    case 7:
        if (i == 4) {
            s32 was = pitch_period();
            vb.vsu.sweep = (u8)v;
            /* A shorter step counts from the start of the one under way. */
            if (was > vb.vsu.mod_wait && pitch_period() > was - vb.vsu.mod_wait)
                vb.vsu.mod_wait += pitch_period() - was;
            else if (!was) vb.vsu.mod_wait = pitch_period();
        }
        break;
    default: break;
    }
}

/* Only the lowest of every four bytes exists. The waves can't be changed
 * while anything sounds, nor the pitch table while channel 5 does. */
void vb_vsu_write(u32 a, u32 v) {
    VbVsu *s = &vb.vsu;
    u32 i, any = 0;
    v &= 0xFF;
    a &= 0x7FC;
    vb_vsu_sync(vb.now);
    for (i = 0; i < 6; i++) any |= s->ch[i].on;
    if (a < 0x280) {
        if (!any) s->wave[a >> 7][a >> 2 & 31] = v & 63;
    } else if (a < 0x300) {
        if (!s->ch[4].on) s->mod[a >> 2 & 31] = (s8)v;
    } else if (a == 0x580) {
        if (v & 1) for (i = 0; i < 6; i++) s->ch[i].on = 0;
    } else if (a >= 0x400 && a < 0x580) {
        channel_write(a >> 6 & 7, a >> 2 & 15, v);
    }
}
