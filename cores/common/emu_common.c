/*
 * emu_common.c — what emu_common.h and emu_sound.h describe, compiled into
 * every core.
 */
#include "emu_common.h"
#include "emu_sound.h"

#if EMU_HOSTED

#include <stdlib.h>

void *emu_alloc(u32 size) {
    void *p = aligned_alloc(16, ((unsigned long)(size ? size : 1) + 15) & ~15ul);
    if (p) memset(p, 0, size);
    return p;
}

#else

/* ---- Memory functions (the compiler may emit calls to these) ---- */

void *memcpy(void *dst, const void *src, unsigned long n) {
    u8 *d = (u8 *)dst;
    const u8 *s = (const u8 *)src;
    while (n--) *d++ = *s++;
    return dst;
}

/* A copy between places that may overlap. */
void *memmove(void *dst, const void *src, unsigned long n) {
    u8 *d = (u8 *)dst;
    const u8 *s = (const u8 *)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n; s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

void *memset(void *dst, int c, unsigned long n) {
    u8 *d = (u8 *)dst;
    while (n--) *d++ = (u8)c;
    return dst;
}

int memcmp(const void *a, const void *b, unsigned long n) {
    const u8 *x = (const u8 *)a, *y = (const u8 *)b;
    for (; n; n--, x++, y++) if (*x != *y) return *x < *y ? -1 : 1;
    return 0;
}

/* ---- Bump allocator ---- */

extern u8 __heap_base;
static unsigned long heap_top;

void *emu_alloc(u32 size) {
    if (!heap_top) heap_top = (unsigned long)&__heap_base;
    unsigned long start = (heap_top + 15) & ~15ul;
    unsigned long end = start + size;
    if (end < start) return 0;
    unsigned long have = __builtin_wasm_memory_size(0) * 65536ul;
    if (end > have) {
        unsigned long pages = (end - have + 65535) / 65536;
        if (__builtin_wasm_memory_grow(0, pages) == (unsigned long)-1) return 0;
    }
    heap_top = end;
    memset((void *)start, 0, size); /* grown pages are zero; reused never */
    return (void *)start;
}

#endif /* EMU_HOSTED */

/* ---- Errors ---- */

static const char *last_error = "";

s32 emu_fail(s32 code, const char *message) {
    last_error = message;
    return code;
}

EMU_EXPORT const char *emu_error(void) { return last_error; }

/* ---- Notes for test tools ---- */
#define NOTE_MAX 64
static struct { const char *kind; u32 detail, count; } notes[NOTE_MAX];
static u32 note_n;
static char note_text[NOTE_MAX * 48];

/* Counts something worth telling the user; the same kind and detail again
 * only raises its count. */
void emu_note(const char *kind, u32 detail) {
    u32 i;
    for (i = 0; i < note_n; i++)
        if (notes[i].kind == kind && notes[i].detail == detail) {
            if (notes[i].count < 0xFFFFFFFFu) notes[i].count++;
            return;
        }
    if (note_n == NOTE_MAX) return;
    notes[note_n].kind = kind; notes[note_n].detail = detail; notes[note_n].count = 1;
    note_n++;
}

/* Text, hexadecimal and decimal into a buffer, stopping at its end. */
static char *put_str(char *p, char *end, const char *s) {
    while (*s && p < end) *p++ = *s++;
    return p;
}

/* A number as hex or decimal digits, for the notes. */
static char *put_hex(char *p, char *end, u32 v) {
    char t[8]; int n = 0;
    do { t[n++] = "0123456789ABCDEF"[v & 15]; v >>= 4; } while (v);
    while (n && p < end) *p++ = t[--n];
    return p;
}
static char *put_dec(char *p, char *end, u32 v) {
    char t[10]; int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n && p < end) *p++ = t[--n];
    return p;
}

EMU_EXPORT const char *emu_notes(void) {
    char *p = note_text, *end = note_text + sizeof note_text - 1;
    u32 i;
    for (i = 0; i < note_n; i++) {
        p = put_str(p, end, notes[i].kind); p = put_str(p, end, " ");
        p = put_hex(p, end, notes[i].detail); p = put_str(p, end, " ");
        p = put_dec(p, end, notes[i].count); p = put_str(p, end, "\n");
    }
    *p = 0;
    return note_text;
}

/* ---- Save-state container ---- */

/* Numbers in the container are little-endian, wherever they lie. */
static void put32(u8 *p, u32 v) {
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

static u32 get32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

#define HEADER_SIZE 20u  /* magic, format, system_id[8], core_version */

/* Past the end nothing is written, and emu_state_end reports it. */
static void write_bytes(EmuStateWriter *w, const void *data, u32 len) {
    if (w->overflow || len > w->cap - w->len) { w->overflow = 1; return; }
    memcpy(w->buf + w->len, data, len);
    w->len += len;
}

static void write32(EmuStateWriter *w, u32 v) {
    u8 b[4];
    put32(b, v);
    write_bytes(w, b, 4);
}

void emu_state_begin(EmuStateWriter *w, u8 *buf, u32 cap,
                     const char *system_id, u32 core_version) {
    u8 id[8] = {0};
    u32 i;
    w->buf = buf;
    w->cap = cap;
    w->len = 0;
    w->overflow = 0;
    for (i = 0; i < 8 && system_id[i]; i++) id[i] = (u8)system_id[i];
    write_bytes(w, "MEMS", 4);
    write32(w, EMU_STATE_FORMAT);
    write_bytes(w, id, 8);
    write32(w, core_version);
}

void emu_state_chunk(EmuStateWriter *w, const char tag[4],
                     const void *data, u32 len) {
    static const u8 zero[4] = {0};
    write_bytes(w, tag, 4);
    write32(w, len);
    write_bytes(w, data, len);
    write_bytes(w, zero, (4 - (len & 3)) & 3);
}

u8 *emu_state_reserve(EmuStateWriter *w, const char tag[4], u32 len) {
    static const u8 zero[4] = {0};
    u32 padded = len + ((4 - (len & 3)) & 3);
    u8 *data;
    if (w->overflow || padded < len || padded + 8 > w->cap - w->len) { w->overflow = 1; return 0; }
    write_bytes(w, tag, 4);
    write32(w, len);
    data = w->buf + w->len;
    memset(data, 0, padded);
    w->len += len;
    write_bytes(w, zero, padded - len);
    return data;
}

u32 emu_state_end(EmuStateWriter *w) {
    return w->overflow ? 0 : w->len;
}

u32 emu_state_size_for(u32 data_bytes, u32 chunk_count) {
    return HEADER_SIZE + chunk_count * (8 + 3) + data_bytes;
}

s32 emu_state_open(EmuStateReader *r, const u8 *buf, u32 len,
                   const char *system_id) {
    u32 i, pos;
    r->buf = buf; r->len = len; r->core_version = 0;
    if (len < HEADER_SIZE || memcmp(buf, "MEMS", 4) != 0)
        return emu_fail(EMU_ERR_STATE, "Not a MULTI_EMU save state.");
    if (get32(buf + 4) != EMU_STATE_FORMAT)
        return emu_fail(EMU_ERR_STATE, "Unknown save-state format version.");
    for (i = 0; i < 8; i++) {
        u8 want = system_id[i];
        if (buf[8 + i] != want)
            return emu_fail(EMU_ERR_STATE, "Save state is for a different system.");
        if (!want) break;
    }
    r->core_version = get32(buf + 16);
    for (pos = HEADER_SIZE; pos < len;) {
        u32 clen, padded;
        if (len - pos < 8)
            return emu_fail(EMU_ERR_STATE, "Save state is truncated.");
        clen = get32(buf + pos + 4);
        padded = clen + ((4 - (clen & 3)) & 3);
        if (padded < clen || padded > len - pos - 8)
            return emu_fail(EMU_ERR_STATE, "Save state is truncated.");
        pos += 8 + padded;
    }
    return EMU_OK;
}

const u8 *emu_state_find(const EmuStateReader *r, const char tag[4], u32 *len) {
    u32 pos;
    for (pos = HEADER_SIZE; pos + 8 <= r->len;) {
        u32 clen = get32(r->buf + pos + 4);
        if (memcmp(r->buf + pos, tag, 4) == 0) {
            if (len) *len = clen;
            return r->buf + pos + 8;
        }
        pos += 8 + clen + ((4 - (clen & 3)) & 3);
    }
    return 0;
}

const u8 *emu_state_need(const EmuStateReader *r, const char tag[4], u32 len) {
    u32 have = 0;
    const u8 *p = emu_state_find(r, tag, &have);
    return (p && have == len) ? p : 0;
}

/* ---- Values by name ---- */

/* One line of a layout, read. */
typedef struct {
    char kind;                      /* u, s or f */
    u32 size, count, offset;
    const char *name;
    u32 name_len;
} Value;

static u32 text_len(const char *s) {
    u32 n = 0;
    while (s[n]) n++;
    return n;
}

/* The layout of a chunk's struct (state_layout.c, written by a tool). */
static const EmuLayout *layout_of(const char tag[4]) {
    const EmuLayout *l;
    for (l = emu_layouts; l->tag[0]; l++) if (memcmp(l->tag, tag, 4) == 0) return l;
    return 0;
}

/* A number of up to 8 digits, then `after`. */
static int text_number(const char **p, const char *end, char after, u32 *out) {
    const char *s = *p;
    u32 n = 0;
    while (s < end && *s >= '0' && *s <= '9' && s - *p < 8) n = n * 10 + (u32)(*s++ - '0');
    if (s == *p || s == end || *s != after) return 0;
    *p = s + 1;
    *out = n;
    return 1;
}

/* One line of a layout: 1 read, 0 at the end, -1 malformed. */
static int next_value(const char **p, const char *end, Value *v) {
    const char *s = *p;
    if (s == end) return 0;
    if (end - s < 3) return -1;
    v->kind = s[0];
    v->size = (u32)(s[1] - '0');
    v->count = 1;
    if (v->kind != 'u' && v->kind != 's' && v->kind != 'f') return -1;
    if (v->size != 1 && v->size != 2 && v->size != 4 && v->size != 8) return -1;
    if (v->kind == 'f' && v->size < 4) return -1;
    s += 3;
    if (s[-1] == '*') { if (!text_number(&s, end, ' ', &v->count)) return -1; }
    else if (s[-1] != ' ') return -1;
    if (!text_number(&s, end, ' ', &v->offset)) return -1;
    v->name = s;
    while (s < end && *s != '\n') s++;
    if (s == end || s == v->name) return -1;
    v->name_len = (u32)(s - v->name);
    *p = s + 1;
    return 1;
}

/* Is the name a + b? */
static int is_name(const Value *v, const char *a, u32 a_len, const char *b, u32 b_len) {
    return v->name_len == a_len + b_len && memcmp(v->name, a, a_len) == 0
        && memcmp(v->name + a_len, b, b_len) == 0;
}

/* Finds a + b in this build's layout. The lists are mostly in the same
 * order, so the search goes on from the last find and wraps around. */
static int find_value(const char *first, const char *end, const char **from,
                      const char *a, u32 a_len, const char *b, u32 b_len, Value *v) {
    const char *p = *from, *stop = end;
    int pass;
    for (pass = 0; pass < 2; pass++) {
        while (p < stop && next_value(&p, end, v) == 1)
            if (is_name(v, a, a_len, b, b_len)) { *from = p; return 1; }
        p = first;
        stop = *from;
    }
    return 0;
}

/* As find_value, for a value whose name, or the start of it up to a "." or
 * "[", has been changed since. */
static int find_renamed(
    const char *first, const char *end, const char **from, const Value *old, Value *v) {
    const char *p = emu_layout_renames;
    while (*p) {
        const char *was = p, *is;
        u32 was_len, is_len;
        while (*p != ' ') p++;
        was_len = (u32)(p++ - was);
        is = p;
        while (*p != '\n') p++;
        is_len = (u32)(p++ - is);
        if (old->name_len >= was_len && memcmp(old->name, was, was_len) == 0
            && (old->name_len == was_len || old->name[was_len] == '.' || old->name[was_len] == '[')
            && find_value(
                first, end, from, is, is_len, old->name + was_len, old->name_len - was_len, v))
            return 1;
    }
    return 0;
}

/* Copies a value into a type of another size. 0 if it doesn't fit. */
static int convert(u8 *to, char to_kind, u32 to_size, const u8 *from, char kind, u32 size) {
    u64 n = 0;
    u32 i;
    if ((kind == 'f') != (to_kind == 'f')) return 0;
    if (kind == 'f') {
        float f;
        double d;
        if (size == 4) {
            memcpy(&f, from, 4);
            d = f;
            memcpy(to, &d, 8);
        } else {
            memcpy(&d, from, 8);
            f = (float)d;
            memcpy(to, &f, 4);
        }
        return 1;
    }
    for (i = 0; i < size; i++) n |= (u64)from[i] << (8 * i);
    if (kind == 's' && size < 8 && (n >> (8 * size - 1) & 1)) n |= ~(u64)0 << (8 * size);
    if (to_kind == 'u') {
        if (kind == 's' && n >> 63) return 0;
        if (to_size < 8 && n >> (8 * to_size)) return 0;
    } else {
        /* It fits if every bit from the sign bit up is the same. */
        u64 top = n >> (8 * to_size - 1);
        if (kind == 'u' ? top != 0 : top != 0 && top != ~(u64)0 >> (8 * to_size - 1)) return 0;
    }
    for (i = 0; i < to_size; i++) to[i] = (u8)(n >> (8 * i));
    return 1;
}

u32 emu_layout_room(void) {
    const EmuLayout *l;
    u32 n = 0x10000;
    for (l = emu_layouts; l->tag[0]; l++) n += text_len(l->now) + 4 + 8 + 3;
    return n;
}

void emu_state_layout(EmuStateWriter *w, const char tag[4]) {
    const EmuLayout *l = layout_of(tag);
    u32 len = l ? text_len(l->now) : 0;
    u8 *p = emu_state_reserve(w, "LAYO", len + 4);
    if (!p || !l) { w->overflow = 1; return; }
    memcpy(p, tag, 4);
    memcpy(p + 4, l->now, len);
}

s32 emu_state_version(const EmuStateReader *r, u32 oldest, u32 current) {
    if (r->core_version > current)
        return emu_fail(EMU_ERR_VERSION, "Save state is from a newer version of this player.");
    if (r->core_version < oldest
        || (!emu_state_find(r, "LAYO", 0) && r->core_version != emu_layout_base_version))
        return emu_fail(
            EMU_ERR_VERSION, "Save state is from a version of this player too old to convert.");
    return EMU_OK;
}

s32 emu_state_values(const EmuStateReader *r, const char tag[4], void *out, u32 size) {
    const EmuLayout *l = layout_of(tag);
    const char *theirs = 0, *theirs_end, *ours, *ours_end, *from;
    const u8 *data;
    u32 len = 0, pos, their_size, our_size, i;
    Value old, v;
    int more;
    data = emu_state_find(r, tag, &len);
    if (!data || !l) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    /* The state's own layout, or the one all states had before they carried
     * it. */
    theirs = l->base;
    theirs_end = theirs ? theirs + text_len(theirs) : 0;
    for (pos = HEADER_SIZE; pos + 8 <= r->len;) {
        u32 clen = get32(r->buf + pos + 4);
        const u8 *p = r->buf + pos;
        if (memcmp(p, "LAYO", 4) == 0 && clen >= 4 && memcmp(p + 8, tag, 4) == 0) {
            theirs = (const char *)p + 12;
            theirs_end = theirs + clen - 4;
            break;
        }
        pos += 8 + clen + ((4 - (clen & 3)) & 3);
    }
    if (!theirs) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    ours = l->now;
    ours_end = ours + text_len(ours);
    if (theirs_end - theirs == ours_end - ours
        && memcmp(theirs, ours, (u32)(ours_end - ours)) == 0) {
        if (len != size) return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
        memcpy(out, data, size);
        return EMU_OK;
    }
    if (!text_number(&ours, ours_end, '\n', &our_size) || our_size != size)
        return emu_fail(EMU_ERR_STATE, "The core's own state layout is wrong.");
    if (!text_number(&theirs, theirs_end, '\n', &their_size) || their_size != len)
        return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    memset(out, 0, size);
    /* Each of the state's values goes to the one of that name here. */
    from = ours;
    while ((more = next_value(&theirs, theirs_end, &old)) == 1) {
        const u8 *src;
        u8 *dst;
        u32 n;
        if (old.offset > len || old.count > (len - old.offset) / old.size)
            return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
        if (!find_value(ours, ours_end, &from, old.name, old.name_len, "", 0, &v) &&
            !find_renamed(ours, ours_end, &from, &old, &v)) continue;
        src = data + old.offset;
        dst = (u8 *)out + v.offset;
        n = old.count < v.count ? old.count : v.count;
        if (old.size == v.size && (old.kind == 'f') == (v.kind == 'f'))
            memcpy(dst, src, n * v.size);
        else for (i = 0; i < n; i++)
            if (!convert(dst + i * v.size, v.kind, v.size, src + i * old.size, old.kind, old.size))
                return emu_fail(
                    EMU_ERR_STATE, "Save state holds a value this version of the core can't.");
        /* A list that is shorter now may only lose empty places. */
        for (i = n * old.size; i < old.count * old.size; i++)
            if (src[i])
                return emu_fail(
                    EMU_ERR_STATE, "Save state holds more than this version of the core can.");
    }
    return more < 0 ? emu_fail(EMU_ERR_STATE, "Save state is damaged.") : EMU_OK;
}

/* ---- Cheats: changed ROM bytes, undone last first ---- */

static struct { u8 *p; u8 old; } patches[EMU_PATCH_MAX];
static u32 patch_count;

/* Changes one byte until the patches are undone, keeping the old value.
 * Returns 0 when there is no room for another. */
u32 emu_patch_byte(u8 *p, u32 value) {
    if (patch_count == EMU_PATCH_MAX) return 0;
    patches[patch_count].p = p;
    patches[patch_count++].old = *p;
    *p = (u8)value;
    return 1;
}

#ifndef EMU_OWN_UNPATCH
EMU_EXPORT void emu_rom_unpatch(void) {
    while (patch_count) { patch_count--; *patches[patch_count].p = patches[patch_count].old; }
}
#endif

/* ---- Sound (emu_sound.h) ---- */

/* Takes a step's level in; every eighth step makes a sample. */
void emu_sound_step(EmuSound *s, float left, float right, EmuSoundOut out) {
    u32 side, i;
    if (!s->started) {              /* begin as if it had always been at this level */
        s->started = 1;
        for (i = 0; i < SOUND_TAPS; i++) { s->past[0][i] = left; s->past[1][i] = right; }
        s->base[0] = left;
        s->base[1] = right;
    }
    if (s->place >= SOUND_TAPS) s->place = 0;       /* only in a damaged state */
    s->past[0][s->place] = left;
    s->past[1][s->place] = right;
    s->place = s->place + 1 == SOUND_TAPS ? 0 : s->place + 1;
    if (++s->step < SOUND_STEPS) return;
    s->step = 0;
    if (*out.frames >= out.max) return;
    for (side = 0; side < 2; side++) {
        const float *past = s->past[side];
        float part[4] = { 0, 0, 0, 0 }, v;
        u32 old = s->place, young = (old ? old : SOUND_TAPS) - 1;
        /* The filter is the same from either end. */
        for (i = 0; i < SOUND_TAPS / 2; i++) {
            part[i & 3] += sound_filter[i] * (past[old] + past[young]);
            old = old + 1 == SOUND_TAPS ? 0 : old + 1;
            young = (young ? young : SOUND_TAPS) - 1;
        }
        v = part[0] + part[1] + part[2] + part[3] - s->base[side];
        s->base[side] += v * 0.001f;                /* about 8 Hz at 48,000 samples a second */
        v += v < 0.0f ? -0.5f : 0.5f;
        out.samples[*out.frames * 2 + side] = (s16)(v > 32767.0f ? 32767.0f
            : v < -32768.0f ? -32768.0f
            : v);
    }
    ++*out.frames;
}
