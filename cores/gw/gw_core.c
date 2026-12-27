/*
 * gw_core.c — the Game & Watch core for MULTI_EMU: which game has which chip
 * and buttons, and the interface every core has.
 *
 * A game file here is the chip's program, followed by its tune memory where
 * it has one. The picture comes on its own (gw_picture.c), as it is a choice
 * of the host's and not part of the machine.
 */
#include "gw.h"

#define GW_STATE_VERSION 1 /* raise only when a value's meaning changes (docs/CORE_INTERFACE.md) */
#define GW_STATE_VERSION_OLDEST 1

GW gw;
u8 gw_program[4096], gw_melody[256];
u32 gw_chip;

/* All machine state is in `gw`, and a save state is a copy of it. Every
 * other changeable variable in cores/gw is listed here with the reason it
 * isn't machine state (read by tests/gw_state_coverage.py):
 *   gw_program gw_melody gw_chip rom_buf rom_size rom_hash game
 *                          the game file and facts derived from it at load
 *   gw_width gw_height gw_screen pic block block_room block_size drawn dirty
 *   everything taken       the picture, which follows from the segments' levels
 *   samples sample_count   output, rewritten every frame
 *   volume                 a host setting
 *   loaded state_buf state_new state_max buttons
 *                          adapter bookkeeping, buffers, and input the host
 *                          sets before every frame
 * GW_STATE_EXCLUDED: gw_program gw_melody gw_chip rom_buf rom_size rom_hash
 *   game gw_width gw_height gw_screen pic block block_room block_size drawn
 *   dirty everything taken samples sample_count volume loaded state_buf
 *   state_new state_max buttons
 */

/* ---------------------------------------------------------- the games */

/* How each unit is wired. `k` has the four buttons on each line the chip
 * can ask, the lines apart by spaces; ba and b are two pins of their own.
 * A letter is a button:
 *   T A B M  Time, Game A, Game B, Alarm
 *   U D L R  a direction         J  the action button
 *   l r      the left and right button of a game with one for each thumb
 *   u d ^ v  up and down for the left hand and for the right
 *   1 2 3 4 5  up, down, left, right and action for player 2
 *   .        nothing             +  (a pin) always on, as when not connected
 * Pins marked low are off while the button is down. */
typedef struct {
    u32 crc;                            /* of the program */
    u8 chip;
    char ba, b;
    u8 low, fixed, second_speaker;      /* fixed: its one line is always asked */
    const char *k;
} Game;
static const Game games[] = {
    { 0xAC94E6E4, SM5A, 'r', 'l', 1, 1, 0, "TBA." },               /* Ball */
    { 0xCC7A99E4, SM5A, '+', '+', 0, 0, 0, ".... u^dv TBA." },     /* Flagman */
    { 0xF8493177, SM5A, 'r', 'l', 1, 1, 0, "TBA." },               /* Vermin */
    { 0x154EF27D, SM5A, 'r', 'l', 1, 1, 0, "TBA." },               /* Fire (Silver) */
    { 0xF6ED6F62, SM5A, '+', '+', 0, 0, 0, ".... v^du TBA." },     /* Judge */
    { 0x1B28A834, SM5A, '+', '+', 0, 0, 0, ".... v^du TBA." },     /* Judge, older */
    { 0xAE52C425, SM5A, '+', '+', 0, 0, 0, ".... v^du TBAM" },     /* Manhole (Gold) */
    { 0x6D251E2E, SM5A, 'r', 'l', 1, 0, 0, ".... .... TBAM" },     /* Helmet */
    { 0x30C8BC90, SM5A, 'r', 'l', 1, 0, 0, ".... .... TBAM" },     /* Helmet, older */
    { 0x9677681D, SM5A, '+', '+', 0, 0, 0, ".... v^du TBAM" },     /* Lion */
    { 0x392B545E, SM5A, 'r', 'l', 0, 0, 0, ".... .... TBAM" },     /* Parachute */
    { 0xBD27781D, SM5A, 'r', 'l', 0, 0, 0, ".... .... TBAM" },     /* Octopus */
    { 0x49987769, SM5A, 'r', 'l', 0, 0, 0, ".... .... TBAM" },     /* Popeye (Wide Screen) */
    { 0x2806AB39, SM5A, '+', '+', 0, 0, 0, ".... ..rl TBAM" },     /* Chef */
    { 0xCB820C32, SM5A, '+', '+', 0, 0, 0, ".... v^du TBAM" },     /* Mickey Mouse, Egg */
    { 0xF4C53EF0, SM5A, 'r', 'l', 0, 0, 0, ".... .... TBAM" },     /* Fire (Wide Screen) */
    { 0x284E7224, SM510, '+', '+', 0, 0, 0, "r..l TBAM" },         /* Turtle Bridge */
    { 0x5F6E8042, SM510, '+', '+', 0, 0, 0, "v^ud TBAM" },         /* Fire Attack */
    { 0xBA1D9504, SM510, '+', '+', 0, 0, 0, "DU.J TBAM" },         /* Snoopy Tennis */
    { 0x31C288C9, SM510, '+', '+', 0, 0, 0, "r..l TBAM" },         /* Oil Panic */
    { 0x5180CBF8, SM510, '+', '+', 0, 0, 0, "...J RULD TBAM" },    /* Donkey Kong */
    { 0xE21FC0F5, SM510, '+', '+', 0, 0, 1, "RULD TBAM" },         /* Mickey & Donald */
    { 0x4DF12B4D, SM510, '+', '+', 0, 0, 0, "...J RULD TBAM" },    /* Green House */
    { 0x46AED0AE, SM510, '+', '+', 0, 0, 0, "...J RULD TBAM" },    /* Donkey Kong II */
    { 0x385E59DA, SM510, '+', '+', 0, 0, 0, "v^ud TBAM" },         /* Mario Bros. */
    { 0x51A2C5C4, SM510, '+', '+', 0, 0, 0, ".TJ. .BAM RULD" },    /* Rain Shower */
    { 0x1F88F6A2, SM510, '+', '+', 0, 0, 0, "lr.. TBAM" },         /* Life Boat */
    { 0x8DCFB5D1, SM510, '+', '+', 0, 0, 0, "...J RULD TBAM" },    /* Donkey Kong Jr. (Wide) */
    { 0xC1128DEA, SM510, '+', '+', 0, 0, 0, "JRL. TBAM" },         /* Cement Factory (Wide) */
    { 0xEC03ACF7, SM510, '+', '+', 0, 0, 0, "v^ud TBAM" },         /* Manhole (Wide) */
    { 0x53CDE918, SM510, '+', '+', 0, 0, 0, "lr.. TABM" },         /* Tropical Fish */
    { 0xAE0D28E7, SM510, '+', '+', 0, 0, 0, "LRJ. TBAM" },         /* Spitball Sparky */
    { 0x65E97963, SM510, '+', '+', 0, 0, 0, "RULD TBAM" },         /* Crab Grab */
    { 0x79CD509C, SM510, '+', '+', 0, 0, 0, "DRUL TABM" },         /* Squish */
    { 0xD29DAB34, SM511, '+', '+', 0, 0, 0, ".rl. TBAM" },         /* Pinball */
    { 0x8E74F633, SM512, '+', '+', 0, 0, 0, "udv^ TBAM" },         /* Black Jack */
    { 0xF3AC66EA, SM512, '+', '+', 0, 0, 0, "LURD TBAM" },         /* Bomb Sweeper */
    { 0x231D358D, SM511, '+', '+', 0, 0, 0, "lr.. TBAM" },         /* Safe Buster */
    { 0x2448A3BF, SM512, '+', '+', 0, 0, 0, "LURD J... TBAM" },    /* Gold Cliff */
    { 0xB96AA64E, SM512, '+', '+', 0, 0, 0, "LURD J... TBAM" },    /* Zelda */
    { 0xB2AE4596, SM511, '+', '+', 0, 0, 0, "JRL. TBAM" },         /* Cement Factory (Table Top) */
    { 0x893BD7E3, SM511, '+', '+', 0, 0, 0, "JRL. TBAM" },         /* Snoopy (Panorama) */
    { 0xF9A2F181, SM511, '+', '+', 0, 0, 0, "JRL. TBAM" },         /* Popeye (Panorama) */
    { 0xA2CD5A91, SM511, '+', '+', 0, 0, 0, "...J RULD TBAM" },    /* Donkey Kong Jr. (Panorama) */
    { 0x11D18A48, SM511, '+', '+', 0, 0, 0, "JRL. TBAM" },         /* Mario's Bombs Away */
    { 0x39DD864A, SM511, '+', '+', 0, 0, 0, ".rl. TBAM" },         /* Mickey (Panorama), Circus */
    { 0x2ADCBD6D, SM511, '+', '+', 0, 0, 0, "TAM. URDL J..." },    /* Climber */
    { 0x4C8D07ED, SM511, '+', '+', 0, 0, 0, "TAM. URDL J..." },    /* Balloon Fight */
    { 0x0DFF3B12, SM511, '+', '+', 0, 0, 0, "TAM. URDL J..." },    /* Super Mario Bros. */
    { 0xF7118BB4, SM511, '+', '+', 0, 0, 0, "r..l TBAM" },         /* Mario the Juggler */
    { 0x0FDF0303, SM511, '+', '+', 0, 0, 0, "..5. J... ..21 DU.. ..43 RL.. TBAM" }, /* Boxing */
    { 0xED59C15E, SM511, '+', '+', 0, 0, 0, "..5. J... ..21 DU.. ..43 RL.. TBAM" }, /* DK 3 */
    { 0xDC73EEC7, SM511, '+', '+', 0, 0, 0, "..5. J... ..21 DU.. ..43 RL.. TBAM" }, /* DK Hockey */
};
/* What an unknown program gets, by the size of its file. */
static const Game unknown[3] = {
    { 0, SM5A, '+', '+', 0, 0, 0, "...J RULD TBAM" },
    { 0, SM510, '+', '+', 0, 0, 0, "...J RULD TBAM" },
    { 0, SM511, '+', '+', 0, 0, 0, "...J RULD TBAM" },
};
static const Game *game;

/* ------------------------------------------------------- the interface */

/* The buttons for the right hand use the places of the C buttons. */
enum { C_UP = 1 << 12, C_DOWN = 1 << 13 };

static const EmuInfo info = {
    EMU_API_VERSION, sizeof(EmuInfo),
    "gw", "Game & Watch", "1.0.0", "gw",
    GW_MAX_WIDTH, GW_MAX_HEIGHT,
    GW_CLOCK, GW_FRAME,
    1, 1,
    GW_RATE,
    EMU_BTN_UP | EMU_BTN_DOWN | EMU_BTN_LEFT | EMU_BTN_RIGHT | EMU_BTN_A | EMU_BTN_B |
        EMU_BTN_X | EMU_BTN_L | EMU_BTN_R | EMU_BTN_START | EMU_BTN_SELECT | C_UP | C_DOWN,
    2,
    EMU_BIOS_NONE,
};

static u8 *rom_buf, *state_buf;
static GW *state_new;                   /* a state being loaded, until it is checked */
static u32 rom_size, rom_hash[2], loaded, state_max, buttons[2];
static u32 volume = 256;
static s16 samples[GW_SAMPLES * 2];
static u32 sample_count;

EMU_EXPORT const EmuInfo *emu_info(void) { return &info; }

/* Whether the button with this letter is down. */
static u32 down(char letter) {
    static const struct { char letter; u8 port; u16 any; } map[] = {
        { 'T', 0, EMU_BTN_L }, { 'M', 0, EMU_BTN_R },
        { 'A', 0, EMU_BTN_START }, { 'B', 0, EMU_BTN_SELECT },
        { 'U', 0, EMU_BTN_UP }, { 'D', 0, EMU_BTN_DOWN },
        { 'L', 0, EMU_BTN_LEFT }, { 'R', 0, EMU_BTN_RIGHT },
        { 'J', 0, EMU_BTN_A | EMU_BTN_B },
        { 'l', 0, EMU_BTN_LEFT }, { 'r', 0, EMU_BTN_RIGHT | EMU_BTN_A },
        { 'u', 0, EMU_BTN_UP }, { 'd', 0, EMU_BTN_DOWN },
        { '^', 0, EMU_BTN_X | C_UP }, { 'v', 0, EMU_BTN_B | C_DOWN },
        { '1', 1, EMU_BTN_UP }, { '2', 1, EMU_BTN_DOWN },
        { '3', 1, EMU_BTN_LEFT }, { '4', 1, EMU_BTN_RIGHT },
        { '5', 1, EMU_BTN_A | EMU_BTN_B },
    };
    u32 i;
    for (i = 0; i < sizeof map / sizeof map[0]; i++)
        if (map[i].letter == letter) return (buttons[map[i].port] & map[i].any) != 0;
    return 0;
}

/* The letter of a button on one of the lines in a wiring like those above. */
static char wired(const char *k, u32 line, u32 bit) {
    for (; line; line--, k += 5)
        if (k[4] != ' ') return '.';
    return k[bit];
}

/* The lines the chip asks now, each with four buttons, all in one. */
u32 gw_read_k(void) {
    u32 asked = gw_chip == SM5A ? (~gw.r & 15) >> 1 : gw.s, line, bit, out = 0;
    if (game->fixed) asked = 1;
    for (line = 0; line < 8; line++)
        if (asked >> line & 1)
            for (bit = 0; bit < 4; bit++) out |= down(wired(game->k, line, bit)) << bit;
    return out;
}
u32 gw_read_ba(void) { return game->ba == '+' ? 1 : down(game->ba) ^ game->low; }
u32 gw_read_b(void) { return game->b == '+' ? 1 : down(game->b) ^ game->low; }

/* Whether a button in the picture is down: on a line (port 0 to 6), or on
 * the pins BA (8) and B (9). The artwork for the Panorama Screens of Snoopy
 * and Popeye was drawn for another idea of how they are wired. */
static u32 pressed(u32 port, u32 mask) {
    const char *k = game->crc == 0x893BD7E3 || game->crc == 0xF9A2F181 ? "...J RULD TBAM" : game->k;
    u32 bit;
    if (port >= 8) return down(port == 8 ? game->ba : game->b);
    for (bit = 0; bit < 4; bit++)
        if (mask >> bit & 1 && down(wired(k, port, bit))) return 1;
    return 0;
}

EMU_EXPORT u8 *emu_bios_buffer(u32 size) { (void)size; return 0; }
EMU_EXPORT s32 emu_load_bios(u32 size) {
    (void)size;
    return emu_fail(EMU_ERR_BIOS, "A Game & Watch has no BIOS.");
}

/* The sizes a file can have, in the order of `unknown`. */
static u32 size_kind(u32 size) {
    return size == 1856 ? 0 : size == 4096 ? 1 : size == 4096 + 256 ? 2 : 3;
}

EMU_EXPORT u8 *emu_rom_buffer(u32 size) {
    if (loaded) { emu_fail(EMU_ERR_ROM, "A game is already loaded."); return 0; }
    if (size_kind(size) == 3) {
        emu_fail(EMU_ERR_ROM, "This isn't a Game & Watch program: those are 1,856 or 4,096 bytes, "
            "some with 256 more for the tunes.");
        return 0;
    }
    rom_buf = (u8 *)emu_alloc(size);
    if (!rom_buf) emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    rom_size = size;
    return rom_buf;
}

/* The checksum ZIP files have, which names a program. */
static u32 crc32(const u8 *p, u32 n) {
    u32 crc = ~0u, k;
    while (n--) {
        crc ^= *p++;
        for (k = 0; k < 8; k++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    return ~crc;
}

static void power_on(void) {
    memset(&gw, 0, sizeof gw);
    gw_cpu_reset();
}

EMU_EXPORT s32 emu_load_rom(u32 size) {
    u32 i, crc, length = size < 4096 ? size : 4096;
    u64 h = 1469598103934665603ull;
    s32 rc;
    if (loaded) return emu_fail(EMU_ERR_ROM, "A game is already loaded.");
    if (!rom_buf || size != rom_size) return emu_fail(EMU_ERR_ROM, "ROM buffer size mismatch.");
    for (i = 0; i < size; i++) h = (h ^ rom_buf[i]) * 1099511628211ull;
    rom_hash[0] = (u32)h;
    rom_hash[1] = (u32)(h >> 32);
    memcpy(gw_program, rom_buf, length);
    memcpy(gw_melody, rom_buf + length, size - length);
    crc = crc32(gw_program, length);
    game = &unknown[size_kind(size)];
    for (i = 0; i < sizeof games / sizeof games[0]; i++)
        if (games[i].crc == crc) game = &games[i];
    if (game->chip >= SM511 && size == 4096)
        return emu_fail(EMU_ERR_ROM, "This game's tune memory (its .melody file) is missing.");
    gw_chip = game->chip;
    rc = gw_picture_start();
    if (rc) return rc;
    state_max = emu_state_size_for((u32)sizeof(GW) + (u32)sizeof rom_hash, 2) + emu_layout_room();
    state_buf = (u8 *)emu_alloc(state_max);
    state_new = (GW *)emu_alloc(sizeof(GW));
    if (!state_buf || !state_new) return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    power_on();
    loaded = 1;
    return EMU_OK;
}

/* Soft is the ACL switch, hard is new batteries. */
EMU_EXPORT void emu_reset(u32 hard) {
    if (!loaded) return;
    if (hard) power_on();
    else gw_cpu_reset();
}

EMU_EXPORT void emu_set_input(u32 port, u32 held) { if (port < 2) buttons[port] = held; }

/* The speaker: the melody chip's note, or an output of the program's. The
 * SM510 lets a 4,096 Hz tone through to it. */
static u32 speaker(void) {
    u32 tone = gw.divider >> 2 & 1;
    if (gw_chip == SM5A) return ~gw.r & 1;
    if (gw_chip != SM510) return gw.sound_level;
    return game->second_speaker ? gw.r >> 1 & (tone ^ 1) & 1 : gw.r & tone;
}

/* 1,024 times a second the segments go a step toward dark or clear. The
 * liquid takes a few hundredths of a second for all of it, and goes dark
 * faster than it clears. */
static void screen_tick(void) {
    u32 i;
    for (i = 0; i < GW_SEGMENTS; i++) {
        s32 v = gw.level[i] + (gw_segment_on(i) ? 26 : -13);
        gw.level[i] = (u16)(v < 0 ? 0 : v > GW_SEG_FULL ? GW_SEG_FULL : v);
    }
}

EMU_EXPORT void emu_run_frame(void) {
    const EmuSoundOut out = { samples, &sample_count, GW_SAMPLES };
    u32 i;
    if (!loaded) return;
    sample_count = 0;
    for (i = 0; i < GW_FRAME; i++) {
        float level;
        gw_cpu_tick();
        if (!(gw.divider & 31)) screen_tick();
        level = speaker() ? 5000.0f * (float)volume / 256.0f : 0.0f;
        emu_sound_run(&gw.sound, GW_SOUND_PARTS, level, level, GW_CLOCK * GW_SOUND_PARTS,
            GW_RATE, out);
    }
    gw_picture_draw(pressed);
}

/* The picture, from the player (gw.js): it may come at any time after the
 * game, and another may take its place. */
EMU_EXPORT u8 *emu_picture_buffer(u32 size) { return loaded ? gw_picture_buffer(size) : 0; }
EMU_EXPORT s32 emu_load_picture(u32 size) {
    s32 rc = gw_picture_load(size);
    gw_picture_draw(pressed);
    return rc;
}

EMU_EXPORT u8  *emu_video_buffer(void) { return gw_screen; }
EMU_EXPORT u32  emu_video_width(void) { return gw_width; }
EMU_EXPORT u32  emu_video_height(void) { return gw_height; }
EMU_EXPORT u32  emu_video_pitch(void) { return gw_width * 4; }

EMU_EXPORT s16 *emu_audio_buffer(void) { return samples; }
EMU_EXPORT u32  emu_audio_frames(void) { return sample_count; }
EMU_EXPORT u32  emu_audio_channel_count(void) { return 1; }
EMU_EXPORT const char *emu_audio_channel_name(u32 index) { return index ? "" : "Speaker"; }
EMU_EXPORT void emu_audio_channel_volume(u32 index, u32 v) {
    if (!index) volume = v > 512 ? 512 : v;
}

EMU_EXPORT u8  *emu_save_ram(void) { return 0; }
EMU_EXPORT u32  emu_save_ram_size(void) { return 0; }

/* ---- Save states: the whole machine is the GW struct ---- */

EMU_EXPORT u32 emu_state_max_size(void) { return state_max; }
EMU_EXPORT u8 *emu_state_buffer(void) { return state_buf; }

EMU_EXPORT u32 emu_state_save(void) {
    EmuStateWriter w;
    if (!loaded) { emu_fail(EMU_ERR_NOT_LOADED, "No game loaded."); return 0; }
    emu_state_begin(&w, state_buf, state_max, info.system_id, GW_STATE_VERSION);
    emu_state_chunk(&w, "ROMH", rom_hash, sizeof rom_hash);
    emu_state_chunk(&w, "GW  ", &gw, sizeof gw);
    emu_state_layout(&w, "GW  ");
    return emu_state_end(&w);
}

/* Whether every value used as an index or a time is in range. */
static u32 state_is_sound(const GW *s) {
    u32 i, ok = s->pc < 4096 && s->stack[0] < 4096 && s->stack[1] < 4096 && s->acc < 16
        && s->carry < 2 && s->bl < 16 && s->bm < 8 && s->divider < 0x8000 && s->melody_phase < 4
        && (s->clock_div == 2 || s->clock_div == 4) && s->wait <= 16
        && s->sound.at < GW_CLOCK * GW_SOUND_PARTS && s->sound.step < SOUND_STEPS
        && s->sound.place < SOUND_TAPS;
    if (gw_chip == SM5A) ok = ok && s->pc < 2048 && s->stack[0] < 2048;
    for (i = 0; i < GW_SEGMENTS; i++) ok = ok && s->level[i] <= GW_SEG_FULL;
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
    rc = emu_state_version(&r, GW_STATE_VERSION_OLDEST, GW_STATE_VERSION);
    if (rc) return rc;
    hash = emu_state_need(&r, "ROMH", sizeof rom_hash);
    if (!hash) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (memcmp(hash, rom_hash, sizeof rom_hash) != 0)
        return emu_fail(EMU_ERR_STATE, "Save state is for a different game.");
    rc = emu_state_values(&r, "GW  ", state_new, sizeof gw);
    if (rc) return rc;
    if (!state_is_sound(state_new)) return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    memcpy(&gw, state_new, sizeof gw);
    return EMU_OK;
}

/* ---- Cheats (see emu_common.h): memory is one digit at each address ---- */

EMU_EXPORT u32 emu_ram_count(void) { return loaded ? 1 : 0; }
EMU_EXPORT u32 emu_ram_address(u32 i) { (void)i; return 0; }
EMU_EXPORT u32 emu_ram_size(u32 i) { return i ? 0 : sizeof gw.ram; }
EMU_EXPORT u8 *emu_ram_find(u32 address) {
    return loaded && address < sizeof gw.ram ? &gw.ram[address] : 0;
}
EMU_EXPORT u32 emu_rom_patch(u32 address, u32 value, s32 compare) {
    if (!loaded || address < 0x1000 || address >= 0x2000) return 0;
    address -= 0x1000;                  /* programs are above the memory */
    if (compare >= 0 && gw_program[address] != (u32)compare) return 0;
    return emu_patch_byte(gw_program + address, value);
}

/* ---- Test tools only ---- */

EMU_EXPORT u32 gw_debug_segment(u32 number) {
    return number < GW_SEGMENTS && gw.level[number] > GW_SEG_FULL / 2;
}
EMU_EXPORT u32 gw_debug_pc(void) { return gw.pc; }
