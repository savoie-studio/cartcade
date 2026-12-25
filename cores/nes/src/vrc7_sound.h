/*
 * The VRC7's sound chip: six channels of FM. The code is ours. What it knows
 * of the chip comes from the YM2413 researchers' measurements (SMS Power) and
 * the NESdev wiki's VRC7 page. emu2413 by Mitsutaka Okazaki, which this
 * replaced, settled two things they leave open: the curve of a rising note,
 * and what happens between two notes (docs/IDEAS.md).
 *
 * A channel is two voices, each a sine wave with a loudness curve. The first,
 * the modulator, isn't heard: it bends the wave of the second, the carrier.
 *
 * What the chip remembers is Vrc7Sound: its registers, its clocks, and
 * how far each voice has come. Whatever else a voice needs follows from the
 * registers, is worked out when one is written (vrc7_tune), and so isn't in
 * save states.
 */
#include "vrc7_tables.h"

/* A note's loudness curve. DAMP silences what the voice was still playing
   before the new note rises. The numbers are in save states. */
enum { FM_RISE, FM_FALL, FM_HOLD, FM_FADE, FM_DAMP };
#define FM_SILENT 127       /* loudness: attenuation in steps of 0.375 dB */
#define FM_FAINT  123       /* quieter than this isn't heard */

typedef struct Vrc7Voice {
    u32 phase;              /* place in the wave: a turn is 2^19, and turns add up */
    u8 level, stage;
} Vrc7Voice;

typedef struct Vrc7Channel {
    s32 echo[2];            /* the modulator's last two samples, newest first */
    Vrc7Voice mod, car;
} Vrc7Channel;

typedef struct Vrc7Sound {
    u8 reg[64];
    u32 clock;              /* samples since the reset: the beat of all curves */
    u32 vibrato, tremolo;   /* samples too, but these two can be held or sped up */
    Vrc7Channel channel[6];
} Vrc7Sound;

static Vrc7Sound vrc7_sound;

/* Worked out from the registers, for each modulator and carrier. */
static struct Vrc7Tuned {
    u32 turn[8];            /* phase steps a sample, in each eighth of vibrato */
    u8 trembles, half_wave, feedback;
    u8 quieter;             /* attenuation by the level or volume and the pitch */
    u8 floor;               /* where FALL ends, in steps of 3 dB */
    u8 rate[5];             /* 0 to 63 for each stage */
} vrc7_tuned[12];

/* The 15 instruments in the chip, as NESdev's VRC7 page lists them; they were
   read from a photograph of it. */
static const u8 vrc7_instruments[15][8] = {
    {0x03, 0x21, 0x05, 0x06, 0xE8, 0x81, 0x42, 0x27},
    {0x13, 0x41, 0x14, 0x0D, 0xD8, 0xF6, 0x23, 0x12},
    {0x11, 0x11, 0x08, 0x08, 0xFA, 0xB2, 0x20, 0x12},
    {0x31, 0x61, 0x0C, 0x07, 0xA8, 0x64, 0x61, 0x27},
    {0x32, 0x21, 0x1E, 0x06, 0xE1, 0x76, 0x01, 0x28},
    {0x02, 0x01, 0x06, 0x00, 0xA3, 0xE2, 0xF4, 0xF4},
    {0x21, 0x61, 0x1D, 0x07, 0x82, 0x81, 0x11, 0x07},
    {0x23, 0x21, 0x22, 0x17, 0xA2, 0x72, 0x01, 0x17},
    {0x35, 0x11, 0x25, 0x00, 0x40, 0x73, 0x72, 0x01},
    {0xB5, 0x01, 0x0F, 0x0F, 0xA8, 0xA5, 0x51, 0x02},
    {0x17, 0xC1, 0x24, 0x07, 0xF8, 0xF8, 0x22, 0x12},
    {0x71, 0x23, 0x11, 0x06, 0x65, 0x74, 0x18, 0x16},
    {0x01, 0x02, 0xD3, 0x05, 0xC9, 0x95, 0x03, 0x02},
    {0x61, 0x63, 0x0C, 0x00, 0x94, 0xC0, 0x33, 0xF6},
    {0x21, 0x72, 0x0D, 0x00, 0xC1, 0xD5, 0x56, 0x06},
};

/* Works out a channel's two voices from the registers. */
static void vrc7_tune(u32 channel) {
    static const u8 multiples[16] = {1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30};
    /* How much quieter the top octave is at 6 dB an octave, by the pitch's
     * top four bits. */
    static const u8 slope[16] = {
        0, 48, 64, 74, 80, 86, 90, 94, 96, 100, 102, 104, 106, 108, 110, 112};
    const u8 *reg = vrc7_sound.reg;
    u32 key = reg[0x20 + channel], choice = reg[0x30 + channel];
    u32 pitch = reg[0x10 + channel] | (key & 1) << 8, octave = key >> 1 & 7;
    const u8 *sound = choice >> 4 ? vrc7_instruments[(choice >> 4) - 1] : reg;
    for (u32 carrier = 0; carrier < 2; carrier++) {
        struct Vrc7Tuned *t = &vrc7_tuned[channel * 2 + carrier];
        u32 flags = sound[carrier], scale = sound[2 + carrier] >> 6;
        u32 rise_fall = sound[4 + carrier], floor_fade = sound[6 + carrier], holds = flags & 0x20;
        /* Vibrato bends the pitch by up to its top three bits: half way, all
           the way, half way back, then the same below. */
        s32 sway = flags & 0x40 ? (s32)(pitch >> 6) : 0;
        for (u32 i = 0; i < 8; i++) {
            s32 bend = i & 1 ? sway >> 1 : i & 2 ? sway : 0;
            u32 bent = (u32)((s32)pitch * 2 + (i & 4 ? -bend : bend));
            t->turn[i] = bent * multiples[flags & 15] << octave >> 2;
        }
        t->trembles = flags >> 7;
        t->half_wave = sound[3] >> (3 + carrier) & 1;
        t->feedback = carrier ? 0 : sound[3] & 7;
        s32 steep = slope[pitch >> 5] - 16 * (s32)(7 - octave);
        u32 cut = scale && steep > 0 ? (u32)steep >> (3 - scale) : 0;
        t->quieter = (u8)(cut + (carrier ? (choice & 15) * 8 : (sound[2] & 63) * 2));
        t->floor = (u8)(floor_fade >> 4);
        /* Higher notes have quicker curves. */
        u32 quicker = octave * 2 + (pitch >> 8);
        if (!(flags & 0x10)) quicker >>= 2;
        u32 rates[5];
        rates[FM_RISE] = rise_fall >> 4;
        rates[FM_FALL] = rise_fall & 15;
        rates[FM_HOLD] = holds ? 0 : floor_fade & 15;
        rates[FM_FADE] = key & 0x20 ? 5 : holds ? floor_fade & 15 : 7;
        rates[FM_DAMP] = 12;
        for (u32 s = 0; s < 5; s++) {
            u32 rate = rates[s] ? rates[s] * 4 + quicker : 0;
            /* A modulator stands still once the key is up. */
            if (!carrier && !(key & 0x10)) rate = 0;
            t->rate[s] = (u8)(rate > 63 ? 63 : rate);
        }
    }
}

static void vrc7_sound_loaded(void) {           /* after a reset or a save state */
    for (u32 c = 0; c < 6; c++) vrc7_tune(c);
}

static void vrc7_sound_reset(void) {
    u32 vibrato = vrc7_sound.vibrato;           /* the one thing a reset leaves alone */
    mem_zero(&vrc7_sound, sizeof vrc7_sound);
    vrc7_sound.vibrato = vibrato;
    for (u32 c = 0; c < 6; c++) {
        Vrc7Channel *ch = &vrc7_sound.channel[c];
        ch->mod.level = ch->car.level = FM_SILENT;
        ch->mod.stage = ch->car.stage = FM_FADE;
    }
    vrc7_sound_loaded();
}

/* A write to a register: 0 to 7 the free instrument, $0F tests, then each
   channel's pitch, key and octave, and instrument and volume. */
static void vrc7_sound_write(u32 r, u8 value) {
    u32 channel = r & 15;
    if (r < 8) {
        vrc7_sound.reg[r] = value;
        for (u32 c = 0; c < 6; c++) if (!(vrc7_sound.reg[0x30 + c] >> 4)) vrc7_tune(c);
    } else if (r == 0x0F) {
        vrc7_sound.reg[r] = value;
    } else if (r >= 0x10 && r < 0x40 && channel < 6) {
        u8 changed = vrc7_sound.reg[r] ^ value;
        vrc7_sound.reg[r] = value;
        if (r >> 4 == 2 && (changed & 0x10)) {          /* a key pressed or let go */
            Vrc7Channel *ch = &vrc7_sound.channel[channel];
            if (value & 0x10) ch->mod.stage = ch->car.stage = FM_DAMP;
            else ch->car.stage = FM_FADE;
        }
        vrc7_tune(channel);
    }
}

/* The curves move on the beats of one clock. A rate's upper bits say how often
   there is a beat; its lower two which of eight beats count: 4, 5, 6 or 7. */
static const u8 fm_beats[4] = {0xAA, 0xBA, 0xEE, 0xFE};

/* Steps a voice gets quieter by in this sample. */
static u32 fm_fall(u32 rate, u32 clock) {
    u32 speed = rate >> 2, beats = fm_beats[rate & 3];
    if (speed == 0) return 0;
    if (speed < 13) {
        u32 wait = 13 - speed;
        return clock & ((1u << wait) - 1) ? 0 : beats >> (clock >> wait & 7) & 1;
    }
    /* Faster than a beat a sample: some samples take two steps. */
    if (speed == 13) return beats >> ((clock >> 1 & 6) | (clock & 1)) & 1;
    return speed == 14 ? 1 + (beats >> (clock >> 1 & 6) & 1) : 2;
}

/* A rising note covers a part of the way that is left, so it slows down as it
   nears the top. Below speed 12 its beats last four samples. */
static u32 fm_rise(u32 level, u32 rate, u32 clock) {
    u32 speed = rate >> 2, beats = fm_beats[rate & 3], part;
    if (speed == 0 || speed == 15) return level;
    if (speed < 12) {
        u32 wait = 13 - speed;
        if ((clock & ((1u << wait) - 1) & ~3u) || !(beats >> (clock >> wait & 7) & 1)) return level;
        part = 4;
    } else {
        part = 16 - speed - (beats >> (clock >> 1 & 6) & 1);
    }
    u32 step = (level >> part) + 1;
    return step < level ? level - step : 0;
}

/* Moves a voice's curve on by a sample. Says when a new note starts. */
static u32 fm_curve(Vrc7Voice *v, const struct Vrc7Tuned *t, u32 clock) {
    u32 rate = t->rate[v->stage], level = v->level;
    if (v->stage == FM_RISE) {
        level = fm_rise(level, rate, clock);
        if (level == 0) v->stage = FM_FALL;
    } else if (v->stage == FM_FALL) {
        if (level >> 3 != t->floor) level += fm_fall(rate, clock);
        if (level > FM_SILENT) level = FM_SILENT;
        if (level >> 3 == t->floor) v->stage = FM_HOLD;
    } else {
        level += fm_fall(rate, clock);
        if (level > FM_SILENT) level = FM_SILENT;
        if (v->stage == FM_DAMP && level >= FM_FAINT && (rate >> 2 != 12 || !(clock & 1))) {
            v->stage = FM_RISE;
            if (t->rate[FM_RISE] >= 60) { level = 0; v->stage = FM_FALL; }
            v->level = (u8)level;
            return 1;
        }
    }
    v->level = (u8)level;
    return 0;
}

/* The voice's wave at `place` (1024 to a turn), as loud as the curve says. */
static s32 fm_wave(const struct Vrc7Tuned *t, u32 place, u32 level, u32 tremble) {
    u32 below = place & 0x200;
    if (level > FM_FAINT || (below && t->half_wave)) return 0;
    u32 quiet = level + t->quieter + (t->trembles ? tremble : 0);
    if (quiet > FM_SILENT) quiet = FM_SILENT;
    u32 loss = quiet * 16 + fm_sine[place & 0x100 ? ~place & 0xFF : place & 0xFF];
    s32 height = fm_level[loss & 0xFF] >> (loss >> 8);
    return below ? ~height : height;            /* the chip has a zero above and one below */
}

/* The chip's next sample: 49,716 a second, all six channels together. */
static s32 vrc7_sound_sample(void) {
    Vrc7Sound *s = &vrc7_sound;
    u32 test = s->reg[0x0F];
    if (test & 2) s->vibrato = s->tremolo = 0;
    else { s->vibrato += test & 8 ? 1024 : 1; s->tremolo += test & 8 ? 64 : 1; }
    s->clock++;
    /* Tremolo climbs to 13 steps and back down in 210 parts of 64 samples. */
    u32 part = (s->tremolo >> 6) % 210, tremble = (part < 105 ? part : 210 - part) >> 3;
    u32 eighth = s->vibrato >> 10 & 7;
    s32 sum = 0;
    for (u32 c = 0; c < 6; c++) {
        Vrc7Channel *ch = &s->channel[c];
        const struct Vrc7Tuned *mod = &vrc7_tuned[c * 2], *car = mod + 1;
        fm_curve(&ch->mod, mod, s->clock);
        ch->mod.phase += mod->turn[eighth];
        u32 place = ch->mod.phase >> 9;
        if (fm_curve(&ch->car, car, s->clock)) ch->mod.phase = ch->car.phase = 0;
        ch->car.phase += car->turn[eighth];
        if (test & 4) place = ch->mod.phase = ch->car.phase = 0;
        /* The modulator bends its own wave too, by its last two samples. */
        if (mod->feedback) place += (u32)((ch->echo[0] + ch->echo[1]) >> (8 - mod->feedback));
        ch->echo[1] = ch->echo[0];
        ch->echo[0] = fm_wave(mod, place, test & 1 ? 0 : ch->mod.level, tremble);
        if (ch->car.level <= FM_FAINT || (test & 1))
            sum -= fm_wave(car, (ch->car.phase >> 9) + (u32)(ch->echo[0] * 2),
                test & 1 ? 0 : ch->car.level, tremble);
    }
    return sum;
}
