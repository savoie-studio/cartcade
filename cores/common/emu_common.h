/*
 * emu_common.h — freestanding helpers shared by all cores:
 * memory functions, a bump allocator, error text and the save-state
 * container format.
 */
#ifndef EMU_COMMON_H
#define EMU_COMMON_H

#include "emu_core.h"

/* Cores are freestanding by default; a core that needs the C library
 * (wasm32-wasi, built with -DEMU_HOSTED=1) gets these from libc instead. */
#if EMU_HOSTED
#include <string.h>
#else
void *memcpy(void *dst, const void *src, unsigned long n);
void *memmove(void *dst, const void *src, unsigned long n);
void *memset(void *dst, int c, unsigned long n);
int   memcmp(const void *a, const void *b, unsigned long n);
#endif

/* Allocator. Memory is never freed: the player makes a new instance for
 * each game. Returns 16-byte aligned, zeroed memory, or 0 if it can't.
 * Freestanding: a bump allocator over the WebAssembly heap. Hosted:
 * libc's allocator. */
void *emu_alloc(u32 size);

/* Sets the text returned by emu_error(); returns code for convenience. */
s32 emu_fail(s32 code, const char *message);

/* Notes for test tools: a core calls emu_note() when a game does something
 * the core doesn't fully handle (an unknown instruction, a register it
 * doesn't decode, a mode it approximates). `kind` is a string literal;
 * `detail` an address, number or value. Notes are never machine state and
 * never change emulation. emu_notes() lists them, one per line, as
 * "kind detail(hex) count", in the order first seen; at most 64 kinds and
 * details are kept. */
void emu_note(const char *kind, u32 detail);
EMU_EXPORT const char *emu_notes(void);

/* ---- Accessories (optional exports; see docs/CORE_INTERFACE.md) ----
 * What emu_set_device(port, kind) can plug in, and emu_wanted_device answers
 * for the game loaded. */
enum {
    EMU_DEV_PAD,            /* the console's own controller */
    EMU_DEV_GUN,            /* the Zapper or the Super Scope */
    EMU_DEV_MOUSE,          /* the Super Nintendo's mouse */
    EMU_DEV_MORE_PADS,      /* an adapter for more controllers */
    EMU_DEV_PADDLE          /* Arkanoid's paddle */
};

/* ---- Cheats (optional exports; see docs/CORE_INTERFACE.md) ----
 * A core with cheats exports, besides emu_rom_unpatch below:
 *   u32 emu_ram_count()         blocks of RAM a game's values can be in
 *   u32 emu_ram_address(i)      a block's first address, as the CPU sees it;
 *                               a bank number, if any, goes above the address
 *   u32 emu_ram_size(i)         its bytes, contiguous in memory
 *   u8 *emu_ram_find(address)   the byte at an address (mirrors included;
 *                               with no bank given, the bank in use), or 0
 *                               if it isn't RAM
 *   u32 emu_rom_patch(address, value, compare)
 *                               makes a ROM address read as value, where the
 *                               ROM has compare there (-1: anywhere). Returns
 *                               0 if nothing matched.
 *   u32 emu_ram_swapped()       only if blocks are kept in swapped words: the
 *                               byte at offset i is then at i ^ this
 * Patches are the host's setting, not machine state. */
#define EMU_PATCH_MAX 4096
/* Changes a ROM byte, remembering the old one. 0 if the list is full. */
u32 emu_patch_byte(u8 *p, u32 value);
EMU_EXPORT void emu_rom_unpatch(void);          /* undoes every patch */

/* ---- Save-state container ----
 * Layout (all integers little-endian u32):
 *   "MEMS"  format(=1)  system_id[8, NUL-padded]  core_state_version
 *   then chunks: tag[4]  length  data[length]  (padded to 4 bytes)
 * Cores write named chunks and read them back by tag. The header is checked
 * before any chunk is read, so a core can validate everything first and
 * only then change its machine state. */
#define EMU_STATE_FORMAT 1

typedef struct {
    u8  *buf;
    u32  cap;
    u32  len;
    u32  overflow;
} EmuStateWriter;

typedef struct {
    const u8 *buf;
    u32 len;
    u32 core_version;
} EmuStateReader;

/* Writing: begin puts the header in buf (cap bytes), then come the chunks. */
void emu_state_begin(EmuStateWriter *w, u8 *buf, u32 cap,
                     const char *system_id, u32 core_version);
void emu_state_chunk(EmuStateWriter *w, const char tag[4],
                     const void *data, u32 len);
/* Adds a chunk of `len` bytes and returns where to write its data, or 0 if
 * the buffer is full. Use it to fill a chunk piece by piece. */
u8  *emu_state_reserve(EmuStateWriter *w, const char tag[4], u32 len);
/* Returns total length, or 0 if the buffer overflowed. */
u32  emu_state_end(EmuStateWriter *w);

/* Bytes needed for a header plus chunks of the given total data size and
 * chunk count; use to compute emu_state_max_size. */
u32  emu_state_size_for(u32 data_bytes, u32 chunk_count);

/* Checks magic, format, system id and that every chunk fits. Returns
 * EMU_OK or EMU_ERR_STATE (and sets the error text). The core compares
 * r->core_version itself. */
s32  emu_state_open(EmuStateReader *r, const u8 *buf, u32 len,
                    const char *system_id);
/* Finds a chunk; returns a pointer to its data or 0. *len receives size. */
const u8 *emu_state_find(const EmuStateReader *r, const char tag[4], u32 *len);
/* Finds a chunk that must be exactly `len` bytes; 0 if missing or wrong. */
const u8 *emu_state_need(const EmuStateReader *r, const char tag[4], u32 len);

/* ---- Values by name ----
 * A chunk that holds a struct is followed by a "LAYO" chunk: the struct's
 * tag, then its layout as text, which is its size and one line for each
 * value: type, place and name ("u2*8 40 apu.fir"). Types are u, s or f and
 * a size in bytes. A core whose struct has changed since finds each value by
 * its name. tools/write_state_layout.mjs writes the lists below. */
typedef struct {
    const char *tag;
    const char *now;            /* the layout this build has */
    const char *base;           /* the layout of states without a LAYO chunk */
} EmuLayout;
extern const EmuLayout emu_layouts[];       /* ends with an empty tag */
extern const u32 emu_layout_base_version;   /* the core version of those states */
extern const char emu_layout_renames[];     /* lines "old new" */

/* Room emu_state_max_size must add for the layouts, and for states from
 * cores that kept more. */
u32  emu_layout_room(void);
/* Adds the LAYO chunk for a struct's chunk. */
void emu_state_layout(EmuStateWriter *w, const char tag[4]);
/* Checks that a state's core version is one this core can read, `oldest` to
 * `current`; states without layouts must be of the base version. */
s32  emu_state_version(const EmuStateReader *r, u32 oldest, u32 current);
/* Reads a struct's chunk into `out` (`size` bytes, not the live machine).
 * Values the state doesn't have are 0; ones this core no longer has are left
 * out. Fails if the state is damaged or a value no longer fits its type. */
s32  emu_state_values(const EmuStateReader *r, const char tag[4], void *out, u32 size);

#endif
