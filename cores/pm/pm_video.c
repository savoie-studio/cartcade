/*
 * pm_video.c — the picture chip (PRC), which builds the picture from a map
 * and sprites, and the screen it sends it to.
 *
 * The chip has a counter with 65 steps, 72 times a second. In every second
 * to twelfth round, as the game chose, it stops the processor, draws, and
 * copies the picture to the screen's own memory.
 */
#include "pm.h"

enum { MODE_INVERT = 1, MODE_MAP = 2, MODE_SPRITES = 4, MODE_COPY = 8 };
enum { IRQ_COPIED = 3, IRQ_ROUND = 4 };

/* What happens in a round, and when. */
enum { STEP_COPIED, STEP_DRAW, STEP_COPY, STEP_END };
static const s32 step_times[4] = { 2 * PM_TICK, 23 * PM_TICK, 56 * PM_TICK, PM_FRAME };

u8 pm_screen[PM_W * PM_H * 4];

/* ------------------------------------------------- drawing in memory */

/* Maps are 12 by 16, 16 by 12, 24 by 8 or 24 by 16 tiles. */
static u32 map_width(void) { static const u8 w[4] = { 12, 16, 24, 24 }; return w[pm.mode >> 4]; }
static u32 map_height(void) { static const u8 h[4] = { 16, 12, 8, 16 }; return h[pm.mode >> 4]; }

/* The chip takes a new place only if the map covers the screen there. */
void pm_scroll(void) {
    if (pm.map_x <= map_width() * 8 - PM_W) pm.map_x_used = pm.map_x;
    if (pm.map_y <= map_height() * 8 - PM_H) pm.map_y_used = pm.map_y;
}

/* Pictures are in strips: a byte is 8 dots below each other, the lowest bit
 * on top. */
static void draw_map(void) {
    u32 x, y, invert = pm.mode & MODE_INVERT ? 0xFF : 0, fine = pm.map_y_used & 7;
    for (y = 0; y < PM_H / 8; y++) {
        const u8 *tiles = pm.ram + 0x360 + (y + pm.map_y_used / 8) * map_width();
        for (x = 0; x < PM_W; x++) {
            u32 at = x + pm.map_x_used, strip;
            strip = pm_peek(pm.map_at + tiles[at >> 3] * 8 + (at & 7));
            if (fine)
                strip = strip >> fine
                    | (u32)pm_peek(pm.map_at + tiles[(at >> 3) + map_width()] * 8 + (at & 7))
                        << (8 - fine);
            pm.ram[y * PM_W + x] = (u8)(strip ^ invert);
        }
    }
}

static u32 upside_down(u32 v) {
    v = (v & 0x55) << 1 | (v >> 1 & 0x55);
    v = (v & 0x33) << 2 | (v >> 2 & 0x33);
    return (v & 0x0F) << 4 | v >> 4;
}

/* One strip of a sprite, 16 dots high: the first byte is the upper one. */
static u32 sprite_strip(u32 at, u32 flip) {
    u32 upper = pm_peek(at), lower = pm_peek(at + 8);
    return flip ? upside_down(lower) | upside_down(upper) << 8 : upper | lower << 8;
}

/* A sprite is 16 by 16 dots, and in memory for each half: two tiles that say
 * what to leave alone, and two with the picture. */
static void draw_sprite(const u8 *sprite) {
    s32 left = (sprite[0] & 0x7F) - 16, top = (sprite[1] & 0x7F) - 16, x, y;
    u32 at = pm.sprites_at + sprite[2] * 64u, flags = sprite[3], i;
    if (!(flags & 8)) return;
    for (i = 0; i < 16; i++) {
        u32 from = flags & 1 ? 15 - i : i, keep, ink;
        x = left + (s32)i;
        if (x < 0 || x >= PM_W) continue;
        from = at + (from & 8) * 4 + (from & 7);
        keep = sprite_strip(from, flags & 2);
        ink = sprite_strip(from + 16, flags & 2);
        if (flags & 4) ink = ~ink;
        for (y = 0; y < 16; y++) {
            s32 line = top + y;
            u8 *out;
            if (line < 0 || line >= PM_H || keep >> y & 1) continue;
            out = pm.ram + (line >> 3) * PM_W + x;
            *out = (u8)((*out & ~(1u << (line & 7))) | (ink >> y & 1) << (line & 7));
        }
    }
}

/* Sends the finished picture to the screen. A dot that has changed in each of
 * the last three pictures is one a game flickers to make it look gray. */
static void copy(void) {
    PmLcd *l = &pm.lcd;
    u32 i;
    for (i = 0; i < sizeof l->gray; i++) {
        u32 now = pm.ram[i], last = l->past[0][i], older = l->past[1][i];
        l->gray[i] = (u8)((now ^ last) & (last ^ older) & (older ^ l->past[2][i]));
        l->past[2][i] = (u8)older;
        l->past[1][i] = (u8)last;
        l->past[0][i] = l->ram[i / PM_W][i % PM_W] = (u8)now;
    }
}

static void draw(void) {
    u32 i;
    if (pm.mode & MODE_MAP) draw_map();
    if (pm.mode & MODE_SPRITES) for (i = 24; i--;) draw_sprite(pm.ram + 0x300 + i * 4);
}

/* ----------------------------------------------------- the round */

/* Whether this is the round in which the chip works. */
static u32 is_working_round(void) {
    static const u8 rounds[8] = { 3, 6, 9, 12, 2, 4, 6, 8 };
    return (pm.rate >> 4) + 1u >= rounds[pm.rate >> 1 & 7];
}

s32 pm_video_next(void) { return step_times[pm.step]; }

void pm_video_event(void) {
    u32 works = is_working_round() && pm.mode & MODE_COPY;
    switch (pm.step++) {
    case STEP_COPIED:
        if (pm.copying) pm_raise(IRQ_COPIED);
        pm.copying = 0;
        break;
    case STEP_DRAW:
        if (!works || !(pm.mode & (MODE_MAP | MODE_SPRITES))) break;
        draw();
        pm.stall_end = PM_FRAME + step_times[STEP_COPIED];
        break;
    case STEP_COPY:
        if (!works) break;
        copy();
        pm.copying = 1;
        pm.stall_end = PM_FRAME + step_times[STEP_COPIED];
        break;
    }
}

void pm_frame_over(void) {
    pm.step = 0;
    if (is_working_round()) {
        pm.rate &= 0x0F;
        pm_raise(IRQ_ROUND);
    } else {
        pm.rate = (u8)(pm.rate + 0x10);
    }
}

/* ---------------------------------------------- the screen's controller */

void pm_lcd_reset(void) {
    PmLcd *l = &pm.lcd;
    l->page = l->column = l->start = 0;
    l->contrast = 0x20;
    l->reversed = l->all_on = l->inverted = l->on = l->upside_down = 0;
    l->rewriting = l->contrast_next = 0;
}

void pm_lcd_command(u32 value) {
    PmLcd *l = &pm.lcd;
    u32 on = value & 1;
    if (l->contrast_next) {
        l->contrast = value & 0x3F;
        l->contrast_next = 0;
    } else if (value < 0x10) l->column = (u8)((l->column & 0xF0) | value);
    else if (value < 0x20) l->column = (u8)((l->column & 0x0F) | (value & 15) << 4);
    else if (value >= 0x40 && value < 0x80) l->start = value & 0x3F;
    else if (value == 0x81) l->contrast_next = 1;
    else if ((value & 0xFE) == 0xA0) l->reversed = (u8)on;
    else if ((value & 0xFE) == 0xA4) l->all_on = (u8)on;
    else if ((value & 0xFE) == 0xA6) l->inverted = (u8)on;
    else if ((value & 0xFE) == 0xAE) l->on = (u8)on;
    else if ((value & 0xF0) == 0xB0) l->page = (u8)((value & 15) > 8 ? 8 : value & 15);
    else if ((value & 0xF0) == 0xC0) l->upside_down = value >> 3 & 1;
    else if (value == 0xE0) { l->rewriting = 1; l->column_kept = l->column; }
    else if (value == 0xEE && l->rewriting) { l->rewriting = 0; l->column = l->column_kept; }
    else if (value == 0xE2) pm_lcd_reset();
}

/* The byte the next access is for, or 0 past the end of the line. */
static u8 *lcd_place(void) {
    PmLcd *l = &pm.lcd;
    if (l->column > 131) return 0;
    return &l->ram[l->page][l->reversed ? 131 - l->column : l->column];
}
static void lcd_move_on(void) { if (pm.lcd.column < 132) pm.lcd.column++; }

void pm_lcd_write(u32 value) {
    u8 *place = lcd_place();
    if (pm.lcd.contrast_next) { pm_lcd_command(value); return; }
    if (place) {
        u32 at = (u32)(place - pm.lcd.ram[0]), column = at % 132;
        *place = (u8)value;
        if (at < PM_H / 8 * 132 && column < PM_W) pm.lcd.gray[at / 132 * PM_W + column] = 0;
    }
    lcd_move_on();
}

u8 pm_lcd_read(void) {
    u8 *place = lcd_place();
    if (!pm.lcd.rewriting) lcd_move_on();
    return place ? *place : 0;
}

/* ------------------------------------------------------- the picture */

/* Liquid crystal is slow, and games use it: a dot that is on in every second
 * picture looks gray. Here those dots are a steady gray, so that the others
 * can be quicker than the console's and moving things stay clear. Each round
 * a dot goes this part of the way to where it should be, in 256ths. */
#define LCD_SPEED 100
#define LCD_FULL 0x8000

/* How dark dots are that are on and off, at a contrast. At the usual one, 31
 * or 32, those that are off just can't be seen. */
static u32 darkness(u32 on) {
    u32 contrast = pm.lcd.contrast;
    if (!pm.lcd.on) return 0;
    if (on) return contrast >= 28 ? LCD_FULL : LCD_FULL / 28 * contrast;
    return contrast <= 36 ? 0 : LCD_FULL / 64 * (contrast - 36);
}

void pm_show(void) {
    static const u8 clear[3] = { 175, 190, 162 }, dark[3] = { 32, 38, 42 };
    const PmLcd *l = &pm.lcd;
    const u32 targets[2] = { darkness(0), darkness(1) };
    u16 *level = pm.lcd.level;
    u8 *out = pm_screen;
    u32 x, y, i;
    for (y = 0; y < PM_H; y++) {
        u32 line = ((l->upside_down ? PM_H - 1 - y : y) + l->start) & 63;
        for (x = 0; x < PM_W; x++, level++, out += 4) {
            u32 on = (l->ram[line >> 3][x] >> (line & 7) & 1) ^ l->inverted, v;
            u32 half = l->gray[(line >> 3) * PM_W + x] >> (line & 7) & 1;
            u32 target = half ? (targets[0] + targets[1]) / 2 : targets[on | l->all_on];
            s32 way = (s32)target - *level;
            *level = (u16)(*level + way * LCD_SPEED / 256);
            v = *level;
            for (i = 0; i < 3; i++)
                out[i] = (u8)(clear[i] - (v * (u32)(clear[i] - dark[i]) + LCD_FULL / 2) / LCD_FULL);
            out[3] = 255;
        }
    }
}
