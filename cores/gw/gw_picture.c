/*
 * gw_picture.c — the picture: the printed background and case, with the
 * screen's segments over it.
 *
 * The player makes a picture from the game's drawing and artwork (gw.js)
 * and hands it over as one block. The game's glass is a box in it. There a
 * dot's color starts at `base`; each layer of segments changes it, then
 * what lies above that layer is a color to multiply by and one to add.
 * Outside the box nothing moves but the buttons (`Button`). Without such a
 * block the segments are squares in a grid.
 *
 * Nothing here is machine state: it all follows from gw.level.
 */
#include "gw.h"

enum { PLAIN_CELL = 12, PLAIN_SIDE = 16 * PLAIN_CELL };
enum {
    TILE = 32,
    TILES_ACROSS = GW_MAX_WIDTH / TILE,
    TILES_DOWN = (GW_MAX_HEIGHT + TILE - 1) / TILE
};
enum { BLEND_SUBTRACT, BLEND_MULTIPLY, BLEND_ADD };
enum { MAX_LAYERS = 6, MAX_BUTTONS = 32, HEADER_WORDS = 12 };

typedef struct { s32 x, y, w, h; } Box;
typedef struct {
    u32 segment;
    Box box;
    const u8 *mask;                     /* how much of each dot it covers */
} Shape;
typedef struct {
    u32 blend, opacity, count;
    const Shape *shapes;
    const u8 *multiply, *add;           /* 3 bytes a dot, over the glass */
    u8 *cover;                          /* how dark each dot of the glass is */
} Layer;
typedef struct {
    u32 port, mask, down;
    Box box;
    const u8 *image;                    /* 4 bytes a dot */
} Button;

u32 gw_width = PLAIN_SIDE, gw_height = PLAIN_SIDE;
u8 *gw_screen;

static struct {
    u32 loaded;
    Box glass;
    const u8 *still, *base;             /* the whole picture without the glass; 3 bytes a dot */
    u32 layers, buttons;
    Layer layer[MAX_LAYERS];
    Button button[MAX_BUTTONS];
} pic;
static u8 *block;                       /* what the player handed over */
static u32 block_room, block_size;
static u8 drawn[GW_SEGMENTS], dirty[TILES_DOWN][TILES_ACROSS], everything;

/* ------------------------------------------------------------ drawing */

/* A segment's darkness from its level, 0 to 255. The ends of the level's
 * range are left out: they hide the flicker of a segment that a program
 * turns off and on again while it draws. */
static u32 darkness(u32 level) {
    s32 v = ((s32)level - 64) * 255 / 256;
    return v < 0 ? 0 : v > 255 ? 255 : (u32)v & ~7u;
}

static void mark(const Box *b, s32 left, s32 top) {
    s32 x0 = (b->x + left) / TILE, x1 = (b->x + left + b->w - 1) / TILE, y,
        y1 = (b->y + top + b->h - 1) / TILE;
    for (y = (b->y + top) / TILE; y <= y1; y++) memset(&dirty[y][x0], 1, (u32)(x1 - x0 + 1));
}

/* The part of `a` in `b`; 0 if there is none. */
static u32 overlap(const Box *a, const Box *b, Box *out) {
    s32 x1 = a->x + a->w < b->x + b->w ? a->x + a->w : b->x + b->w,
        y1 = a->y + a->h < b->y + b->h ? a->y + a->h : b->y + b->h;
    out->x = a->x > b->x ? a->x : b->x;
    out->y = a->y > b->y ? a->y : b->y;
    out->w = x1 - out->x;
    out->h = y1 - out->y;
    return out->w > 0 && out->h > 0;
}

static u32 times(u32 a, u32 b) { return (a * b + 127) / 255; }

/* Works out how dark a layer is in a part of the glass. */
static void cover_part(const Layer *layer, const Box *part) {
    s32 x, y;
    u32 i;
    for (y = 0; y < part->h; y++)
        memset(layer->cover + (part->y + y) * pic.glass.w + part->x, 0, (u32)part->w);
    for (i = 0; i < layer->count; i++) {
        const Shape *shape = &layer->shapes[i];
        u32 dark = drawn[shape->segment];
        Box at;
        if (!dark || !overlap(&shape->box, part, &at)) continue;
        for (y = at.y; y < at.y + at.h; y++) {
            const u8 *mask = shape->mask + (y - shape->box.y) * shape->box.w - shape->box.x;
            u8 *cover = layer->cover + y * pic.glass.w;
            for (x = at.x; x < at.x + at.w; x++)
                if (mask[x])
                    cover[x] = (u8)(255 - times(255 - cover[x], 255 - times(mask[x], dark)));
        }
    }
}

/* A color under a layer whose segments cover this much of it. Ink over a
 * white screen takes light away, ink on something else dims it, and lit
 * segments add. */
static u32 blend(const Layer *layer, u32 color, u32 cover) {
    cover = times(cover, layer->opacity);
    switch (layer->blend) {
    case BLEND_SUBTRACT: return color > cover ? color - cover : 0;
    case BLEND_MULTIPLY: return times(color, 255 - cover);
    default: return color + cover > 255 ? 255 : color + cover;
    }
}

static void draw_glass(const Box *part) {
    u32 k, c;
    s32 x, y;
    for (k = 0; k < pic.layers; k++) cover_part(&pic.layer[k], part);
    for (y = part->y; y < part->y + part->h; y++) {
        s32 at = y * pic.glass.w + part->x;
        u8 *out = gw_screen
            + ((u32)(y + pic.glass.y) * gw_width + (u32)(part->x + pic.glass.x)) * 4;
        for (x = 0; x < part->w; x++, at++, out += 4) {
            for (c = 0; c < 3; c++) {
                u32 v = pic.base[at * 3 + (s32)c];
                for (k = 0; k < pic.layers; k++) {
                    const Layer *layer = &pic.layer[k];
                    v = times(blend(layer, v, layer->cover[at]), layer->multiply[at * 3 + (s32)c])
                        + layer->add[at * 3 + (s32)c];
                    if (v > 255) v = 255;
                }
                out[c] = (u8)v;
            }
        }
    }
}

static void draw_button(const Button *b, const Box *part) {
    s32 x, y;
    u32 c;
    for (y = part->y; y < part->y + part->h; y++) {
        const u8 *in = b->image + ((y - b->box.y) * b->box.w + part->x - b->box.x) * 4;
        u8 *out = gw_screen + ((u32)y * gw_width + (u32)part->x) * 4;
        for (x = 0; x < part->w; x++, in += 4, out += 4)
            for (c = 0; c < 3; c++) out[c] = (u8)(times(out[c], 255 - in[3]) + times(in[c], in[3]));
    }
}

static void draw_tile(s32 left, s32 top) {
    Box whole = { 0, 0, (s32)gw_width, (s32)gw_height }, tile = { left, top, TILE, TILE }, part;
    s32 x, y;
    u32 i;
    if (!overlap(&tile, &whole, &tile)) return;
    for (y = tile.y; y < tile.y + tile.h; y++) {
        const u8 *in = pic.still + ((u32)y * gw_width + (u32)tile.x) * 3;
        u8 *out = gw_screen + ((u32)y * gw_width + (u32)tile.x) * 4;
        for (x = 0; x < tile.w; x++, in += 3, out += 4) {
            out[0] = in[0];
            out[1] = in[1];
            out[2] = in[2];
            out[3] = 255;
        }
    }
    if (overlap(&tile, &pic.glass, &part)) {
        part.x -= pic.glass.x;
        part.y -= pic.glass.y;
        draw_glass(&part);
    }
    for (i = 0; i < pic.buttons; i++)
        if (pic.button[i].down && overlap(&pic.button[i].box, &tile, &part))
            draw_button(&pic.button[i], &part);
}

/* A square for each segment, dark on gray. */
static void draw_plain(void) {
    u32 x, y;
    for (y = 0; y < PLAIN_SIDE; y++)
        for (x = 0; x < PLAIN_SIDE; x++) {
            u32 edge = x % PLAIN_CELL < 2 || y % PLAIN_CELL < 2;
            u32 dark = edge ? 0 : drawn[y / PLAIN_CELL * 16 + x / PLAIN_CELL];
            u8 *out = gw_screen + (y * PLAIN_SIDE + x) * 4;
            out[0] = out[1] = out[2] = (u8)(200 - dark * 180 / 255);
            out[3] = 255;
        }
}

void gw_picture_draw(u32 (*pressed)(u32 port, u32 mask)) {
    u8 changed[GW_SEGMENTS];
    u32 i, k, any = everything;
    s32 x, y;
    for (i = 0; i < GW_SEGMENTS; i++) {
        u32 now = darkness(gw.level[i]);
        changed[i] = now != drawn[i];
        any |= changed[i];
        drawn[i] = (u8)now;
    }
    if (!pic.loaded) {
        if (any) draw_plain();
        everything = 0;
        return;
    }
    for (i = 0; i < pic.buttons; i++) {
        Button *b = &pic.button[i];
        u32 down = pressed(b->port, b->mask);
        if (down != b->down) mark(&b->box, 0, 0);
        b->down = down;
    }
    for (k = 0; k < pic.layers; k++)
        for (i = 0; i < pic.layer[k].count; i++)
            if (changed[pic.layer[k].shapes[i].segment])
                mark(&pic.layer[k].shapes[i].box, pic.glass.x, pic.glass.y);
    for (y = 0; y < TILES_DOWN; y++)
        for (x = 0; x < TILES_ACROSS; x++) {
            if (everything || dirty[y][x]) draw_tile(x * TILE, y * TILE);
            dirty[y][x] = 0;
        }
    everything = 0;
}

/* ------------------------------------------------------------ loading */

s32 gw_picture_start(void) {
    gw_screen = (u8 *)emu_alloc(GW_MAX_WIDTH * GW_MAX_HEIGHT * 4);
    if (!gw_screen) return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    everything = 1;
    return EMU_OK;
}

/* The block takes the last one's place, so the plain picture shows until it
 * is loaded. */
u8 *gw_picture_buffer(u32 size) {
    pic.loaded = 0;
    gw_width = gw_height = PLAIN_SIDE;
    everything = 1;
    block_size = 0;
    if (size > GW_PICTURE_MAX) return 0;
    if (size > block_room) {
        block = (u8 *)emu_alloc(size);
        block_room = block ? size : 0;
    }
    if (block) block_size = size;
    return block;
}

/* Hands out the block's bytes in order; 0 when they run out. */
static u32 taken;
static u8 *take(u32 count, u32 each) {
    u64 size = ((u64)count * each + 3) & ~3ull;
    u8 *p = block + taken;
    if (size > block_size - taken) return 0;
    taken += (u32)size;
    return p;
}

static u32 inside(const Box *b, s32 w, s32 h) {
    return b->x >= 0 && b->y >= 0 && b->w > 0 && b->h > 0 && b->w <= w && b->h <= h
        && b->x <= w - b->w && b->y <= h - b->h;
}

/* The shapes come first in the block with 0 for the mask's address, which is
 * filled in here. */
static u32 take_layer(Layer *layer, u32 dots) {
    u32 i;
    const u32 *head = (const u32 *)(void *)take(4, 4);
    Shape *shapes;
    if (!head || head[2] > GW_SEGMENTS) return 0;
    layer->blend = head[0];
    layer->opacity = head[1] > 255 ? 255 : head[1];
    layer->count = head[2];
    shapes = (Shape *)(void *)take(layer->count, sizeof(Shape));
    if (!shapes) return 0;
    for (i = 0; i < layer->count; i++) {
        if (shapes[i].segment >= GW_SEGMENTS || !inside(&shapes[i].box, pic.glass.w, pic.glass.h))
            return 0;
        shapes[i].mask = take((u32)shapes[i].box.w, (u32)shapes[i].box.h);
        if (!shapes[i].mask) return 0;
    }
    layer->shapes = shapes;
    layer->multiply = take(dots, 3);
    layer->add = take(dots, 3);
    layer->cover = take(dots, 1);
    return layer->multiply && layer->add && layer->cover;
}

static u32 take_button(Button *b) {
    const u32 *head = (const u32 *)(void *)take(6, 4);
    if (!head) return 0;
    b->port = head[0];
    b->mask = head[1];
    b->down = 0;
    memcpy(&b->box, head + 2, sizeof b->box);
    if (!inside(&b->box, (s32)gw_width, (s32)gw_height)) return 0;
    b->image = take((u32)b->box.w * (u32)b->box.h, 4);
    return b->image != 0;
}

/* The header: "GWPX", 1, width, height, the glass, how many layers and
 * buttons, and two for later. */
static u32 read_block(void) {
    const u32 *head = (const u32 *)(void *)take(HEADER_WORDS, 4);
    u32 i, dots;
    if (!head || memcmp(head, "GWPX", 4) != 0 || head[1] != 1) return 0;
    if (!head[2] || head[2] > GW_MAX_WIDTH || !head[3] || head[3] > GW_MAX_HEIGHT) return 0;
    gw_width = head[2];
    gw_height = head[3];
    memcpy(&pic.glass, head + 4, sizeof pic.glass);
    if (!inside(&pic.glass, (s32)gw_width, (s32)gw_height)) return 0;
    pic.layers = head[8];
    pic.buttons = head[9];
    if (pic.layers > MAX_LAYERS || pic.buttons > MAX_BUTTONS) return 0;
    dots = (u32)pic.glass.w * (u32)pic.glass.h;
    pic.still = take(gw_width * gw_height, 3);
    pic.base = take(dots, 3);
    if (!pic.still || !pic.base) return 0;
    for (i = 0; i < pic.layers; i++) if (!take_layer(&pic.layer[i], dots)) return 0;
    for (i = 0; i < pic.buttons; i++) if (!take_button(&pic.button[i])) return 0;
    return 1;
}

s32 gw_picture_load(u32 size) {
    taken = 0;
    everything = 1;
    if (!block || size != block_size || !read_block()) {
        gw_width = gw_height = PLAIN_SIDE;
        return emu_fail(EMU_ERR_ROM, "The game's picture is damaged.");
    }
    pic.loaded = 1;
    return EMU_OK;
}
