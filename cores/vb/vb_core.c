/*
 * vb_core.c — the Virtual Boy core for MULTI_EMU.
 *
 * Original code, written from Guy Perfect's "Virtual Boy - Sacred Tech
 * Scroll", a public description of the hardware. The console has no BIOS.
 */
#include "vb.h"

#define VB_STATE_VERSION 1 /* raise only when a value's meaning changes (docs/CORE_INTERFACE.md) */
#define VB_STATE_VERSION_OLDEST 1
#define VB_ROM_MAX (16u << 20)
#define VB_HEADER 0x220                 /* from the end of the ROM */

VB vb;
s32 vb_until;

/* All machine state is in `vb`, and a save state is a copy of it. Every
 * other changeable variable in cores/vb is listed here with the reason it
 * isn't machine state (read by tests/vb_state_coverage.py):
 *   vb_rom vb_rom_mask rom_buf rom_size rom_hash has_save
 *                          the game file and facts derived from it at load
 *   vb_wait                access times, which follow from WCR
 *   vb_until               how far to run; worked out again before each run
 *   vb_speed vb_speed_rest the overclock setting (a host setting) and its
 *                          remainder, cleared as each frame starts
 *   view color             how the picture is shown, a host setting
 *   strip                  scratch, within one row of drawing
 *   vb_eye screen vb_audio output, rewritten every frame
 *   vb_volume              a host setting
 *   loaded state_buf state_new state_max save_scratch pending_input
 *                          adapter bookkeeping, buffers, and input the host
 *                          sets before every frame
 *   debug_regs             test-tool output only
 * VB_STATE_EXCLUDED: vb_rom vb_rom_mask rom_buf rom_size rom_hash has_save
 *   vb_wait vb_until vb_speed vb_speed_rest view color strip vb_eye screen
 *   vb_audio vb_volume loaded state_buf state_new state_max save_scratch
 *   pending_input debug_regs
 */

/* The right D-pad uses the places of the Nintendo 64's C buttons. */
enum { RIGHT_UP = 1 << 12, RIGHT_DOWN = 1 << 13, RIGHT_LEFT = 1 << 14, RIGHT_RIGHT = 1 << 15 };

static const EmuInfo info = {
    EMU_API_VERSION, sizeof(EmuInfo),
    "vb", "Virtual Boy", "1.0.0", "vb,vboy",
    VB_W * 2, VB_H,
    50, 1,
    1, 1,
    VB_RATE,
    EMU_BTN_UP | EMU_BTN_DOWN | EMU_BTN_LEFT | EMU_BTN_RIGHT | EMU_BTN_A | EMU_BTN_B |
        EMU_BTN_L | EMU_BTN_R | EMU_BTN_START | EMU_BTN_SELECT |
        RIGHT_UP | RIGHT_DOWN | RIGHT_LEFT | RIGHT_RIGHT,
    1,
    EMU_BIOS_NONE,
};

static u8 *rom_buf;
static u32 rom_size, rom_hash[2], has_save, loaded, pending_input;
static u8 *state_buf, *save_scratch;
static VB *state_new;                   /* a state being loaded, until it is checked */
static u32 state_max;
static u8 screen[VB_W * 2 * VB_H * 4];

EMU_EXPORT const EmuInfo *emu_info(void) { return &info; }

/* ------------------------------------------------------------- loading */

EMU_EXPORT u8 *emu_bios_buffer(u32 size) { (void)size; return 0; }
EMU_EXPORT s32 emu_load_bios(u32 size) {
    (void)size;
    return emu_fail(EMU_ERR_BIOS, "The Virtual Boy has no BIOS.");
}

EMU_EXPORT u8 *emu_rom_buffer(u32 size) {
    if (loaded) { emu_fail(EMU_ERR_ROM, "A game is already loaded."); return 0; }
    if (size < 0x400 || size > VB_ROM_MAX || size & (size - 1)) {
        emu_fail(EMU_ERR_ROM, "This isn't a whole Virtual Boy game: its size must be 1 KiB to "
            "16 MiB, doubling each time.");
        return 0;
    }
    rom_buf = (u8 *)emu_alloc(size);
    if (!rom_buf) emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    rom_size = size;
    return rom_buf;
}

/* Everything as at power-on, with the save memory empty. */
static void power_on(void) {
    memset(&vb, 0, sizeof vb);
    vb.tick_at = 400;
    vb.pad_at = vb.link_at = VB_NEVER;
    vb.tim_count = 0xFFFF;
    vb.link_signal = 0x9A;
    vb_cpu_reset();
    vb_vip_reset();
    vb_vsu_reset();
    vb_wait_table();
}

/* Whether the cartridge keeps saves. Nothing in the file says so, but every
 * game that does has the instruction that starts an address there: MOVHI
 * with 0x0600 or 0x0601. A few without saves have it too, which only means
 * that an empty save is kept. */
static u32 looks_for_save(void) {
    u32 i;
    for (i = 0; i + 4 <= rom_size; i += 2)
        if ((get16(rom_buf + i) & 0xFC1F) == 0xBC00 && (get16(rom_buf + i + 2) & ~1u) == 0x0600)
            return 1;
    return 0;
}

EMU_EXPORT s32 emu_load_rom(u32 size) {
    u32 i;
    u64 h = 1469598103934665603ull;
    if (loaded) return emu_fail(EMU_ERR_ROM, "A game is already loaded.");
    if (!rom_buf || size != rom_size) return emu_fail(EMU_ERR_ROM, "ROM buffer size mismatch.");
    vb_rom = rom_buf;
    vb_rom_mask = size - 1;
    for (i = 0; i < size; i++) h = (h ^ rom_buf[i]) * 1099511628211ull;
    rom_hash[0] = (u32)h;
    rom_hash[1] = (u32)(h >> 32);
    has_save = looks_for_save();
    state_max = emu_state_size_for((u32)sizeof(VB) + (u32)sizeof rom_hash, 2) + emu_layout_room();
    state_buf = (u8 *)emu_alloc(state_max);
    state_new = (VB *)emu_alloc(sizeof(VB));
    save_scratch = (u8 *)emu_alloc(sizeof vb.save);
    if (!state_buf || !state_new || !save_scratch)
        return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    power_on();
    loaded = 1;
    return EMU_OK;
}

/* The console has no reset button: both kinds are a power cycle. */
EMU_EXPORT void emu_reset(u32 hard) {
    (void)hard;
    if (!loaded) return;
    memcpy(save_scratch, vb.save, sizeof vb.save);
    power_on();
    memcpy(vb.save, save_scratch, sizeof vb.save);
}

/* ------------------------------------------------------------- running */

EMU_EXPORT void emu_set_input(u32 port, u32 buttons) {
    if (port == 0) pending_input = buttons & info.buttons;
}

/* Our button numbers as the console's 16 bits. Two opposite directions at
 * once are dropped, as a D-pad can't give them. */
static u16 pad_word(u32 b) {
    static const struct { u32 ours; u16 theirs; } map[14] = {
        { RIGHT_DOWN, 0x8000 }, { RIGHT_LEFT, 0x4000 }, { EMU_BTN_SELECT, 0x2000 },
        { EMU_BTN_START, 0x1000 }, { EMU_BTN_UP, 0x0800 }, { EMU_BTN_DOWN, 0x0400 },
        { EMU_BTN_LEFT, 0x0200 }, { EMU_BTN_RIGHT, 0x0100 }, { RIGHT_RIGHT, 0x0080 },
        { RIGHT_UP, 0x0040 }, { EMU_BTN_L, 0x0020 }, { EMU_BTN_R, 0x0010 },
        { EMU_BTN_B, 0x0008 }, { EMU_BTN_A, 0x0004 },
    };
    static const u16 opposite[4] = { 0x0C00, 0x0300, 0x8040, 0x4080 };
    u32 i, out = 2;                     /* this bit says that a controller is there */
    for (i = 0; i < 14; i++) if (b & map[i].ours) out |= map[i].theirs;
    for (i = 0; i < 4; i++) if ((out & opposite[i]) == opposite[i]) out &= ~(u32)opposite[i];
    return (u16)out;
}

/* Does everything whose time has come, and works out when the next is. */
static void run_devices(void) {
    s32 next;
    while (vb.tick_at <= vb.now) vb_timer_tick();
    if (vb.pad_at <= vb.now) vb_pad_done();
    if (vb.link_at <= vb.now) vb_link_done();
    while ((next = vb_vip_next()) <= vb.now) vb_vip_event();
    if (vb.tick_at < next) next = vb.tick_at;
    if (vb.pad_at < next) next = vb.pad_at;
    if (vb.link_at < next) next = vb.link_at;
    vb_until = next < VB_FRAME ? next : VB_FRAME;
}

static void run_interrupts(void) {
    if (vb.vip.intpnd & vb.vip.intenb) vb_cpu_interrupt(4);
    if (vb.link_irq) vb_cpu_interrupt(3);
    if (vb.tim_irq) vb_cpu_interrupt(1);
}

/* Moves a time over to the next frame's count. */
static void next_frame(s32 *time) { if (*time != VB_NEVER) *time -= VB_FRAME; }

static void show(void);

EMU_EXPORT void emu_run_frame(void) {
    if (!loaded) return;
    vb.pad = pad_word(pending_input);
    vb_speed_rest = 0;
    vb_wait_table();                    /* a state may have been loaded */
    while (vb.now < VB_FRAME) {
        run_devices();
        run_interrupts();
        if (vb.cpu.halted || vb.cpu.dead) vb.now = vb.now < vb_until ? vb_until : vb.now;
        else vb_cpu_run();
    }
    vb_vsu_sync(VB_FRAME);
    vb.vsu.made = 0;
    vb.now -= VB_FRAME;
    vb.vip.step = 0;
    next_frame(&vb.tick_at);
    next_frame(&vb.pad_at);
    next_frame(&vb.link_at);
    next_frame(&vb.vip.row_start);
    next_frame(&vb.vip.row_end);
    show();
}

/* Overclock, a host setting: the processor's speed in percent, 100 to 400.
 * The picture, timer and sound keep their speed. */
EMU_EXPORT void emu_set_overclock(u32 percent) {
    vb_speed = percent < 100 ? 100 : percent > 400 ? 400 : percent;
}

/* --------------------------------------------------------------- video */

/* How the two pictures are shown, a host setting: one eye's alone, both in
 * one for red and cyan glasses, or side by side, also with the eyes swapped
 * for looking at them cross-eyed. */
enum { VIEW_LEFT, VIEW_RIGHT, VIEW_GLASSES, VIEW_BESIDE, VIEW_CROSSED, VIEW_COUNT };
static u32 view = VIEW_LEFT;
static u32 color = 0xFF0000;            /* the brightest dot, 0xRRGGBB */

EMU_EXPORT void emu_set_view(u32 which, u32 rgb) {
    view = which < VIEW_COUNT ? which : VIEW_LEFT;
    color = rgb & 0xFFFFFF;
    show();                             /* at once, also while paused */
}

static u32 screen_width(void) { return view >= VIEW_BESIDE ? VB_W * 2 : VB_W; }

/* One eye's picture in the chosen color, from a column of the output on. */
static void show_plain(const u8 *eye, u32 left) {
    u32 r = color >> 16, g = color >> 8 & 255, b = color & 255, x, y, pitch = screen_width() * 4;
    for (y = 0; y < VB_H; y++) {
        u8 *out = screen + y * pitch + left * 4;
        for (x = 0; x < VB_W; x++, out += 4) {
            u32 v = *eye++;
            out[0] = (u8)(v * r / 255);
            out[1] = (u8)(v * g / 255);
            out[2] = (u8)(v * b / 255);
            out[3] = 255;
        }
    }
}

static void show_glasses(void) {
    u32 i;
    for (i = 0; i < VB_W * VB_H; i++) {
        screen[i * 4] = vb_eye[0][i];
        screen[i * 4 + 1] = screen[i * 4 + 2] = vb_eye[1][i];
        screen[i * 4 + 3] = 255;
    }
}

static void show(void) {
    switch (view) {
    case VIEW_GLASSES: show_glasses(); break;
    case VIEW_BESIDE: show_plain(vb_eye[0], 0); show_plain(vb_eye[1], VB_W); break;
    case VIEW_CROSSED: show_plain(vb_eye[1], 0); show_plain(vb_eye[0], VB_W); break;
    default: show_plain(vb_eye[view], 0); break;
    }
}

EMU_EXPORT u8  *emu_video_buffer(void) { return screen; }
EMU_EXPORT u32  emu_video_width(void) { return screen_width(); }
EMU_EXPORT u32  emu_video_height(void) { return VB_H; }
EMU_EXPORT u32  emu_video_pitch(void) { return screen_width() * 4; }

/* --------------------------------------------------------------- audio */

EMU_EXPORT s16 *emu_audio_buffer(void) { return vb_audio; }
EMU_EXPORT u32  emu_audio_frames(void) { return VB_SAMPLES; }

EMU_EXPORT u32 emu_audio_channel_count(void) { return 6; }
EMU_EXPORT const char *emu_audio_channel_name(u32 index) {
    static const char *const names[6] = {
        "Wave 1", "Wave 2", "Wave 3", "Wave 4", "Sweep", "Noise"
    };
    return index < 6 ? names[index] : "";
}
EMU_EXPORT void emu_audio_channel_volume(u32 index, u32 volume) {
    if (index < 6) vb_volume[index] = (u16)(volume > 512 ? 512 : volume);
}

/* --------------------------------------------------------- save memory */

EMU_EXPORT u8  *emu_save_ram(void) { return vb.save; }
EMU_EXPORT u32  emu_save_ram_size(void) { return has_save ? sizeof vb.save : 0; }

/* ---- Save states: the whole machine is the VB struct ---- */

EMU_EXPORT u32 emu_state_max_size(void) { return state_max; }
EMU_EXPORT u8 *emu_state_buffer(void) { return state_buf; }

EMU_EXPORT u32 emu_state_save(void) {
    EmuStateWriter w;
    if (!loaded) { emu_fail(EMU_ERR_NOT_LOADED, "No game loaded."); return 0; }
    emu_state_begin(&w, state_buf, state_max, info.system_id, VB_STATE_VERSION);
    emu_state_chunk(&w, "ROMH", rom_hash, sizeof rom_hash);
    emu_state_chunk(&w, "VB  ", &vb, sizeof vb);
    emu_state_layout(&w, "VB  ");
    return emu_state_end(&w);
}

/* Whether every value used as an index or a time is in range. */
static u32 state_is_sound(const VB *s) {
    u32 i, ok = s->now >= 0 && s->now < VB_FRAME && s->tick_at > -400 && s->tick_at <= VB_FRAME
        && s->tim_tick < 5 && s->pad_clocks <= 16 && s->vip.step == 0 && s->vip.buffer < 2
        && s->vip.row <= VB_H / 8 && s->vip.bkcol_used < 4 && s->vip.wait < 16 && s->vsu.made == 0
        && s->vsu.mod_pos < 32 && s->waits < 4;
    for (i = 0; i < 4; i++) ok = ok && s->vip.spt[i] < 1024;
    for (i = 0; i < 6; i++)
        ok = ok && s->vsu.ch[i].pos < 32 && s->vsu.ch[i].freq_now < 2048
            && s->vsu.ch[i].wait > -VB_FRAME && s->vsu.ch[i].wait <= 2048 * 40;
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
    rc = emu_state_version(&r, VB_STATE_VERSION_OLDEST, VB_STATE_VERSION);
    if (rc) return rc;
    hash = emu_state_need(&r, "ROMH", sizeof rom_hash);
    if (!hash) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (memcmp(hash, rom_hash, sizeof rom_hash) != 0)
        return emu_fail(EMU_ERR_STATE, "Save state is for a different game.");
    rc = emu_state_values(&r, "VB  ", state_new, sizeof vb);
    if (rc) return rc;
    if (!state_is_sound(state_new)) return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    memcpy(&vb, state_new, sizeof vb);
    return EMU_OK;
}

/* ---- Cheats (see emu_common.h) ---- */

EMU_EXPORT u32 emu_ram_count(void) { return loaded ? 1 : 0; }
EMU_EXPORT u32 emu_ram_address(u32 i) { (void)i; return 0x05000000; }
EMU_EXPORT u32 emu_ram_size(u32 i) { return i ? 0 : sizeof vb.wram; }

EMU_EXPORT u8 *emu_ram_find(u32 address) {
    u32 area = address >> 24 & 7;
    if (!loaded || (area != 5 && area != 6)) return 0;
    return area == 5 ? &vb.wram[address & 0xFFFF] : &vb.save[address & (sizeof vb.save - 1)];
}

EMU_EXPORT u32 emu_rom_patch(u32 address, u32 value, s32 compare) {
    u32 at = address & vb_rom_mask;
    if (!loaded || (address >> 24 & 7) != 7) return 0;
    if (compare >= 0 && rom_buf[at] != (u32)compare) return 0;
    return emu_patch_byte(rom_buf + at, value);
}

/* ---- Test tools only ---- */

/* r0 to r31, the program counter and the status word. */
EMU_EXPORT u32 *vb_debug_regs(void) {
    static u32 debug_regs[34];
    memcpy(debug_regs, vb.cpu.r, sizeof vb.cpu.r);
    debug_regs[32] = vb.cpu.pc;
    debug_regs[33] = vb.cpu.psw;
    return debug_regs;
}

EMU_EXPORT u32 vb_debug_peek(u32 address) { return vb_read16(address); }
