/*
 * test_core.c — a stand-in "system" that exercises the whole core
 * interface, so the shared player can be built and checked before any real
 * console is ported.
 *
 *   Video: scrolling background, a box moved by port 1's D-pad, frame and
 *          save counters, and a drawing of each port's controller with
 *          pressed buttons lit.
 *   Audio: two channels. "Tone" plays a note while A, B, X or Y is held;
 *          "Noise" plays left on L and right on R.
 *   Save RAM: counts Start presses, so game saves can be checked.
 *   Save states: the whole machine, in the shared container format.
 *   BIOS: optional, so the player's BIOS handling can be checked. Any file
 *          of 16 bytes to 64 KiB that starts with "TBIO" is accepted, and
 *          shown as a colored square at the top of the screen.
 */
#include "../common/emu_common.h"

#define WIDTH  256
#define HEIGHT 240
#define RATE   48000
#define FPS    60
#define FRAMES_PER_VIDEO_FRAME (RATE / FPS)
#define SAVE_SIZE 64
#define PORTS 2
#define STATE_VERSION 2  /* raise only when a value's meaning changes (docs/CORE_INTERFACE.md) */
#define STATE_VERSION_OLDEST 2
#define BIOS_MIN 16u
#define BIOS_MAX 65536u

static const EmuInfo info = {
    EMU_API_VERSION, sizeof(EmuInfo),
    "test", "Test system", "1.0.0", "test",
    WIDTH, HEIGHT,
    FPS, 1,
    1, 1,
    RATE,
    0xFFFu, /* all 12 virtual buttons */
    PORTS,
    EMU_BIOS_OPTIONAL,
};

/* Everything that must survive a save state lives in Machine. No pointers. */
typedef struct Machine {
    u32 frame;
    s32 box_x, box_y;
    u32 rom_sum;
    u32 bios_sum;          /* 0: no BIOS loaded */
    u32 tone_phase;
    u32 noise_phase;
    u32 noise_lfsr;
    u32 input[PORTS];      /* buttons latched at the start of the frame */
    u32 prev_input0;
} Machine;

static Machine m;
static u8  save_ram[SAVE_SIZE];
static u32 pending_input[PORTS];
static u32 channel_volume[2] = {256, 256}; /* a host setting, not state */
static u8  *rom;
static u8  *bios;
static u32 bios_size;
static u32 rom_size;
static u32 loaded;

static u8  video[WIDTH * HEIGHT * 4];
static s16 audio[FRAMES_PER_VIDEO_FRAME * 2];
static u32 audio_frames;

static u8 *state_buf;
#define STATE_MAX (emu_state_size_for(sizeof(Machine) + SAVE_SIZE, 2) + emu_layout_room())

/* ---------------------------------------------------------------- info */

EMU_EXPORT const EmuInfo *emu_info(void) { return &info; }

/* ------------------------------------------------------------- loading */

/* A checksum (the FNV-1a hash), to tell games and BIOS files apart. */
static u32 fnv1a(const u8 *p, u32 n) {
    u32 i, h = 2166136261u;
    for (i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h | 1;  /* never 0, which means "no BIOS" */
}

EMU_EXPORT u8 *emu_bios_buffer(u32 size) {
    if (size < BIOS_MIN || size > BIOS_MAX) { bios_size = 0; return 0; }
    bios = (u8 *)emu_alloc(size);
    bios_size = bios ? size : 0;
    return bios;
}

/* A rejected BIOS leaves the core as if none had been offered. */
EMU_EXPORT s32 emu_load_bios(u32 size) {
    if (!bios || size != bios_size)
        return emu_fail(EMU_ERR_BIOS, "A test-system BIOS is 16 bytes to 64 KiB.");
    if (memcmp(bios, "TBIO", 4) != 0)
        return emu_fail(EMU_ERR_BIOS, "Not a test-system BIOS: it must start with TBIO.");
    m.bios_sum = fnv1a(bios, size);
    return EMU_OK;
}

EMU_EXPORT u8 *emu_rom_buffer(u32 size) {
    rom = (u8 *)emu_alloc(size ? size : 1);
    rom_size = rom ? size : 0;
    return rom;
}

/* A new cartridge's save: a mark to know it by, and no presses yet. */
static void save_ram_init(void) {
    memset(save_ram, 0, SAVE_SIZE);
    memcpy(save_ram, "TSAV", 4);
}

/* Everything back to the start, except which game and BIOS are loaded. */
static void power_on(void) {
    u32 sum = m.rom_sum, bsum = m.bios_sum;
    memset(&m, 0, sizeof m);
    m.rom_sum = sum;
    m.bios_sum = bsum;
    m.box_x = WIDTH / 2 - 8;
    m.box_y = 60;
    m.noise_lfsr = 1;
}

EMU_EXPORT s32 emu_load_rom(u32 size) {
    u32 i, h = 2166136261u;
    if (!rom || size != rom_size)
        return emu_fail(EMU_ERR_ROM, "ROM buffer size mismatch.");
    for (i = 0; i < size; i++) h = (h ^ rom[i]) * 16777619u;
    m.rom_sum = h;
    state_buf = (u8 *)emu_alloc(STATE_MAX);
    if (!state_buf) return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    save_ram_init();
    power_on();
    loaded = 1;
    return EMU_OK;
}

EMU_EXPORT void emu_reset(u32 hard) {
    if (!loaded) return;
    if (hard) {
        power_on();
    } else {
        m.box_x = WIDTH / 2 - 8;
        m.box_y = 60;
    }
}

EMU_EXPORT void emu_set_input(u32 port, u32 buttons) {
    if (port < PORTS) pending_input[port] = buttons & info.buttons;
}

/* --------------------------------------------------------------- video */

/* Drawing: a dot, a filled box, and a number in the small font below. */
static void pixel(s32 x, s32 y, u32 rgb) {
    u8 *p;
    if (x < 0 || y < 0 || x >= WIDTH || y >= HEIGHT) return;
    p = video + (y * WIDTH + x) * 4;
    p[0] = (u8)(rgb >> 16);
    p[1] = (u8)(rgb >> 8);
    p[2] = (u8)rgb;
    p[3] = 255;
}

static void rect(s32 x, s32 y, s32 w, s32 h, u32 rgb) {
    s32 i, j;
    for (j = 0; j < h; j++) for (i = 0; i < w; i++) pixel(x + i, y + j, rgb);
}

/* 3x5 digits, one row per 3 bits. */
static const u16 digit_font[10] = {
    0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF,
};

static void draw_number(s32 x, s32 y, u32 value, u32 digits, u32 rgb) {
    s32 d;
    for (d = (s32)digits - 1; d >= 0; d--) {
        u16 g = digit_font[value % 10];
        s32 row, col;
        for (row = 0; row < 5; row++)
            for (col = 0; col < 3; col++)
                if (g & (1u << (14 - row * 3 - col)))
                    rect(x + d * 8 + col * 2, y + row * 2, 2, 2, rgb);
        value /= 10;
    }
}

/* A controller, with the pressed buttons lit. */
static void draw_pad(s32 x, s32 y, u32 buttons) {
    const u32 on = 0xFFD040, off = 0x404858;
#define B(bit) ((buttons & (bit)) ? on : off)
    rect(x, y, 116, 38, 0x202430);                 /* body */
    rect(x + 4, y - 4, 20, 4, B(EMU_BTN_L));       /* shoulders */
    rect(x + 92, y - 4, 20, 4, B(EMU_BTN_R));
    rect(x + 14, y + 6, 8, 8, B(EMU_BTN_UP));      /* D-pad */
    rect(x + 14, y + 22, 8, 8, B(EMU_BTN_DOWN));
    rect(x + 6, y + 14, 8, 8, B(EMU_BTN_LEFT));
    rect(x + 22, y + 14, 8, 8, B(EMU_BTN_RIGHT));
    rect(x + 44, y + 22, 10, 4, B(EMU_BTN_SELECT));
    rect(x + 60, y + 22, 10, 4, B(EMU_BTN_START));
    rect(x + 92, y + 6, 8, 8, B(EMU_BTN_X));       /* face buttons */
    rect(x + 92, y + 22, 8, 8, B(EMU_BTN_B));
    rect(x + 84, y + 14, 8, 8, B(EMU_BTN_Y));
    rect(x + 100, y + 14, 8, 8, B(EMU_BTN_A));
#undef B
}

/* How often Start was pressed, kept in the save RAM. */
static u32 start_count(void) {
    return (u32)save_ram[4] | ((u32)save_ram[5] << 8) |
           ((u32)save_ram[6] << 16) | ((u32)save_ram[7] << 24);
}

/* Draws the whole picture; everything in it follows from the state. */
static void render(void) {
    s32 x, y;
    u32 shift = m.frame;
    for (y = 0; y < HEIGHT; y++) {
        for (x = 0; x < WIDTH; x++) {
            u32 checker = (((u32)x + shift) >> 4 ^ (u32)y >> 4) & 1;
            u32 r = 24 + (u32)y / 8, g = 28 + checker * 14, b = 60 + (u32)x / 8;
            pixel(x, y, r << 16 | g << 8 | b);
        }
    }
    rect(m.box_x, m.box_y, 16, 16, 0xF0F0F0);
    rect(m.box_x + 4, m.box_y + 4, 8, 8, 0xE04040 ^ (m.rom_sum & 0x3F3F3F));
    draw_number(8, 8, m.frame, 8, 0xFFFFFF);
    draw_number(WIDTH - 8 - 4 * 8, 8, start_count(), 4, 0x80FF80);
    if (m.bios_sum) rect(WIDTH / 2 - 8, 8, 16, 10, 0x40A0FF ^ (m.bios_sum & 0x3F3F3F));
    draw_pad(8, 160, m.input[0]);
    draw_pad(132, 160, m.input[1]);
    draw_number(8, 206, 1, 1, 0xA0A0A0);
    draw_number(132, 206, 2, 1, 0xA0A0A0);
}

/* --------------------------------------------------------------- audio */

/* A frame's sound: a square wave for the tone, and random bits, 8,000 a
 * second from a 15-bit shift register, for the noise. */
static void mix_audio(void) {
    u32 i, tone_hz = 0, tone_inc, noise_inc = (8000u << 16) / RATE;
    u32 in = m.input[0];
    s32 tone_amp = (s32)(2500 * channel_volume[0] / 256);
    s32 noise_amp = (s32)(1800 * channel_volume[1] / 256);
    if (in & EMU_BTN_A) tone_hz = 440;
    else if (in & EMU_BTN_B) tone_hz = 330;
    else if (in & EMU_BTN_X) tone_hz = 554;
    else if (in & EMU_BTN_Y) tone_hz = 659;
    tone_inc = (u32)(((u64)tone_hz << 32) / RATE);
    for (i = 0; i < FRAMES_PER_VIDEO_FRAME; i++) {
        s32 left = 0, right = 0, n;
        if (tone_hz) {
            s32 t = (m.tone_phase & 0x80000000u) ? tone_amp : -tone_amp;
            left += t; right += t;
            m.tone_phase += tone_inc;
        }
        m.noise_phase += noise_inc;
        while (m.noise_phase >= 0x10000) {
            u32 bit = (m.noise_lfsr ^ (m.noise_lfsr >> 1)) & 1;
            m.noise_lfsr = (m.noise_lfsr >> 1) | (bit << 14);
            m.noise_phase -= 0x10000;
        }
        n = (m.noise_lfsr & 1) ? noise_amp : -noise_amp;
        if (in & EMU_BTN_L) left += n;
        if (in & EMU_BTN_R) right += n;
        audio[i * 2] = (s16)left;
        audio[i * 2 + 1] = (s16)right;
    }
    audio_frames = FRAMES_PER_VIDEO_FRAME;
}

/* --------------------------------------------------------------- frame */

EMU_EXPORT void emu_run_frame(void) {
    u32 p, in, pressed;
    if (!loaded) return;
    for (p = 0; p < PORTS; p++) m.input[p] = pending_input[p];
    in = m.input[0];
    pressed = in & ~m.prev_input0;
    if (in & EMU_BTN_LEFT) m.box_x -= 2;
    if (in & EMU_BTN_RIGHT) m.box_x += 2;
    if (in & EMU_BTN_UP) m.box_y -= 2;
    if (in & EMU_BTN_DOWN) m.box_y += 2;
    if (m.box_x < 0) m.box_x = 0;
    if (m.box_x > WIDTH - 16) m.box_x = WIDTH - 16;
    if (m.box_y < 28) m.box_y = 28;
    if (m.box_y > 136) m.box_y = 136;
    if (pressed & EMU_BTN_START) {
        u32 c = start_count() + 1;
        save_ram[4] = (u8)c; save_ram[5] = (u8)(c >> 8);
        save_ram[6] = (u8)(c >> 16); save_ram[7] = (u8)(c >> 24);
    }
    m.prev_input0 = in;
    mix_audio();
    render();
    m.frame++;
}

EMU_EXPORT u8  *emu_video_buffer(void) { return video; }
EMU_EXPORT u32  emu_video_width(void) { return WIDTH; }
EMU_EXPORT u32  emu_video_height(void) { return HEIGHT; }
EMU_EXPORT u32  emu_video_pitch(void) { return WIDTH * 4; }
EMU_EXPORT s16 *emu_audio_buffer(void) { return audio; }
EMU_EXPORT u32  emu_audio_frames(void) { return audio_frames; }

EMU_EXPORT u32 emu_audio_channel_count(void) { return 2; }
EMU_EXPORT const char *emu_audio_channel_name(u32 index) {
    return index == 0 ? "Tone" : index == 1 ? "Noise" : "";
}
EMU_EXPORT void emu_audio_channel_volume(u32 index, u32 volume) {
    if (index < 2) channel_volume[index] = volume > 512 ? 512 : volume;
}

/* ----------------------------------------------------------- save RAM */

EMU_EXPORT u8  *emu_save_ram(void) { return save_ram; }
EMU_EXPORT u32  emu_save_ram_size(void) { return SAVE_SIZE; }

/* -------------------------------------------------------- save states */

EMU_EXPORT u32 emu_state_max_size(void) { return STATE_MAX; }
EMU_EXPORT u8 *emu_state_buffer(void) { return state_buf; }

EMU_EXPORT u32 emu_state_save(void) {
    EmuStateWriter w;
    if (!loaded) { emu_fail(EMU_ERR_NOT_LOADED, "No game loaded."); return 0; }
    emu_state_begin(&w, state_buf, STATE_MAX, info.system_id, STATE_VERSION);
    emu_state_chunk(&w, "MACH", &m, sizeof m);
    emu_state_layout(&w, "MACH");
    emu_state_chunk(&w, "SRAM", save_ram, SAVE_SIZE);
    return emu_state_end(&w);
}

EMU_EXPORT s32 emu_state_load(u32 size) {
    EmuStateReader r;
    const u8 *sram;
    s32 rc;
    Machine next;
    if (!loaded) return emu_fail(EMU_ERR_NOT_LOADED, "No game loaded.");
    if (size > STATE_MAX) return emu_fail(EMU_ERR_STATE, "Save state is too large.");
    rc = emu_state_open(&r, state_buf, size, info.system_id);
    if (rc) return rc;
    rc = emu_state_version(&r, STATE_VERSION_OLDEST, STATE_VERSION);
    if (rc) return rc;
    sram = emu_state_need(&r, "SRAM", SAVE_SIZE);
    if (!sram) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    rc = emu_state_values(&r, "MACH", &next, sizeof next);
    if (rc) return rc;
    if (next.rom_sum != m.rom_sum)
        return emu_fail(EMU_ERR_STATE, "Save state is for a different game.");
    if (next.bios_sum != m.bios_sum)
        return emu_fail(EMU_ERR_STATE, next.bios_sum && m.bios_sum
            ? "Save state was made with a different BIOS."
            : next.bios_sum ? "Save state was made with a BIOS file; none is loaded now."
            : "Save state was made without a BIOS file; one is loaded now.");
    /* Validated: commit. */
    m = next;
    memcpy(save_ram, sram, SAVE_SIZE);
    return EMU_OK;
}
