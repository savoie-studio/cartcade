/*
 * gb_core.c — the Game Boy and Game Boy Color core for MULTI_EMU.
 *
 * Original code. By default a game whose header marks it as Color-capable
 * runs on Color hardware, and every other game on the original monochrome
 * Game Boy; emu_set_model chooses one console for all. Boot ROMs are
 * optional: without one, the machine starts in the state it leaves.
 */
#include "gb.h"
#include "../common/emu_core.h"

#define GB_STATE_VERSION 2 /* raise only when a value's meaning changes (docs/CORE_INTERFACE.md) */
#define GB_STATE_VERSION_OLDEST 2
#define GB_ROM_MAX (8u << 20)           /* the largest MBC5 game */

GB g;
GBModel gm;
const u8 *gb_boot;
u32 gb_boot_size;
const u8 *gb_rom;
const u8 *gb_header;
u32 gb_rom_size, gb_rom_banks;
u16 gb_channel_volume[4] = { 256, 256, 256, 256 };
s16 gb_audio[GB_AUDIO_MAX * 2];
u32 gb_audio_frames;
u8 gb_serial_log[4096];
u32 gb_serial_len;
u32 gb_debug_ld_b_b;
u8 gb_debug_snapshot[6];

/* All machine state is in `g` and `gm`, and a save state is a copy of them.
 * Every other changeable variable in cores/gb is listed here with the reason
 * it isn't machine state (read by tests/gb_state_coverage.py):
 *   gb_rom gb_header gb_rom_size gb_rom_banks rom_buf rom_hash
 *                          the game file and facts derived from it at load
 *   cart_mbc cart_cgb cart_battery cart_rtc cart_multicart cart_ram_bytes
 *                          cartridge type from the header; checked against
 *                          the state on load
 *   loaded save_size state_buf state_new state_max save_scratch message
 *                          adapter bookkeeping and buffers
 *   model boot_files boot_buf boot_label gb_boot gb_boot_size header_ok
 *                          a host setting, the host's boot ROM files, and
 *                          which one the current model uses
 *   pending_input          set by the host before every frame
 *   F drew_window          a line being drawn dot by dot; dropped between frames
 *   sgb                    saved as its own part when it is the console
 *   sgb_framebuffer        drawn from it; sgb_players_buttons: input
 *   sgb_new data           a state being loaded; scratch
 *   gb_audio gb_audio_frames gb_framebuffer
 *                          output, rewritten every frame (the picture is
 *                          blanked when a state is loaded)
 *   gb_channel_volume channel_names
 *                          a host audio setting, and fixed names
 *   quiet owed apu_owed     time not yet counted, always 0 between frames
 *   rom_map                where the ROM banks in use are
 *   tac_write              holds a TAC write only within one M-cycle
 *   oc_left oc_percent     the overclock setting (a host setting) and its
 *                          time left, always 0 between frames
 *   gb_serial_log gb_serial_len gb_debug_ld_b_b gb_debug_snapshot debug_regs
 *                          test-tool output only
 *   gb_mbc6_mem            an MBC6's RAM and flash; saved as its own part
 *   gb_tilt_x gb_tilt_y gb_camera_image
 *                          sensor input the host sets before a frame
 *   gb_clock_held          a host setting, for fast forward
 *   link_on link_until link_base frame_open link_due link_out
 *                          the link cable and the turns two consoles take;
 *                          no states are made while it is in
 * GB_STATE_EXCLUDED: gb_mbc6_mem gb_tilt_x gb_tilt_y gb_camera_image cart_rumble
 *   gb_clock_held
 *   link_on link_until link_base frame_open link_due link_out
 *   gb_rom gb_header gb_rom_size gb_rom_banks rom_buf rom_hash
 *   cart_mbc cart_cgb cart_battery cart_rtc cart_multicart cart_ram_bytes
 *   loaded save_size state_buf state_new state_max save_scratch message pending_input
 *   model boot_files boot_buf boot_label gb_boot gb_boot_size header_ok
 *   gb_audio gb_audio_frames gb_channel_volume channel_names tac_write
 *   oc_left oc_percent quiet owed apu_owed rom_map
 *   gb_serial_log gb_serial_len gb_debug_ld_b_b gb_debug_snapshot debug_regs gb_framebuffer F
 *   drew_window
 *   sgb sgb_framebuffer sgb_players_buttons sgb_new data
 */

static const EmuInfo info = {
    EMU_API_VERSION, sizeof(EmuInfo),
    "gb", "Game Boy / Game Boy Color", "1.0.0", "gb,gbc,cgb",
    SGB_W, SGB_H,                                       /* the Super Game Boy's; others 160 x 144 */
    GB_CLOCK, GB_DOTS_PER_FRAME,        /* 59.73 frames per second */
    1, 1,
    GB_AUDIO_RATE,
    EMU_BTN_UP | EMU_BTN_DOWN | EMU_BTN_LEFT | EMU_BTN_RIGHT |
        EMU_BTN_A | EMU_BTN_B | EMU_BTN_START | EMU_BTN_SELECT,
    4,                                  /* controllers: more than one only on a Super Game Boy */
    EMU_BIOS_OPTIONAL,                  /* boot ROMs */
};

static u8 *rom_buf;
static u32 loaded;
static u32 rom_hash[2];
static u32 save_size;
static u32 pending_input[4];
static u8 *state_buf;
static Sgb *sgb_new;
static GB *state_new;            /* a state being loaded, until it is checked */
static u32 state_max;
static u8 *save_scratch;
static u8 cart_mbc, cart_cgb, cart_battery, cart_rtc, cart_multicart, cart_rumble;
static u32 cart_ram_bytes;

EMU_EXPORT const EmuInfo *emu_info(void) { return &info; }

/* ---- Boot ROMs. The host may offer several, one after another, one kept
 * for each console (HW_*). The common revision of each is named
 * "(Nintendo)", so the host can prefer it. ---- */

#define BOOT_MAX 0x900
static struct {
    u8 have;
    u32 crc;
    u8 data[BOOT_MAX];
} boot_files[3];
static u8 boot_buf[BOOT_MAX];
static const char *boot_label;
static u8 header_ok;             /* a boot ROM would let this cartridge start */
static u32 model;                /* 0: by the game; else HW_* + 1 */

EMU_EXPORT u8 *emu_bios_buffer(u32 size) {
    if (size != 0x100 && size != BOOT_MAX) {
        emu_fail(EMU_ERR_BIOS,
            "A Game Boy boot file is 256 bytes, and a Game Boy Color or Advance one 2,304.");
        return 0;
    }
    return boot_buf;
}

EMU_EXPORT const char *emu_bios_label(void) { return boot_label ? boot_label : ""; }

/* The usual CRC-32, which tells the known boot files apart. */
static u32 crc32(const u8 *p, u32 n) {
    u32 c = 0xFFFFFFFFu, k;
    while (n--) {
        c ^= *p++;
        for (k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

EMU_EXPORT s32 emu_load_bios(u32 size) {
    u32 crc, kind;
    if (loaded) return emu_fail(EMU_ERR_BIOS, "Load boot files before the game.");
    if (size != 0x100 && size != BOOT_MAX)
        return emu_fail(EMU_ERR_BIOS, "This isn't a Game Boy boot file.");
    /* Every one starts by setting the stack pointer, and must end its first
       page by switching itself off. */
    if (boot_buf[0] != 0x31 || boot_buf[0xFE] != 0xE0 || boot_buf[0xFF] != 0x50)
        return emu_fail(EMU_ERR_BIOS, "This isn't a Game Boy boot file.");
    crc = crc32(boot_buf, size);
    switch (crc) {
    case 0xEC8A83B9u: case 0x53D0DD63u: case 0x4C866029u: case 0x3AD83B6Eu:
        return emu_fail(EMU_ERR_BIOS,
            "This is a Super Game Boy boot file, which isn't needed: choose Super Game Boy as the "
            "console and games start at once.");
    case 0x59C8598Eu: kind = HW_DMG; boot_label = "Game Boy boot file (Nintendo)"; break;
    case 0x41884E46u: kind = HW_CGB; boot_label = "Game Boy Color boot file (Nintendo)"; break;
    case 0xFFD6B0F1u:
        kind = HW_AGB;
        boot_label = "Game Boy Advance boot file for Game Boy games (Nintendo)";
        break;
    /* An early Advance one, Gambatte's and SameBoy's. */
    case 0x570337EAu: case 0x3D8765B9u: case 0xE082C15Au:
        kind = HW_AGB; boot_label = "Game Boy Advance boot file for Game Boy games"; break;
    default:
        kind = size == 0x100 ? HW_DMG : HW_CGB;
        boot_label = size == 0x100 ? "Game Boy boot file" : "Game Boy Color boot file";
    }
    memcpy(boot_files[kind].data, boot_buf, size);
    boot_files[kind].have = 1;
    boot_files[kind].crc = crc;
    return EMU_OK;
}

/* Which console to be, from the next load or reset: 0 the one the game was
 * made for, 1 Game Boy, 2 Game Boy Color, 3 Game Boy Advance, 4 Super Game
 * Boy (games only for the Color still get a Color). */
#define MODEL_SGB 4
EMU_EXPORT void emu_set_model(u32 which) { model = which > 4 ? 0 : which; }

/* Real boot ROMs lock up on a cartridge without the Nintendo logo (checked
 * here by its hash) and a right header checksum. Such a game skips it. */
#define LOGO_HASH 0x016BAD3Fu
static u8 header_valid(const u8 *p) {
    u32 i, h = 2166136261u;
    u8 sum = 0;
    for (i = 0x104; i < 0x134; i++) h = (h ^ p[i]) * 16777619u;
    for (i = 0x134; i < 0x14D; i++) sum = (u8)(sum - p[i] - 1);
    return h == LOGO_HASH && sum == p[0x14D];
}

EMU_EXPORT u8 *emu_rom_buffer(u32 size) {
    if (loaded) { emu_fail(EMU_ERR_ROM, "A game is already loaded."); return 0; }
    if (size < 0x150 || size > GB_ROM_MAX) {
        emu_fail(EMU_ERR_ROM, "The file is too small or too large to be a Game Boy game.");
        return 0;
    }
    rom_buf = (u8 *)emu_alloc(size);
    if (!rom_buf) emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    return rom_buf;
}

static int mmm01_type(u8 t) { return t >= 0x0B && t <= 0x0D; }

/* An MMM01's own header is its menu's, in the last 32 KiB; the file starts
 * with the first game's. Two more things are taken care of, as the SameBoy
 * emulator does: some of these menus say MBC3 (Mani 4 in 1), and some files
 * have the menu first, which is put last here. Returns the cartridge's
 * header. */
static const u8 *find_header(u32 size) {
    u8 *last = rom_buf + (size - 0x8000);
    u32 i, k;
    if (size < 0x10000 || size % 0x8000) return rom_buf;
    if (mmm01_type(last[0x147]) && memcmp(last + 0x104, rom_buf + 0x104, 48) == 0) return last;
    if (last[0x147] == 0x11 && header_valid(last) && header_valid(rom_buf)) return last;
    if (!mmm01_type(rom_buf[0x147])) return rom_buf;
    for (i = 0; i + 0x8000 < size; i += 0x8000)
        for (k = 0; k < 0x8000; k++) {
            u8 b = rom_buf[i + k];
            rom_buf[i + k] = rom_buf[i + 0x8000 + k];
            rom_buf[i + 0x8000 + k] = b;
        }
    return last;
}

/* Cartridge type byte ($0147) -> chip, battery, clock. Returns 0 if
 * unsupported. */
static int parse_type(u8 t) {
    cart_battery = 0; cart_rtc = 0;
    cart_rumble = t >= 0x1C && t <= 0x1E;
    switch (t) {
    case 0x00: cart_mbc = MBC_NONE; return 1;
    case 0x08: cart_mbc = MBC_NONE; return 1;
    case 0x09: cart_mbc = MBC_NONE; cart_battery = 1; return 1;
    case 0x01: case 0x02: cart_mbc = MBC_1; return 1;
    case 0x03: cart_mbc = MBC_1; cart_battery = 1; return 1;
    case 0x05: cart_mbc = MBC_2; return 1;
    case 0x06: cart_mbc = MBC_2; cart_battery = 1; return 1;
    case 0x0F: case 0x10:
        cart_mbc = MBC_3;
        cart_battery = 1;
        cart_rtc = 1;
        return 1;
    case 0x11: case 0x12: cart_mbc = MBC_3; return 1;
    case 0x13: cart_mbc = MBC_3; cart_battery = 1; return 1;
    case 0x19: case 0x1A: case 0x1C: case 0x1D: cart_mbc = MBC_5; return 1;
    case 0x1B: case 0x1E: cart_mbc = MBC_5; cart_battery = 1; return 1;
    case 0xFF: cart_mbc = MBC_HUC1; cart_battery = 1; return 1;
    case 0x0B: case 0x0C: cart_mbc = MBC_MMM01; return 1;
    case 0x0D: cart_mbc = MBC_MMM01; cart_battery = 1; return 1;
    case 0x20: cart_mbc = MBC_6; cart_battery = 1; return 1;
    case 0x22: cart_mbc = MBC_7; cart_battery = 1; return 1;
    case 0xFC: cart_mbc = MBC_CAMERA; cart_battery = 1; return 1;
    case 0xFD: cart_mbc = MBC_TAMA5; cart_battery = 1; return 1;
    case 0xFE: cart_mbc = MBC_HUC3; cart_battery = 1; return 1;
    default: return 0;
    }
}

/* Names the chip that isn't supported. */
static char message[96];
static s32 unsupported_type(u8 t) {
    u32 n = 0;
    const char *a = "This game's cartridge chip (";
    const char *b = ") isn't supported.";
    static const char hex[] = "0123456789ABCDEF";
    while (*a) message[n++] = *a++;
    message[n++] = 't';
    message[n++] = 'y';
    message[n++] = 'p';
    message[n++] = 'e';
    message[n++] = ' ';
    message[n++] = '$'; message[n++] = hex[t >> 4]; message[n++] = hex[t & 15];
    while (*b) message[n++] = *b++;
    message[n] = 0;
    return emu_fail(EMU_ERR_ROM, message);
}

/* Which console it is, its boot ROM if there is one, and everything as at
 * power-on. */
static void power_on(void) {
    u32 file;
    memset(&g, 0, sizeof g);
    memset(&gm, 0, sizeof gm);
    gm.sgb = model == MODEL_SGB && gb_header[0x143] != 0xC0;
    gm.hw = gm.sgb ? HW_DMG
        : model && model != MODEL_SGB ? (u8)(model - 1)
        : cart_cgb ? HW_CGB
        : HW_DMG;
    sgb_reset();
    /* A Color boot ROM can stand in for the Advance's: B is all that
     * differs. */
    file = gm.hw == HW_AGB && !boot_files[HW_AGB].have ? HW_CGB : gm.hw;
    if (boot_files[file].have && header_ok && !gm.sgb) {
        gm.boot = 1;
        gm.boot_add_b = file != gm.hw;
        gm.boot_crc = boot_files[file].crc;
        gb_boot = boot_files[file].data;
        gb_boot_size = file == HW_DMG ? 0x100 : BOOT_MAX;
    }
    g.cgb = gm.hw && (cart_cgb || gm.boot);
    g.mbc = cart_mbc;
    g.mbc1_multicart = cart_multicart;
    g.has_battery = cart_battery;
    g.has_rtc = cart_rtc;
    g.has_rumble = cart_rumble;
    g.cart_ram_size = cart_ram_bytes;
    cart_reset();
    gb_reset_io();
    ppu_reset();
    apu_reset(!gm.boot);
    cpu_reset();
    ppu_blank_frame();
}

/* Reads the cartridge's header: chip, sizes, battery and which console. */
EMU_EXPORT s32 emu_load_rom(u32 size) {
    u8 type, rom_code, ram_code;
    u32 i, declared;
    u64 h = 1469598103934665603ull;
    if (loaded) return emu_fail(EMU_ERR_ROM, "A game is already loaded.");
    if (!rom_buf || size < 0x150)
        return emu_fail(EMU_ERR_ROM, "The file is too small to be a Game Boy game.");
    gb_header = find_header(size);
    type = gb_header[0x147];
    rom_code = gb_header[0x148];
    ram_code = gb_header[0x149];
    if (!parse_type(type)) return unsupported_type(type);
    if (gb_header != rom_buf) cart_mbc = MBC_MMM01;      /* also when its menu says MBC3 */
    if (rom_code > 8)
        return emu_fail(EMU_ERR_ROM, "This isn't a Game Boy game (its ROM size byte is invalid).");
    declared = 0x8000u << rom_code;
    if (size < 0x4000) return emu_fail(EMU_ERR_ROM, "The game file is incomplete.");
    gb_rom = rom_buf;
    gb_rom_size = size;
    /* Bank count: what the header declares, or the file's own size if larger,
       rounded up to a power of two so bank numbers wrap like the hardware's. */
    {
        u32 bytes = declared > size ? declared : size, banks = 2;
        while (banks * 0x4000u < bytes) banks <<= 1;
        gb_rom_banks = banks;
    }
    if (cart_mbc == MBC_2) cart_ram_bytes = 512;
    else if (cart_mbc == MBC_7) cart_ram_bytes = 256;       /* the EEPROM */
    else if (cart_mbc == MBC_TAMA5) cart_ram_bytes = 32;
    else if (cart_mbc == MBC_6) cart_ram_bytes = MBC6_RAM;
    else if (cart_mbc == MBC_CAMERA) cart_ram_bytes = 0x20000;
    else {
        static const u32 ram_sizes[6] = { 0, 0x800, 0x2000, 0x8000, 0x20000, 0x10000 };
        if (ram_code > 5) return emu_fail(EMU_ERR_ROM, "This game's RAM size byte is invalid.");
        cart_ram_bytes = ram_sizes[ram_code];
        if (cart_mbc == MBC_NONE && cart_ram_bytes > 0x2000) cart_ram_bytes = 0x2000;
    }
    cart_cgb = (gb_header[0x143] & 0x80) != 0;
    header_ok = header_valid(gb_header);
    /* MBC1 multicart (8 Mbit compilations): a second game header, with the
       Nintendo logo, at the start of bank $10. */
    cart_multicart = 0;
    if (cart_mbc == MBC_1 && size == 0x100000
        && memcmp(rom_buf + 0x40104, rom_buf + 0x104, 48) == 0)
        cart_multicart = 1;
    for (i = 0; i < size; i++) h = (h ^ rom_buf[i]) * 1099511628211ull;
    rom_hash[0] = (u32)h;
    rom_hash[1] = (u32)(h >> 32);
    save_size = !cart_battery ? 0
        : cart_ram_bytes
            + (cart_rtc || cart_mbc == MBC_HUC3 || cart_mbc == MBC_TAMA5 ? GB_RTC_BYTES : 0);
    if (cart_mbc == MBC_6) {
        save_size = MBC6_BYTES;
        gb_mbc6_mem = (u8 *)emu_alloc(MBC6_BYTES);
        if (!gb_mbc6_mem) return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    }
    state_max = emu_state_size_for((u32)sizeof(GB) + (u32)sizeof gm + (u32)sizeof rom_hash
                        + (u32)sizeof sgb + (gb_mbc6_mem ? MBC6_BYTES : 0),
                    5)
        + emu_layout_room();
    state_buf = (u8 *)emu_alloc(state_max);
    state_new = (GB *)emu_alloc(sizeof(GB));
    sgb_new = (Sgb *)emu_alloc(sizeof(Sgb));
    save_scratch = (u8 *)emu_alloc(GB_CART_RAM_MAX + GB_RTC_BYTES);
    if (!state_buf || !state_new || !sgb_new || !save_scratch)
        return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    power_on();
    loaded = 1;
    return EMU_OK;
}

/* The Game Boy has no reset button, so both kinds of reset are a power cycle.
 * Cartridge RAM and the clock survive, as they do on a real cartridge. */
EMU_EXPORT void emu_reset(u32 hard) {
    (void)hard;
    if (!loaded) return;
    memcpy(save_scratch, g.cart_ram, sizeof g.cart_ram);
    power_on();
    memcpy(g.cart_ram, save_scratch, sizeof g.cart_ram);
    if (g.mbc >= MBC_7) chip_reset();
}

EMU_EXPORT void emu_set_input(u32 port, u32 buttons) {
    /* 1 to 3: the Super Game Boy's other controllers */
    if (port < 4) pending_input[port] = buttons;
}

/* Virtual pad -> joypad bits: A, B, Select, Start, Right, Left, Up, Down.
 * Opposite directions together are dropped, as a real D-pad can't do it. */
static u8 gb_buttons(u32 b) {
    u8 out = 0;
    if ((b & (EMU_BTN_UP | EMU_BTN_DOWN)) == (EMU_BTN_UP | EMU_BTN_DOWN))
        b &= ~(EMU_BTN_UP | EMU_BTN_DOWN);
    if ((b & (EMU_BTN_LEFT | EMU_BTN_RIGHT)) == (EMU_BTN_LEFT | EMU_BTN_RIGHT))
        b &= ~(EMU_BTN_LEFT | EMU_BTN_RIGHT);
    if (b & EMU_BTN_A) out |= 0x01;
    if (b & EMU_BTN_B) out |= 0x02;
    if (b & EMU_BTN_SELECT) out |= 0x04;
    if (b & EMU_BTN_START) out |= 0x08;
    if (b & EMU_BTN_RIGHT) out |= 0x10;
    if (b & EMU_BTN_LEFT) out |= 0x20;
    if (b & EMU_BTN_UP) out |= 0x40;
    if (b & EMU_BTN_DOWN) out |= 0x80;
    return out;
}

/* Sets out on a frame: the buttons, and what counts from its start. */
void gb_frame_begin(void) {
    u32 i;
    for (i = 0; i < 4; i++) sgb_players_buttons[i] = gb_buttons(pending_input[i]);
    gb_set_buttons(gb_buttons(pending_input[0]));
    gb_audio_frames = 0;
    g.frame_done = 0;
    g.frame_dots = 0;
    g.rumble_dots = 0;
    ppu_frame_begin();
    rom_map_clear();                    /* a state may have been loaded */
}

/* One frame ends when V-Blank starts. With the screen off there is no
 * V-Blank, so a frame is then a fixed 70,224 dots. */
u32 gb_frame_over(void) {
    if (g.frame_done) return 1;
    if (!(g.lcdc & 0x80) && g.frame_dots >= GB_DOTS_PER_FRAME) return 1;
    return g.frame_dots >= 2 * GB_DOTS_PER_FRAME;
}

/* Finishes the frame's sound and picture. */
void gb_frame_end(void) {
    time_settle();
    apu_sync();
    if (gm.sgb) sgb_frame_end();
}

EMU_EXPORT void emu_run_frame(void) {
    if (!loaded) return;
    gb_frame_begin();
    do cpu_step(); while (!gb_frame_over());
    gb_frame_end();
}

EMU_EXPORT u8  *emu_video_buffer(void) { return gm.sgb ? sgb_framebuffer : gb_framebuffer; }
EMU_EXPORT u32  emu_video_width(void) { return gm.sgb && sgb.border ? SGB_W : GB_W; }
EMU_EXPORT u32  emu_video_height(void) { return gm.sgb && sgb.border ? SGB_H : GB_H; }
EMU_EXPORT u32  emu_video_pitch(void) { return emu_video_width() * 4; }
EMU_EXPORT s16 *emu_audio_buffer(void) { return gb_audio; }
EMU_EXPORT u32  emu_audio_frames(void) { return gb_audio_frames; }

/* Overclock, a host setting like the channel volumes (not machine state):
 * percent of the console's CPU time each frame, 100 to 400. The extra
 * comes as line 0 begins, with the rest of the console paused (gb_bus.c),
 * so busy scenes slow down less. Games that time themselves by the CPU can
 * behave differently. */
EMU_EXPORT void emu_set_overclock(u32 percent) {
    oc_percent = percent < 100 ? 100 : percent > 400 ? 400 : percent;
}

static const char *const channel_names[4] = { "Pulse 1", "Pulse 2", "Wave", "Noise" };
EMU_EXPORT u32 emu_audio_channel_count(void) { return 4; }
EMU_EXPORT const char *emu_audio_channel_name(u32 index) {
    return index < 4 ? channel_names[index] : "";
}
EMU_EXPORT void emu_audio_channel_volume(u32 index, u32 volume) {
    if (index < 4) gb_channel_volume[index] = (u16)(volume > 512 ? 512 : volume);
}

EMU_EXPORT u8 *emu_save_ram(void) {
    return !save_size ? 0 : gb_mbc6_mem ? gb_mbc6_mem : g.cart_ram;
}
EMU_EXPORT u32  emu_save_ram_size(void) { return save_size; }

/* ---- Cartridges with sensors, a motor or a camera ---- */

/* What this cartridge has: 1 tilt sensor, 4 motor, 8 camera (2, a gyro
 * sensor, is only on the Game Boy Advance). */
EMU_EXPORT u32 emu_cart_extras(void) {
    return !loaded
        ? 0
        : (g.mbc == MBC_7 ? 1u : 0) | (g.has_rumble ? 4u : 0) | (g.mbc == MBC_CAMERA ? 8u : 0);
}
/* How the console is held, for the next frame: 1024 is one g. Positive x:
 * the left side is down; positive y: the top is down. `spin` is for gyros. */
EMU_EXPORT void emu_set_tilt(s32 x, s32 y, s32 spin) {
    (void)spin;
    gb_tilt_x = x;
    gb_tilt_y = y;
}
/* How much the motor ran in the last frame, 0 to 255. */
EMU_EXPORT u32 emu_rumble(void) {
    return g.rumble_dots >= GB_DOTS_PER_FRAME ? 255 : g.rumble_dots * 255 / GB_DOTS_PER_FRAME;
}
/* What the camera sees: 128 x 112 bytes, 0 black to 255 white. */
EMU_EXPORT u8 *emu_camera_buffer(void) { return gb_camera_image; }

/* Moves the cartridge's clock on by the time the game wasn't running, which
 * only the host knows. Returns 1 if the cartridge has a clock. */
EMU_EXPORT u32 emu_advance_clock(u32 seconds) { return loaded ? gb_advance_clock(seconds) : 0; }

/* On, the cartridge's clock stands still, for fast forward: the host moves it
 * on by real time with emu_advance_clock instead. */
EMU_EXPORT void emu_hold_clock(u32 on) { gb_clock_held = on != 0; }

/* ---- Save states: the whole machine is the GB struct ---- */

EMU_EXPORT u32 emu_state_max_size(void) { return state_max; }
EMU_EXPORT u8 *emu_state_buffer(void) { return state_buf; }

EMU_EXPORT u32 emu_state_save(void) {
    EmuStateWriter w;
    if (!loaded) { emu_fail(EMU_ERR_NOT_LOADED, "No game loaded."); return 0; }
    emu_state_begin(&w, state_buf, state_max, info.system_id, GB_STATE_VERSION);
    emu_state_chunk(&w, "ROMH", rom_hash, sizeof rom_hash);
    emu_state_chunk(&w, "GB  ", &g, sizeof g);
    emu_state_layout(&w, "GB  ");
    emu_state_chunk(&w, "MODL", &gm, sizeof gm);
    emu_state_layout(&w, "MODL");
    if (gm.sgb) {
        emu_state_chunk(&w, "SGBS", &sgb, sizeof sgb);
        emu_state_layout(&w, "SGBS");
    }
    if (gb_mbc6_mem) emu_state_chunk(&w, "MBC6", gb_mbc6_mem, MBC6_BYTES);
    return emu_state_end(&w);
}

/* Everything is checked before anything changes. */
EMU_EXPORT s32 emu_state_load(u32 size) {
    EmuStateReader r;
    const u8 *hash, *mbc6 = 0;
    const GB *s = state_new;
    GBModel m;
    s32 rc;
    if (!loaded) return emu_fail(EMU_ERR_NOT_LOADED, "No game loaded.");
    if (size > state_max) return emu_fail(EMU_ERR_STATE, "Save state is too large.");
    rc = emu_state_open(&r, state_buf, size, info.system_id);
    if (rc) return rc;
    rc = emu_state_version(&r, GB_STATE_VERSION_OLDEST, GB_STATE_VERSION);
    if (rc) return rc;
    hash = emu_state_need(&r, "ROMH", sizeof rom_hash);
    if (!hash) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (memcmp(hash, rom_hash, sizeof rom_hash) != 0)
        return emu_fail(EMU_ERR_STATE, "Save state is for a different game.");
    rc = emu_state_values(&r, "GB  ", state_new, sizeof g);
    if (rc) return rc;
    /* The console it ran on. States from before there was a choice don't say:
       they ran on the one the game was made for, with no boot ROM. */
    memset(&m, 0, sizeof m);
    m.hw = cart_cgb ? HW_CGB : HW_DMG;
    if (emu_state_find(&r, "MODL", 0)) {
        rc = emu_state_values(&r, "MODL", &m, sizeof m);
        if (rc) return rc;
    }
    if (m.sgb != gm.sgb)
        return emu_fail(EMU_ERR_STATE,
            m.sgb ? "Save state was made with this game running on a Super Game Boy. Choose that "
                    "console to load it."
                  : "Save state was made with this game running on another console than the Super "
                    "Game Boy.");
    if (m.sgb) {
        rc = emu_state_values(&r, "SGBS", sgb_new, sizeof sgb);
        if (rc) return rc;
        if (!sgb_state_ok(sgb_new)) return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    }
    if (gb_mbc6_mem && !(mbc6 = emu_state_need(&r, "MBC6", MBC6_BYTES)))
        return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (m.hw != gm.hw)
        return emu_fail(EMU_ERR_STATE,
            m.hw == HW_DMG ? "Save state was made with this game running on a Game Boy. Choose "
                             "that console to load it."
                : m.hw == HW_CGB ? "Save state was made with this game running on a Game Boy "
                                   "Color. Choose that console to load it."
                                 : "Save state was made with this game running on a Game Boy "
                                   "Advance. Choose that console to load it.");
    /* Only a state made during startup depends on the boot file. */
    if (m.boot > 1
        || (m.boot
            && (!gb_boot
                || m.boot_crc
                    != boot_files[gb_boot == boot_files[HW_CGB].data ? HW_CGB : gm.hw].crc)))
        return emu_fail(
            EMU_ERR_STATE, "Save state was made during startup with a different boot file.");
    /* Values used as array indexes or sizes must be in range. */
    if (s->cgb != (m.hw && (cart_cgb || m.boot)) || s->mbc != cart_mbc
        || s->cart_ram_size != cart_ram_bytes || s->wram_bank > 7 || s->vram_bank > 1 || s->mode > 3
        || s->ly > 153 || s->dot > 456 || s->mode3_end > 456 || s->dma_index > 0xA0
        || s->apu.fs_step > 7 || s->apu.sq[0].duty > 3 || s->apu.sq[1].duty > 3 || s->apu.w_pos > 31
        || s->apu.w_vol_code > 3 || (s->chip_on > 15 && s->mbc == MBC_TAMA5) || s->ee_addr > 127
        || s->ee_step > 3 || s->mbc6.last >= MBC6_FLASH || s->apu.n_divisor > 7)
        return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    memcpy(&g, state_new, sizeof g);
    gm = m;
    if (mbc6) memcpy(gb_mbc6_mem, mbc6, MBC6_BYTES);
    if (gm.sgb) { memcpy(&sgb, sgb_new, sizeof sgb); sgb_state_loaded(); sgb_draw(); }
    ppu_blank_frame();   /* the picture isn't in the state; the next frame redraws it */
    return EMU_OK;
}

/* ---- Test tools only (tests/gb_test_roms.mjs) ---- */

/* Bytes the game sent through the link port with its own clock. Test ROMs
 * print their results this way. */
EMU_EXPORT u8 *gb_debug_serial(void) { return gb_serial_log; }
EMU_EXPORT u32 gb_debug_serial_len(void) { return gb_serial_len; }

/* CPU registers A F B C D E H L, SP and PC (little-endian), then the
 * picture processor's line, mode and dot (little-endian). */
static u8 debug_regs[16];
EMU_EXPORT u8 *gb_debug_regs(void) {
    time_settle();
    debug_regs[0] = g.a;
    debug_regs[1] = g.f;
    debug_regs[2] = g.b;
    debug_regs[3] = g.c;
    debug_regs[4] = g.d;
    debug_regs[5] = g.e;
    debug_regs[6] = g.h;
    debug_regs[7] = g.l;
    debug_regs[8] = (u8)g.sp; debug_regs[9] = (u8)(g.sp >> 8);
    debug_regs[10] = (u8)g.pc; debug_regs[11] = (u8)(g.pc >> 8);
    debug_regs[12] = g.ly; debug_regs[13] = g.mode;
    debug_regs[14] = (u8)g.dot; debug_regs[15] = (u8)(g.dot >> 8);
    return debug_regs;
}

/* 1 if the CPU ran an illegal opcode and locked up (game testing). */
EMU_EXPORT u32 gb_debug_cpu_locked(void) { return g.stopped == 2; }

/* Reads memory without side effects: ROM, VRAM (current bank, raw), cartridge
 * RAM, WRAM, OAM (raw), the LCD registers and HRAM. Other I/O reads 0. */
EMU_EXPORT u32 gb_debug_peek(u32 addr) {
    addr &= 0xFFFF;
    time_settle();
    if (addr >= 0x8000 && addr < 0xA000)
        return g.vram[(u32)g.vram_bank * 0x2000u + (addr & 0x1FFF)];
    if (addr >= 0xFE00 && addr < 0xFEA0) return g.oam[addr - 0xFE00];
    if (addr >= 0xFF40 && addr <= 0xFF4B) return bus_read((u16)addr);
    if (addr == 0xFFFF) return g.ie;
    if (addr < 0x8000 || (addr >= 0xC000 && addr < 0xFE00) || (addr >= 0xFF80 && addr < 0xFFFF))
        return bus_read((u16)addr);
    if (addr >= 0xA000 && addr < 0xC000) return bus_read((u16)addr);
    return 0;
}

/* Runs instructions until PC equals pc (or max_steps pass); returns 1 if
 * reached. */
EMU_EXPORT u32 gb_debug_step_to(u32 pc, u32 max_steps) {
    while (max_steps--) {
        if (g.pc == pc && !g.halted) return 1;
        cpu_step();
    }
    return 0;
}

/* How many times LD B,B (the "test finished" signal) has run. */
EMU_EXPORT u32 gb_debug_finished(void) { return gb_debug_ld_b_b; }
/* B C D E H L at that moment. */
EMU_EXPORT u8 *gb_debug_finish_regs(void) { return gb_debug_snapshot; }

/* ---- Cheats (see emu_common.h). Banks: work RAM 1-7 at $D000, cartridge
 * RAM at $A000; the bank goes in bits 16 up. ---- */

/* Block i of the RAM a cheat can be in: its address and size. */
static u32 ram_block(u32 i, u32 *size) {
    u32 banks = g.cgb ? 8 : 2, cart = (g.cart_ram_size + 0x1FFF) / 0x2000;
    *size = 0x1000;
    if (i == 0) return 0xC000;
    if (i < banks) return (g.cgb ? i << 16 : 0) | 0xD000;
    i -= banks;
    if (i == 0) { *size = sizeof g.hram; return 0xFF80; }
    i--;
    if (i >= cart) { *size = 0; return 0; }
    *size = g.cart_ram_size - i * 0x2000 < 0x2000 ? g.cart_ram_size - i * 0x2000 : 0x2000;
    return i << 16 | 0xA000;
}

EMU_EXPORT u32 emu_ram_count(void) {
    return loaded ? (g.cgb ? 8u : 2u) + 1 + (g.cart_ram_size + 0x1FFF) / 0x2000 : 0;
}
EMU_EXPORT u32 emu_ram_address(u32 i) { u32 size; return ram_block(i, &size); }
EMU_EXPORT u32 emu_ram_size(u32 i) {
    u32 size;
    ram_block(i, &size);
    return size;
}

EMU_EXPORT u8 *emu_ram_find(u32 address) {
    u32 a = address & 0xFFFF, bank = address >> 16;
    if (!loaded) return 0;
    if (a >= 0xFF80 && a < 0xFFFF) return &g.hram[a - 0xFF80];
    if (a >= 0xE000 && a < 0xFE00) a -= 0x2000;
    if (a >= 0xC000 && a < 0xD000) return &g.wram[a - 0xC000];
    if (a >= 0xD000 && a < 0xE000) {
        if (!bank) bank = g.cgb && g.wram_bank ? g.wram_bank : 1;
        if (!g.cgb || bank > 7) bank = 1;
        return &g.wram[bank * 0x1000 + (a - 0xD000)];
    }
    if (a >= 0xA000 && a < 0xC000 && g.cart_ram_size)
        return (gb_mbc6_mem ? gb_mbc6_mem : g.cart_ram)
            + ((bank * 0x2000 + (a - 0xA000)) % g.cart_ram_size);
    return 0;
}

/* A Game Genie sees only the address, not the bank, so every bank whose
 * byte there matches is changed. On an MMM01 any even bank can start a game. */
EMU_EXPORT u32 emu_rom_patch(u32 address, u32 value, s32 compare) {
    u32 bank, hits = 0, off = address & 0x3FFF;
    if (!loaded || address >= 0x8000) return 0;
    for (bank = address < 0x4000 ? 0 : 1;
        bank < (address >= 0x4000 || (g.mbc == MBC_MMM01 && compare >= 0) ? gb_rom_banks : 1);
        bank += address < 0x4000 ? 2 : 1) {
        u32 i = bank * 0x4000 + off;
        if (i < gb_rom_size && (compare < 0 || gb_rom[i] == (u32)compare))
            hits += emu_patch_byte(rom_buf + i, value);
    }
    return hits;
}
