/*
 * gba_apu.c — sound: the four Game Boy channels (two pulses, wave, noise)
 * and the two Direct Sound FIFOs, which timers 0 and 1 drain and DMA 1 and
 * 2 refill, filtered down to 48 kHz (emu_sound.h).
 *
 * It runs only when something could tell: when its registers are used, when
 * a FIFO's level changes, and as a frame ends (apu_sync).
 */
#include "gba.h"

#define A g.apu
#define SOUND_ON (g.io[0x84] & 0x80)

/* ------------------------------------------------------------- channels */

/* Moves pulse 1's frequency by the sweep. One too high to play turns it off. */
static void sweep_check(void) {
    u32 delta = A.sweep_shadow >> A.sweep_shift;
    u32 f = A.sweep_negate ? A.sweep_shadow - delta : A.sweep_shadow + delta;
    if (f > 2047) A.sq[0].enabled = 0;
    else if (A.sweep_shift && A.sweep_period) {
        A.sweep_shadow = (u16)f;
        A.sq[0].freq = (u16)f;
        delta = f >> A.sweep_shift;
        if ((A.sweep_negate ? f - delta : f + delta) > 2047) A.sq[0].enabled = 0;
    }
}

/* 256 times a second: a channel whose length runs out stops. */
static void length_clock(void) {
    u32 i;
    for (i = 0; i < 2; i++)
        if (A.sq[i].length_enable && A.sq[i].length && --A.sq[i].length == 0) A.sq[i].enabled = 0;
    if (A.w_length_enable && A.w_length && --A.w_length == 0) A.w_enabled = 0;
    if (A.n_length_enable && A.n_length && --A.n_length == 0) A.n_enabled = 0;
}

/* 64 times a second: a channel's volume goes up or down a step. */
static void envelope(u8 *vol, u8 up, u8 period, u8 *timer) {
    if (!period) return;
    if (*timer) (*timer)--;
    if (*timer) return;
    *timer = period;
    if (up && *vol < 15) (*vol)++;
    else if (!up && *vol > 0) (*vol)--;
}

/* Eight steps, 512 a second, that clock lengths, sweep and envelopes. */
static void frame_sequencer(void) {
    u32 step = A.fs_step;
    A.fs_step = (u8)((step + 1) & 7);
    if (!(step & 1)) length_clock();
    if (step == 2 || step == 6) {
        if (A.sweep_enabled && A.sweep_timer && --A.sweep_timer == 0) {
            A.sweep_timer = A.sweep_period ? A.sweep_period : 8;
            if (A.sweep_period) sweep_check();
        }
    }
    if (step == 7) {
        envelope(&A.sq[0].vol, A.sq[0].env_up, A.sq[0].env_period, &A.sq[0].env_timer);
        envelope(&A.sq[1].vol, A.sq[1].env_up, A.sq[1].env_period, &A.sq[1].env_timer);
        envelope(&A.n_vol, A.n_env_up, A.n_env_period, &A.n_env_timer);
    }
}

/* The pulses' shapes: 12.5%, 25%, 50% and 75%. */
static const u8 duty_table[4] = { 0x01, 0x81, 0x87, 0x7E };

static s32 noise_period(void) {
    u32 d = A.n_divisor ? A.n_divisor * 16u : 8u;
    return (s32)((d << A.n_shift) * 4);
}

/* A channel's timer came round. */
static void channel_step(u32 ch) {
    if (ch < 2) A.sq[ch].duty_pos = (u8)((A.sq[ch].duty_pos + 1) & 7);
    else if (ch == 2) {
        u32 bank, byte;
        A.w_pos = (u8)((A.w_pos + 1) & (A.w_dimension ? 63 : 31));
        bank = (A.w_bank + (A.w_pos >> 5)) & 1;
        byte = A.wave_ram[bank * 16 + ((A.w_pos & 31) >> 1)];
        A.w_sample = (u8)((A.w_pos & 1) ? byte & 15 : byte >> 4);
    } else {
        u32 x = (A.n_lfsr ^ (A.n_lfsr >> 1)) & 1;
        A.n_lfsr = (u16)((A.n_lfsr >> 1) | (x << 14));
        if (A.n_width7) A.n_lfsr = (u16)((A.n_lfsr & ~0x40u) | (x << 6));
    }
}

/* ------------------------------------------------------------------ mix */

/* A Game Boy channel's level now, -15 to 15. */
static s32 psg_out(u32 ch) {
    switch (ch) {
    case 0: case 1:
        if (!A.sq[ch].enabled || !A.sq[ch].dac) return 0;
        return ((duty_table[A.sq[ch].duty] >> (7 - A.sq[ch].duty_pos)) & 1) ? A.sq[ch].vol
            : -(s32)A.sq[ch].vol;
    case 2: {
        s32 v;
        if (!A.w_enabled || !A.w_dac) return 0;
        v = (s32)A.w_sample * 2 - 15;
        if (A.w_vol & 4) return v * 3 / 4;
        switch (A.w_vol & 3) {
        case 0: return 0;
        case 1: return v;
        case 2: return v / 2;
        default: return v / 4;
        }
    }
    default:
        if (!A.n_enabled || !A.n_dac) return 0;
        return (A.n_lfsr & 1) ? -(s32)A.n_vol : A.n_vol;
    }
}

/* The mixer works in 10 bits: a FIFO alone can fill them (+-512), a Game Boy
 * channel a quarter (+-120). The bias moves the sum to the middle of 0 to
 * 1023, and what doesn't fit is cut off (GBATEK). */
static float mixed(s32 sum) {
    sum += io16(0x88) & 0x3FE;
    return (float)(sum < 0 ? 0 : sum > 1023 ? 1023 : sum) * 32.0f;
}

/* Runs the channels from one change of level to the next. */
static void apu_run(u32 cycles) {
    const EmuSoundOut out = { gba_audio, &gba_audio_frames, GBA_AUDIO_MAX };
    s32 *const timer[4] = { &A.sq[0].timer, &A.sq[1].timer, &A.w_timer, &A.n_timer };
    static const u8 psg_shift[4] = { 2, 1, 0, 2 };
    u32 cnt_l = io16(0x80), cnt_h = io16(0x82), ch, n;
    s32 fifo_l = 0, fifo_r = 0;
    if (!SOUND_ON || g.cpu.halted == 2) {
        emu_sound_run(&A.out, cycles, mixed(0), mixed(0), GBA_CLOCK, GBA_AUDIO_RATE, out);
        return;
    }
    for (ch = 0; ch < 2; ch++) {
        s32 v = (s32)A.fifo_sample[ch] * ((cnt_h >> (2 + ch)) & 1 ? 4 : 2)
            * gba_channel_volume[4 + ch] / 256;
        if (cnt_h & (0x100u << (ch * 4))) fifo_r += v;
        if (cnt_h & (0x200u << (ch * 4))) fifo_l += v;
    }
    if (!(A.sq[0].enabled | A.sq[1].enabled | A.w_enabled | A.n_enabled)
        && A.fs_cycles + cycles < 32768) {
        A.fs_cycles += cycles;                          /* often only the FIFOs play */
        emu_sound_run(&A.out, cycles, mixed(fifo_l), mixed(fifo_r), GBA_CLOCK, GBA_AUDIO_RATE, out);
        return;
    }
    while (cycles) {
        const s32 period[4] = { (2048 - A.sq[0].freq) * 16, (2048 - A.sq[1].freq) * 16,
                                (2048 - A.w_freq) * 8, noise_period() };
        const u32 on = A.sq[0].enabled | A.sq[1].enabled << 1 | A.w_enabled << 2 | A.n_enabled << 3;
        u32 left = 32768 - A.fs_cycles;                 /* to the frame sequencer's next step */
        s32 level[4], l = 0, r = 0;
        if (left > cycles) left = cycles;
        cycles -= left;
        A.fs_cycles += left;
        for (ch = 0; ch < 4; ch++) {
            level[ch] = psg_out(ch) * gba_channel_volume[ch] / 256;
            if (cnt_l & (0x100u << ch)) r += level[ch];
            if (cnt_l & (0x1000u << ch)) l += level[ch];
        }
        while (left) {
            s32 out_l = 0, out_r = 0;
            for (n = left, ch = 0; ch < 4; ch++)
                if ((on & (1u << ch)) && *timer[ch] < (s32)n)
                    n = *timer[ch] > 0 ? (u32)*timer[ch] : 0;
            if ((cnt_h & 3) != 3) {
                out_l = l * (s32)(((cnt_l >> 4) & 7) + 1) >> psg_shift[cnt_h & 3];
                out_r = r * (s32)((cnt_l & 7) + 1) >> psg_shift[cnt_h & 3];
            }
            emu_sound_run(&A.out, n, mixed(out_l + fifo_l), mixed(out_r + fifo_r), GBA_CLOCK,
                GBA_AUDIO_RATE, out);
            left -= n;
            for (ch = 0; ch < 4; ch++) {
                s32 now;
                if (!(on & (1u << ch)) || (*timer[ch] -= (s32)n) > 0) continue;
                *timer[ch] += period[ch];
                channel_step(ch);
                now = psg_out(ch) * gba_channel_volume[ch] / 256;
                if (cnt_l & (0x100u << ch)) r += now - level[ch];
                if (cnt_l & (0x1000u << ch)) l += now - level[ch];
                level[ch] = now;
            }
        }
        if (A.fs_cycles >= 32768) { A.fs_cycles = 0; frame_sequencer(); }
    }
}

/* Cycles the sound hasn't run yet. */
u32 apu_owed;

void apu_sync(void) {
    u32 cycles = apu_owed;
    apu_owed = 0;
    if (cycles) apu_run(cycles);
}

/* --------------------------------------------------------------- FIFOs */

/* A FIFO holds seven words besides the one being played; an eighth empties
 * it. With the sound off nothing goes in. at: the byte's place in its word. */
static void fifo_push(u32 f, u32 at, u32 v) {
    if (!SOUND_ON) return;
    if (at == 0) A.fifo_skip[f] = A.fifo_count[f] >= 28;
    if (A.fifo_skip[f]) { A.fifo_count[f] = 0; return; }
    if (A.fifo_count[f] >= 32) return;
    A.fifo[f][(A.fifo_read[f] + A.fifo_count[f]) & 31] = (s8)v;
    A.fifo_count[f]++;
}

/* Timer 0 or 1 came round: each FIFO that follows it plays its next sample, and
 * asks DMA for more when half empty. */
void apu_timer_overflow(u32 timer) {
    u32 cnt_h = io16(0x82), f;
    for (f = 0; f < 2; f++) {
        if (((cnt_h >> (10 + f * 4)) & 1) != timer) continue;
        if (A.fifo_count[f] < 16) dma_fifo_request(f);
        if (A.fifo_count[f]) {
            if (A.fifo_sample[f] != A.fifo[f][A.fifo_read[f]]) apu_sync();
            A.fifo_sample[f] = A.fifo[f][A.fifo_read[f]];
            A.fifo_read[f] = (u8)((A.fifo_read[f] + 1) & 31);
            A.fifo_count[f]--;
        }
    }
}

/* ------------------------------------------------------------ registers */

/* A note starts. */
static void square_trigger(u32 i) {
    A.sq[i].enabled = A.sq[i].dac;
    if (!A.sq[i].length) A.sq[i].length = 64;
    A.sq[i].timer = (s32)((2048 - A.sq[i].freq) * 16);
    A.sq[i].vol = A.sq[i].env_init;
    A.sq[i].env_timer = A.sq[i].env_period;
    if (i == 0) {
        A.sweep_shadow = A.sq[0].freq;
        A.sweep_timer = A.sweep_period ? A.sweep_period : 8;
        A.sweep_enabled = A.sweep_period || A.sweep_shift;
        if (A.sweep_shift) {
            u32 d = A.sweep_shadow >> A.sweep_shift;
            if ((A.sweep_negate ? A.sweep_shadow - d : A.sweep_shadow + d) > 2047)
                A.sq[0].enabled = 0;
        }
    }
}

/* The upper byte of a channel's volume register. */
static void envelope_reg(u32 v, u8 *init, u8 *up, u8 *period, u8 *dac) {
    *period = (u8)((v >> 8) & 7);
    *up = (u8)((v >> 11) & 1);
    *init = (u8)((v >> 12) & 15);
    *dac = (v & 0xF800) != 0;
}

/* off: the register from 0x04000000, a halfword at a time, or for a byte into a
 * FIFO with 0x1000 added. */
void apu_io_write(u32 off, u32 v) {
    if (off & 0x1000) {                       /* a byte into a FIFO */
        fifo_push((off & 0xFFF) >= 0xA4, off & 3, v);
        return;
    }
    if (off >= 0x90 && off < 0xA0) {          /* wave RAM: the bank not playing */
        u32 bank = A.w_bank ^ 1;
        A.wave_ram[bank * 16 + (off - 0x90)] = (u8)v;
        A.wave_ram[bank * 16 + (off - 0x90) + 1] = (u8)(v >> 8);
        return;
    }
    if (off == 0x84) {
        if (!(v & 0x80)) {
            /* Sound off: the Game Boy channels and their registers reset. */
            u8 wave[32];
            memcpy(wave, A.wave_ram, 32);
            memset(&A.sq, 0, sizeof A.sq);
            A.w_enabled = A.n_enabled = 0;
            A.fifo_count[0] = A.fifo_count[1] = 0;
            memset(g.io + 0x60, 0, 0x20);
            memcpy(A.wave_ram, wave, 32);
        }
        return;
    }
    if (off == 0x82) {
        u32 f;
        for (f = 0; f < 2; f++)
            if (v & (0x800u << (f * 4))) {
                A.fifo_count[f] = 0;
                A.fifo_read[f] = 0;
            }
        g.io[0x83] &= 0x77;   /* the reset bits read back as 0 */
        return;
    }
    if (!SOUND_ON && off < 0x80) return;
    switch (off) {
    case 0x60:
        A.sweep_shift = (u8)(v & 7);
        A.sweep_negate = (u8)((v >> 3) & 1);
        A.sweep_period = (u8)((v >> 4) & 7);
        break;
    case 0x62: case 0x68: {
        u32 i = off == 0x68;
        A.sq[i].length = (u16)(64 - (v & 63));
        A.sq[i].duty = (u8)((v >> 6) & 3);
        envelope_reg(v, &A.sq[i].env_init, &A.sq[i].env_up, &A.sq[i].env_period, &A.sq[i].dac);
        if (!A.sq[i].dac) A.sq[i].enabled = 0;
        break;
    }
    case 0x64: case 0x6C: {
        u32 i = off == 0x6C;
        A.sq[i].freq = (u16)(v & 0x7FF);
        A.sq[i].length_enable = (u8)((v >> 14) & 1);
        if (v & 0x8000) square_trigger(i);
        break;
    }
    case 0x70:
        A.w_dimension = (u8)((v >> 5) & 1);
        A.w_bank = (u8)((v >> 6) & 1);
        A.w_dac = (u8)((v >> 7) & 1);
        if (!A.w_dac) A.w_enabled = 0;
        break;
    case 0x72:
        A.w_length = (u16)(256 - (v & 0xFF));
        A.w_vol = (u8)(((v >> 13) & 3) | ((v >> 13) & 4));
        break;
    case 0x74:
        A.w_freq = (u16)(v & 0x7FF);
        A.w_length_enable = (u8)((v >> 14) & 1);
        if (v & 0x8000) {
            A.w_enabled = A.w_dac;
            if (!A.w_length) A.w_length = 256;
            A.w_timer = (s32)((2048 - A.w_freq) * 8);
            A.w_pos = 0;
        }
        break;
    case 0x78:
        A.n_length = (u16)(64 - (v & 63));
        envelope_reg(v, &A.n_env_init, &A.n_env_up, &A.n_env_period, &A.n_dac);
        if (!A.n_dac) A.n_enabled = 0;
        break;
    case 0x7C:
        A.n_divisor = (u8)(v & 7);
        A.n_width7 = (u8)((v >> 3) & 1);
        A.n_shift = (u8)((v >> 4) & 15);
        A.n_length_enable = (u8)((v >> 14) & 1);
        if (v & 0x8000) {
            A.n_enabled = A.n_dac;
            if (!A.n_length) A.n_length = 64;
            A.n_timer = noise_period();
            A.n_vol = A.n_env_init;
            A.n_env_timer = A.n_env_period;
            A.n_lfsr = 0x7FFF;
        }
        break;
    default:
        break;
    }
}

/* Bits that can't be read back come as 0. */
u32 apu_io_read(u32 off) {
    apu_sync();
    if (off >= 0x90 && off < 0xA0) {
        u32 bank = A.w_bank ^ 1, i = bank * 16 + (off - 0x90);
        return (u32)A.wave_ram[i] | (u32)A.wave_ram[i + 1] << 8;
    }
    switch (off) {
    case 0x84:
        return (g.io[0x84] & 0x80) | (A.sq[0].enabled ? 1 : 0) | (A.sq[1].enabled ? 2 : 0) |
               (A.w_enabled ? 4 : 0) | (A.n_enabled ? 8 : 0);
    case 0x60: return io16(off) & 0x7F;
    case 0x62: case 0x68: case 0x78: return io16(off) & 0xFFC0;
    case 0x64: case 0x6C: case 0x74: return io16(off) & 0x4000;
    case 0x7C: return io16(off) & 0x40FF;
    case 0x70: return io16(off) & 0xE0;
    case 0x72: return io16(off) & 0xE000;
    case 0x82: return io16(off) & 0x770F;
    case 0xA0: case 0xA2: case 0xA4: case 0xA6: return 0;
    default: return io16(off);
    }
}

/* The registers and channels; what is on its way out goes on. */
void apu_reset(void) {
    EmuSound out = A.out;
    memset(&A, 0, sizeof A);
    A.out = out;
    A.n_lfsr = 0x7FFF;
}
