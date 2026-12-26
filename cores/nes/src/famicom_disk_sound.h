/* famicom_disk_sound.h: the sound of the Famicom Disk System's RAM adapter.
 *
 * One channel plays a wave of 64 steps that the game draws itself. A second
 * unit bends its pitch, stepping through a table of 32 changes, and each has
 * an envelope. Written from the NESdev wiki's "FDS audio" page. Everything
 * happens on every 8th or 16th CPU cycle. */

static u8 fds_wave[64], fds_mod_table[32];
static u8 fds_sound_on;                /* $4023 bit 1 */
static u8 fds_div;                     /* CPU cycles, for the steps of 8 and 16 */
static u8 fds_volume_reg, fds_bend_reg; /* $4080 and $4084 */
static u8 fds_volume, fds_bend;        /* the envelopes' levels, 0 to 63 */
static u32 fds_volume_wait, fds_bend_wait; /* steps of 8 cycles to their next change */
static u16 fds_pitch, fds_mod_pitch;   /* 12 bits, and in 14 and 15 the switches above them */
static u32 fds_wave_at, fds_mod_at;    /* 24 bits with the step on top; 18 bits */
static s8 fds_mod_count;               /* -64 to 63 */
static u8 fds_master, fds_env_speed;   /* $4089 and $408A */
static u8 fds_loud, fds_sample;        /* the volume and the step being played */
static float fds_level;                /* after the low-pass */

/* $4083's switches, as they are in fds_pitch */
#define FDS_WAVE_STOP 0x8000
#define FDS_ENV_STOP 0x4000
/* and $4087's, in fds_mod_pitch */
#define FDS_MOD_STOP 0x8000
#define FDS_MOD_FAST 0x4000

/* An envelope's register says how long a step is; $408A makes both slower. */
static u32 fds_env_time(u8 reg) { return ((reg & 63) + 1u) * (fds_env_speed + 1u); }

/* What $4023 does when it turns the sound off. */
static void fds_sound_off(void) {
    fds_volume_reg = 0x80;
    fds_volume = fds_loud = fds_sample = 0;
    fds_wave_at = 0;
    fds_mod_count = 0;
}

/* Power on. */
static void fds_sound_reset(void) {
    mem_zero(fds_wave, sizeof(fds_wave));
    mem_zero(fds_mod_table, sizeof(fds_mod_table));
    fds_sound_on = fds_div = 0;
    fds_bend_reg = 0x80;
    fds_bend = 0;
    fds_pitch = FDS_WAVE_STOP;
    fds_mod_pitch = FDS_MOD_STOP;
    fds_mod_at = 0;
    fds_master = 0;
    fds_env_speed = 0xE8;
    fds_volume_wait = fds_bend_wait = 1;
    fds_level = 0.0f;
    fds_sound_off();
}

/* One step of an envelope: up as far as 32, or down to 0. */
static u8 fds_env_step(u8 reg, u8 level) {
    if (reg & 0x40) return level < 32 ? level + 1 : level;
    return level ? level - 1 : 0;
}

/* Both envelopes, every 8 CPU cycles. */
static void fds_envelopes(void) {
    if (fds_pitch & (FDS_WAVE_STOP | FDS_ENV_STOP)) return;
    if (!--fds_volume_wait) {
        fds_volume_wait = fds_env_time(fds_volume_reg);
        if (!(fds_volume_reg & 0x80)) fds_volume = fds_env_step(fds_volume_reg, fds_volume);
    }
    if (!--fds_bend_wait) {
        fds_bend_wait = fds_env_time(fds_bend_reg);
        if (!(fds_bend_reg & 0x80)) fds_bend = fds_env_step(fds_bend_reg, fds_bend);
    }
}

/* The table's next change, each used twice, whenever the position passes a
 * whole step. The count wraps in 7 bits. */
static void fds_mod_step(void) {
    static const s8 change[8] = { 0, 1, 2, 4, 0, -4, -2, -1 };
    if (fds_mod_pitch & FDS_MOD_STOP) return;
    u32 next = fds_mod_at + (fds_mod_pitch & 0xFFF);
    if ((next ^ fds_mod_at) & 0x1000 || (fds_mod_pitch & FDS_MOD_FAST)) {
        u8 entry = fds_mod_table[(fds_mod_at >> 13) & 31];
        s32 count = entry == 4 ? 0 : fds_mod_count + change[entry];
        fds_mod_count = (s8)(((count + 64) & 127) - 64);
        if (!((next ^ fds_mod_at) & 0x1000)) next += 0x1000;
    }
    fds_mod_at = next & 0x3FFFF;
}

/* The pitch after bending: 64 times the game's own when there is none. */
static u32 fds_bent_pitch(void) {
    s32 by = fds_mod_count * fds_bend;
    if ((by & 15) && !(by & 0x800)) by += 0x20;
    return ((fds_pitch & 0xFFFu) * (((u32)(by + 0x400) >> 4) & 0xFF)) & 0xFFFFF;
}

/* The chip, once a CPU cycle. */
static void fds_sound_tick(void) {
    /* $4089's volumes: all, 2/3, 2/4 and 2/5. The loudest wave is 2.4 times
     * as loud as a pulse channel. */
    static const float master[4] = { 0.3586f / 2016.0f, 0.3586f * 2.0f / 3.0f / 2016.0f,
                                     0.3586f / 2.0f / 2016.0f, 0.3586f * 0.4f / 2016.0f };
    if (++fds_div & 7) return;
    if (fds_sound_on) fds_envelopes();
    if (fds_div & 15) return;
    if (fds_sound_on) {
        if (fds_pitch & FDS_WAVE_STOP)
            fds_wave_at = 0;
        else {
            fds_mod_step();
            fds_wave_at = (fds_wave_at + fds_bent_pitch()) & 0xFFFFFF;
        }
        /* A new volume waits for the wave to start again. */
        if (!(fds_wave_at >> 18)) fds_loud = fds_volume > 32 ? 32 : fds_volume;
        if (!(fds_master & 0x80)) fds_sample = fds_wave[fds_wave_at >> 18];
    }
    /* The adapter's filter lets through what is below about 2,000 Hz. */
    float to = (float)(fds_sample * fds_loud) * master[fds_master & 3], by = to - fds_level;
    if (by > -0.00001f && by < 0.00001f) {
        if (by != 0.0f) sound_changed = 1;
        fds_level = to;
    } else {
        fds_level += by * 0.10626f;
        sound_changed = 1;
    }
}

/* $4040 to $408A. */
static void fds_sound_write(u16 addr, u8 val) {
    if (addr < 0x4080) {
        if (fds_master & 0x80) fds_wave[addr & 63] = val & 63;
        return;
    }
    switch (addr) {
        case 0x4080:
            if (!fds_sound_on) return;
            fds_volume_reg = val;
            if (val & 0x80) fds_volume = val & 63;
            fds_volume_wait = fds_env_time(val);
            break;
        case 0x4082: fds_pitch = (u16)((fds_pitch & 0xFF00) | val); break;
        case 0x4083:
            fds_pitch = (u16)((fds_pitch & 0xFF) | (val & 0xCF) << 8);
            if (val & 0x40) {
                fds_volume_wait = fds_env_time(fds_volume_reg);
                fds_bend_wait = fds_env_time(fds_bend_reg);
            }
            break;
        case 0x4084:
            fds_bend_reg = val;
            if (val & 0x80) fds_bend = val & 63;
            fds_bend_wait = fds_env_time(val);
            break;
        case 0x4085: fds_mod_count = (s8)((((s32)(val & 127) + 64) & 127) - 64); break;
        case 0x4086: fds_mod_pitch = (u16)((fds_mod_pitch & 0xFF00) | val); break;
        case 0x4087:
            fds_mod_pitch = (u16)((fds_mod_pitch & 0xFF) | (val & 0xCF) << 8);
            if (val & 0x80) fds_mod_at &= 0x3E000;
            break;
        case 0x4088:
            /* The table fills from the place it is being read at. */
            if (!(fds_mod_pitch & FDS_MOD_STOP)) return;
            fds_mod_table[(fds_mod_at >> 13) & 31] = val & 7;
            fds_mod_at = (fds_mod_at + 0x2000) & 0x3FFFF;
            break;
        case 0x4089: fds_master = val & 0x83; break;
        case 0x408A: fds_env_speed = val; break;
        default: break;
    }
}

/* $4040 to $4097, with `bus` in the bits nothing drives. */
static u8 fds_sound_read(u16 addr, u8 bus) {
    if (addr < 0x4080)
        return 0x40 | ((fds_master & 0x80) ? fds_wave[addr & 63] : fds_wave[fds_wave_at >> 18]);
    switch (addr) {
        case 0x4090: return 0x40 | fds_volume;
        case 0x4091: return (u8)(fds_wave_at >> 12);
        case 0x4092: return 0x40 | fds_bend;
        case 0x4093: return (u8)((fds_mod_at >> 5) & 0x7F);
        case 0x4094: return (u8)((u32)(fds_mod_count * fds_bend) >> 4);
        case 0x4096: return 0x40 | fds_sample;
        case 0x4097: return (u8)(fds_mod_count & 0x7F);
        default: return bus;
    }
}
