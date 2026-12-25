/*
 * emu_core.h — the contract every MULTI_EMU system core implements.
 *
 * Each core is plain, freestanding C (no libc, no browser APIs) compiled to
 * its own WebAssembly module. The player creates one fresh module instance
 * per loaded game; a core never has to unload a game or free memory.
 *
 * See docs/CORE_INTERFACE.md for the call sequence and rules.
 */
#ifndef EMU_CORE_H
#define EMU_CORE_H

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;
typedef signed char        s8;
typedef signed short       s16;
typedef signed int         s32;
typedef signed long long   s64;

#define EMU_API_VERSION 1

#if defined(__wasm__)
#define EMU_EXPORT __attribute__((visibility("default"), used))
#else
#define EMU_EXPORT
#endif

/* ---- Result codes (negative = failure; emu_error() gives the reason) ---- */
#define EMU_OK              0
#define EMU_ERR_ROM        -1  /* ROM rejected: bad header, unsupported board */
#define EMU_ERR_BIOS       -2  /* BIOS missing or rejected */
#define EMU_ERR_MEMORY     -3  /* allocation failed */
#define EMU_ERR_STATE      -4  /* save state malformed or from another system */
#define EMU_ERR_VERSION    -5  /* save state from an incompatible core version */
#define EMU_ERR_NOT_LOADED -6  /* called before a successful emu_load_rom */

/* ---- The shared virtual controller ----
 * One button layout for every system (a superset: the SNES pad). Each core
 * reports which of these its system actually has, and maps them to its own
 * hardware. Controller mapping in the player targets these bits, so a
 * mapping works the same way for every system. */
#define EMU_BTN_UP     (1u << 0)
#define EMU_BTN_DOWN   (1u << 1)
#define EMU_BTN_LEFT   (1u << 2)
#define EMU_BTN_RIGHT  (1u << 3)
#define EMU_BTN_A      (1u << 4)
#define EMU_BTN_B      (1u << 5)
#define EMU_BTN_X      (1u << 6)
#define EMU_BTN_Y      (1u << 7)
#define EMU_BTN_L      (1u << 8)
#define EMU_BTN_R      (1u << 9)
#define EMU_BTN_START  (1u << 10)
#define EMU_BTN_SELECT (1u << 11)
#define EMU_BTN_COUNT  12
/* The Nintendo 64 adds C up, down, left and right (bits 12 to 15), and bits
 * 16 to 19 to say it has a stick (emu_set_stick). Its Z is EMU_BTN_X. */

/* ---- BIOS requirement ---- */
#define EMU_BIOS_NONE     0
#define EMU_BIOS_OPTIONAL 1
#define EMU_BIOS_REQUIRED 2

/* ---- Static description of a core ----
 * Every field is 32 bits wide (pointers are 32-bit on wasm32), so the host
 * reads it as an array of u32 in this exact order. Strings are
 * NUL-terminated UTF-8. Append new fields only at the end and bump
 * info_size; never reorder. */
typedef struct {
    u32 api_version;      /* EMU_API_VERSION */
    u32 info_size;        /* sizeof(EmuInfo) */
    const char *system_id;    /* "nes", "gb", "gbc", "gba", "snes", "test" */
    const char *system_name;  /* human-readable */
    const char *core_version; /* e.g. "0.1.0" */
    const char *extensions;   /* comma-separated, lowercase, no dots */
    u32 max_width;        /* largest frame the core can produce */
    u32 max_height;
    u32 fps_num;          /* frames per second = fps_num / fps_den */
    u32 fps_den;
    u32 par_num;          /* pixel aspect ratio = par_num / par_den */
    u32 par_den;
    u32 audio_rate;       /* Hz of emu_audio_buffer samples */
    u32 buttons;          /* mask of EMU_BTN_* the system has */
    u32 ports;            /* number of controller ports */
    u32 bios;             /* EMU_BIOS_* */
} EmuInfo;

/* ---- Functions each core exports ---- */

/* Description; valid before anything else is called. emu_load_rom may
 * change fps_num and fps_den to match the game (a PAL Super Nintendo game
 * runs at 50 frames a second); nothing else changes. */
const EmuInfo *emu_info(void);

/* Text for the most recent failure (never NULL). */
const char *emu_error(void);

/* Loading: the host asks for a buffer of the exact size, writes the file
 * into it, then calls the matching load function. A BIOS, if any, is loaded
 * before the ROM. A core may keep pointing into these buffers. */
u8  *emu_bios_buffer(u32 size);
s32  emu_load_bios(u32 size);
u8  *emu_rom_buffer(u32 size);
s32  emu_load_rom(u32 size);

/* hard = 1: power cycle. hard = 0: the console's reset button. */
void emu_reset(u32 hard);

/* buttons is a mask of EMU_BTN_*; applies from the next emu_run_frame. */
void emu_set_input(u32 port, u32 buttons);

/* Emulate exactly one video frame. */
void emu_run_frame(void);

/* Video: RGBA8888 (bytes R,G,B,A in memory order), top-left origin.
 * Width and height may change between frames but never exceed max_*. */
u8  *emu_video_buffer(void);
u32  emu_video_width(void);
u32  emu_video_height(void);
u32  emu_video_pitch(void);   /* bytes per row */

/* Audio: interleaved stereo s16 at info.audio_rate. emu_audio_frames is
 * the number of stereo frames produced by the last emu_run_frame. */
s16 *emu_audio_buffer(void);
u32  emu_audio_frames(void);

/* Per-channel volume, for audio filters. Channels are the system's sound
 * sources (e.g. "Pulse 1", "Noise"). volume: 0 = mute, 256 = normal. */
u32  emu_audio_channel_count(void);
const char *emu_audio_channel_name(u32 index);
void emu_audio_channel_volume(u32 index, u32 volume);

/* Game save memory (battery RAM, flash, EEPROM): the bytes a cartridge
 * keeps when the power is off. Size is 0 when the game has none. The host
 * reads it to persist saves, and restores a save by writing it after
 * emu_load_rom and before the first emu_run_frame, so a core must not copy
 * save RAM elsewhere at load time. To import a save into a running game,
 * the host writes it and then calls emu_reset(1). */
u8  *emu_save_ram(void);
u32  emu_save_ram_size(void);

/* Save states: the complete machine. A state saved, then loaded into a
 * fresh instance with the same ROM (and BIOS), must continue identically,
 * frame for frame. emu_state_buffer holds at least emu_state_max_size
 * bytes; save writes into it and returns the length (0 = failure); load
 * reads `size` bytes the host wrote into it. A failed load must leave the
 * machine unchanged. */
u32  emu_state_max_size(void);
u8  *emu_state_buffer(void);
u32  emu_state_save(void);
s32  emu_state_load(u32 size);

#endif
