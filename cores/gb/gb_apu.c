/*
 * gb_apu.c — the sound chip: two pulse channels (the first with a frequency
 * sweep), a wave channel and a noise channel, mixed to stereo by NR50/NR51
 * and filtered down to 48 kHz (emu_sound.h).
 *
 * It runs only when something could tell: when its registers are used, when
 * the frame sequencer steps, and as a frame ends (apu_sync).
 */
#include "gb.h"

#define A (g.apu)

static const u8 duty_table[4] = { 0x01, 0x81, 0x87, 0x7E };   /* 12.5%, 25%, 50%, 75% */
/* Register bits that can't be read back come as 1. */
static const u8 read_masks[0x30] = {
    0x80, 0x3F, 0x00, 0xFF, 0xBF,  0xFF, 0x3F, 0x00, 0xFF, 0xBF,
    0x7F, 0xFF, 0x9F, 0xFF, 0xBF,  0xFF, 0xFF, 0x00, 0x00, 0xBF,
    0x00, 0x00, 0x70,  0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

/* The next frame-sequencer step is one that does not clock length counters. */
static int length_off_step(void) { return (A.fs_step & 1) != 0; }

/* ---- Pulse ---- */

/* The sweep's next frequency. One too high to play turns the channel off. */
static u16 sweep_calc(void) {
    u16 delta = (u16)(A.sweep_shadow >> A.sweep_shift);
    u16 f;
    if (A.sweep_negate) { f = (u16)(A.sweep_shadow - delta); A.sweep_negated = 1; }
    else f = (u16)(A.sweep_shadow + delta);
    if (f > 2047) A.sq[0].enabled = 0;
    return f;
}

/* The first channel's sweep: moves its pitch each time its timer runs out. */
static void sweep_clock(void) {
    if (A.sweep_timer && --A.sweep_timer) return;
    A.sweep_timer = A.sweep_period ? A.sweep_period : 8;
    if (A.sweep_enabled && A.sweep_period) {
        u16 f = sweep_calc();
        if (f <= 2047 && A.sweep_shift) {
            A.sweep_shadow = f;
            A.sq[0].freq = f;
            sweep_calc();
        }
    }
}

/* A note starts. */
static void square_trigger(int i) {
    A.sq[i].enabled = A.sq[i].dac;
    if (A.sq[i].length == 0) {
        A.sq[i].length = 64;
        if (A.sq[i].length_enable && length_off_step()) A.sq[i].length = 63;
    }
    A.sq[i].timer = (s32)(2048 - A.sq[i].freq) * 4;
    A.sq[i].vol = A.sq[i].env_init;
    A.sq[i].env_timer = A.sq[i].env_period ? A.sq[i].env_period : 8;
    if (i == 0) {
        A.sweep_shadow = A.sq[0].freq;
        A.sweep_timer = A.sweep_period ? A.sweep_period : 8;
        A.sweep_enabled = A.sweep_period || A.sweep_shift;
        A.sweep_negated = 0;
        if (A.sweep_shift) sweep_calc();
    }
}

/* ---- Frame sequencer ---- */

/* 256 times a second: a channel whose length runs out stops. */
static void length_clock(void) {
    int i;
    for (i = 0; i < 2; i++)
        if (A.sq[i].length_enable && A.sq[i].length && --A.sq[i].length == 0) A.sq[i].enabled = 0;
    if (A.w_length_enable && A.w_length && --A.w_length == 0) A.w_enabled = 0;
    if (A.n_length_enable && A.n_length && --A.n_length == 0) A.n_enabled = 0;
}

/* 64 times a second: a channel's volume goes up or down a step. */
static void env_step(u8 period, u8 up, u8 *timer, u8 *vol) {
    if (!period) return;
    if (*timer && --*timer) return;
    *timer = period;
    if (up && *vol < 15) (*vol)++;
    else if (!up && *vol > 0) (*vol)--;
}

/* The frame sequencer's eight steps, 512 a second. */
void apu_div_event(void) {
    apu_sync();
    if (!A.power) return;
    switch (A.fs_step) {
    case 0: case 4: length_clock(); break;
    case 2: case 6: length_clock(); sweep_clock(); break;
    case 7:
        env_step(A.sq[0].env_period, A.sq[0].env_up, &A.sq[0].env_timer, &A.sq[0].vol);
        env_step(A.sq[1].env_period, A.sq[1].env_up, &A.sq[1].env_timer, &A.sq[1].vol);
        env_step(A.n_env_period, A.n_env_up, &A.n_env_timer, &A.n_vol);
        break;
    }
    A.fs_step = (u8)((A.fs_step + 1) & 7);
}

/* ---- Channel clocks and mixing ---- */

/* How many dots each channel's step takes. */
static u32 noise_period(void) {
    static const u8 div[8] = { 8, 16, 32, 48, 64, 80, 96, 112 };
    return (u32)div[A.n_divisor] << A.n_shift;
}

/* The noise's shift register, 15 bits or 7. */
static void noise_step(void) {
    u16 x = (u16)((A.n_lfsr ^ (A.n_lfsr >> 1)) & 1);
    A.n_lfsr = (u16)((A.n_lfsr >> 1) | (x << 14));
    if (A.n_width7) A.n_lfsr = (u16)((A.n_lfsr & ~0x40) | (x << 6));
}

/* Runs a timer on; returns how many times it came round. */
static u32 timer_run(s32 *timer, u32 period, u32 dots) {
    u32 times;
    *timer -= (s32)dots;
    if (*timer > 0) return 0;
    times = (u32)-*timer / period + 1;
    *timer += (s32)(times * period);
    return times;
}

static u32 square_period(u32 i) { return (2048u - A.sq[i].freq) * 4; }
static u32 wave_period(void) { return (2048u - A.w_freq) * 2; }

static void wave_move(u32 steps) {
    if (!A.w_enabled || !steps) return;
    A.w_pos = (u8)((A.w_pos + steps) & 31);
    A.w_sample = A.wave_ram[A.w_pos >> 1];
}

/* Each DAC turns a 0-15 level into a signed value; a channel whose DAC is
 * off is silent. */
static s32 channel_level(u32 i) {
    static const u8 shift[4] = { 4, 0, 1, 2 };
    s32 d = 0;
    if (i < 2) {
        if (!A.sq[i].dac) return 0;
        if (A.sq[i].enabled && ((duty_table[A.sq[i].duty] >> A.sq[i].duty_pos) & 1))
            d = A.sq[i].vol;
    } else if (i == 2) {
        if (!A.w_dac) return 0;
        if (A.w_enabled)
            d = ((A.w_pos & 1) ? (A.w_sample & 0x0F) : (A.w_sample >> 4)) >> shift[A.w_vol_code];
    } else {
        if (!A.n_dac) return 0;
        if (A.n_enabled && !(A.n_lfsr & 1)) d = A.n_vol;
    }
    return 2 * d - 15;
}

/* Runs the channels from one change of level to the next. */
static void apu_run(u32 dots) {
    /* +-15 x 4 channels x 8 x 256 becomes +-16000. After the constant part is
       taken off, a full swing can reach twice that, which still fits. */
    const float scale = 16000.0f / (60.0f * 8.0f * 256.0f);
    const EmuSoundOut out = { gb_audio, &gb_audio_frames, GB_AUDIO_MAX };
    s32 gain[4][2], l = 0, r = 0, level[4],
                    *timer[4] = {&A.sq[0].timer, &A.sq[1].timer, &A.w_timer, &A.n_timer};
    u32 period[4], heard = 0, i, n;
    if (!A.power) { emu_sound_run(&A.out, dots, 0.0f, 0.0f, GB_CLOCK, GB_AUDIO_RATE, out); return; }
    for (i = 0; i < 4; i++) {
        gain[i][0] = (A.nr51 & (0x10 << i)) ? (s32)gb_channel_volume[i] * (((A.nr50 >> 4) & 7) + 1)
            : 0;
        gain[i][1] = (A.nr51 & (0x01 << i)) ? (s32)gb_channel_volume[i] * ((A.nr50 & 7) + 1) : 0;
        level[i] = channel_level(i);
        l += level[i] * gain[i][0];
        r += level[i] * gain[i][1];
        if (gain[i][0] | gain[i][1]) heard |= 1u << i;
    }
    period[0] = square_period(0);
    period[1] = square_period(1);
    period[2] = wave_period();
    period[3] = noise_period();
    if (!(A.sq[0].enabled && A.sq[0].vol)) heard &= ~1u;
    if (!(A.sq[1].enabled && A.sq[1].vol)) heard &= ~2u;
    if (!(A.w_enabled && A.w_vol_code)) heard &= ~4u;
    if (!(A.n_enabled && A.n_vol) || A.n_shift >= 14) heard &= ~8u;
    /* Those whose level can't change go straight to the end. */
    for (i = 0; i < 2; i++)
        if (!(heard & (1u << i)))
            A.sq[i].duty_pos = (u8)((A.sq[i].duty_pos + timer_run(timer[i], period[i], dots)) & 7);
    if (!(heard & 4)) wave_move(timer_run(timer[2], period[2], dots));
    if (!(heard & 8) && A.n_shift < 14)
        for (n = timer_run(timer[3], period[3], dots); n; n--) noise_step();
    while (dots) {
        n = dots;
        for (i = 0; i < 4; i++)
            if ((heard & (1u << i)) && *timer[i] < (s32)n) n = *timer[i] > 0 ? (u32)*timer[i] : 0;
        emu_sound_run(&A.out, n, (float)l * scale, (float)r * scale, GB_CLOCK, GB_AUDIO_RATE, out);
        dots -= n;
        for (i = 0; i < 4; i++) {
            s32 now;
            if (!(heard & (1u << i))) continue;
            *timer[i] -= (s32)n;
            if (*timer[i] > 0) continue;
            *timer[i] += (s32)period[i];
            if (i < 2) A.sq[i].duty_pos = (u8)((A.sq[i].duty_pos + 1) & 7);
            else if (i == 2) wave_move(1);
            else noise_step();
            now = channel_level(i);
            l += (now - level[i]) * gain[i][0];
            r += (now - level[i]) * gain[i][1];
            level[i] = now;
        }
    }
}

/* Dots the sound hasn't run yet. */
u32 apu_owed;

void apu_sync(void) {
    u32 dots = apu_owed;
    apu_owed = 0;
    if (dots) apu_run(dots);
}

/* ---- Registers ---- */

u8 apu_read(u16 addr) {
    u8 r = (u8)(addr - 0xFF10);
    apu_sync();
    if (addr >= 0xFF30) {
        if (A.w_enabled) return A.wave_ram[A.w_pos >> 1];   /* while playing: the current byte */
        return A.wave_ram[addr - 0xFF30];
    }
    if (addr == 0xFF26) {
        return (u8)(0x70 | (A.power ? 0x80 : 0) | (A.sq[0].enabled ? 1 : 0)
            | (A.sq[1].enabled ? 2 : 0) | (A.w_enabled ? 4 : 0) | (A.n_enabled ? 8 : 0));
    }
    if (r >= 0x17) return 0xFF;
    return (u8)(A.regs[r] | read_masks[r]);
}

/* The length bit of a channel's last register. */
static void length_enable_write(u8 *enable, u16 *length, u8 *enabled, u8 val) {
    u8 was = *enable;
    *enable = (val & 0x40) != 0;
    /* Enabling the counter on a step that skips length clocking clocks it
     * once. */
    if (!was && *enable && length_off_step() && *length) {
        if (--*length == 0 && !(val & 0x80)) *enabled = 0;
    }
}

/* The other way: $FF10-$FF3F as the game writes them. The high bit of each
 * channel's last register starts it. */
void apu_write(u16 addr, u8 val) {
    u8 r = (u8)(addr - 0xFF10);
    apu_sync();
    if (addr >= 0xFF30) {
        if (A.w_enabled) A.wave_ram[A.w_pos >> 1] = val;
        else A.wave_ram[addr - 0xFF30] = val;
        return;
    }
    if (addr == 0xFF26) {
        if (!(val & 0x80) && A.power) {
            u16 a;
            for (a = 0xFF10; a < 0xFF26; a++) apu_write(a, 0);
            A.power = 0;
        } else if ((val & 0x80) && !A.power) {
            A.power = 1;
            A.fs_step = 0;
            A.sq[0].duty_pos = 0; A.sq[1].duty_pos = 0;
            A.w_sample = 0;
        }
        return;
    }
    if (!A.power) {
        /* Monochrome hardware still accepts length writes while powered off. */
        if (gm.hw) return;
        if (addr == 0xFF11) A.sq[0].length = (u16)(64 - (val & 0x3F));
        else if (addr == 0xFF16) A.sq[1].length = (u16)(64 - (val & 0x3F));
        else if (addr == 0xFF1B) A.w_length = (u16)(256 - val);
        else if (addr == 0xFF20) A.n_length = (u16)(64 - (val & 0x3F));
        return;
    }
    if (r < 0x17) A.regs[r] = val;
    switch (addr) {
    case 0xFF10:
        A.sweep_period = (val >> 4) & 7;
        A.sweep_negate = (val >> 3) & 1;
        A.sweep_shift = val & 7;
        /* Clearing negate after a negated calculation disables the channel. */
        if (!A.sweep_negate && A.sweep_negated) A.sq[0].enabled = 0;
        break;
    case 0xFF11: case 0xFF16: {
        int i = addr == 0xFF11 ? 0 : 1;
        A.sq[i].duty = val >> 6;
        A.sq[i].length = (u16)(64 - (val & 0x3F));
        break;
    }
    case 0xFF12: case 0xFF17: {
        int i = addr == 0xFF12 ? 0 : 1;
        A.sq[i].env_init = val >> 4;
        A.sq[i].env_up = (val >> 3) & 1;
        A.sq[i].env_period = val & 7;
        A.sq[i].dac = (val & 0xF8) != 0;
        if (!A.sq[i].dac) A.sq[i].enabled = 0;
        break;
    }
    case 0xFF13: case 0xFF18: {
        int i = addr == 0xFF13 ? 0 : 1;
        A.sq[i].freq = (u16)((A.sq[i].freq & 0x700) | val);
        break;
    }
    case 0xFF14: case 0xFF19: {
        int i = addr == 0xFF14 ? 0 : 1;
        A.sq[i].freq = (u16)((A.sq[i].freq & 0xFF) | (val & 7) << 8);
        length_enable_write(&A.sq[i].length_enable, &A.sq[i].length, &A.sq[i].enabled, val);
        if (val & 0x80) square_trigger(i);
        break;
    }
    case 0xFF1A:
        A.w_dac = (val & 0x80) != 0;
        if (!A.w_dac) A.w_enabled = 0;
        break;
    case 0xFF1B: A.w_length = (u16)(256 - val); break;
    case 0xFF1C: A.w_vol_code = (val >> 5) & 3; break;
    case 0xFF1D: A.w_freq = (u16)((A.w_freq & 0x700) | val); break;
    case 0xFF1E:
        A.w_freq = (u16)((A.w_freq & 0xFF) | (val & 7) << 8);
        length_enable_write(&A.w_length_enable, &A.w_length, &A.w_enabled, val);
        if (val & 0x80) {
            A.w_enabled = A.w_dac;
            if (A.w_length == 0) {
                A.w_length = 256;
                if (A.w_length_enable && length_off_step()) A.w_length = 255;
            }
            A.w_timer = (s32)(2048 - A.w_freq) * 2 + 6;
            A.w_pos = 0;
        }
        break;
    case 0xFF20: A.n_length = (u16)(64 - (val & 0x3F)); break;
    case 0xFF21:
        A.n_env_init = val >> 4;
        A.n_env_up = (val >> 3) & 1;
        A.n_env_period = val & 7;
        A.n_dac = (val & 0xF8) != 0;
        if (!A.n_dac) A.n_enabled = 0;
        break;
    case 0xFF22:
        A.n_shift = val >> 4;
        A.n_width7 = (val >> 3) & 1;
        A.n_divisor = val & 7;
        break;
    case 0xFF23:
        length_enable_write(&A.n_length_enable, &A.n_length, &A.n_enabled, val);
        if (val & 0x80) {
            A.n_enabled = A.n_dac;
            if (A.n_length == 0) {
                A.n_length = 64;
                if (A.n_length_enable && length_off_step()) A.n_length = 63;
            }
            A.n_timer = (s32)noise_period();
            A.n_vol = A.n_env_init;
            A.n_env_timer = A.n_env_period ? A.n_env_period : 8;
            A.n_lfsr = 0x7FFF;
        }
        break;
    case 0xFF24: A.nr50 = val; break;
    case 0xFF25: A.nr51 = val; break;
    }
}

/* State after the boot ROM: sound on, pulse 1 just played the startup chime. */
void apu_reset(int power_on) {
    static const u8 dmg_wave[16] = { 0x84, 0x40, 0x43, 0xAA, 0x2D, 0x78, 0x92, 0x3C,
                                     0x60, 0x59, 0x59, 0xB0, 0x34, 0xB8, 0x2E, 0xDA };
    static const u8 cgb_wave[16] = { 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF,
                                     0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF };
    u8 keep_wave[16];
    memcpy(keep_wave, gm.hw ? cgb_wave : dmg_wave, 16);
    memset(&g.apu, 0, sizeof g.apu);
    memcpy(A.wave_ram, keep_wave, 16);
    A.n_lfsr = 0x7FFF;
    A.sq[0].timer = A.sq[1].timer = 8192;
    A.w_timer = 4096; A.n_timer = 8;
    if (!power_on) return;
    A.power = 1;
    apu_write(0xFF10, 0x80);
    apu_write(0xFF11, 0xBF);
    apu_write(0xFF12, 0xF3);
    apu_write(0xFF14, 0x3F);   /* not a trigger: no channel playing at hand-over */
    apu_write(0xFF16, 0x3F);
    apu_write(0xFF19, 0x3F);
    apu_write(0xFF1A, 0x7F);
    apu_write(0xFF1B, 0xFF);
    apu_write(0xFF1C, 0x9F);
    apu_write(0xFF1E, 0x3F);
    apu_write(0xFF20, 0xFF);
    apu_write(0xFF23, 0x3F);
    apu_write(0xFF24, 0x77);
    apu_write(0xFF25, 0xF3);
    /* The boot ROM's chime leaves pulse 1 enabled but silent. */
    apu_write(0xFF13, 0xC1);
    apu_write(0xFF14, 0x87);
    A.sq[0].vol = 0;
    A.sq[0].length_enable = 0;
    A.sq[1].length_enable = 0;
    A.w_length_enable = 0;
    A.n_length_enable = 0;
}
