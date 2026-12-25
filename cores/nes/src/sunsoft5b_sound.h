/* sunsoft5b_sound.h: the Sunsoft 5B's sound (one game: the Japanese Gimmick!).
 *
 * A YM2149 inside the cartridge's FME-7: three square tones, noise and an
 * envelope, at half the usual speed. Written from the NESdev wiki's
 * "Sunsoft 5B audio" page and from rainwarrior's recordings of the chip
 * (forums.nesdev.org, topic 17745, and the NSFe page's mixing levels):
 * - one channel at volume 12 is 1.3 dB below a pulse channel at full volume;
 * - the chip's own amplifier passes everything up to 7 dB above that, and of
 *   what is louder one dB in 2.7;
 * - it sees the sound after a high-pass of about 12 Hz.
 * It runs once every 16 CPU cycles, from the first time a channel gets any
 * volume. */

/* 1.5 dB a step; a volume from 0 to 15 is step 2n+1. The scale is the
 * mixer's. */
static const float s5b_amp[32] = { 0.000000f, 0.000000f, 0.002423f, 0.002879f, 0.003422f, 0.004067f,
                                   0.004834f, 0.005745f, 0.006828f, 0.008115f, 0.009645f, 0.011463f,
                                   0.013624f, 0.016192f, 0.019245f, 0.022872f, 0.027184f, 0.032308f,
                                   0.038398f, 0.045636f, 0.054239f, 0.064463f, 0.076614f, 0.091056f,
                                   0.108220f, 0.128620f, 0.152865f, 0.181680f, 0.215928f, 0.256630f,
                                   0.305006f, 0.362500f };
/* How much louder the amplifier's output gets, for 1, 1.5, 2 ... 8 times its
 * limit. */
#define S5B_LIMIT 0.14397f
static const float s5b_knee[15] = { 1.00000f, 1.16203f, 1.29268f, 1.40406f, 1.50214f,
                                    1.59040f, 1.67103f, 1.74554f, 1.81500f, 1.88022f,
                                    1.94180f, 2.00023f, 2.05589f, 2.10910f, 2.16012f };
static u8 s5b_select, s5b_regs[16], s5b_on, s5b_div;
static u16 s5b_timer[3], s5b_env_timer;
/* the tones' levels, a bit each; steps into the envelope */
static u8 s5b_high, s5b_noise_timer, s5b_env_at;
static u32 s5b_noise;                            /* 17 bits */
/* what the high-pass takes off, and what is heard */
static float s5b_middle, s5b_out;

static void s5b_reset(void) {
    mem_zero(s5b_regs, sizeof s5b_regs);
    mem_zero(s5b_timer, sizeof s5b_timer);
    s5b_select = s5b_on = s5b_div = s5b_high = s5b_noise_timer = s5b_env_at = 0;
    s5b_env_timer = 0;
    s5b_noise = 1;
    s5b_middle = s5b_out = 0.0f;
}
static void s5b_write(u8 val) {
    if (s5b_select > 15) return; /* as the chip: not selected */
    s5b_regs[s5b_select] = val;
    if (s5b_select == 13) s5b_env_at = 0, s5b_env_timer = 0;
    if (s5b_select >= 8 && s5b_select <= 10 && (val & 31)) s5b_on = 1;
}
/* The envelope's step, 0 to 31. After the first 32 steps it goes back and
 * forth between the next two groups of 32, or holds. */
static u8 s5b_envelope(void) {
    u8 shape = s5b_regs[13], up = (shape >> 2) & 1, turn = (shape >> 1) & 1,
       group = s5b_env_at >> 5;
    if (group) {
        if (!(shape & 8)) return 0;
        if (shape & 1) return (up ^ turn) ? 31 : 0;
        up ^= turn & group;
    }
    return up ? (s5b_env_at & 31) : 31 - (s5b_env_at & 31);
}
/* Once a CPU cycle; every sixteenth moves the chip on and mixes it. */
static void s5b_tick(void) {
    if (!s5b_on) return;
    s5b_div = (s5b_div + 1) & 31;
    if (s5b_div & 15) return;
    for (u32 i = 0; i < 3; i++) {
        u16 period = (u16)(s5b_regs[i * 2] | (s5b_regs[i * 2 + 1] & 15) << 8);
        if (++s5b_timer[i] >= period) {
            s5b_timer[i] = 0;
            s5b_high ^= 1u << i;
        }
    }
    /* The noise and the envelope: the noise at half the tones' speed. */
    if (!s5b_div && ++s5b_noise_timer >= (s5b_regs[6] & 31)) {
        s5b_noise_timer = 0;
        if (!s5b_noise) s5b_noise = 1; /* from a state older than the chip */
        s5b_noise = ((s5b_noise << 1) | ((s5b_noise >> 16 ^ s5b_noise >> 13) & 1)) & 0x1ffff;
    }
    if (++s5b_env_timer >= (u16)(s5b_regs[11] | s5b_regs[12] << 8)) {
        s5b_env_timer = 0;
        s5b_env_at = s5b_env_at >= 95 ? 32 : s5b_env_at + 1;
    }
    /* A channel is heard while its tone and the noise are both high; register
       7 can take either out of it. */
    float sum = 0.0f;
    for (u32 i = 0; i < 3; i++) {
        u8 tone = (s5b_high | s5b_regs[7]) >> i & 1, volume = s5b_regs[8 + i];
        u8 noise_on = (s5b_noise | s5b_regs[7] >> (3 + i)) & 1;
        if (tone & noise_on) sum += s5b_amp[(volume & 16) ? s5b_envelope() : (volume & 15) * 2 + 1];
    }
    s5b_middle += (sum - s5b_middle) * 0.000674f; /* 12 Hz */
    float level = sum - s5b_middle, over = (level < 0.0f ? -level : level) * (1.0f / S5B_LIMIT);
    if (over > 1.0f) {
        u32 k = (u32)((over - 1.0f) * 2.0f);
        float part = (over - 1.0f) * 2.0f - (float)k;
        float to = k < 14 ? s5b_knee[k] + (s5b_knee[k + 1] - s5b_knee[k]) * part : s5b_knee[14];
        level = level < 0.0f ? -to * S5B_LIMIT : to * S5B_LIMIT;
    }
    if (level != s5b_out) {
        s5b_out = level;
        sound_changed = 1;
    }
}
