/*
 * gba_ppu.c — the picture: line timing and interrupts, and a renderer that
 * draws each line at its start from the registers, VRAM, palette and OAM.
 * It covers the tiled modes 0-2 (text and affine backgrounds), the bitmap
 * modes 3-5, normal and affine sprites, the three windows and the blending
 * effects, and mosaic.
 */
#include "gba.h"

enum { L_BG0, L_BG1, L_BG2, L_BG3, L_OBJ, L_BD };

u8 gba_framebuffer[GBA_W * GBA_H * 4];

/* Each layer's line: a 15-bit color with bit 15 set where something is
 * drawn. */
static u16 layer[5][GBA_W];
static u8 obj_prio[GBA_W], obj_semi[GBA_W], obj_window[GBA_W];
static u32 any_semi, any_window;    /* the line's sprites have some of each */

static inline u16 half_at(const u8 *p) {
    u16 v;
    __builtin_memcpy(&v, p, 2);
    return v;
}
static inline u16 pal(u32 index) { return half_at(&g.palette[index * 2]) & 0x7FFF; }
static inline u16 vram16(u32 o) { return half_at(&g.vram[o]); }

/* ------------------------------------------------------------ backgrounds */

/* Eight pixels of a tile, leftmost first: 8 bits each or 4. */
static inline u64 tile_pixels(u32 addr, u32 wide, u32 flip) {
    u64 v;
    if (wide) {
        __builtin_memcpy(&v, &g.vram[addr], 8);
    } else {
        u32 four;
        __builtin_memcpy(&four, &g.vram[addr], 4);
        v = four;                               /* a byte for each 4 bits */
        v = (v | v << 16) & 0x0000FFFF0000FFFFull;
        v = (v | v << 8) & 0x00FF00FF00FF00FFull;
        v = (v | v << 4) & 0x0F0F0F0F0F0F0F0Full;
    }
    return flip ? __builtin_bswap64(v) : v;
}

/* A background of tiles that scrolls. */
static void draw_text_bg(u32 bg, u32 line) {
    u32 cnt = io16(0x08 + bg * 2);
    u32 char_base = ((cnt >> 2) & 3) * 0x4000, wide = (cnt >> 7) & 1, size = cnt >> 14,
        bytes = wide ? 64 : 32;
    u32 hofs = io16(0x10 + bg * 4) & 0x1FF,
        y = (line + (io16(0x12 + bg * 4) & 0x1FF)) & ((size & 2) ? 511 : 255);
    /* Maps of 32 x 32 tiles: the one below comes after the one or two side
     * by side. */
    u32 map = ((cnt >> 8) & 31) * 0x800 + (y >> 8) * ((size & 1) ? 0x1000 : 0x800)
        + ((y & 255) >> 3) * 64;
    u32 column = hofs >> 3, i;
    s32 x = -(s32)(hofs & 7);
    u16 *out = layer[bg];
    for (; x < GBA_W; x += 8, column++) {
        u32 entry = vram16(map + ((size & 1) && (column & 32) ? 0x800 : 0) + (column & 31) * 2);
        u32 addr = char_base + (entry & 0x3FF) * bytes
            + ((entry & 0x800) ? 7 - (y & 7) : y & 7) * (bytes >> 3);
        u32 bank = wide ? 0 : (entry >> 12) * 16;
        u64 px = addr < 0x10000 ? tile_pixels(addr, wide, entry & 0x400) : 0;
        if (x >= 0 && x <= GBA_W - 8) {
            if (!px) { memset(&out[x], 0, 16); continue; }
            for (i = 0; i < 8; i++, px >>= 8)
                out[x + (s32)i] = (px & 0xFF) ? pal(bank + (px & 0xFF)) | 0x8000 : 0;
        } else {
            for (i = 0; i < 8; i++, px >>= 8)
                if (x + (s32)i >= 0 && x + (s32)i < GBA_W)
                    out[x + (s32)i] = (px & 0xFF) ? pal(bank + (px & 0xFF)) | 0x8000 : 0;
        }
    }
}

/* Affine and bitmap backgrounds sample through the rotation/scaling matrix. */
static void draw_affine_bg(u32 bg, u32 mode, u32 mosaic_rows) {
    u32 i = bg - 2, x;
    u32 cnt = io16(0x08 + bg * 2);
    s32 pa = (s16)io16(0x20 + i * 16), pc = (s16)io16(0x24 + i * 16);
    s32 pb = (s16)io16(0x22 + i * 16), pd = (s16)io16(0x26 + i * 16);
    /* Vertical mosaic: the line repeats the first line of its block. */
    s32 rx = g.bg_ref_x[i] - (s32)mosaic_rows * pb, ry = g.bg_ref_y[i] - (s32)mosaic_rows * pd;
    u16 *out = layer[bg];
    u32 char_base = ((cnt >> 2) & 3) * 0x4000, screen_base = ((cnt >> 8) & 31) * 0x800;
    u32 size = 128u << ((cnt >> 14) & 3), wrap = (cnt >> 13) & 1;
    u32 frame = (g.io[0] & 0x10) ? 0xA000 : 0;
    for (x = 0; x < GBA_W; x++, rx += pa, ry += pc) {
        s32 tx = rx >> 8, ty = ry >> 8;
        if (mode >= 3) {
            u32 w = mode == 5 ? 160 : 240, h = mode == 5 ? 128 : 160;
            if (tx < 0 || ty < 0 || (u32)tx >= w || (u32)ty >= h) { out[x] = 0; continue; }
            if (mode == 4) {
                u32 idx = g.vram[frame + (u32)ty * 240 + (u32)tx];
                out[x] = idx ? (pal(idx) | 0x8000) : 0;
            } else {
                u32 base = mode == 5 ? frame : 0;
                out[x] = (vram16(base + ((u32)ty * w + (u32)tx) * 2) & 0x7FFF) | 0x8000;
            }
            continue;
        }
        if (wrap) { tx &= (s32)size - 1; ty &= (s32)size - 1; }
        else if (tx < 0 || ty < 0 || (u32)tx >= size || (u32)ty >= size) { out[x] = 0; continue; }
        {
            u32 tile = g.vram[screen_base + ((u32)ty >> 3) * (size >> 3) + ((u32)tx >> 3)];
            u32 addr = char_base + tile * 64 + ((u32)ty & 7) * 8 + ((u32)tx & 7), idx;
            if (addr >= 0x10000) { out[x] = 0; continue; }
            idx = g.vram[addr];
            out[x] = idx ? (pal(idx) | 0x8000) : 0;
        }
    }
}

/* ----------------------------------------------------------------- sprites */

/* Sprite sizes by shape (square, wide, tall) and size. */
static const u8 obj_w[3][4] = { { 8, 16, 32, 64 }, { 16, 32, 32, 64 }, { 8, 8, 16, 32 } };
static const u8 obj_h[3][4] = { { 8, 16, 32, 64 }, { 8, 8, 16, 32 }, { 16, 32, 32, 64 } };

/* Horizontal mosaic: each pixel repeats the first of its block. */
static void mosaic_row(u16 *row, u32 width) {
    u32 x;
    if (width < 2) return;
    for (x = 0; x < GBA_W; x++) row[x] = row[x - x % width];
}

/* Earlier sprites win ties; a lower priority number wins outright. */
static inline void put_object(s32 x, u16 color, u32 prio, u32 mode) {
    if (mode == 2) {
        obj_window[x] = 1;
        any_window = 1;
        return;
    }
    if ((layer[L_OBJ][x] & 0x8000) && prio >= obj_prio[x]) return;
    layer[L_OBJ][x] = color | 0x8000;
    obj_prio[x] = (u8)prio;
    obj_semi[x] = mode == 1;
    any_semi |= mode;
}

/* All sprites on a line, into one layer. */
static void draw_objects(u32 line) {
    u32 n, one_d = (g.io[0] >> 6) & 1, bitmap = (g.io[0] & 7) >= 3;
    u32 mos_w = (g.io[0x4D] & 15) + 1, mos_h = (g.io[0x4D] >> 4) + 1;
    memset(layer[L_OBJ], 0, sizeof layer[L_OBJ]);
    memset(obj_semi, 0, sizeof obj_semi);
    memset(obj_window, 0, sizeof obj_window);
    any_semi = any_window = 0;
    if (!(g.io[1] & 0x10)) return;
    for (n = 0; n < 128; n++) {
        u32 a0 = (u32)g.oam[n * 8] | (u32)g.oam[n * 8 + 1] << 8;
        u32 a1 = (u32)g.oam[n * 8 + 2] | (u32)g.oam[n * 8 + 3] << 8;
        u32 a2 = (u32)g.oam[n * 8 + 4] | (u32)g.oam[n * 8 + 5] << 8;
        u32 affine = (a0 >> 8) & 1, shape = (a0 >> 14) & 3, size = (a1 >> 14) & 3,
            mode = (a0 >> 10) & 3;
        u32 w, h, bw, bh, color256 = (a0 >> 13) & 1, prio = (a2 >> 10) & 3, tile = a2 & 0x3FF,
                          row_tiles;
        s32 y, x, dy, i;
        s32 pa = 256, pb = 0, pc = 0, pd = 256;
        if (!affine && (a0 & 0x200)) continue;          /* hidden */
        if (shape == 3 || mode == 3) continue;
        w = obj_w[shape][size]; h = obj_h[shape][size];
        bw = w; bh = h;
        if (affine && (a0 & 0x200)) { bw *= 2; bh *= 2; }   /* double size */
        y = (s32)(a0 & 0xFF);
        if (y + (s32)bh > 256) y -= 256;
        dy = (s32)line - y;
        if (dy < 0 || dy >= (s32)bh) continue;
        if (a0 & 0x1000) {                               /* mosaic */
            dy -= (s32)(line % mos_h);
            if (dy < 0) dy = 0;
        }
        if (bitmap && tile < 512) continue;              /* that VRAM holds the bitmap */
        x = (s32)(a1 & 0x1FF);
        if (x >= 240) x -= 512;
        if (affine) {
            u32 p = ((a1 >> 9) & 31) * 32;
            pa = (s16)(g.oam[p + 6] | g.oam[p + 7] << 8);
            pb = (s16)(g.oam[p + 14] | g.oam[p + 15] << 8);
            pc = (s16)(g.oam[p + 22] | g.oam[p + 23] << 8);
            pd = (s16)(g.oam[p + 30] | g.oam[p + 31] << 8);
        }
        row_tiles = one_d ? (w >> 3) * (color256 ? 2 : 1) : 32;
        if (!affine && !(a0 & 0x1000)) {                 /* plain: by tiles */
            u32 row = (u32)((a1 & 0x2000) ? (s32)h - 1 - dy : dy), k, wide = color256 != 0;
            u32 bank = 256 + (wide ? 0 : (a2 >> 12) * 16);
            for (k = 0; k < w >> 3; k++, x += 8) {
                u32 column = (a1 & 0x1000) ? (w >> 3) - 1 - k : k;
                u32 t = (wide ? (tile & ~1u) + column * 2 : tile + column) + (row >> 3) * row_tiles;
                u32 addr = 0x10000 + (t & 0x3FF) * 32 + (row & 7) * (wide ? 8 : 4);
                u64 px;
                if (x <= -8 || x >= GBA_W) continue;
                for (i = 0, px = tile_pixels(addr, wide, a1 & 0x1000); px; i++, px >>= 8)
                    if ((px & 0xFF) && x + i >= 0 && x + i < GBA_W)
                        put_object(x + i, pal(bank + (px & 0xFF)), prio, mode);
            }
            continue;
        }
        for (i = 0; i < (s32)bw; i++) {
            s32 sx = x + i, tx, ty, si = i;
            u32 addr, idx;
            u16 color;
            if (sx < 0 || sx >= GBA_W) continue;
            if (a0 & 0x1000) {                           /* mosaic */
                si = i - (s32)((u32)sx % mos_w);
                if (si < 0) si = 0;
            }
            if (affine) {
                s32 cx = si - (s32)bw / 2, cy = dy - (s32)bh / 2;
                tx = ((pa * cx + pb * cy) >> 8) + (s32)w / 2;
                ty = ((pc * cx + pd * cy) >> 8) + (s32)h / 2;
                if (tx < 0 || ty < 0 || tx >= (s32)w || ty >= (s32)h) continue;
            } else {
                tx = (a1 & 0x1000) ? (s32)w - 1 - si : si;
                ty = (a1 & 0x2000) ? (s32)h - 1 - dy : dy;
            }
            if (color256) {
                u32 t = (tile & ~1u) + (u32)(ty >> 3) * row_tiles + (u32)(tx >> 3) * 2;
                addr = 0x10000 + (t & 0x3FF) * 32 + (u32)(ty & 7) * 8 + (u32)(tx & 7);
                idx = g.vram[addr];
                if (!idx) continue;
                color = pal(256 + idx);
            } else {
                u32 t = tile + (u32)(ty >> 3) * row_tiles + (u32)(tx >> 3);
                addr = 0x10000 + (t & 0x3FF) * 32 + (u32)(ty & 7) * 4 + (u32)((tx & 7) >> 1);
                idx = (g.vram[addr] >> ((tx & 1) * 4)) & 15;
                if (!idx) continue;
                color = pal(256 + (a2 >> 12) * 16 + idx);
            }
            put_object(sx, color, prio, mode);
        }
    }
}

/* ---------------------------------------------------------------- compose */

/* A window's edges; it wraps round when the first is past the second. */
static u32 in_range(u32 v, u32 lo, u32 hi) {
    return lo <= hi ? (v >= lo && v < hi) : (v >= lo || v < hi);
}

/* The three effects. eva, evb and y are in sixteenths. */
static u16 blend_alpha(u16 a, u16 b, u32 eva, u32 evb) {
    u32 r = ((a & 31) * eva + (b & 31) * evb) >> 4;
    u32 gg = (((a >> 5) & 31) * eva + ((b >> 5) & 31) * evb) >> 4;
    u32 bb = (((a >> 10) & 31) * eva + ((b >> 10) & 31) * evb) >> 4;
    if (r > 31) r = 31;
    if (gg > 31) gg = 31;
    if (bb > 31) bb = 31;
    return (u16)(r | gg << 5 | bb << 10);
}

static u16 brighten(u16 c, u32 y) {
    u32 r = c & 31, gg = (c >> 5) & 31, b = (c >> 10) & 31;
    r += ((31 - r) * y) >> 4; gg += ((31 - gg) * y) >> 4; b += ((31 - b) * y) >> 4;
    return (u16)(r | gg << 5 | b << 10);
}

static u16 darken(u16 c, u32 y) {
    u32 r = c & 31, gg = (c >> 5) & 31, b = (c >> 10) & 31;
    r -= (r * y) >> 4; gg -= (gg * y) >> 4; b -= (b * y) >> 4;
    return (u16)(r | gg << 5 | b << 10);
}

/* The two topmost layers at each pixel, and which they are. */
static u16 top[GBA_W], second[GBA_W];
static u8 top_id[GBA_W], second_id[GBA_W], shown[GBA_W];

/* What the windows show at each pixel: bits 0-4 the layers, 5 the effects. */
static void window_line(u32 line, u32 windows) {
    u32 x, w;
    memset(shown, g.io[0x4A], GBA_W);
    if ((windows & 4) && any_window)
        for (x = 0; x < GBA_W; x++)
            if (obj_window[x]) shown[x] = g.io[0x4B];
    for (w = 2; w--;) {                 /* window 0 goes over window 1 */
        u32 x1 = g.io[0x41 + w * 2], x2 = g.io[0x40 + w * 2];
        if (!(windows & (1u << w)) || !in_range(line, g.io[0x45 + w * 2], g.io[0x44 + w * 2]))
            continue;
        for (x = 0; x < GBA_W; x++) if (in_range(x, x1, x2)) shown[x] = g.io[0x48 + w];
    }
}

/* Puts a layer over what is there. Where the windows hide it, or a sprite
 * has another priority, it isn't. */
static void put_layer(u32 id, u32 prio, u32 windows, u32 two) {
    const u16 *in = layer[id];
    u32 x, bit = 1u << id;
    for (x = 0; x < GBA_W; x++) {
        if (!(in[x] & 0x8000) || (windows && !(shown[x] & bit))
            || (id == L_OBJ && obj_prio[x] != prio))
            continue;
        if (two) { second[x] = top[x]; second_id[x] = top_id[x]; }
        top[x] = in[x];
        top_id[x] = (u8)id;
    }
}

/* Draws a line from pixel `from` to its end. */
static void render_line(u32 line, u32 from) {
    u32 dispcnt = io16(0x00), mode = dispcnt & 7, x, bg, p;
    u32 enabled = (dispcnt >> 8) & 0x1F, bg_prio[4];
    u32 windows = (dispcnt >> 13) & 7;
    u32 bldcnt = io16(0x50), bmode = (bldcnt >> 6) & 3, two;
    u32 eva = io16(0x52) & 31, evb = (io16(0x52) >> 8) & 31, evy = io16(0x54) & 31;
    u8 *row = gba_framebuffer + line * GBA_W * 4;
    if (eva > 16) eva = 16;
    if (evb > 16) evb = 16;
    if (evy > 16) evy = 16;
    if (dispcnt & 0x80) {                    /* forced blank: white */
        memset(row + from * 4, 0xFF, (GBA_W - from) * 4);
        return;
    }
    /* Which backgrounds exist in this mode. */
    if (mode == 1) enabled &= 0x17;
    else if (mode == 2) enabled &= 0x1C;
    else if (mode >= 3) enabled &= 0x14;
    for (bg = 0; bg < 4; bg++) {
        u32 cnt = io16(0x08 + bg * 2), mosaic = (cnt >> 6) & 1;
        u32 mos_w = (g.io[0x4C] & 15) + 1, mos_h = (g.io[0x4C] >> 4) + 1;
        bg_prio[bg] = cnt & 3;
        if (!(enabled & (1u << bg))) continue;
        if (mode == 0 || (mode == 1 && bg < 2))
            draw_text_bg(bg, mosaic ? line - line % mos_h : line);
        else draw_affine_bg(bg, mode, mosaic ? line % mos_h : 0);
        if (mosaic) mosaic_row(layer[bg], mos_w);
    }
    draw_objects(line);
    if (windows) window_line(line, windows);

    /* From the back: of one priority, sprites over backgrounds and those over
       the higher-numbered ones. What is underneath matters only to a blend. */
    two = any_semi || (bmode == 1 && (bldcnt & 0x3F));
    for (x = 0; x < GBA_W; x++) top[x] = pal(0);
    memset(top_id, L_BD, GBA_W);
    if (two) { memcpy(second, top, sizeof second); memset(second_id, L_BD, GBA_W); }
    for (p = 4; p--;) {
        for (bg = 4; bg--;)
            if ((enabled & (1u << bg)) && bg_prio[bg] == p) put_layer(bg, p, windows, two);
        if (enabled & 0x10) put_layer(L_OBJ, p, windows, two);
    }
    if (two || (bmode >= 2 && (bldcnt & 0x3F))) {
        for (x = from; x < GBA_W; x++) {
            u32 id = top_id[x], over = two && (bldcnt >> 8 & 1u << second_id[x]);
            u16 c = top[x] & 0x7FFF;
            if (windows && !(shown[x] & 0x20)) continue;
            if (id == L_OBJ && obj_semi[x] && over)
                top[x] = blend_alpha(c, second[x] & 0x7FFF, eva, evb);
            else if (bldcnt & (1u << id)) {
                if (bmode == 1 && over) top[x] = blend_alpha(c, second[x] & 0x7FFF, eva, evb);
                else if (bmode == 2) top[x] = brighten(c, evy);
                else if (bmode == 3) top[x] = darken(c, evy);
            }
        }
    }
    for (x = from; x < GBA_W; x++) {        /* 5 bits of each color to 8 */
        u32 c = top[x], v = (c & 0x1F) | (c & 0x3E0) << 3 | (c & 0x7C00) << 6;
        v = v << 3 | (v >> 2 & 0x070707) | 0xFF000000u;
        __builtin_memcpy(row + x * 4, &v, 4);
    }
}

/* A line is drawn whole as it starts. When a display register is written
 * while it is being shown, the rest of the line is drawn again with the new
 * value, once for all the writes at one pixel: redraw_from is where that
 * will start, or none is waiting. */
#define NONE 0xFFFFu
#define FIRST_PIXEL 46u                 /* the cycle of a line's first pixel; then one each 4 */
static u32 redraw_from = NONE;

/* Moves the affine backgrounds' start points on by lines. */
static void step_refs(s32 by) {
    g.bg_ref_x[0] += by * (s16)io16(0x22); g.bg_ref_y[0] += by * (s16)io16(0x26);
    g.bg_ref_x[1] += by * (s16)io16(0x32); g.bg_ref_y[1] += by * (s16)io16(0x36);
}

/* Draws the rest of this line again from where a register changed. */
static void redraw(void) {
    if (redraw_from == NONE) return;
    step_refs(-1);                      /* back to this line's */
    render_line(g.vcount, redraw_from);
    step_refs(1);
    redraw_from = NONE;
}

/* Called before a display register changes. The affine registers aren't
 * among them: they take effect on the next line. */
void ppu_before_write(u32 off, u32 v) {
    u32 x;
    if (off >= 0x56 || off == 4 || off == 6 || (off >= 0x20 && off < 0x40)) return;
    if (g.vcount >= GBA_H || g.line_cycle >= GBA_HDRAW_CYCLES || io16(off) == (v & 0xFFFF)) return;
    x = g.line_cycle < FIRST_PIXEL ? 0 : (g.line_cycle - FIRST_PIXEL) / 4;
    if (redraw_from != NONE && redraw_from != x) redraw();
    redraw_from = x;
}

/* ----------------------------------------------------------------- timing */

/* The start points as the registers have them, for a new frame. */
static void latch_refs(void) {
    u32 i;
    for (i = 0; i < 2; i++) {
        g.bg_ref_x[i] = (s32)(io32(0x28 + i * 16) << 4) >> 4;
        g.bg_ref_y[i] = (s32)(io32(0x2C + i * 16) << 4) >> 4;
    }
}

static void set_stat(u32 bit, u32 on) {
    if (on) g.io[4] |= (u8)bit; else g.io[4] &= (u8)~bit;
}

/* V-Blank starts at line 160. Its flag is off again on the last line, 227. */
static void start_line(void) {
    u32 lyc = g.io[5];
    set_stat(4, g.vcount == lyc);
    if (g.vcount == lyc && (g.io[4] & 0x20)) irq_raise(IRQ_VCOUNT);
    if (g.vcount == 160) {
        set_stat(1, 1);
        if (g.io[4] & 0x08) irq_raise(IRQ_VBLANK);
        latch_refs();
        dma_trigger(1);
        g.frame_done = 1;
    } else if (g.vcount == 227) {
        set_stat(1, 0);
    }
    if (g.vcount < GBA_H) {
        render_line(g.vcount, 0);
        step_refs(1);
    }
}

/* At power-on the screen starts at line 0. Without the BIOS (from_bios 0)
 * the game starts where the BIOS hands over on the hardware: cycle 826 of
 * line 126, the one position that fits the hardware test programs (alyosha's
 * start_up, Internal_Cycle_DMA_Mul and DMA_pause_timing). */
void ppu_reset(u32 from_bios) {
    g.line_cycle = from_bios ? 0 : 826;
    redraw_from = NONE;
    g.vcount = from_bios ? 0 : 126;
    latch_refs();
    if (from_bios) start_line();
}

/* Cycles until the next line event, so idle time can be skipped. */
u32 ppu_next_event(void) {
    if (g.line_cycle < GBA_HDRAW_CYCLES) return GBA_HDRAW_CYCLES - g.line_cycle;
    return GBA_LINE_CYCLES - g.line_cycle;
}

/* Moves the picture on, from one event to the next. */
void ppu_run(u32 cycles) {
    while (cycles) {
        u32 next = ppu_next_event(), n = cycles < next ? cycles : next;
        g.line_cycle += n;
        cycles -= n;
        if (g.line_cycle == GBA_HDRAW_CYCLES) {
            redraw();
            set_stat(2, 1);         /* H-Blank flag */
            if (g.io[4] & 0x10) irq_raise(IRQ_HBLANK);
            if (g.vcount < GBA_H) dma_trigger(2);
        } else if (g.line_cycle >= GBA_LINE_CYCLES) {
            g.line_cycle = 0;
            set_stat(2, 0);
            g.vcount = g.vcount + 1 == GBA_LINES ? 0 : g.vcount + 1;
            start_line();
        }
    }
}
