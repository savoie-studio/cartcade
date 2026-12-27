/*
 * pm_time.c — the three timers, the clocks, and the sound, which is the
 * third timer's output.
 *
 * They are worked out only when something looks at them, or when one of them
 * will interrupt the processor. Both crystals fit one unit: a 128th of a
 * processor cycle. A step of the 32,768 Hz one is 15,625 of them.
 */
#include "pm.h"

/* The interrupts of the three timers: the high half or whole timer, and the
 * low half (of the third timer: the pivot). */
static const u8 irq_main[3] = { 7, 5, 9 };
enum { IRQ_PIVOT = 0x0A };

static u32 is_whole(const PmTimer *t) { return t->control[0] & 0x80; }

/* The length of a step of a timer's half (0 low or whole), or 0: stopped. */
static u32 step_length(const PmTimer *t, u32 half) {
    static const u8 shifts[8] = { 1, 3, 5, 6, 7, 8, 10, 12 };
    u32 scale = t->scale >> half * 4, crystal = t->source >> half & 1;
    if (!(scale & 8) || !(t->control[half] & 4)) return 0;
    if (!(pm.timer[0].source & (crystal ? 0x10 : 0x20))) return 0;
    return crystal ? 15625u << (scale & 7) : 128u << shifts[scale & 7];
}

void pm_timer_scale(u32 timer, u32 value) {
    PmTimer *t = &pm.timer[timer];
    u32 half;
    t->scale = (u8)value;
    for (half = 0; half < 2; half++) {
        u32 length = step_length(t, half);
        if (length && (!t->wait[half] || t->wait[half] > length)) t->wait[half] = length;
    }
}

void pm_timer_control(u32 timer, u32 half, u32 value) {
    PmTimer *t = &pm.timer[timer];
    u32 was = step_length(t, half), length;
    t->control[half] = (u8)(value & (half ? 0x0D : 0x8D));
    length = step_length(t, half);
    if (length && !was) t->wait[half] = length;
    if (!(value & 2)) return;
    if (is_whole(t)) { if (!half) t->count = t->preset; }
    else if (half) t->count = (u16)((t->count & 0xFF) | (t->preset & 0xFF00));
    else t->count = (u16)((t->count & 0xFF00) | (t->preset & 0xFF));
}

/* Lets a count run for `time` and returns how often it passed zero. Its
 * round is one step longer than the preset. */
static u32 run_count(u32 *wait, u32 length, u32 time, u32 *count, u32 preset) {
    u32 steps, rounds = 0;
    if (time < *wait) { *wait -= time; return 0; }
    steps = 1 + (time - *wait) / length;
    *wait += steps * length - time;
    if (steps > *count) {
        u32 past = steps - *count - 1;
        rounds = 1 + past / (preset + 1);
        *count = preset - past % (preset + 1);
    } else {
        *count -= steps;
    }
    return rounds;
}

/* Lets one half (or the whole) of a timer run. */
static u32 run_half(PmTimer *t, u32 half, u32 time) {
    u32 length = step_length(t, half), whole = is_whole(t), shift = half * 8, rounds;
    u32 mask = whole ? 0xFFFF : 0xFF, count = t->count >> shift & mask;
    if (!length) return 0;
    rounds = run_count(&t->wait[half], length, time, &count, t->preset >> shift & mask);
    t->count = (u16)((t->count & ~(mask << shift)) | count << shift);
    return rounds;
}

static void sound(u32 cycles, u32 high) {
    static const u8 loudness[4] = { 0, 1, 1, 2 };
    EmuSoundOut out = { pm_audio, &pm_audio_frames, PM_SAMPLES };
    float level = 0;
    if (high && !(pm.mute & 3)) level = (float)(loudness[pm.volume & 3] * pm_volume) * 24.0f;
    emu_sound_run(&pm.sound, cycles, level, level, PM_CLOCK, PM_RATE, out);
}

/* The third timer: its output is on while the count is at the pivot or
 * below. The time is cut wherever that changes. */
static void run_sound_timer(u32 cycles) {
    PmTimer *t = &pm.timer[2];
    u32 whole = is_whole(t), half = whole ? 0 : 1, shift = half * 8;
    u32 mask = whole ? 0xFFFF : 0xFF, length = step_length(t, half);
    u32 time = cycles * 128, passed = 0, heard = 0;
    u32 pivot = t->pivot >> shift & mask;
    if (!whole) run_half(t, 0, time);
    while (length) {
        u32 count = t->count >> shift & mask, high = count <= pivot;
        u64 change = t->wait[half] + (u64)(high ? count : count - pivot - 1) * length;
        if (change > time - passed) break;
        if (run_half(t, half, (u32)change)) pm_raise(irq_main[2]);
        passed += (u32)change;
        count = t->count >> shift & mask;
        if (!high || pivot >= (t->preset >> shift & mask)) pm_raise(IRQ_PIVOT);
        if ((count <= pivot) == high) continue;
        sound(passed / 128 - heard, high);
        heard = passed / 128;
    }
    if (length) run_half(t, half, time - passed);
    sound(cycles - heard, (t->count >> shift & mask) <= pivot);
}

static void run_clocks(u32 cycles) {
    u32 left = cycles;
    while (pm.clock256_on && left >= pm.wait256) {
        left -= pm.wait256;
        pm.wait256 = PM_CLOCK / 256;
        pm.clock256++;
        if (!(pm.clock256 & 7)) pm_raise(0x0B);
        if (!(pm.clock256 & 31)) pm_raise(0x0C);
        if (!(pm.clock256 & 127)) pm_raise(0x0D);
        if (!pm.clock256) pm_raise(0x0E);
    }
    if (pm.clock256_on) pm.wait256 -= left;
    if (!pm.seconds_on || pm_clock_held) return;
    if (cycles < pm.wait_second) { pm.wait_second -= cycles; return; }
    pm.wait_second += PM_CLOCK - cycles;
    pm_set_seconds(pm_seconds() + 1);
}

void pm_time_sync(void) {
    u32 cycles = (u32)(pm.now - pm.timers_at), i;
    if (!cycles) return;
    pm.timers_at = pm.now;
    for (i = 0; i < 2; i++) {
        PmTimer *t = &pm.timer[i];
        if (is_whole(t)) {
            if (run_half(t, 0, cycles * 128)) pm_raise(irq_main[i]);
        } else {
            if (run_half(t, 1, cycles * 128)) pm_raise(irq_main[i]);
            if (run_half(t, 0, cycles * 128)) pm_raise(irq_main[i] + 1u);
        }
    }
    run_sound_timer(cycles);
    run_clocks(cycles);
}

/* Whether an interrupt with this bit of the first two registers is one to
 * wait for: it is on, and hasn't come yet. */
static u32 awaited(u32 group, u32 bit) {
    return (pm.enabled[group] & ~pm.active[group]) >> bit & 1;
}

/* The earlier of two times, the second in 128ths of a cycle from now. */
static s32 sooner(s32 next, u64 time) {
    u64 at = (u64)pm.timers_at + (time + 127) / 128;
    return at < (u64)next ? (s32)at : next;
}

/* Called right after pm_time_sync. */
s32 pm_time_next(void) {
    s32 next = PM_FRAME;
    u32 i, half;
    for (i = 0; i < 3; i++) {
        const PmTimer *t = &pm.timer[i];
        u32 whole = is_whole(t), bit = 0x0A - irq_main[i];
        for (half = whole ? 0 : 1; half < 2; half--) {
            u32 shift = half * 8, mask = whole ? 0xFFFF : 0xFF;
            u32 count = t->count >> shift & mask, length = step_length(t, half);
            u32 main = whole || half;
            if (length && (main || i < 2) && awaited(0, main ? bit : bit - 1))
                next = sooner(next, t->wait[half] + (u64)count * length);
            if (length && i == 2 && main && awaited(0, 0)) {
                u32 pivot = t->pivot >> shift & mask;
                u32 steps = count > pivot ? count - pivot - 1 : count;
                next = sooner(next, t->wait[half] + (u64)steps * length);
            }
        }
    }
    if (pm.clock256_on && (pm.enabled[1] & ~pm.active[1] & 0x3C))
        next = sooner(next, (u64)pm.wait256 * 128);
    return next;
}
