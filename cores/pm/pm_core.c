/*
 * pm_core.c — the Pokémon Mini core for MULTI_EMU.
 *
 * Original code, written from the hardware documentation of
 * pokemon-mini.net. The console's BIOS is optional: pm_bios.c stands in for
 * it.
 */
#include "pm.h"

#define PM_STATE_VERSION 1 /* raise only when a value's meaning changes (docs/CORE_INTERFACE.md) */
#define PM_STATE_VERSION_OLDEST 1
#define PM_ROM_MAX (2u << 20)

PM pm;
const u8 *pm_rom;
u32 pm_rom_mask;
u8 pm_bios[0x1000];
u32 pm_has_bios;
u32 pm_clock_held;
s32 pm_motor_time;
u32 pm_volume = 256;
s16 pm_audio[PM_SAMPLES * 2];
u32 pm_audio_frames;

/* All machine state is in `pm`, and a save state is a copy of it. Every
 * other changeable variable in cores/pm is listed here with the reason it
 * isn't machine state (read by tests/pm_state_coverage.py):
 *   pm_rom pm_rom_mask rom_buf rom_size rom_hash
 *                          the game file and facts derived from it at load
 *   pm_bios pm_has_bios bios_hash
 *                          the BIOS file, which a state names
 *   pm_until pm_irq_level  how far to run, and what waits: worked out again
 *                          before each run
 *   pm_speed pm_speed_rest the overclock setting (a host setting) and its
 *                          remainder, cleared as each frame starts
 *   pm_clock_held          a host setting
 *   pm_motor_time motor    what the frame's rumble comes from, and it
 *   pm_screen pm_audio pm_audio_frames
 *                          output, rewritten every frame
 *   pm_volume              a host setting
 *   loaded started state_buf state_new state_max save_scratch pending_input
 *                          adapter bookkeeping, buffers, and input the host
 *                          sets before every frame
 *   debug_regs             test-tool output only
 * PM_STATE_EXCLUDED: pm_rom pm_rom_mask rom_buf rom_size rom_hash pm_bios
 *   pm_has_bios bios_hash pm_until pm_irq_level pm_speed pm_speed_rest
 *   pm_clock_held pm_motor_time motor pm_screen pm_audio pm_audio_frames
 *   pm_volume loaded started state_buf state_new state_max save_scratch
 *   pending_input debug_regs
 */

/* C is the button on the console's edge. L shakes the console, and Select is
 * its power button. */
static const EmuInfo info = {
    EMU_API_VERSION, sizeof(EmuInfo),
    "pm", "Pok\xC3\xA9mon Mini", "1.0.0", "min",
    PM_W, PM_H,
    PM_CLOCK, PM_FRAME,
    1, 1,
    PM_RATE,
    EMU_BTN_UP | EMU_BTN_DOWN | EMU_BTN_LEFT | EMU_BTN_RIGHT | EMU_BTN_A | EMU_BTN_B |
        EMU_BTN_L | EMU_BTN_R | EMU_BTN_SELECT,
    1,
    EMU_BIOS_OPTIONAL,
};

static u8 *rom_buf;
static u32 rom_size, rom_hash[2], bios_hash, loaded, started, pending_input, motor;
static u8 *state_buf, *save_scratch;
static PM *state_new;                   /* a state being loaded, until it is checked */
static u32 state_max;

EMU_EXPORT const EmuInfo *emu_info(void) { return &info; }

/* ------------------------------------------------------------- loading */

EMU_EXPORT u8 *emu_bios_buffer(u32 size) {
    if (size == sizeof pm_bios && !loaded) return pm_bios;
    emu_fail(EMU_ERR_BIOS, "This isn't the Pok\xC3\xA9mon Mini's BIOS: that is 4 KiB.");
    return 0;
}

/* It starts with 32 addresses in the BIOS itself, and somewhere it jumps to
 * the game (0xF3 and a distance): other files of this size don't. */
EMU_EXPORT s32 emu_load_bios(u32 size) {
    u32 i, h = 2166136261u, good = size == sizeof pm_bios, jumps = 0;
    pm_has_bios = 0;
    for (i = 0; i < 64; i += 2) {
        u32 to = pm_bios[i] | (u32)pm_bios[i + 1] << 8;
        good = good && to >= 64 && to < sizeof pm_bios;
    }
    for (i = 64; i < sizeof pm_bios - 2; i++)
        jumps |= pm_bios[i] == 0xF3
            && i + 2 + (pm_bios[i + 1] | (u32)pm_bios[i + 2] << 8) == 0x2102;
    if (!good || !jumps)
        return emu_fail(EMU_ERR_BIOS, "This isn't the Pok\xC3\xA9mon Mini's BIOS.");
    for (i = 0; i < size; i++) h = (h ^ pm_bios[i]) * 16777619u;
    bios_hash = h | 1;                  /* 0 is for none */
    pm_has_bios = 1;
    return EMU_OK;
}

EMU_EXPORT u8 *emu_rom_buffer(u32 size) {
    u32 room = 0x4000;
    if (loaded) { emu_fail(EMU_ERR_ROM, "A game is already loaded."); return 0; }
    if (size < 0x21D0 || size > PM_ROM_MAX) {
        emu_fail(EMU_ERR_ROM, "This isn't a Pok\xC3\xA9mon Mini game: they are 8 KiB to 2 MiB.");
        return 0;
    }
    while (room < size) room *= 2;
    rom_buf = (u8 *)emu_alloc(room);
    if (!rom_buf) emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    else memset(rom_buf + size, 0xFF, room - size);
    pm_rom_mask = room - 1;
    rom_size = size;
    return rom_buf;
}

/* Everything as at power-on. The save memory stays. */
static void power_on(void) {
    memcpy(save_scratch, pm.save, sizeof pm.save);
    memset(&pm, 0, sizeof pm);
    memcpy(pm.save, save_scratch, sizeof pm.save);
    pm.motor_since = PM_NEVER;
    pm.serial.clock = pm.serial.data = pm.serial.answer = 1;
    pm.wait256 = PM_CLOCK / 256;
    pm.wait_second = PM_CLOCK;
    if (memcmp(pm.save + PM_EEPROM + 4, "PMRT", 4) == 0) {
        pm.seconds_on = pm.save[PM_EEPROM + 3] & 1;
        pm.system[2] = pm.save[PM_EEPROM + 3] & 2;
    }
    pm_lcd_reset();
    pm_cpu_reset();
    if (pm_has_bios) pm.cpu.pc = (u16)(pm_bios[0] | pm_bios[1] << 8);
    else pm_boot();
    pm_irq_update();
}

EMU_EXPORT s32 emu_load_rom(u32 size) {
    u32 i;
    u64 h = 1469598103934665603ull;
    if (loaded) return emu_fail(EMU_ERR_ROM, "A game is already loaded.");
    if (!rom_buf || size != rom_size) return emu_fail(EMU_ERR_ROM, "ROM buffer size mismatch.");
    if (memcmp(rom_buf + 0x21A4, "NINTENDO", 8) != 0)
        return emu_fail(EMU_ERR_ROM, "This isn't a Pok\xC3\xA9mon Mini game: the console's mark "
            "is missing.");
    pm_rom = rom_buf;
    for (i = 0; i < size; i++) h = (h ^ rom_buf[i]) * 1099511628211ull;
    rom_hash[0] = (u32)h;
    rom_hash[1] = (u32)(h >> 32);
    state_max = emu_state_size_for((u32)sizeof(PM) + (u32)sizeof rom_hash + 4, 3)
        + emu_layout_room();
    state_buf = (u8 *)emu_alloc(state_max);
    state_new = (PM *)emu_alloc(sizeof(PM));
    save_scratch = (u8 *)emu_alloc(sizeof pm.save);
    if (!state_buf || !state_new || !save_scratch)
        return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    memset(pm.save, 0xFF, PM_EEPROM);
    loaded = 1;
    return EMU_OK;
}

/* The console has no reset button: both kinds are a power cycle. */
EMU_EXPORT void emu_reset(u32 hard) {
    (void)hard;
    if (loaded) started = 0;
}

/* The console starts with the first frame, or whatever comes before it: the
 * host has put the save in by then. */
static void start(void) {
    if (started) return;
    power_on();
    started = 1;
}

/* ------------------------------------------------------------- running */

EMU_EXPORT void emu_set_input(u32 port, u32 buttons) {
    if (port == 0) pending_input = buttons & info.buttons;
}

/* Takes the buttons over. Each one that goes down is an interrupt. */
static void set_keys(void) {
    static const u16 ours[8] = {
        EMU_BTN_A, EMU_BTN_B, EMU_BTN_R, EMU_BTN_UP, EMU_BTN_DOWN, EMU_BTN_LEFT, EMU_BTN_RIGHT,
        EMU_BTN_SELECT
    };
    u32 i, keys = 0, shaken = pending_input & EMU_BTN_L ? 1 : 0, new_keys;
    for (i = 0; i < 8; i++) if (pending_input & ours[i]) keys |= 1u << i;
    if ((keys & 0x18) == 0x18) keys &= ~0x18u;      /* no D-pad gives both */
    if ((keys & 0x60) == 0x60) keys &= ~0x60u;
    new_keys = keys & ~(u32)pm.keys;
    pm.keys = (u8)keys;
    if (pm.asleep && new_keys & 0x80) {
        if (pm.asleep == PM_OFF) power_on();
        pm.keys = (u8)keys;             /* it is still down */
        pm.asleep = PM_AWAKE;
        pm.lcd.on = 1;
        return;
    }
    for (i = 0; i < 8; i++) if (new_keys >> i & 1) pm_raise(0x1C - i);
    if (shaken && !pm.shaken) pm_raise(0x10);
    pm.shaken = (u8)shaken;
}

/* Does everything whose time has come, and works out when the next is. */
static void run_devices(void) {
    s32 video;
    while ((video = pm_video_next()) <= pm.now && video < PM_FRAME) pm_video_event();
    pm_time_sync();
    pm_until = pm_time_next();
    if (video < pm_until) pm_until = video;
}

EMU_EXPORT void emu_run_frame(void) {
    if (!loaded) return;
    start();
    pm_audio_frames = 0;
    pm_motor_time = 0;
    pm_speed_rest = 0;
    pm_irq_update();                    /* a state may have been loaded */
    set_keys();
    while (pm.now < PM_FRAME) {
        run_devices();
        if (pm.now < pm.stall_end) pm.now = pm_until < pm.stall_end ? pm_until : pm.stall_end;
        else pm_cpu_run();
    }
    pm_time_sync();
    pm_frame_over();
    if (pm.motor_since != PM_NEVER) {
        pm_motor_time += pm.now - pm.motor_since;
        pm.motor_since = pm.now - PM_FRAME;
    }
    motor = ((u32)pm_motor_time * 255 + PM_FRAME / 2) / PM_FRAME;
    if (motor > 255) motor = 255;
    pm.now -= PM_FRAME;
    pm.timers_at -= PM_FRAME;
    pm.stall_end = pm.stall_end > PM_FRAME ? pm.stall_end - PM_FRAME : 0;
    pm_show();
}

/* Overclock, a host setting: the processor's speed in percent, 100 to 400.
 * The picture, timers and sound keep their speed. */
EMU_EXPORT void emu_set_overclock(u32 percent) {
    pm_speed = percent < 100 ? 100 : percent > 400 ? 400 : percent;
}

/* Time that passed while the game wasn't running. */
EMU_EXPORT u32 emu_advance_clock(u32 seconds) {
    if (!loaded) return 0;
    if (started ? pm.seconds_on : pm.save[PM_EEPROM + 3] & 1)
        pm_set_seconds(pm_seconds() + seconds);
    return 2;                           /* a clock, not kept as Game Boy ones are */
}
EMU_EXPORT void emu_hold_clock(u32 on) { pm_clock_held = on; }

EMU_EXPORT u32 emu_cart_extras(void) { return 4; }
EMU_EXPORT u32 emu_rumble(void) { return motor; }

/* ------------------------------------------------- picture and sound */

EMU_EXPORT u8  *emu_video_buffer(void) { return pm_screen; }
EMU_EXPORT u32  emu_video_width(void) { return PM_W; }
EMU_EXPORT u32  emu_video_height(void) { return PM_H; }
EMU_EXPORT u32  emu_video_pitch(void) { return PM_W * 4; }

EMU_EXPORT s16 *emu_audio_buffer(void) { return pm_audio; }
EMU_EXPORT u32  emu_audio_frames(void) { return pm_audio_frames; }

EMU_EXPORT u32 emu_audio_channel_count(void) { return 1; }
EMU_EXPORT const char *emu_audio_channel_name(u32 index) { return index ? "" : "Speaker"; }
EMU_EXPORT void emu_audio_channel_volume(u32 index, u32 volume) {
    if (!index) pm_volume = volume > 512 ? 512 : volume;
}

/* --------------------------------------------------------- save memory */

EMU_EXPORT u8  *emu_save_ram(void) { return pm.save; }
EMU_EXPORT u32  emu_save_ram_size(void) { return loaded ? sizeof pm.save : 0; }

/* ---- Save states: the whole machine is the PM struct ---- */

EMU_EXPORT u32 emu_state_max_size(void) { return state_max; }
EMU_EXPORT u8 *emu_state_buffer(void) { return state_buf; }

EMU_EXPORT u32 emu_state_save(void) {
    EmuStateWriter w;
    if (!loaded) { emu_fail(EMU_ERR_NOT_LOADED, "No game loaded."); return 0; }
    start();
    emu_state_begin(&w, state_buf, state_max, info.system_id, PM_STATE_VERSION);
    emu_state_chunk(&w, "ROMH", rom_hash, sizeof rom_hash);
    emu_state_chunk(&w, "BIOS", &bios_hash, 4);
    emu_state_chunk(&w, "PM  ", &pm, sizeof pm);
    emu_state_layout(&w, "PM  ");
    return emu_state_end(&w);
}

/* Whether every value used as an index or a time is in range. */
static u32 state_is_sound(const PM *s) {
    const u32 most = 15625u << 7;
    u32 i, ok = s->now >= 0 && s->now < PM_FRAME && s->timers_at == s->now && s->step == 0
        && s->stall_end >= 0 && s->stall_end <= PM_FRAME && s->mode < 64 && s->asleep <= PM_OFF
        && s->map_x_used < 128 && s->map_y_used < 128
        && s->map_at < PM_ROM_MAX && s->sprites_at < PM_ROM_MAX
        && s->wait256 && s->wait256 <= PM_CLOCK / 256
        && s->wait_second && s->wait_second <= PM_CLOCK
        && s->lcd.page < 9 && s->lcd.start < 64 && s->lcd.contrast < 64
        && s->lcd.inverted < 2 && s->lcd.all_on < 2
        && s->serial.at < PM_EEPROM && s->serial.bits <= 9
        && (s->motor_since == PM_NEVER || (s->motor_since <= s->now && s->motor_since > -PM_FRAME))
        && s->sound.at < PM_CLOCK && s->sound.step < SOUND_STEPS && s->sound.place < SOUND_TAPS;
    for (i = 0; i < 3; i++) ok = ok && s->timer[i].wait[0] <= most && s->timer[i].wait[1] <= most;
    for (i = 0; i < PM_W * PM_H; i++) ok = ok && s->lcd.level[i] <= 0x8000;
    return ok;
}

/* Everything is checked before anything changes. */
EMU_EXPORT s32 emu_state_load(u32 size) {
    EmuStateReader r;
    const u8 *hash;
    s32 rc;
    if (!loaded) return emu_fail(EMU_ERR_NOT_LOADED, "No game loaded.");
    if (size > state_max) return emu_fail(EMU_ERR_STATE, "Save state is too large.");
    rc = emu_state_open(&r, state_buf, size, info.system_id);
    if (rc) return rc;
    rc = emu_state_version(&r, PM_STATE_VERSION_OLDEST, PM_STATE_VERSION);
    if (rc) return rc;
    hash = emu_state_need(&r, "ROMH", sizeof rom_hash);
    if (!hash) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (memcmp(hash, rom_hash, sizeof rom_hash) != 0)
        return emu_fail(EMU_ERR_STATE, "Save state is for a different game.");
    hash = emu_state_need(&r, "BIOS", 4);
    if (!hash) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (memcmp(hash, &bios_hash, 4) != 0)
        return emu_fail(EMU_ERR_STATE, "Save state was made with a different BIOS choice.");
    rc = emu_state_values(&r, "PM  ", state_new, sizeof pm);
    if (rc) return rc;
    if (!state_is_sound(state_new)) return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    memcpy(&pm, state_new, sizeof pm);
    started = 1;
    return EMU_OK;
}

/* ---- Cheats (see emu_common.h) ---- */

EMU_EXPORT u32 emu_ram_count(void) { return loaded ? 1 : 0; }
EMU_EXPORT u32 emu_ram_address(u32 i) { (void)i; return 0x1000; }
EMU_EXPORT u32 emu_ram_size(u32 i) { return i ? 0 : sizeof pm.ram; }

EMU_EXPORT u8 *emu_ram_find(u32 address) {
    return loaded && address >= 0x1000 && address < 0x2000 ? &pm.ram[address & 0xFFF] : 0;
}

EMU_EXPORT u32 emu_rom_patch(u32 address, u32 value, s32 compare) {
    u32 at = address & pm_rom_mask;
    if (!loaded || address < 0x2100 || address >= PM_ROM_MAX) return 0;
    if (compare >= 0 && rom_buf[at] != (u32)compare) return 0;
    return emu_patch_byte(rom_buf + at, value);
}

/* ---- Test tools only ---- */

/* BA, HL, IX, IY, PC, SP, SC, BR, CB, NB, EP, XP, YP, halted, dead, time. */
EMU_EXPORT u32 *pm_debug_regs(void) {
    static u32 debug_regs[16];
    const PmCpu *c = &pm.cpu;
    u32 i;
    const u32 rest[12] = {
        c->pc, c->sp, c->sc, c->br, c->cb, c->nb, c->ep, c->xp, c->yp, c->halted, c->dead,
        (u32)pm.now
    };
    for (i = 0; i < 4; i++) debug_regs[i] = c->r[i];
    memcpy(debug_regs + 4, rest, sizeof rest);
    return debug_regs;
}

EMU_EXPORT u32 pm_debug_peek(u32 address) { return pm_peek(address); }
