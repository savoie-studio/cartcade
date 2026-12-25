/*
 * gb_sgb.c — the Super Game Boy: a Game Boy in a Super Nintendo cartridge.
 * Games send it commands through the joypad port to color their four shades,
 * draw a border around the picture and read up to four controllers.
 *
 * Original code, written from the public description of the commands (Pan
 * Docs). The Super Nintendo side is stood in for here: no Super Game Boy
 * program is needed, and none is part of this core. Not done: its sound
 * commands, its own menus and borders, and commands that run Super Nintendo
 * code (a few Space Invaders-like extras).
 */
#include "gb.h"

Sgb sgb;
u8 sgb_framebuffer[SGB_W * SGB_H * 4];     /* the finished picture, 160 or 256 wide */
u32 sgb_players_buttons[4];                /* pressed bits per controller, set by gb_core.c */

/* The colors the Super Game Boy starts with. */
static const u16 start_colors[4] = { 0x67BF, 0x265B, 0x10B5, 0x2866 };

void sgb_reset(void) {
    u32 p, i;
    memset(&sgb, 0, sizeof sgb);
    for (p = 0; p < 4; p++) for (i = 0; i < 4; i++) sgb.pal[p][i] = start_colors[i];
    sgb.players = 1;
    sgb.split = 1;
}

/* A state from before a border was gathered out of sight has only the one on
 * the screen, perhaps with some of the next one's tiles already in it. */
void sgb_state_loaded(void) {
    if (sgb.split) return;
    memcpy(sgb.new_tiles, sgb.tiles, sizeof sgb.tiles);
    memcpy(sgb.new_map, sgb.map, sizeof sgb.map);
    memcpy(sgb.new_border_pal, sgb.border_pal, sizeof sgb.border_pal);
    sgb.split = 1;
    sgb.fresh = 1;
}

static u16 word_at(const u8 *p) { return (u16)(p[0] | p[1] << 8); }

/* ---- coloring: 20 x 18 cells, each with one of four palettes ---- */

static void set_cell(u32 x, u32 y, u32 pal) {
    if (x < 20 && y < 18) sgb.attr[y * 20 + x] = pal & 3;
}

/* ATTR_BLK: up to 18 rectangles, with palettes for inside, edge and outside. */
static void attr_block(const u8 *d) {
    u32 n = d[1] & 31, k;
    if (n > 18) n = 18;
    for (k = 0; k < n; k++) {
        const u8 *s = d + 2 + k * 6;
        u32 what = s[0] & 7, in = s[1] & 3, edge = s[1] >> 2 & 3, out = s[1] >> 4 & 3;
        u32 x1 = s[2] & 31, y1 = s[3] & 31, x2 = s[4] & 31, y2 = s[5] & 31, x, y;
        /* the edge follows the only side set */
        if (what == 1) { what = 3; edge = in; }
        if (what == 4) { what = 6; edge = out; }
        for (y = 0; y < 18; y++) for (x = 0; x < 20; x++) {
            if (x > x1 && x < x2 && y > y1 && y < y2) { if (what & 1) set_cell(x, y, in); }
            else if (x < x1 || x > x2 || y < y1 || y > y2) { if (what & 4) set_cell(x, y, out); }
            else if (what & 2) set_cell(x, y, edge);
        }
    }
}

/* ATTR_LIN: whole rows or columns. */
static void attr_lines(const u8 *d) {
    u32 n = d[1], k, i;
    if (n > 110) n = 110;
    for (k = 0; k < n; k++) {
        u32 v = d[2 + k];
        if (v & 0x80) for (i = 0; i < 20; i++) set_cell(i, v & 31, v >> 5);
        else for (i = 0; i < 18; i++) set_cell(v & 31, i, v >> 5);
    }
}

/* ATTR_DIV: the picture in two halves and the line between. */
static void attr_divide(const u8 *d) {
    u32 x, y, at = d[2] & 31;
    for (y = 0; y < 18; y++) for (x = 0; x < 20; x++) {
        u32 pos = d[1] & 0x40 ? y : x;
        set_cell(x, y, pos < at ? d[1] >> 2u : pos == at ? d[1] >> 4u : d[1]);
    }
}

/* ATTR_CHR: cell by cell from a starting place, going right or down. */
static void attr_chars(const u8 *d) {
    u32 x = d[1] & 31, y = d[2] & 31, n = word_at(d + 3), k;
    if (n > 360) n = 360;
    for (k = 0; k < n; k++) {
        set_cell(x, y, d[6 + k / 4] >> (6 - (k & 3) * 2));
        if (d[5] & 1) { if (++y >= 18) { y = 0; if (++x >= 20) x = 0; } }
        else if (++x >= 20) { x = 0; if (++y >= 18) y = 0; }
    }
}

/* One of 45 colorings the game has stored. */
static void attr_file(u32 n) {
    u32 i;
    if (n >= 45) return;
    for (i = 0; i < 360; i++) sgb.attr[i] = sgb.attr_files[n * 90 + i / 4] >> (6 - (i & 3) * 2) & 3;
}

/* Two palettes sent at once; color 0 is shared by all four. */
static void two_palettes(const u8 *d, u32 a, u32 b) {
    u32 i;
    for (i = 0; i < 4; i++) sgb.pal[i][0] = word_at(d + 1) & 0x7FFF;
    for (i = 0; i < 3; i++) {
        sgb.pal[a][i + 1] = word_at(d + 3 + i * 2) & 0x7FFF;
        sgb.pal[b][i + 1] = word_at(d + 9 + i * 2) & 0x7FFF;
    }
}

/* PAL_SET: four of the 512 palettes the game has stored. */
static void stored_palettes(const u8 *d) {
    u32 p, i;
    for (p = 0; p < 4; p++) {
        const u8 *c = &sgb.stored_pal[(word_at(d + 1 + p * 2) & 511) * 8];
        for (i = 0; i < 4; i++) sgb.pal[p][i] = word_at(c + i * 2) & 0x7FFF;
    }
    for (p = 1; p < 4; p++) sgb.pal[p][0] = sgb.pal[0][0];
    if (d[9] & 0x80) attr_file(d[9] & 63);
    if (d[9] & 0x40) sgb.mask = 0;
}

/* Games wait for the Super Nintendo side by counting CPU time, so for a few
 * frames after some commands there is no overclock. */
static void no_overclock(u8 frames) {
    oc_left = 0;
    if (sgb.plain < frames) sgb.plain = frames;
}

/* A whole command is in; its number is in the top five bits. */
static void command(void) {
    const u8 *d = sgb.packet;
    switch (d[0] >> 3) {
    case 0x00: two_palettes(d, 0, 1); break;
    case 0x01: two_palettes(d, 2, 3); break;
    case 0x02: two_palettes(d, 0, 3); break;
    case 0x03: two_palettes(d, 1, 2); break;
    case 0x04: attr_block(d); break;
    case 0x05: attr_lines(d); break;
    case 0x06: attr_divide(d); break;
    case 0x07: attr_chars(d); break;
    case 0x0A: stored_palettes(d); break;
    case 0x11:
        sgb.players = (d[1] & 3) == 0 ? 1 : (d[1] & 3) == 1 ? 2 : 4;
        sgb.player = 0;
        /* how games look for this console; Pokemon Yellow takes this long */
        no_overclock(45);
        break;
    case 0x16: attr_file(d[1] & 63); if (d[1] & 0x40) sgb.mask = 0; break;
    case 0x17: sgb.mask = d[1] & 3; break;
    /* Transfers: 4 KiB the game shows as tiles on its screen, read from the
     * picture a few frames later. */
    case 0x0B: case 0x13: case 0x14: case 0x15:
        sgb.transfer = d[0] >> 3;
        sgb.transfer_arg = d[1];
        sgb.transfer_wait = 3;
        no_overclock(4);
        break;
    default: break;                         /* sounds, menus and Super Nintendo code */
    }
}

/* ---- the joypad port: commands come as pulses, one bit each ---- */

enum { SGB_PAUSE = 1, SGB_PULSE };           /* sgb.ready: what came last; 0: nothing usable */

void sgb_joypad_write(u8 before, u8 lines) {     /* bits 4 and 5 of $FF00, as 0-3 */
    if ((lines & 2) && !(before & 2) && sgb.players > 1)
        sgb.player = (sgb.player + 1) & (sgb.players - 1);
    /* the cartridge must ask for it */
    if (!(gb_header[0x146] == 0x03 && gb_header[0x14B] == 0x33)) return;
    if (lines == 0) {                           /* a packet starts */
        sgb.receiving = 1;
        sgb.ready = 0;
        sgb.bits = 0;
        return;
    }
    if (!sgb.receiving) return;
    /* A bit is one pulse and then a pause. Both pulses with no pause between
     * are the game reading its buttons, perhaps from an interrupt in the
     * middle of a packet: they don't count, and the packet goes on. */
    if (lines != 3) {
        if (sgb.ready == SGB_PAUSE) sgb.ready = SGB_PULSE;
        else if (sgb.ready == SGB_PULSE && lines != before) sgb.ready = 0;
        return;
    }
    if (sgb.ready != SGB_PULSE) { sgb.ready = SGB_PAUSE; return; }
    sgb.ready = SGB_PAUSE;
    if (sgb.bits == 128) {                      /* the stop bit */
        sgb.receiving = 0;
        if (++sgb.packets >= (sgb.packet[0] & 7 ? sgb.packet[0] & 7 : 1)) {
            command();
            sgb.packets = 0;
        }
        return;
    }
    {
        u8 *p = &sgb.packet[sgb.packets * 16 + (sgb.bits >> 3)];
        u32 bit = sgb.bits & 7;
        *p = (u8)((*p & ~(1u << bit)) | (before == 1 ? 1u << bit : 0));
    }
    sgb.bits++;
}

/* ---- the picture, once a frame ---- */

/* The picture's shade at a pixel, 0 white to 3 black. */
static u32 lcd_shade(u32 x, u32 y) { return 3u - (gb_framebuffer[(y * GB_W + x) * 4] >> 6); }

/* Puts the border that came in on the screen. */
static void show_border(void) {
    memcpy(sgb.tiles, sgb.new_tiles, sizeof sgb.tiles);
    memcpy(sgb.map, sgb.new_map, sizeof sgb.map);
    memcpy(sgb.border_pal, sgb.new_border_pal, sizeof sgb.border_pal);
    sgb.border = 1;
    sgb.fresh = 0;
    sgb.border_wait = 0;
}

/* A border comes in up to three transfers, two of tiles and one of its map
 * and colors, some 15 frames apart. Shown piece by piece it would be
 * scrambled for that long, so it is shown whole: when the map comes, as most
 * games send it last, or, if no tiles came before it, once no piece has come
 * for this many frames. The longest gap seen in a game is 32 (Madden 96). */
#define BORDER_WAIT 40

/* Reads the 256 tiles on the screen as 4 KiB of data. */
static void take_transfer(void) {
    static u8 data[4096];
    u32 i, k;
    for (i = 0; i < 2048; i++) {                /* a tile row: 8 pixels, two bytes */
        u32 tile = i >> 3, y = (tile / 20) * 8 + (i & 7), lo = 0, hi = 0;
        for (k = 0; k < 8; k++) {
            u32 v = lcd_shade((tile % 20) * 8 + k, y);
            lo = lo << 1 | (v & 1);
            hi = hi << 1 | v >> 1;
        }
        data[i * 2] = (u8)lo;
        data[i * 2 + 1] = (u8)hi;
    }
    switch (sgb.transfer) {
    case 0x0B: memcpy(sgb.stored_pal, data, sizeof sgb.stored_pal); break;
    case 0x13:
        memcpy(sgb.new_tiles + (sgb.transfer_arg & 1) * 4096, data, 4096);
        sgb.fresh = 1;
        if (sgb.border_wait) sgb.border_wait = BORDER_WAIT;
        break;
    case 0x14:
        memcpy(sgb.new_map, data, sizeof sgb.new_map);
        memcpy(sgb.new_border_pal, data + 0x800, sizeof sgb.new_border_pal);
        if (sgb.fresh) show_border();
        else sgb.border_wait = BORDER_WAIT;
        break;
    default: memcpy(sgb.attr_files, data, sizeof sgb.attr_files); break;
    }
}

/* One 15-bit color as the player's four bytes. */
static void put_color(u8 *px, u32 c) {
    u32 r = c & 31, gr = c >> 5 & 31, b = c >> 10 & 31;
    px[0] = (u8)(r << 3 | r >> 2);
    px[1] = (u8)(gr << 3 | gr >> 2);
    px[2] = (u8)(b << 3 | b >> 2);
    px[3] = 0xFF;
}

/* The border: 32 x 28 tiles of 16 colors. Where it is clear, the picture
 * shows. */
static void draw_border(void) {
    u32 x, y;
    for (y = 0; y < SGB_H; y++) for (x = 0; x < SGB_W; x++) {
        u8 *px = &sgb_framebuffer[(y * SGB_W + x) * 4];
        u32 e = word_at(&sgb.map[((y >> 3) * 32 + (x >> 3)) * 2]);
        u32 tx = e & 0x4000 ? 7 - (x & 7) : x & 7, ty = e & 0x8000 ? 7 - (y & 7) : y & 7;
        const u8 *t = &sgb.tiles[(e & 255) * 32 + ty * 2];
        u32 b = 7 - tx,
            v = (t[0] >> b & 1u) | (t[1] >> b & 1u) << 1 | (t[16] >> b & 1u) << 2
            | (t[17] >> b & 1u) << 3;
        if (v) put_color(px, word_at(&sgb.border_pal[((e >> 10 & 3) * 16 + v) * 2]) & 0x7FFF);
        else if (x < 48 || x >= 48 + GB_W || y < 40 || y >= 40 + GB_H) put_color(px, sgb.pal[0][0]);
    }
}

/* Colors the picture and puts the border around it. */
void sgb_draw(void) {
    u32 left = sgb.border ? 48 : 0, top = sgb.border ? 40 : 0, wide = sgb.border ? SGB_W : GB_W, x,
        y;
    for (y = 0; y < GB_H; y++) for (x = 0; x < GB_W; x++) {
        u8 *px = &sgb_framebuffer[((y + top) * wide + x + left) * 4];
        u32 v = sgb.screen[(y * GB_W + x) >> 2] >> (x & 3) * 2 & 3;
        if (sgb.mask == 2) put_color(px, 0);
        else if (sgb.mask == 3) put_color(px, sgb.pal[0][0]);
        else put_color(px, sgb.pal[sgb.attr[(y >> 3) * 20 + (x >> 3)]][v]);
    }
    if (sgb.border) draw_border();
}

/* Once a frame: a transfer that is due, a copy of the Game Boy's screen in
 * shades, and the finished picture. */
void sgb_frame_end(void) {
    u32 x, y;
    if (sgb.plain) sgb.plain--;
    if (sgb.border_wait && --sgb.border_wait == 0) show_border();
    if (sgb.transfer_wait && --sgb.transfer_wait == 0) take_transfer();
    if (!sgb.mask)                              /* mask 1 holds the last picture */
        for (y = 0; y < GB_H; y++) for (x = 0; x < GB_W; x += 4)
                sgb.screen[(y * GB_W + x) >> 2] = (u8)(lcd_shade(x, y) | lcd_shade(x + 1, y) << 2
                    | lcd_shade(x + 2, y) << 4 | lcd_shade(x + 3, y) << 6);
    sgb_draw();
}

/* Values from a save state used as indexes. */
u32 sgb_state_ok(const Sgb *s) {
    u32 i;
    if (s->bits > 128 || s->packets > 6 || s->mask > 3 || s->player > 3 ||
        (s->players != 1 && s->players != 2 && s->players != 4)) return 0;
    for (i = 0; i < 360; i++) if (s->attr[i] > 3) return 0;
    return 1;
}
