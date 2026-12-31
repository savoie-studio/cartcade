/*
 * gba_core.c — the Game Boy Advance core for Cartcade.
 *
 * Original code. With no BIOS file the core starts the game directly, in
 * the state the BIOS leaves, and runs BIOS calls itself (gba_bios.c). With
 * the user's own BIOS file it boots through it, as the console does.
 */
#include "gba.h"
#include "../common/emu_core.h"

#define GBA_STATE_VERSION 2 /* raise only when a value's meaning changes (docs/CORE_INTERFACE.md) */
#define GBA_STATE_VERSION_OLDEST 2

GBA g;
const u8 *gba_rom;
u32 gba_rom_size, gba_rom_mask, cart_locked, cart_prints, cart_banked;
u8 gba_bios[0x4000];
u32 gba_bios_real;
s16 gba_audio[GBA_AUDIO_MAX * 2];
u32 gba_audio_frames;
u16 gba_channel_volume[6] = { 256, 256, 256, 256, 256, 256 };

/* All machine state is in `g`, and a save state is a copy of it. Every other
 * changeable variable in cores/gba is listed here with the reason it isn't
 * machine state (read by tests/gba_state_coverage.py):
 *   gba_rom gba_rom_size gba_rom_mask rom_buf rom_hash cart_locked cart_prints
 *   cart_banked
 *   normal_speed           the game file and facts derived from it at load
 *   gba_bios gba_bios_real bios_buf bios_sum sin_table
 *                          the BIOS (a file, or the built-in replacement);
 *                          bios_sum is checked against the state on load
 *   cart_save_type cart_gpio
 *                          save type and cartridge-port chips found in the
 *                          ROM; checked on load
 *   redraw_from            a line being redrawn; none between frames
 *   gba_light gba_tilt_x gba_tilt_y gba_spin
 *                          the host's sensor input
 *   gba_clock_held         a host setting, for fast forward
 *   link_end link_until link_base frame_open link_busy link_from link_to
 *   link_due link_out link_seen
 *                          the link cable and the turns two consoles take;
 *                          no states are made while it is in
 *   loaded state_buf state_new state_max save_scratch pending_input
 *                          adapter bookkeeping, buffers, and input the host
 *                          sets before every frame
 *   gba_audio gba_audio_frames gba_framebuffer
 *                          output, rewritten every frame
 *   gba_channel_volume channel_names
 *                          a host audio setting, and fixed names
 *   branched cur_addr cpu_busy bios_running cpu_stalled dma_rom dma_edge
 *                          scratch values within one CPU instruction
 *   due horizon dma_go settling apu_owed
 *                          time not yet passed on (none between frames), and
 *                          what follows from the state (time_plan)
 *   loop_seen round_       a waiting loop being looked for; forgetting costs
 *                          only time
 *   waits                  the access times WAITCNT asks for (wait_table)
 *   oc_percent oc_frac     the overclock setting (a host setting) and its
 *                          remainder, cleared as each frame starts
 *   layer obj_prio obj_semi obj_window any_semi any_window top second top_id
 *   second_id shown history
 *                          scratch buffers within one line or one BIOS call
 *   debug_regs             test-tool output only
 * GBA_STATE_EXCLUDED: gba_rom gba_rom_size gba_rom_mask rom_buf rom_hash
 *   normal_speed gba_clock_held
 *   link_end link_until link_base frame_open link_busy link_from link_to
 *   link_due link_out link_seen
 *   cart_locked cart_prints cart_banked gba_bios gba_bios_real bios_buf bios_sum sin_table
 *   cart_save_type cart_gpio gba_light gba_tilt_x gba_tilt_y gba_spin redraw_from
 *   loaded state_buf state_new state_max save_scratch pending_input
 *   gba_audio gba_audio_frames gba_channel_volume channel_names
 *   due horizon dma_go settling apu_owed waits loop_seen round_ cpu_busy
 *   bios_running cpu_stalled dma_rom dma_edge branched cur_addr layer obj_prio obj_semi
 *   obj_window any_semi any_window top second top_id second_id shown history
 *   debug_regs gba_framebuffer oc_percent oc_frac
 */

static const EmuInfo info = {
    EMU_API_VERSION, sizeof(EmuInfo),
    "gba", "Game Boy Advance", "1.0.0", "gba",
    GBA_W, GBA_H,
    GBA_CLOCK, GBA_FRAME_CYCLES,        /* 59.73 frames per second */
    1, 1,
    GBA_AUDIO_RATE,
    EMU_BTN_UP | EMU_BTN_DOWN | EMU_BTN_LEFT | EMU_BTN_RIGHT | EMU_BTN_A | EMU_BTN_B |
        EMU_BTN_L | EMU_BTN_R | EMU_BTN_START | EMU_BTN_SELECT,
    1,
    EMU_BIOS_OPTIONAL,
};

static u8 *rom_buf, *bios_buf;
static u32 loaded;
static u32 rom_hash[2];
static u32 normal_speed;                /* a game that never runs overclocked */
static u32 bios_sum;            /* 0: the built-in replacement */
static u32 cart_save_type, cart_gpio;
static u32 pending_input;
static u8 *state_buf;
static GBA *state_new;           /* a state being loaded, until it is checked */
static u32 state_max;
static u8 *save_scratch;

EMU_EXPORT const EmuInfo *emu_info(void) { return &info; }

/* ------------------------------------------------------------- loading */

EMU_EXPORT u8 *emu_bios_buffer(u32 size) {
    if (size != sizeof gba_bios) {
        emu_fail(EMU_ERR_BIOS, "A Game Boy Advance BIOS file is exactly 16 KiB.");
        return 0;
    }
    if (!bios_buf) bios_buf = (u8 *)emu_alloc(sizeof gba_bios);
    return bios_buf;
}

/* What the accepted file is, for the host to show: the console's own BIOS
 * (by checksum) or another, such as a free replacement. */
#define NINTENDO_BIOS_SUM 0x66AD2C4Du
EMU_EXPORT const char *emu_bios_label(void) {
    return !bios_sum ? "" : bios_sum == NINTENDO_BIOS_SUM ? "Nintendo's BIOS" : "another BIOS";
}

/* A rejected BIOS leaves the core as if none had been offered. */
EMU_EXPORT s32 emu_load_bios(u32 size) {
    u32 i, h = 2166136261u;
    if (loaded) return emu_fail(EMU_ERR_BIOS, "Load the BIOS before the game.");
    if (!bios_buf || size != sizeof gba_bios)
        return emu_fail(EMU_ERR_BIOS, "A Game Boy Advance BIOS file is exactly 16 KiB.");
    /* Every GBA BIOS starts with a branch to its reset code. */
    if (bios_buf[3] != 0xEA)
        return emu_fail(EMU_ERR_BIOS, "This file isn't a Game Boy Advance BIOS.");
    for (i = 0; i < size; i++) h = (h ^ bios_buf[i]) * 16777619u;
    memcpy(gba_bios, bios_buf, sizeof gba_bios);
    gba_bios_real = 1;
    bios_sum = h | 1;
    return EMU_OK;
}

EMU_EXPORT u8 *emu_rom_buffer(u32 size) {
    if (loaded) { emu_fail(EMU_ERR_ROM, "A game is already loaded."); return 0; }
    if (size < 0xC0 || size > GBA_ROM_MAX) {
        emu_fail(EMU_ERR_ROM, "The file is too small or too large to be a Game Boy Advance game.");
        return 0;
    }
    rom_buf = (u8 *)emu_alloc(size);
    if (!rom_buf) emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    return rom_buf;
}

/* Everything as at power-on, with the save memory empty. */
static void power_on(void) {
    memset(&g, 0, sizeof g);
    memset(g.save, 0xFF, sizeof g.save);
    g.save_type = cart_save_type;
    g.gpio_features = cart_gpio;
    if (cart_banked) bank_reset();
    io_reset();
    apu_reset();
    if (gba_bios_real) {
        cpu_reset(0);
    } else {
        cpu_reset(1);
        g.postflg = 1;
        g.io[0x300] = 1;
    }
    ppu_reset(gba_bios_real);
}

EMU_EXPORT s32 emu_load_rom(u32 size) {
    u32 i;
    u64 h = 1469598103934665603ull;
    if (loaded) return emu_fail(EMU_ERR_ROM, "A game is already loaded.");
    if (!rom_buf || size < 0xC0)
        return emu_fail(EMU_ERR_ROM, "The file is too small to be a Game Boy Advance game.");
    if (rom_buf[0xB2] != 0x96)
        return emu_fail(EMU_ERR_ROM, "This isn't a Game Boy Advance game (its header is missing).");
    if (size > GBA_ROM_SPACE && !bank_ok(rom_buf))
        return emu_fail(EMU_ERR_ROM, "The file is too large to be a Game Boy Advance game.");
    cart_banked = size > GBA_ROM_SPACE;
    gba_rom = rom_buf;
    gba_rom_size = size;
    /* The Classic NES Series' 1 MiB chips repeat through the whole address
     * space. The games check for that, and go wrong on purpose without it. */
    gba_rom_mask = size == 0x100000 && rom_buf[0xAC] == 'F' ? 0xFFFFF : 0x01FFFFFF;
    if (!gba_bios_real) bios_hle_init();
    for (i = 0; i < size; i++) h = (h ^ rom_buf[i]) * 1099511628211ull;
    rom_hash[0] = (u32)h;
    rom_hash[1] = (u32)(h >> 32);
    cart_detect();
    save_detect();
    cart_save_type = g.save_type;
    cart_gpio = gpio_cart_features(rom_buf, size);
    normal_speed = memcmp(rom_buf + 0xAC, "AI3", 3) == 0;       /* Iridion 3D */
    if (normal_speed) oc_percent = 100;
    state_max = emu_state_size_for((u32)sizeof(GBA) + (u32)sizeof rom_hash + 4, 3)
        + emu_layout_room();
    state_buf = (u8 *)emu_alloc(state_max);
    state_new = (GBA *)emu_alloc(sizeof(GBA));
    save_scratch = (u8 *)emu_alloc(sizeof g.save);
    if (!state_buf || !state_new || !save_scratch)
        return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    power_on();
    loaded = 1;
    return EMU_OK;
}

/* Both resets restart the console; the cartridge's save memory survives. */
EMU_EXPORT void emu_reset(u32 hard) {
    (void)hard;
    if (!loaded) return;
    memcpy(save_scratch, g.save, sizeof g.save);
    {
        u32 bits = g.eeprom_bits;
        power_on();
        g.eeprom_bits = bits;
    }
    memcpy(g.save, save_scratch, sizeof g.save);
}

EMU_EXPORT void emu_set_input(u32 port, u32 buttons) {
    if (port == 0) pending_input = buttons;
}

/* Virtual pad -> KEYINPUT bits: A, B, Select, Start, Right, Left, Up, Down,
 * R, L. Opposite directions together are dropped, as a real D-pad can't. */
static u32 gba_buttons(u32 b) {
    u32 out = 0;
    if ((b & (EMU_BTN_UP | EMU_BTN_DOWN)) == (EMU_BTN_UP | EMU_BTN_DOWN))
        b &= ~(EMU_BTN_UP | EMU_BTN_DOWN);
    if ((b & (EMU_BTN_LEFT | EMU_BTN_RIGHT)) == (EMU_BTN_LEFT | EMU_BTN_RIGHT))
        b &= ~(EMU_BTN_LEFT | EMU_BTN_RIGHT);
    if (b & EMU_BTN_A) out |= 0x001;
    if (b & EMU_BTN_B) out |= 0x002;
    if (b & EMU_BTN_SELECT) out |= 0x004;
    if (b & EMU_BTN_START) out |= 0x008;
    if (b & EMU_BTN_RIGHT) out |= 0x010;
    if (b & EMU_BTN_LEFT) out |= 0x020;
    if (b & EMU_BTN_UP) out |= 0x040;
    if (b & EMU_BTN_DOWN) out |= 0x080;
    if (b & EMU_BTN_R) out |= 0x100;
    if (b & EMU_BTN_L) out |= 0x200;
    return out;
}

/* Overclock, a host setting like the channel volumes (not machine state):
 * the CPU's speed in percent, 100 to 400. Its instructions take that much
 * less time while the picture, timers, sound and DMA keep their speed, so
 * busy scenes slow down less. oc_frac keeps the remainder and is cleared
 * as each frame starts. Pausing everything but the CPU once a frame for
 * the extra time instead (as the NES and Game Boy cores do) left Kim
 * Possible 2 with a looped list and a crash. Games that time themselves
 * by the CPU can behave differently.
 *
 * Iridion 3D always runs at normal speed. It keeps one DMA channel for the
 * picture's lines and copies with it as well, and when faster it sometimes
 * starts a copy while the channel is taken, and waits for ever. */
EMU_EXPORT void emu_set_overclock(u32 percent) {
    oc_percent = percent < 100 || normal_speed ? 100 : percent > 400 ? 400 : percent;
}

/* Sets out on a frame: the buttons, and what counts from its start. */
void gba_frame_begin(void) {
    g.keys = gba_buttons(pending_input);
    keypad_check();
    gba_audio_frames = 0;
    g.frame_done = 0;
    g.cycles_run = 0;
    g.rumble_cycles = 0;
    oc_frac = 0;
    wait_table();                       /* a state may have been loaded */
    loop_seen = 1;
    time_plan();
}

/* A frame ends when V-Blank starts (or after two frames' time, if the
 * game has stopped the CPU for good). Without the BIOS the game starts at line
 * 126, so the first V-Blank comes 34 lines in: that one runs on to the next,
 * as every frame is about a frame long. */
u32 gba_frame_over(void) {
    if (g.frame_done && g.cycles_run < GBA_FRAME_CYCLES / 2) g.frame_done = 0;
    return g.frame_done || g.cycles_run >= 2 * GBA_FRAME_CYCLES;
}

/* Finishes the frame's sound. */
void gba_frame_end(void) {
    time_sync();
    apu_sync();
}

EMU_EXPORT void emu_run_frame(void) {
    if (!loaded) return;
    gba_frame_begin();
    do cpu_step(); while (!gba_frame_over());
    gba_frame_end();
}

EMU_EXPORT u8  *emu_video_buffer(void) { return gba_framebuffer; }
EMU_EXPORT u32  emu_video_width(void) { return GBA_W; }
EMU_EXPORT u32  emu_video_height(void) { return GBA_H; }
EMU_EXPORT u32  emu_video_pitch(void) { return GBA_W * 4; }
EMU_EXPORT s16 *emu_audio_buffer(void) { return gba_audio; }
EMU_EXPORT u32  emu_audio_frames(void) { return gba_audio_frames; }

static const char *const channel_names[6] = {
    "Pulse 1", "Pulse 2", "Wave", "Noise", "Direct A", "Direct B"};
EMU_EXPORT u32 emu_audio_channel_count(void) { return 6; }
EMU_EXPORT const char *emu_audio_channel_name(u32 index) {
    return index < 6 ? channel_names[index] : "";
}
EMU_EXPORT void emu_audio_channel_volume(u32 index, u32 volume) {
    if (index < 6) gba_channel_volume[index] = (u16)(volume > 512 ? 512 : volume);
}

/* The game's save data (see save_data_size), then for a cartridge with a
 * clock, the clock's bytes. */
static u32 save_size(void) {
    return save_data_size() + (cart_gpio & GPIO_RTC ? GBA_RTC_BYTES : 0);
}

EMU_EXPORT u8  *emu_save_ram(void) { return save_size() ? g.save : 0; }
EMU_EXPORT u32  emu_save_ram_size(void) { return save_size(); }

/* Cartridges with sensors or a motor: 1 tilt sensor, 2 gyro sensor, 4
 * motor, 16 light sensor (8, a camera, is only on the Game Boy). */
EMU_EXPORT u32 emu_cart_extras(void) {
    return !loaded ? 0 : (cart_gpio & GPIO_TILT ? 1u : 0) | (cart_gpio & GPIO_GYRO ? 2u : 0) |
           (cart_gpio & GPIO_RUMBLE ? 4u : 0) | (cart_gpio & GPIO_SOLAR ? 16u : 0);
}
/* How the console is held and turned, for the next frame (gba_gpio.c). */
EMU_EXPORT void emu_set_tilt(s32 x, s32 y, s32 spin) {
    gba_tilt_x = x;
    gba_tilt_y = y;
    gba_spin = spin;
}
EMU_EXPORT void emu_set_light(u32 level) { gba_light = level > 255 ? 255 : level; }
/* How much the motor ran in the last frame, 0 to 255. */
EMU_EXPORT u32 emu_rumble(void) {
    return g.rumble_cycles >= GBA_FRAME_CYCLES ? 255 : g.rumble_cycles * 255 / GBA_FRAME_CYCLES;
}

/* Moves the cartridge's clock on by the time the game wasn't running, which
 * only the host knows. Returns 1 if the cartridge has a clock. */
EMU_EXPORT u32 emu_advance_clock(u32 seconds) { return loaded ? gpio_advance_clock(seconds) : 0; }

/* On, the cartridge's clock stands still, for fast forward: the host moves it
 * on by real time with emu_advance_clock instead. */
EMU_EXPORT void emu_hold_clock(u32 on) { gba_clock_held = on != 0; }

/* ---- Save states: the whole machine is the GBA struct ---- */

EMU_EXPORT u32 emu_state_max_size(void) { return state_max; }
EMU_EXPORT u8 *emu_state_buffer(void) { return state_buf; }

EMU_EXPORT u32 emu_state_save(void) {
    EmuStateWriter w;
    if (!loaded) { emu_fail(EMU_ERR_NOT_LOADED, "No game loaded."); return 0; }
    emu_state_begin(&w, state_buf, state_max, info.system_id, GBA_STATE_VERSION);
    emu_state_chunk(&w, "ROMH", rom_hash, sizeof rom_hash);
    emu_state_chunk(&w, "BIOS", &bios_sum, sizeof bios_sum);
    emu_state_chunk(&w, "GBA ", &g, sizeof g);
    emu_state_layout(&w, "GBA ");
    return emu_state_end(&w);
}

/* Everything is checked before anything changes. */
EMU_EXPORT s32 emu_state_load(u32 size) {
    EmuStateReader r;
    const u8 *hash, *bios;
    const GBA *s = state_new;
    u32 their_bios, i;
    s32 rc;
    if (!loaded) return emu_fail(EMU_ERR_NOT_LOADED, "No game loaded.");
    if (size > state_max) return emu_fail(EMU_ERR_STATE, "Save state is too large.");
    rc = emu_state_open(&r, state_buf, size, info.system_id);
    if (rc) return rc;
    rc = emu_state_version(&r, GBA_STATE_VERSION_OLDEST, GBA_STATE_VERSION);
    if (rc) return rc;
    hash = emu_state_need(&r, "ROMH", sizeof rom_hash);
    bios = emu_state_need(&r, "BIOS", sizeof bios_sum);
    if (!hash || !bios) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (memcmp(hash, rom_hash, sizeof rom_hash) != 0)
        return emu_fail(EMU_ERR_STATE, "Save state is for a different game.");
    memcpy(&their_bios, bios, 4);
    if (their_bios != bios_sum)
        return emu_fail(EMU_ERR_STATE,
            their_bios && bios_sum ? "Save state was made with a different BIOS file."
            : their_bios
                ? "Save state was made with a BIOS file; none is loaded now."
                : "Save state was made with the built-in BIOS; a BIOS file is loaded now.");
    rc = emu_state_values(&r, "GBA ", state_new, sizeof g);
    if (rc) return rc;
    /* Values used as array indexes or sizes must be in range. */
    if (s->save_type != cart_save_type || s->flash_bank > 1 || s->eeprom_state > 4
        || s->eeprom_addr > 0x80000400u
        || s->eeprom_busy > 2 * EEPROM_STORE || s->vcount >= GBA_LINES
        || s->line_cycle >= GBA_LINE_CYCLES || s->apu.w_bank > 1 || s->apu.w_pos >= 64
        || s->apu.fs_step > 7 || s->apu.n_divisor > 7 || s->gpio_features != cart_gpio
        || s->rtc_step > 2 || s->rtc_bits_read > 7 || s->rtc_count > 7 || s->rtc_index > 7)
        return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    for (i = 0; i < 2; i++)
        if (s->apu.sq[i].duty > 3 || s->apu.sq[i].duty_pos > 7 || s->apu.fifo_read[i] > 31
            || s->apu.fifo_count[i] > 32)
            return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    for (i = 0; i < 16; i++)
        if (cart_banked && s->bank_from[i] != 1 && (s->bank_from[i] & ~(GBA_ROM_MAX - 512)))
            return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    memcpy(&g, state_new, sizeof g);
    return EMU_OK;
}

/* ---- Test tools only ---- */

/* Runs one instruction (or one idle stretch) with everything else kept in
 * step; for tracing. */
EMU_EXPORT void gba_debug_step(void) {
    wait_table();
    time_plan();
    cpu_step();
    time_sync();
    apu_sync();
}

/* Reads a halfword as the CPU would, except that I/O registers show the
 * value last written, write-only ones included. */
EMU_EXPORT u32 gba_debug_peek16(u32 addr) {
    if (addr >> 24 == 4 && (addr & 0xFFFFFF) < 0x400) return io16(addr & 0x3FE);
    return mem_read16(addr & ~1u);
}

/* Save-chip state, for tracing: EEPROM address width, protocol state, and
 * the save type. */
EMU_EXPORT u32 gba_debug_save(void) {
    return g.eeprom_bits | g.eeprom_state << 8 | g.save_type << 16;
}

/* r0-r15 and the CPSR, little-endian. */
static u32 debug_regs[17];
EMU_EXPORT u32 *gba_debug_regs(void) {
    u32 i;
    for (i = 0; i < 16; i++) debug_regs[i] = g.cpu.r[i];
    debug_regs[16] = g.cpu.cpsr;
    return debug_regs;
}

/* ---- Cheats (see emu_common.h) ---- */

EMU_EXPORT u32 emu_ram_count(void) { return loaded ? 2 : 0; }
EMU_EXPORT u32 emu_ram_address(u32 i) { return i ? 0x03000000 : 0x02000000; }
EMU_EXPORT u32 emu_ram_size(u32 i) { return i ? sizeof g.iwram : sizeof g.ewram; }

/* The picture's memory can be written too, but isn't worth searching. */
EMU_EXPORT u8 *emu_ram_find(u32 address) {
    u32 o;
    if (!loaded) return 0;
    switch (address >> 24) {
    case 0x02: return &g.ewram[address & 0x3FFFF];
    case 0x03: return &g.iwram[address & 0x7FFF];
    case 0x05: return &g.palette[address & 0x3FF];
    case 0x06: o = address & 0x1FFFF; return &g.vram[o >= 0x18000 ? o - 0x8000 : o];
    case 0x07: return &g.oam[address & 0x3FF];
    default: return 0;
    }
}

EMU_EXPORT u32 emu_rom_patch(u32 address, u32 value, s32 compare) {
    u32 off = address & gba_rom_mask;
    if (cart_banked) return 0;       /* an address there isn't one place in the ROM */
    if (!loaded || address < 0x08000000 || address >= 0x0E000000 || off >= gba_rom_size) return 0;
    if (compare >= 0 && gba_rom[off] != (u32)compare) return 0;
    return emu_patch_byte(rom_buf + off, value);
}

