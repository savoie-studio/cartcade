/*
 * vb_vip.c — the picture chip (VIP): it draws up to 32 layers ("worlds") of
 * background and objects into a picture for each eye, and shows the pair
 * drawn before.
 *
 * The chip draws 8 lines at a time from top to bottom, so this does too:
 * a change the game makes while drawing shows from the next 8 lines on.
 */
#include "vb.h"

enum {                                  /* the interrupts */
    INT_LEFT_DONE = 2, INT_RIGHT_DONE = 4, INT_GAME = 8, INT_FRAME = 0x10,
    INT_ROW = 0x2000, INT_DRAWN = 0x4000, INT_LATE = 0x8000
};
enum { SHOW = 2, SYNC = 0x200 };        /* DPCTRL */

/* What each eye saw in this frame, as brightness from 0 to 255. */
u8 vb_eye[2][VB_W * VB_H];

/* The 8 lines being drawn, a byte for each dot. */
static u8 strip[8][VB_W];

void vb_vip_reset(void) {
    memset(&vb.vip, 0, sizeof vb.vip);
    vb.vip.buffer = 1;
    vb.vip.row_end = VB_NEVER;
    vb.vip.row_start = VB_NEVER;
}

/* ---- Drawing ---- */

static inline u32 vram16(u32 a) { return get16(vb.vram + a); }

/* A line of a character: 8 dots of 2 bits, the left one lowest. The
 * characters lie in four places, after each of the frame buffers. */
static inline u32 char_line(u32 n, u32 y) {
    return vram16((n >> 9 & 3) << 15 | 0x6000 | (n & 511) << 4 | y << 1);
}

/* One layer, as its 32 bytes say. */
typedef struct {
    u32 head, kind;
    s32 x, parallax, y;
    s32 from_x, from_parallax, from_y;
    s32 w, h;
    u32 param;                          /* the table with a value for each line */
    /* The background: a square number of maps, each of 64 x 64 characters. */
    u32 first, across, wide, high;      /* wide and high in characters */
    u32 outside;                        /* the map entry past the edges; 0x10000: repeat */
} World;

static World read_world(u32 n) {
    const u8 *p = vb.vram + 0x3D800 + n * 32;
    u32 head = get16(p), sx = head >> 10 & 3, sy = head >> 8 & 3, count = 1u << (sx + sy);
    World w;
    w.head = head;
    w.kind = head >> 12 & 3;
    w.x = sign(get16(p + 2), 10);
    w.parallax = sign(get16(p + 4), 10);
    w.y = sign(get16(p + 6), 16);
    w.from_x = sign(get16(p + 8), 13);
    w.from_parallax = sign(get16(p + 10), 15);
    w.from_y = sign(get16(p + 12), 13);
    w.w = (w.kind == 2 ? (s32)(get16(p + 14) & 0x3FF) : sign(get16(p + 14), 13)) + 1;
    w.h = sign(get16(p + 16), 16) + 1;
    if (w.kind != 2 && w.h < 8) w.h = 8;
    w.param = get16(p + 18);
    if (count > 8) count = 8;
    w.first = (head & 15) & ~(count - 1);
    w.across = count >> sy;             /* maps before they repeat */
    w.wide = 64u << sx;
    w.high = 64u << sy;
    w.outside = head & 0x80 ? vram16(0x20000 | get16(p + 20) << 1) : 0x10000;
    return w;
}

/* The map entry at a place in the background, counted in characters. */
static inline u32 map_entry(const World *w, u32 cx, u32 cy) {
    u32 map;
    if (w->outside != 0x10000 && (cx >= w->wide || cy >= w->high)) return w->outside;
    cx &= w->wide - 1;
    cy &= w->high - 1;
    map = w->first + (cy >> 6) * w->across + (cx >> 6) % w->across;
    return vram16(0x20000 | (map & 15) << 13 | (cy & 63) << 7 | (cx & 63) << 1);
}

/* An entry's 8 dots at a line, the left one lowest. */
static inline u32 entry_line(u32 entry, u32 y) {
    u32 line = char_line(entry & 0x7FF, entry & 0x1000 ? 7 - y : y);
    if (!(entry & 0x2000)) return line;
    line = line >> 8 | line << 8;
    line = (line >> 4 & 0x0F0F) | (line << 4 & 0xF0F0);
    return (line >> 2 & 0x3333) | (line << 2 & 0xCCCC);
}

/* A line that is only moved sideways, if at all. */
static void draw_line(const World *w, u8 *out, s32 x, s32 end, s32 sx, s32 sy) {
    if (x < 0) {
        sx -= x;
        x = 0;
    }
    if (end > VB_W) end = VB_W;
    while (x < end) {
        u32 entry = map_entry(w, (u32)(sx >> 3), (u32)(sy >> 3));
        u32 dots = entry_line(entry, (u32)sy & 7) >> (sx & 7) * 2;
        u32 colors = vb.vip.gplt[entry >> 14 & 3];
        s32 stop = x + 8 - (sx & 7);
        if (stop > end) stop = end;
        sx += stop - x;
        for (; x < stop; x++, dots >>= 2)
            if (dots & 3) out[x] = colors >> (dots & 3) * 2 & 3;
    }
}

/* A line that runs through the background in any direction. Places are in
 * 512ths of a dot. */
static void draw_slanted(const World *w, u8 *out, u32 line, s32 x, s32 end, u32 eye) {
    u32 p = 0x20000 | ((w->param + line * 8) << 1 & 0x1FFFE);
    s32 fx = sign(vram16(p), 16) * 64, fy = sign(vram16(p | 4), 16) * 64;
    s32 shift = sign(vram16(p | 2), 16);
    s32 dx = sign(vram16(p | 6), 16), dy = sign(vram16(p | 8), 16), skip = 0;
    if (shift < 0 && !eye) skip = -shift;
    if (shift > 0 && eye) skip = shift;
    if (x < 0) {
        skip -= x;
        x = 0;
    }
    if (end > VB_W) end = VB_W;
    fx += dx * skip;
    fy += dy * skip;
    for (; x < end; x++, fx += dx, fy += dy) {
        u32 px = (u32)(fx >> 9), py = (u32)(fy >> 9);
        u32 entry = map_entry(w, (u32)((s32)px >> 3), (u32)((s32)py >> 3));
        u32 dot;
        if (entry & 0x2000) px ^= 7;
        if (entry & 0x1000) py ^= 7;
        dot = char_line(entry & 0x7FF, py & 7) >> (px & 7) * 2 & 3;
        if (dot) out[x] = vb.vip.gplt[entry >> 14 & 3] >> dot * 2 & 3;
    }
}

/* A layer's part of the strip for one eye. Returns the cycles the chip
 * takes, an estimate. */
static u32 draw_world(const World *w, s32 top, u32 eye) {
    s32 side = eye ? 1 : -1, x = w->x + side * w->parallax, end = x + w->w, i, y, sx;
    s32 seen = (end > VB_W ? VB_W : end) - (x < 0 ? 0 : x);
    u32 lines = 0;
    if (seen <= 0) return 0;
    for (i = 0; i < 8; i++) {
        y = top + i - w->y;
        if (y < 0 || y >= w->h) continue;
        lines++;
        if (w->kind == 2) {
            draw_slanted(w, strip[i], (u32)y, x, end, eye);
            continue;
        }
        sx = w->from_x + side * w->from_parallax;
        if (w->kind == 1) {
            u32 p = (w->param + (u32)y * 2) | eye;
            sx += sign(vram16(0x20000 | (p << 1 & 0x1FFFE)), 13);
        }
        draw_line(w, strip[i], x, end, sx, w->from_y + y);
    }
    if (!lines) return 0;
    if (w->kind == 2) return lines * (u32)seen * 5 / 2;
    return (u32)seen * (w->kind == 1 ? 5 : 3) / 2 + 40;
}

/* A group of objects, the last one first and so furthest back. */
static u32 draw_objects(u32 group, s32 top, u32 eye) {
    u32 n = vb.vip.spt[group], first = group ? (vb.vip.spt[group - 1] + 1u) & 1023 : 0;
    u32 cycles = 0;
    for (;; n = (n - 1) & 1023) {
        const u8 *p = vb.vram + 0x3E000 + n * 8;
        s32 y = (s32)get16(p + 4) & 0xFF, x, i, k;
        u32 look = get16(p + 6), sides = get16(p + 2);
        if (y > VB_H) y -= 256;
        if (sides >> (15 - eye) & 1 && y > top - 8 && y < top + 8) {
            x = sign(get16(p), 10) + (eye ? 1 : -1) * sign(sides, 10);
            cycles += 20;
            for (i = 0; i < 8; i++) {
                s32 to = y + i - top;
                u32 dots;
                if (to < 0 || to > 7) continue;
                dots = entry_line(look & 0x3FFF, (u32)i);
                for (k = 0; k < 8; k++, dots >>= 2)
                    if (dots & 3 && x + k >= 0 && x + k < VB_W)
                        strip[to][x + k] = vb.vip.jplt[look >> 14] >> (dots & 3) * 2 & 3;
            }
        }
        if (n == first) return cycles;
    }
}

/* Draws 8 lines for both eyes. Returns how long the chip takes: about 2.8 ms
 * for an empty picture, and more for each layer. */
static u32 draw_row(u32 row) {
    s32 top = (s32)row * 8;
    u32 eye, n, x, i, group, cycles = 2000;
    for (eye = 0; eye < 2; eye++) {
        u8 *out = vb.vram + eye * 0x10000 + vb.vip.buffer * 0x8000 + row * 2;
        memset(strip, vb.vip.bkcol_used, sizeof strip);
        group = 3;
        for (n = 32; n-- > 0;) {
            World w;
            u32 head = vram16(0x3D800 + n * 32);
            if (head & 0x40) break;
            if (!(head & 0xC000)) continue;
            if ((head >> 12 & 3) == 3) {
                cycles += draw_objects(group, top, eye);
                group = (group - 1) & 3;
                continue;
            }
            if (!(head >> (15 - eye) & 1)) continue;
            w = read_world(n);
            cycles += draw_world(&w, top, eye);
        }
        for (x = 0; x < VB_W; x++, out += 64) {
            u32 v = 0;
            for (i = 0; i < 8; i++) v |= (u32)strip[i][x] << i * 2;
            put16(out, v);
        }
    }
    vb.vip.bkcol_used = vb.vip.bkcol;
    return cycles;
}

/* ---- Showing ---- */

/* How bright a dot looks. The light has one strength; what counts is how
 * long it is on, up to about 128 units, each 5 ns. The square root is
 * near how screens and eyes treat brightness. */
static u8 brightness(u32 time) {
    u32 v = 0, target;
    if (time > 128) time = 128;
    target = time * 508;                /* 255 squared, over 128 */
    while ((v + 1) * (v + 1) <= target) v++;
    return (u8)v;
}

/* Shows a picture to one eye. The table of columns says for every 4 columns
 * how often the light repeats. */
static void show_eye(u32 eye) {
    const u8 *from = vb.vram + eye * 0x10000 + (vb.vip.buffer ^ 1u) * 0x8000;
    u32 a = vb.vip.brta, b = vb.vip.brtb, c = a + b + vb.vip.brtc, x, y, last = 0xFFFFFFFF;
    u8 level[4] = { 0, 0, 0, 0 };
    if ((vb.vip.dpctrl & (SHOW | SYNC)) != (SHOW | SYNC)) {
        memset(vb_eye[eye], 0, sizeof vb_eye[eye]);
        return;
    }
    for (x = 0; x < VB_W; x++, from += 64) {
        u32 times = (vram16(0x3DC00 + eye * 0x200 + (175 - x / 4) * 2) >> 8) + 1;
        if (times != last) {
            level[1] = brightness(a * times);
            level[2] = brightness(b * times);
            level[3] = brightness(c * times);
            last = times;
        }
        for (y = 0; y < VB_H; y++)
            vb_eye[eye][y * VB_W + x] = level[from[y >> 2] >> (y & 3) * 2 & 3];
    }
}

/* ---- Time ---- */

static void raise(u32 bits) { vb.vip.intpnd |= (u16)bits; }

static void begin_row(void) {
    VbVip *v = &vb.vip;
    if (v->row == v->sbcmp) raise(INT_ROW);
    v->row_start = v->row_end;
    v->row_end += (s32)draw_row(v->row);
}

/* A game frame: time to draw the next picture into the other buffer. */
static void begin_game_frame(void) {
    VbVip *v = &vb.vip;
    v->wait = v->frmcyc;
    raise(INT_GAME);
    if (v->drawing) {
        v->overtime = 1;
        raise(INT_LATE);
        return;
    }
    v->overtime = 0;
    if (!v->xpen) return;
    v->drawing = 1;
    v->buffer ^= 1;
    v->row = 0;
    v->row_end = vb.now;
    begin_row();
}

/* The frame's fixed events: its start, then each eye's picture from 3 to 8
 * ms and from 13 to 18 ms. */
static const s32 step_time[6] = {
    0, 3 * VB_MS, 8 * VB_MS, 13 * VB_MS, 18 * VB_MS, VB_NEVER
};

static void frame_step(void) {
    VbVip *v = &vb.vip;
    u32 on = (v->dpctrl & (SHOW | SYNC)) == (SHOW | SYNC);
    switch (v->step++) {
    case 0:
        raise(INT_FRAME);
        if (v->wait) v->wait--; else begin_game_frame();
        break;
    case 1:
        show_eye(0);
        v->busy_eye = on ? 1 : 0;
        break;
    case 2:
        v->busy_eye = 0;
        if (on) raise(INT_LEFT_DONE);
        break;
    case 3:
        show_eye(1);
        v->busy_eye = on ? 2 : 0;
        break;
    default:
        v->busy_eye = 0;
        if (on) raise(INT_RIGHT_DONE);
        break;
    }
}

s32 vb_vip_next(void) {
    s32 step = step_time[vb.vip.step];
    return step < vb.vip.row_end ? step : vb.vip.row_end;
}

void vb_vip_event(void) {
    VbVip *v = &vb.vip;
    if (step_time[v->step] <= vb.now) frame_step();
    if (v->row_end > vb.now) return;
    if (++v->row < VB_H / 8) {
        begin_row();
    } else {
        v->drawing = 0;
        v->row_end = v->row_start = VB_NEVER;
        raise(INT_DRAWN);
    }
}

/* ---- Registers ---- */

static u32 display_status(void) {
    const VbVip *v = &vb.vip;
    u32 busy = v->busy_eye ? v->busy_eye << (v->buffer ? 2 : 4) : 0;
    return v->dpctrl | (vb.now < 10 * VB_MS ? 0x80 : 0) | 0x40 | busy;
}

static u32 drawing_status(void) {
    const VbVip *v = &vb.vip;
    u32 s = v->xpen ? 2 : 0;
    if (v->overtime) s |= 0x10;
    if (!v->drawing) return s;
    if (vb.now - v->row_start < 56 * 20) s |= 0x8000;
    return s | (u32)v->row << 8 | (v->buffer ? 8 : 4);
}

static u32 register_read(u32 a) {
    const VbVip *v = &vb.vip;
    switch (a) {
    case 0x00: return v->intpnd;
    case 0x02: return v->intenb;
    case 0x20: return display_status();
    case 0x24: return v->brta;
    case 0x26: return v->brtb;
    case 0x28: return v->brtc;
    case 0x2A: return v->rest;
    case 0x2E: return v->frmcyc;
    case 0x30: return 0xAFAF;           /* where the table of columns starts */
    case 0x40: return drawing_status();
    case 0x44: return 2;                /* the chip's version */
    case 0x48: case 0x4A: case 0x4C: case 0x4E: return v->spt[a >> 1 & 3];
    case 0x60: case 0x62: case 0x64: case 0x66: return v->gplt[a >> 1 & 3];
    case 0x68: case 0x6A: case 0x6C: case 0x6E: return v->jplt[a >> 1 & 3];
    case 0x70: return v->bkcol;
    default: return 0;
    }
}

static void register_write(u32 a, u32 value) {
    VbVip *v = &vb.vip;
    u16 w = (u16)value;
    switch (a) {
    case 0x02: v->intenb = w & 0xE01F; break;
    case 0x04: v->intpnd &= (u16)~w; break;
    case 0x22:
        v->dpctrl = w & 0x702;
        if (w & 1) {
            v->intenb &= 0x6000;
            v->intpnd &= 0x6000;
        }
        break;
    case 0x24: v->brta = w & 0xFF; break;
    case 0x26: v->brtb = w & 0xFF; break;
    case 0x28: v->brtc = w & 0xFF; break;
    case 0x2A: v->rest = w & 0xFF; break;
    case 0x2E: v->frmcyc = w & 15; break;
    case 0x42:
        v->xpen = w >> 1 & 1;
        v->sbcmp = w >> 8 & 31;
        if (w & 1) {
            v->xpen = v->drawing = v->overtime = 0;
            v->row_end = v->row_start = VB_NEVER;
            v->intenb &= 0x1FFF;
            v->intpnd &= 0x1FFF;
        }
        break;
    case 0x48: case 0x4A: case 0x4C: case 0x4E: v->spt[a >> 1 & 3] = w & 0x3FF; break;
    case 0x60: case 0x62: case 0x64: case 0x66: v->gplt[a >> 1 & 3] = w & 0xFC; break;
    case 0x68: case 0x6A: case 0x6C: case 0x6E: v->jplt[a >> 1 & 3] = w & 0xFC; break;
    case 0x70: v->bkcol = w & 3; break;
    default: break;
    }
    vb_until = 0;
}

/* The characters' addresses, where all of them follow each other, as the
 * places in memory they stand for. */
static inline u32 char_address(u32 a) { return (a >> 13 & 3) << 15 | 0x6000 | (a & 0x1FFE); }

u32 vb_vip_read(u32 a) {
    a &= 0x7FFFE;
    if (a < 0x40000) return vram16(a);
    if (a >= 0x78000) return vram16(char_address(a));
    if (a >= 0x5E000 && a < 0x60000) return register_read(a >= 0x5F800 ? a - 0x5F800 : 0xFFFF);
    return 0;
}

void vb_vip_write(u32 a, u32 v) {
    a &= 0x7FFFE;
    if (a < 0x40000) put16(vb.vram + a, v);
    else if (a >= 0x78000) put16(vb.vram + char_address(a), v);
    else if (a >= 0x5F800 && a < 0x60000) register_write(a - 0x5F800, v);
}
