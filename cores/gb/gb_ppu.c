/*
 * gb_ppu.c — the picture processor. Timing is modelled per line with exact
 * mode boundaries (OAM scan, drawing, H-Blank, V-Blank); each line is drawn
 * in one go when its drawing period ends, unless the game writes a register
 * while it is being drawn: then dot by dot, up to each write (see "Drawing
 * dot by dot").
 */
#include "gb.h"

/* The monochrome screen's four shades, white to black. The player colors
 * them. */
static const u8 dmg_shade[4] = { 0xFF, 0xAA, 0x55, 0x00 };

static int lcd_on(void) { return (g.lcdc & 0x80) != 0; }

/* LY as the CPU sees it: on line 153 it reads 0 after the first 4 dots. */
static u8 ly_reg(void) {
    if (!lcd_on()) return 0;
    if (g.ly == 153 && g.dot >= 4) return 0;
    return g.ly;
}

/* STAT sources: bit 3 H-Blank, bit 4 V-Blank, bit 5 OAM scan, bit 6 LY=LYC.
 * The LY=LYC flag is a latch: it updates only while the screen is on, and
 * keeps its value while the screen is off. */
static void compare_lyc(void) {
    if (lcd_on()) g.lyc_flag = ly_reg() == g.lyc;
}

/* The STAT interrupt comes when the line made of all enabled sources rises. */
static void update_stat(int extra) {
    int line;
    if (lcd_on()) {
        line = ((g.stat & 0x40) && g.lyc_flag) || ((g.stat & 0x08) && g.mode == 0) ||
               ((g.stat & 0x10) && g.mode == 1) ||
               ((g.stat & 0x20) && g.mode == 2 && !(g.ly == 0 && g.dot < 4)) || extra;
    } else {
        line = (g.stat & 0x40) && g.lyc_flag;
    }
    if (line && !g.stat_line) g.iflag |= INT_STAT;
    g.stat_line = (u8)line;
}

/* Whether the CPU can reach video memory now. */
int ppu_vram_blocked(void) { return lcd_on() && (g.mode == 3 || g.vram_lock); }
int ppu_oam_blocked(void) { return lcd_on() && (g.mode == 2 || g.mode == 3 || g.oam_lock); }
/* Writes lock differently from reads (mooneye ppu/lcdon_write_timing): VRAM
 * only while drawing; OAM while drawing and during the OAM scan except its
 * last 4 dots. */
int ppu_vram_write_blocked(void) { return lcd_on() && g.mode == 3; }
int ppu_oam_write_blocked(void) {
    return lcd_on() && (g.mode == 3 || (g.mode == 2 && !g.vram_lock));
}

#define RGB(r, g, b) ((u16)((r) | (g) << 5 | (b) << 10))

/* The registers and memory as the boot ROM leaves them. */
void ppu_reset(void) {
    g.lcdc = 0x91;
    g.stat = 0x00;
    g.scy = 0;
    g.scx = 0;
    g.lyc = 0;
    g.bgp = 0xFC;
    g.obp0 = 0xFF;
    g.obp1 = 0xFF;
    g.wy = 0;
    g.wx = 0;
    /* The boot ROM hands over near the end of the last V-Blank line. */
    g.ly = 153;
    g.dot = 400;
    g.mode = 1;
    g.stat_line = 0;
    g.window_line = 0;
    g.wy_hit = 0;
    g.lcd_on_line = 0;
    g.first_frame = 0;
    g.mode3_end = 252;
    g.bcps = 0; g.ocps = 0; g.opri = g.cgb ? 0 : 1;
    memset(g.bg_pal, 0xFF, sizeof g.bg_pal);
    memset(g.obj_pal, 0xFF, sizeof g.obj_pal);
    if (!gm.hw) { memset(g.bg_pal, 0, sizeof g.bg_pal); memset(g.obj_pal, 0, sizeof g.obj_pal); }
    else if (!g.cgb) {
        /* Color hardware running a monochrome game, with no boot ROM to choose
           its colors: a set of our own. */
        static const u16 bg[4] = { RGB(31, 31, 30), RGB(16, 25, 17), RGB(5, 14, 18), RGB(2, 3, 6) };
        static const u16 obj[8] = { RGB(31, 31, 31), RGB(31, 20, 14), RGB(21, 7, 7), RGB(3, 1, 2),
                                    RGB(31, 31, 31), RGB(17, 22, 31), RGB(8, 9, 23), RGB(1, 1, 4) };
        int i;
        g.bcps = 0x88; g.ocps = 0x90;      /* where the boot ROM leaves them */
        for (i = 0; i < 4; i++) {
            g.bg_pal[i * 2] = (u8)bg[i];
            g.bg_pal[i * 2 + 1] = (u8)(bg[i] >> 8);
        }
        for (i = 0; i < 8; i++) {
            g.obj_pal[i * 2] = (u8)obj[i];
            g.obj_pal[i * 2 + 1] = (u8)(obj[i] >> 8);
        }
    }
    if (!gm.hw && !gm.boot && !gm.sgb) {
        /* What the boot ROM leaves in video memory: the header's logo at
           twice its size, the (R) beside it, and their places on the map. */
        static const u8 r[8] = { 0x3C, 0x42, 0xB9, 0xA5, 0xB9, 0xA5, 0x42, 0x3C };
        u32 n, k;
        for (n = 0; n < 96; n++) {
            u32 half = gb_header[0x104 + n / 2] >> (n & 1 ? 0 : 4) & 15, wide = 0;
            for (k = 0; k < 4; k++) if (half >> k & 1) wide |= 3u << k * 2;
            g.vram[0x10 + n * 4] = g.vram[0x12 + n * 4] = (u8)wide;
        }
        for (k = 0; k < 8; k++) g.vram[0x190 + k * 2] = r[k];
        for (k = 0; k < 12; k++) {
            g.vram[0x1904 + k] = (u8)(k + 1);
            g.vram[0x1924 + k] = (u8)(k + 13);
        }
        g.vram[0x1910] = 0x19;
    }
    if (gm.boot) {                 /* at power-on, before the boot ROM */
        g.lcdc = 0;
        g.bgp = 0;
        g.obp0 = 0;
        g.obp1 = 0;
        g.opri = gm.hw ? 0 : 1;
        g.ly = 0; g.dot = 0; g.mode = 0;
    }
    compare_lyc();
    update_stat(0);
}

u8 gb_framebuffer[GB_W * GB_H * 4];

void ppu_blank_frame(void) {
    memset(gb_framebuffer, 0xFF, sizeof gb_framebuffer);
}

/* When a line's first dot is drawn, and how many dots after the machine
 * cycle of a register write each change shows, fitted to the tests. */
#define FIRST_DOT 91
#define TAIL 7                     /* pixels still to come when H-Blank starts */
#define LATE_LCDC 1
#define LATE_SCY 1
#define LATE_SCX 1
#define LATE_OBP 0
#define LATE_WX 2
#define LATE_BGP 0

/* ---- Drawing ---------------------------------------------------------- */

typedef struct { u8 y, x, tile, attr, index; } Sprite;

/* The OAM scan for the current line (end of mode 2). While OAM DMA runs the
 * scan reads $FF everywhere and finds no sprites (strikethrough test). */
static void oam_scan(void) {
    int h = (g.lcdc & 4) ? 16 : 8, n = 0, i;
    if (!g.dma_active) {
        for (i = 0; i < 40 && n < 10; i++) {
            const u8 *o = &g.oam[i * 4];
            int top = o[0] - 16;
            if (g.ly >= top && g.ly < top + h) {
                u8 *d = &g.line_sprites[n * 5];
                d[0] = o[0];
                d[1] = o[1];
                d[2] = o[2];
                d[3] = o[3];
                d[4] = (u8)i;
                n++;
            }
        }
    }
    g.line_sprite_count = (u8)n;
}

/* This line's sprites, in OAM order or by X (those at one X in OAM order). */
static int scan_sprites(Sprite out[10], int by_x) {
    int n = g.line_sprite_count, i, at;
    for (i = 0; i < n; i++) {
        const u8 *d = &g.line_sprites[i * 5];
        for (at = i; by_x && at && out[at - 1].x > d[1]; at--) out[at] = out[at - 1];
        out[at].y = d[0];
        out[at].x = d[1];
        out[at].tile = d[2];
        out[at].attr = d[3];
        out[at].index = d[4];
    }
    return n;
}

/* On a monochrome console bit 0 of LCDC turns the window off too. */
static int window_visible(void) {
    if (!(g.lcdc & 0x20) || !g.wy_hit || g.wx > 166) return 0;
    if (!g.cgb && !(g.lcdc & 1)) return 0;
    return 1;
}

/* Colors as the player's four bytes, red first: from a Color palette, or a
 * shade of gray through a palette register. */
static void put_rgb15(u8 *px, const u8 *pal, int entry) {
    u16 c = (u16)(pal[entry * 2] | pal[entry * 2 + 1] << 8);
    u8 r = c & 0x1F, gg = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;
    px[0] = (u8)(r << 3 | r >> 2);
    px[1] = (u8)(gg << 3 | gg >> 2);
    px[2] = (u8)(b << 3 | b >> 2);
    px[3] = 0xFF;
}

static void put_shade(u8 *px, u8 palette, int color) {
    u8 v = dmg_shade[(palette >> (color * 2)) & 3];
    px[0] = v;
    px[1] = v;
    px[2] = v;
    px[3] = 0xFF;
}

/* Two bitplane bytes of a tile row, from the given VRAM bank. */
static void tile_row(int bank, u16 tile_addr, int row, u8 *lo, u8 *hi) {
    u32 base = (u32)bank * 0x2000u + (u32)(tile_addr - 0x8000) + (u32)row * 2;
    *lo = g.vram[base];
    *hi = g.vram[base + 1];
}

/* Background tiles are numbered from $8000, or around $9000 as signed
 * numbers. */
static u16 bg_tile_addr(u8 tile_id) {
    if (g.lcdc & 0x10) return (u16)(0x8000 + tile_id * 16);
    return (u16)(0x9000 + (s8)tile_id * 16);
}

static u8 drew_window;             /* the last line drawn whole showed the window */

/* (__builtin_memcpy of a fixed size is a plain load and store.) */

/* A tile row's eight colors, leftmost first, a byte each from the lowest: the
 * bits of the two planes are spread out and put side by side. */
static u64 spread(u32 bits) {
    /* bit 7 to the first byte */
    u64 v = bits * 0x0101010101010101ull & 0x0102040810204080ull;
    return (v + 0x7F7F7F7F7F7F7F7Full) >> 7 & 0x0101010101010101ull;
}
static u32 mirror(u32 b) {
    b = (b >> 4 | b << 4) & 0xFF;
    b = (b >> 2 & 0x33) | (b & 0x33) << 2;
    return (b >> 1 & 0x55) | (b & 0x55) << 1;
}
static void row_colors(u8 *out, u32 lo, u32 hi, u32 flip) {
    u64 v;
    if (flip) { lo = mirror(lo); hi = mirror(hi); }
    v = spread(lo) | spread(hi) << 1;
    __builtin_memcpy(out, &v, 8);
}

/* One line of a tile map from pixel x to the end: 32 tiles across, starting
 * `from` pixels into it. A tile's color and attributes go into one byte:
 * bits 0-1 color, 2-4 palette, 7 "over sprites". */
static void map_line(u8 *line, int x, u32 from, u32 y, u32 map) {
    u32 row = (map ? 0x1C00 : 0x1800) + (y >> 3 & 31) * 32;
    x -= (int)(from & 7);
    for (; x < GB_W; x += 8, from += 8) {
        u32 at = row + (from >> 3 & 31), attr = g.cgb ? g.vram[0x2000 + at] : 0, k, extra;
        u8 lo, hi, color[8];
        tile_row(attr & 8 ? 1 : 0, bg_tile_addr(g.vram[at]), attr & 0x40 ? 7 - (y & 7) : y & 7, &lo,
            &hi);
        row_colors(color, lo, hi, attr & 0x20);
        extra = (attr & 7) << 2 | (attr & 0x80);
        if (x >= 0 && x <= GB_W - 8) {
            for (k = 0; k < 8; k++) line[x + (int)k] = (u8)(color[k] | extra);
        } else
            for (k = 0; k < 8; k++)
                if (x + (int)k >= 0 && x + (int)k < GB_W) line[x + (int)k] = (u8)(color[k] | extra);
    }
}

/* The colors of this line as pixels: 8 background palettes, then 8 for
 * sprites, 4 each (monochrome games: BGP, and OBP0 and OBP1). */
static void line_palettes(u32 *pal) {
    u32 i;
    for (i = 0; i < 64; i++) {
        u8 px[4];
        const u8 *ram = i < 32 ? g.bg_pal : g.obj_pal;
        u32 set = i >> 2 & 7, reg = i < 32 ? g.bgp : set ? g.obp1 : g.obp0;
        if (!g.cgb && set > (i < 32 ? 0u : 1u)) continue;
        if (g.cgb) put_rgb15(px, ram, (int)(i & 31));
        else if (gm.hw) put_rgb15(px, ram, (int)(set * 4 + (reg >> (i & 3) * 2 & 3)));
        else put_shade(px, (u8)reg, (int)(i & 3));
        __builtin_memcpy(&pal[i], px, 4);
    }
}

/* A whole line at once. */
static void render_line(void) {
    u8 *row = &gb_framebuffer[(u32)g.ly * GB_W * 4];
    /* the background, and the sprites: 0 or color, palette, bit 7 "behind" */
    u8 line[GB_W], tops[GB_W];
    u32 pal[64];
    Sprite spr[10];
    int n = (g.lcdc & 2) ? scan_sprites(spr, g.opri & 1) : 0, h = (g.lcdc & 4) ? 16 : 8, x, i,
        start = GB_W;
    line_palettes(pal);
    drew_window = 0;
    if (g.cgb || (g.lcdc & 1)) {
        if (window_visible()) start = g.wx < 7 ? 0 : g.wx - 7;
        if (start) map_line(line, 0, g.scx, (u32)(g.ly + g.scy) & 0xFF, g.lcdc & 0x08);
        if (start < GB_W) {
            map_line(line, start, g.wx < 7 ? 7u - g.wx : 0, g.window_line, g.lcdc & 0x40);
            g.window_line++;
            drew_window = 1;
        }
    } else {                        /* no background: white */
        memset(line, 0, sizeof line);
        if (gm.hw) put_rgb15((u8 *)pal, g.bg_pal, 0); else pal[0] = 0xFFFFFFFFu;
    }
    if (!n) {
        for (x = 0; x < GB_W; x++) __builtin_memcpy(&row[x * 4], &pal[line[x] & 31], 4);
        return;
    }
    memset(tops, 0, sizeof tops);
    /* the first sprite is drawn last, over the others */
    for (i = n - 1; i >= 0; i--) {
        const Sprite *s = &spr[i];
        int trow = g.ly - (s->y - 16), k;
        u32 extra = g.cgb ? (u32)(s->attr & 7) << 2 : (s->attr & 0x10) ? 4 : 0;
        u8 lo, hi, color[8];
        if (s->attr & 0x40) trow = h - 1 - trow;
        tile_row(g.cgb && (s->attr & 8), (u16)(0x8000 + (h == 16 ? s->tile & 0xFE : s->tile) * 16),
            trow, &lo, &hi);
        row_colors(color, lo, hi, s->attr & 0x20);
        extra |= s->attr & 0x80;
        for (k = 0; k < 8; k++) {
            x = s->x - 8 + k;
            if (color[k] && x >= 0 && x < GB_W) tops[x] = (u8)(color[k] | extra);
        }
    }
    {
        /* Which marks keep a sprite behind the background's colors 1 to 3. */
        u32 behind = !g.cgb || (g.lcdc & 1) ? 0x80 : 0;
        for (x = 0; x < GB_W; x++) {
            u32 b = line[x], o = tops[x];
            __builtin_memcpy(&row[x * 4],
                o && !((b & 3) && ((b | o) & behind)) ? &pal[32 + (o & 31)] : &pal[b & 31], 4);
        }
    }
}

/* ---- Drawing dot by dot -------------------------------------------------
 * How the console draws: a fetcher reads a tile's number and two bytes, two
 * dots each, into a queue of 8 pixels, and one pixel a dot leaves the queue
 * for the screen. A sprite stops the queue while its own bytes are read. A
 * line starts this way at its first register write during drawing, catching
 * up from the start of the line, whose registers haven't changed until
 * then. The behavior follows Pan Docs and the Mealybug Tearoom tests, and
 * the dot each write takes effect was fitted to those tests' photographs. */

/* The line being drawn. */
static struct {
    u8 active, done;               /* a line is drawn this way; all of it is out */
    u8 in_window, window_x;        /* drawing the window; its next column */
    u8 window_used, first;         /* it was drawn; none of it has left the queue yet */
    u8 extra;                      /* a white pixel is pushed in */
    u8 wx_new;                     /* WX changed on this dot */
    u8 step, wait;                 /* the fetcher's dot; dots of a pause left */
    u8 reading;                    /* the pause is for a sprite's bytes */
    u8 col, tile, attr, lo, hi;
    u8 bg_count, sprites, next;    /* pixels queued; this line's sprites, and the next to draw */
    u8 bg[8], bg_attr[8];
    u8 obj[8], obj_attr[8], obj_index[8];
    s16 x;                         /* the next pixel to leave the queue: -16 to 159 */
    u8 shown;                      /* pixels on the screen */
    s16 dot;                       /* the next dot to run, counted as g.dot */
    Sprite list[10];
} F;

/* Starts drawing the line dot by dot. */
static void dots_begin(void) {
    memset(&F, 0, sizeof F);
    F.active = 1;
    F.x = -16;
    F.bg_count = 8;                /* eight unseen pixels lead the line */
    F.dot = FIRST_DOT;
    F.sprites = (u8)scan_sprites(F.list, 1);
}

/* The fetcher's dot. With the queue empty, it puts its tile in. */
static void dots_fetch(void) {
    u32 row = F.in_window ? g.window_line : (u8)(g.ly + g.scy), y;
    switch (F.step) {
    case 0:                                        /* the column is settled a dot before the rest */
        F.col = (u8)(F.in_window ? F.window_x
            : F.x + 16 < 8 ? g.scx >> 3
            : (u32)(g.scx + F.x + 8) >> 3);
        break;
    case 1: {
        u32 map = g.lcdc & (F.in_window ? 0x40 : 0x08) ? 0x1C00 : 0x1800;
        map += (row >> 3) * 32 + (F.col & 31);
        F.tile = g.vram[map];
        F.attr = g.cgb ? g.vram[0x2000 + map] : 0;
        break;
    }
    case 3: case 5: {
        u32 base = g.lcdc & 0x10 ? F.tile * 16u : (u32)(0x1000 + (s8)F.tile * 16);
        y = F.attr & 0x40 ? 7 - (row & 7) : row & 7;
        base += y * 2 + (F.attr & 8 ? 0x2000 : 0);
        if (F.step == 3) F.lo = g.vram[base];
        else { F.hi = g.vram[base + 1]; if (F.in_window) F.window_x++; }
        break;
    }
    default: break;
    }
    if (F.step < 5) { F.step++; return; }
    if (F.step == 5) F.step = 6;
    if (F.bg_count) return;
    for (y = 0; y < 8; y++) {
        u32 bit = F.attr & 0x20 ? y : 7 - y;
        F.bg[y] = (u8)((F.lo >> bit & 1) | (F.hi >> bit & 1) << 1);
        F.bg_attr[y] = F.attr;
    }
    F.bg_count = 8;
    F.step = 0;
}

/* Puts a sprite's bytes in the sprite queue, where no other already is. */
static void dots_sprite(const Sprite *s) {
    int h = g.lcdc & 4 ? 16 : 8, i, row = g.ly - (s->y - 16);
    u8 lo, hi, tile = h == 16 ? s->tile & 0xFE : s->tile;
    row &= h - 1;
    if (s->attr & 0x40) row = h - 1 - row;
    tile_row(g.cgb && (s->attr & 8) ? 1 : 0, (u16)(0x8000 + tile * 16), row, &lo, &hi);
    for (i = 0; i < 8; i++) {
        int at = s->x - 8 + i - (F.x < -8 ? -8 : F.x), bit = s->attr & 0x20 ? i : 7 - i;
        u8 c = (u8)((lo >> bit & 1) | (hi >> bit & 1) << 1);
        if (at < 0 || at > 7 || !c) continue;
        if (F.obj[at] && !(!(g.opri & 1) && s->index < F.obj_index[at])) continue;
        F.obj[at] = c; F.obj_attr[at] = s->attr; F.obj_index[at] = s->index;
    }
}

/* A pixel leaves the queues for the screen. */
static void dots_pixel(void) {
    u8 c = F.bg[0], attr = F.bg_attr[0], o = F.obj[0], oa = F.obj_attr[0], *px;
    if (!F.bg_count) return;
    if (F.extra) {
        F.extra = 0;
        c = 0;
        attr = 0;
    } else {
        memmove(F.bg, F.bg + 1, 7); memmove(F.bg_attr, F.bg_attr + 1, 7);
        F.bg_count--;
    }
    /* The first eight pixels also drop the part of a tile scrolled off. */
    if (F.x < -8) {
        if (((u32)(F.x + 16) & 7) == (g.scx & 7)) F.x = -8;
        else if (F.first && ((u32)(F.x + 16) & 7) == 6 && (g.scx & 7) == 7) F.x = -8;
        else { F.x = F.x == -9 ? -16 : (s16)(F.x + 1); return; }
    }
    F.first = 0;
    memmove(F.obj, F.obj + 1, 7);
    memmove(F.obj_attr, F.obj_attr + 1, 7);
    memmove(F.obj_index, F.obj_index + 1, 7);
    F.obj[7] = 0;
    if (F.x++ < 0) return;
    px = &gb_framebuffer[((u32)g.ly * GB_W + F.shown++) * 4];
    if (!g.cgb && !(g.lcdc & 1)) {
        c = 0;
        if (gm.hw) put_rgb15(px, g.bg_pal, 0); else put_shade(px, 0, 0);
    } else if (g.cgb) put_rgb15(px, g.bg_pal, (attr & 7) * 4 + c);
    else if (gm.hw) put_rgb15(px, g.bg_pal, g.bgp >> (c * 2) & 3);
    else put_shade(px, g.bgp, c);
    if (o && (g.lcdc & 2)) {
        if (g.cgb) {
            if (!((g.lcdc & 1) && c && ((attr | oa) & 0x80)))
                put_rgb15(px, g.obj_pal, (oa & 7) * 4 + o);
        } else if (!((oa & 0x80) && c)) {
            u8 pal = oa & 0x10 ? g.obp1 : g.obp0;
            if (gm.hw) put_rgb15(px, g.obj_pal, (oa & 0x10 ? 4 : 0) + (pal >> (o * 2) & 3));
            else put_shade(px, pal, o);
        }
    }
    if (F.shown == GB_W) F.done = 1;
}

/* Starts the window where WX says, with the odd effects of changing it
 * partway. */
static void dots_window(void) {
    static const s8 at_wx0[8] = { -7, -9, -10, -11, -12, -13, -14, -14 };
    if (F.in_window) {
        if (!(g.lcdc & 0x20) && !g.cgb) F.in_window = 0;
        /* Meeting WX again as a tile starts pushes one white pixel in. */
        else if (!gm.hw && !F.first && F.step == 0 && F.bg_count == 8 && g.wx == F.x + 7)
            F.extra = 1;
        return;
    }
    if (!(g.lcdc & 0x20) || !g.wy_hit || g.wx > 166) return;
    if (!g.wx) { if (F.x != at_wx0[g.scx & 7]) return; }
    else if (g.wx != F.x + 7) {
        if (g.wx != F.x + 6 || F.wx_new || gm.hw) return;
        if (F.shown) F.shown--;                    /* one dot late: the picture shifts */
    }
    if (F.window_used) g.window_line++;
    F.in_window = F.window_used = 1;
    F.window_x = 0;
    F.bg_count = 0;
    F.step = 0;
    F.first = 1;
    if (!g.wx && (g.scx & 7) && !gm.hw) F.wait = 1;
}

/* Runs the line up to (not including) a dot. */
static void dots_until(int end) {
    while (!F.done && F.dot < end) {
        F.dot++;
        if (F.wait) {                              /* a sprite's bytes are being read */
            if (--F.wait == 0 && F.reading) { F.reading = 0; dots_sprite(&F.list[F.next++]); }
            continue;
        }
        dots_window();
        while (F.next < F.sprites && F.list[F.next].x < F.x + 8) F.next++;
        if (F.next < F.sprites && F.list[F.next].x == (F.x < -8 ? 0 : F.x + 8)
            && ((g.lcdc & 2) || g.cgb)) {
            if (F.step >= 5 && F.bg_count) { F.wait = 5; F.reading = 1; }
            dots_fetch();
            continue;
        }
        F.wx_new = 0;
        dots_pixel();
        dots_fetch();
    }
}

/* A register is about to change at this moment. */
static void dots_before_write(int late) {
    if (!lcd_on() || g.first_frame || g.ly >= GB_H) return;
    if (!F.active) {
        if (g.mode == 0 && g.dot >= g.mode3_end && g.dot < g.mode3_end + TAIL) {
            if (drew_window) g.window_line--;      /* draw the finished line again */
        } else if (g.mode != 3) return;
        dots_begin();
    }
    dots_until(g.dot + late);
}

/* Between frames nothing of a line is left over, as F isn't in save states. */
void ppu_frame_begin(void) { F.active = 0; drew_window = 0; }

/* The line is over: draws what is left of it. */
static void dots_end(void) {
    dots_until(1000);
    if (F.window_used) g.window_line++;
    F.active = 0;
}

/* Length of the drawing period: 172 dots, plus fine scroll, the window and
 * sprites. Each sprite costs 6 dots; the first sprite in each 8-pixel
 * column also waits for the background fetch to finish that column, up to
 * 5 more dots. Mode 0 then shows 3 dots before that total ends: this fits
 * all 109 layouts in mooneye ppu/intr_2_mode0_timing_sprites. */
static u16 mode3_length(void) {
    Sprite spr[10];
    int n = (g.lcdc & 2) ? scan_sprites(spr, 1) : 0, i;       /* by X, as they are fetched */
    u32 len = 172 + (g.scx & 7);
    u8 column_done[32];
    memset(column_done, 0, sizeof column_done);
    if (window_visible()) len += 6;
    {
        u32 penalty = 0;
        for (i = 0; i < n; i++) {
            u32 pos = (u32)spr[i].x + (g.scx & 7), col = pos >> 3;
            if (spr[i].x >= 168) continue;
            penalty += 6;
            if (!column_done[col]) {
                u32 off = pos & 7;
                column_done[col] = 1;
                penalty += off < 5 ? 5 - off : 0;
            }
        }
        if (penalty) len += penalty - 3;
    }
    if (len > 289) len = 289;
    return (u16)len;
}

/* ---- Timing ----------------------------------------------------------- */

/* Line timing, in dots (from mooneye ppu/lcdon_timing and the intr_2 tests):
 *   0    OAM scan (mode 2) starts; LY=LYC is compared
 *   76   VRAM locks
 *   80   drawing (mode 3) starts
 *   252+ H-Blank (mode 0) once drawing ends
 *   452  LY reads the next line, the LY=LYC flag drops, OAM locks
 *   456  next line
 * The first line after the screen is switched on starts at dot 4 and has no
 * OAM scan. */
/* The dot of this line at which something next happens. */
static u16 next_event(void) {
    if (g.ly < 144) {
        if (g.ly == 0 && g.dot < 4) return 4;
        if (g.dot < 76 && !g.lcd_on_line) return 76;
        if (g.dot < 80) return 80;
        if (g.mode == 3) return g.mode3_end;
    } else if ((g.ly == 153 || g.ly == 144) && g.dot < 4) {
        return 4;
    }
    return g.dot < 452 ? 452 : 456;
}

/* What each new line begins with: the comparisons with WY and LYC, and the
 * mode. */
static void line_start(void) {
    if (g.ly == g.wy) g.wy_hit = 1;
    g.oam_lock = 0;
    compare_lyc();
    if (g.ly < 144) {
        g.mode = 2;
        update_stat(0);
    } else if (g.ly == 144) {
        /* V-Blank itself starts 4 dots later (handle_event). */
    } else {
        update_stat(0);
    }
}

/* Does what is due at this dot of the line, as next_event found. */
static void handle_event(void) {
    switch (g.dot) {
    case 456:
        g.dot = 0;
        g.lcd_on_line = 0;
        if (++g.ly == 154) {
            g.ly = 0; g.window_line = 0; g.wy_hit = 0;
            if (oc_percent > 100 && !(gm.sgb && sgb.plain))
                oc_left = (g.double_speed ? 35112u : 17556u) * (oc_percent - 100) / 100;
        }
        line_start();
        return;
    case 452:
        if (F.active) dots_end();
        /* LY keeps reading 0 from line 153 into line 0, so the comparison
           stays valid there and LYC=0 matches only once per frame (Final
           Fantasy Legend's line interrupt nests forever if it fires twice). */
        if (g.ly != 153) g.lyc_flag = 0;
        if (g.ly < 143 || g.ly == 153) g.oam_lock = 1;
        /* The interrupt line isn't re-evaluated here: an LY=LYC request
           stays high into the next line's OAM scan, so an OAM interrupt
           there makes no new edge ("STAT blocking"). Cliffhanger and Pinball
           Deluxe handle the LYC line and the next line's OAM interrupt in
           one go; a second request chains their handler forever. */
        return;
    }
    if (g.ly == 144) {
        g.mode = 1;
        g.iflag |= INT_VBLANK;
        g.frame_done = 1;
        if (g.first_frame) { g.first_frame = 0; ppu_blank_frame(); }
        /* The OAM interrupt condition also fires as V-Blank starts. */
        update_stat((g.stat & 0x20) != 0);
        return;
    }
    /* line 153, dot 4: LY reads 0 */
    if (g.ly > 144) {
        compare_lyc();
        update_stat(0);
        return;
    }
    /* line 0's OAM interrupt comes this much later */
    if (g.dot == 4) { update_stat(0); return; }
    if (g.dot == 76) { g.vram_lock = 1; return; }
    if (g.dot == 80) {
        oam_scan();
        g.mode = 3;
        g.vram_lock = 0;
        g.mode3_end = (u16)(80 + mode3_length());
        update_stat(0);
        return;
    }
    /* End of drawing, later if a write partway made the line longer. */
    if (F.active) {
        dots_until(g.dot);
        if (F.shown + TAIL < GB_W && g.dot < 440) { g.mode3_end = (u16)(g.dot + 1); return; }
    } else if (!g.first_frame) render_line();
    g.mode = 0;
    if (g.hdma_hblank) g.hdma_request = 1;
    update_stat(0);
}

/* Dots certain to pass with no event. */
u32 ppu_quiet_dots(void) {
    u32 next = next_event();
    if (!lcd_on()) return 0xFFFFFFFFu;
    return next > g.dot ? next - g.dot - 1u : 0;
}

/* Moves the picture on, from one event to the next. */
void ppu_tick(u32 dots) {
    if (!lcd_on()) return;
    while (dots) {
        u16 next = next_event();
        u32 step = (u32)(next - g.dot);
        if (step > dots) step = dots;
        g.dot = (u16)(g.dot + step);
        dots -= step;
        if (g.dot == next) handle_event();
    }
}

/* ---- Registers -------------------------------------------------------- */

static int palette_blocked(void) { return lcd_on() && g.mode == 3; }

/* The picture's registers, $FF40-$FF4B and the Color's, as the game reads
 * and writes them. */
u8 ppu_read(u16 addr) {
    switch (addr & 0xFF) {
    case 0x40: return g.lcdc;
    case 0x41: return (u8)(0x80 | (g.stat & 0x78) | (g.lyc_flag ? 4 : 0) | (lcd_on() ? g.mode : 0));
    case 0x42: return g.scy;
    case 0x43: return g.scx;
    case 0x44: {
        /* LY as of the end of the CPU's M-cycle (mooneye
         * ppu/hblank_ly_scx_timing). */
        u32 dot = g.dot + (g.double_speed ? 2u : 4u);
        u32 line = g.ly;
        if (dot >= 456) { dot -= 456; line = line == 153 ? 0 : line + 1; }
        if (line == 153 && dot >= 4) return 0;
        return (u8)line;
    }
    case 0x45: return g.lyc;
    case 0x47: return g.bgp;
    case 0x48: return g.obp0;
    case 0x49: return g.obp1;
    case 0x4A: return g.wy;
    case 0x4B: return g.wx;
    }
    if (!gm.hw || (!g.cgb && addr != 0xFF68 && addr != 0xFF6A)) return 0xFF;
    switch (addr & 0xFF) {
    case 0x68: return (u8)(g.bcps | 0x40);
    case 0x69: return palette_blocked() ? 0xFF : g.bg_pal[g.bcps & 0x3F];
    case 0x6A: return (u8)(g.ocps | 0x40);
    case 0x6B: return palette_blocked() ? 0xFF : g.obj_pal[g.ocps & 0x3F];
    case 0x6C: return (u8)(0xFE | (g.opri & 1));
    }
    return 0xFF;
}

void ppu_write(u16 addr, u8 val) {
    switch (addr & 0xFF) {
    case 0x40: {
        int was_on = lcd_on();
        dots_before_write(LATE_LCDC);
        g.lcdc = val;
        if (was_on && !lcd_on()) {
            g.ly = 0;
            g.dot = 0;
            g.mode = 0;
            g.window_line = 0;
            g.wy_hit = 0;
            g.oam_lock = 0; g.vram_lock = 0;
            F.active = 0;
            ppu_blank_frame();
            update_stat(0);
        } else if (!was_on && lcd_on()) {
            /* The first line after switching on skips the OAM scan, and the
               first frame is not shown. */
            g.ly = 0;
            g.dot = 4;
            g.mode = 0;
            g.lcd_on_line = 1;
            g.first_frame = 1;
            g.oam_lock = 0; g.vram_lock = 0;
            g.window_line = 0; g.wy_hit = (g.wy == 0);
            compare_lyc();
            update_stat(0);
        }
        return;
    }
    case 0x41:
        /* Monochrome hardware briefly sees every source enabled during a
           STAT write, which can raise an interrupt in H-Blank or V-Blank. */
        if (!gm.hw && lcd_on() && (g.mode == 0 || g.mode == 1)) {
            g.stat = 0x78;
            update_stat(0);
        }
        g.stat = val & 0x78;
        update_stat(0);
        return;
    case 0x42: dots_before_write(LATE_SCY); g.scy = val; return;
    case 0x43: dots_before_write(LATE_SCX); g.scx = val; return;
    case 0x45:
        g.lyc = val;
        if (g.dot < 452 || g.ly == 153) compare_lyc();
        update_stat(0);
        return;
    case 0x47:
        dots_before_write(LATE_BGP);
        if (F.active && !F.done && !gm.hw) {                  /* one dot sees both values at once */
            g.bgp |= val;
            dots_until(g.dot + LATE_BGP + 1);
        }
        g.bgp = val;
        return;
    case 0x48: dots_before_write(LATE_OBP); g.obp0 = val; return;
    case 0x49: dots_before_write(LATE_OBP); g.obp1 = val; return;
    case 0x4A: g.wy = val; return;
    case 0x4B:
        dots_before_write(LATE_WX);
        g.wx = val;
        F.wx_new = 1;
        return;
    }
    if (!g.cgb) return;
    switch (addr & 0xFF) {
    case 0x68: g.bcps = val & 0xBF; return;
    case 0x69:
        if (!palette_blocked()) g.bg_pal[g.bcps & 0x3F] = val;
        if (g.bcps & 0x80) g.bcps = (u8)(0x80 | ((g.bcps + 1) & 0x3F));
        return;
    case 0x6A: g.ocps = val & 0xBF; return;
    case 0x6B:
        if (!palette_blocked()) g.obj_pal[g.ocps & 0x3F] = val;
        if (g.ocps & 0x80) g.ocps = (u8)(0x80 | ((g.ocps + 1) & 0x3F));
        return;
    case 0x6C: g.opri = val & 1; return;
    }
}
