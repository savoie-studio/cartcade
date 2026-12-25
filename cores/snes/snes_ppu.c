/*
 * snes_ppu.c — the picture processor: its registers, and drawing one line.
 *
 * Original code, from public documentation. Each line is drawn whole when
 * the clock reaches H-Blank (snes_mem.c), from the registers as they are
 * then. The output is 512 pixels wide: in the 256-pixel modes each pixel is
 * doubled; in the high-resolution modes (5, 6, pseudo-hires) the even pixels
 * come from the sub screen and the odd ones from the main screen.
 */
#include "snes.h"

u32 snes_framebuffer[SNES_W * SNES_H * 2];       /* RGBA; twice the lines, for interlace */
u32 snes_frame_height = 224;
u32 snes_interlaced;            /* the last frame was: both fields' lines, woven together */

/* ---- register access ---- */

/* The first line of V-Blank, which overscan moves down. */
static u32 vblank_line(void) { return (g.setini & 4) ? 240 : 225; }

/* Changes partway along a line. A line's layers are drawn from the registers
 * as they are at H_DRAW, but the registers that put the layers together
 * (brightness, windows, screens, color math) act on the pixels as they go
 * by, so each piece of the line between two changes gets its own. Air Strike
 * Patrol draws with these. */
#define MIX_REGS(X) X(inidisp) X(w12sel) X(w34sel) X(wobjsel) X(wbglog) X(wobjlog) \
    X(wh[0]) X(wh[1]) X(wh[2]) X(wh[3]) \
    X(tm) X(ts) X(tmw) X(tsw) X(cgwsel) X(cgadsub) X(setini) \
    X(coldata[0]) X(coldata[1]) X(coldata[2])
typedef struct {
    u8 inidisp, w12sel, w34sel, wobjsel, wbglog, wobjlog, wh[4];
    u8 tm, ts, tmw, tsw, cgwsel, cgadsub, setini, coldata[3];
} Mix;
#define MIX_PIECES 32
static struct {
    u32 line, count, drawn;         /* which line's; how many; the line already drawn */
    u32 end[MIX_PIECES];            /* the pixel each piece ends before */
    Mix mix[MIX_PIECES];            /* the registers during it */
} pieces;

/* Copies those registers out of the state and back. */
#define GET(f) m->f = g.f;
#define SET(f) g.f = m->f;
static void mix_get(Mix *m) { MIX_REGS(GET) }
static void mix_set(const Mix *m) { MIX_REGS(SET) }
static void draw_piece(u32 line, u32 from, u32 to);

static void set_reg(u32 reg, u8 v);
/* Whether a register is one of those. */
static u32 mix_reg(u32 r) { return r == 0 || (r >= 0x23 && r <= 0x33); }

/* A register is written: PPU registers go through here. */
void ppu_write(u32 reg, u8 v) {
    u32 r = reg & 0x3F, x = g.h / 4 - 22;                       /* the pixel being shown */
    Mix before, after;
    if (!mix_reg(r) || g.v < 1 || g.v >= vblank_line() || g.h < 23 * 4 || x >= 256) {
        set_reg(reg, v);
        return;
    }
    mix_get(&before);
    set_reg(reg, v);
    mix_get(&after);
    if (!memcmp(&before, &after, sizeof before)) return;
    if (pieces.line != g.v) { pieces.line = g.v; pieces.count = 0; }
    if (pieces.count == MIX_PIECES) return;
    pieces.end[pieces.count] = x;
    pieces.mix[pieces.count++] = before;
    if (pieces.drawn == g.v) draw_piece(g.v, x, 256);           /* the rest again, the new way */
}

/* The VRAM address, with VMAIN's rearranging of its bits, which lets a game
 * write tiles row by row. */
static u16 vram_addr(void) {
    u16 a = g.vmaddr;
    switch ((g.vmain >> 2) & 3) {
    case 1: a = (u16)((a & 0xFF00) | ((a << 3) & 0x00F8) | ((a >> 5) & 7)); break;
    case 2: a = (u16)((a & 0xFE00) | ((a << 3) & 0x01F8) | ((a >> 6) & 7)); break;
    case 3: a = (u16)((a & 0xFC00) | ((a << 3) & 0x03F8) | ((a >> 7) & 7)); break;
    default: break;
    }
    return a & 0x7FFF;
}

/* Moves the VRAM address on by VMAIN's step. */
static void vram_step(void) {
    static const u16 inc[4] = { 1, 32, 128, 128 };
    g.vmaddr = (u16)(g.vmaddr + inc[g.vmain & 3]);
}

/* VRAM can only be written in V-Blank or with the screen forced blank. */
static int vram_writable(void) { return (g.inidisp & 0x80) || g.v >= vblank_line(); }

/* Remembers where the beam is, for $213C and $213D. */
void ppu_latch_counters(void) {
    g.hlatch = (u16)(g.h >> 2);
    g.vlatch = (u16)g.v;
    g.ppu_hv_latched = 1;
}

void ppu_reset(void) {
    g.inidisp = 0x80;
    g.vmain = 0x80;
    g.m7a = g.m7d = 0x100;
    snes_frame_height = 224;
}

void ppu_frame_start(void) {
    g.stat77 = 0;
    g.mosaic_line = 1;
}

/* V-Blank starts: the object address goes back to what the game set, unless the
 * screen is forced blank. */
void ppu_vblank(void) {
    pieces.line = pieces.drawn = 0;    /* nothing of a line is left between frames */
    snes_interlaced = g.setini & 1;
    if (!(g.inidisp & 0x80)) g.oam_addr = (u16)((g.oamadd & 0x1FF) << 1);
}

/* Each PPU chip keeps the last value it put on the data bus; bits a
 * register doesn't drive read back from that chip's own bus, not the CPU's.
 * PPU1 drives $2134-$2136, $2138-$213A and $213E; PPU2 drives $213B-$213D
 * and $213F. The other addresses read PPU1's bus. */
u8 ppu_read(u32 reg) {
    u8 v;
    switch (reg & 0x3F) {
    case 0x34: case 0x35: case 0x36: {                               /* MPY */
        s32 r = (s32)g.m7a * (s8)(g.m7b >> 8);
        return g.ppu1_mdr = (u8)(r >> ((reg - 0x2134) * 8));
    }
    case 0x37:                                                       /* SLHV */
        if (g.wrio & 0x80) ppu_latch_counters();
        return g.mdr;
    case 0x38:                                                       /* RDOAM */
        v = g.oam_addr < 0x200 ? g.oam[g.oam_addr] : g.oam[0x200 | (g.oam_addr & 0x1F)];
        g.oam_addr = (g.oam_addr + 1) & 0x3FF;
        return g.ppu1_mdr = v;
    case 0x39:                                                       /* RDVRAML */
        v = (u8)g.vram_buf;
        if (!(g.vmain & 0x80)) { g.vram_buf = g.vram[vram_addr()]; vram_step(); }
        return g.ppu1_mdr = v;
    case 0x3A:                                                       /* RDVRAMH */
        v = (u8)(g.vram_buf >> 8);
        if (g.vmain & 0x80) { g.vram_buf = g.vram[vram_addr()]; vram_step(); }
        return g.ppu1_mdr = v;
    case 0x3B:                                                       /* RDCGRAM */
        if (!g.cgadd_byte) { v = (u8)g.cgram[g.cgadd & 0xFF]; }
        else {
            v = (u8)(((g.cgram[g.cgadd & 0xFF] >> 8) & 0x7F) | (g.ppu2_mdr & 0x80));
            g.cgadd = (g.cgadd + 1) & 0xFF;
        }
        g.cgadd_byte ^= 1;
        return g.ppu2_mdr = v;
    case 0x3C:                                                       /* OPHCT */
        v = g.hlatch_flip ? (u8)(((g.hlatch >> 8) & 1) | (g.ppu2_mdr & 0xFE)) : (u8)g.hlatch;
        g.hlatch_flip ^= 1;
        return g.ppu2_mdr = v;
    case 0x3D:                                                       /* OPVCT */
        v = g.vlatch_flip ? (u8)(((g.vlatch >> 8) & 1) | (g.ppu2_mdr & 0xFE)) : (u8)g.vlatch;
        g.vlatch_flip ^= 1;
        return g.ppu2_mdr = v;
    case 0x3E: return g.ppu1_mdr = (u8)(g.stat77 | (g.ppu1_mdr & 0x10) | 1); /* STAT77 */
    case 0x3F:                                                       /* STAT78 */
        v = (u8)((g.field << 7) | (g.ppu_hv_latched << 6) | (g.ppu2_mdr & 0x20) |
                 (g.lines == SNES_LINES_PAL ? 0x10 : 0) | 3);
        g.hlatch_flip = g.vlatch_flip = 0;
        if (g.wrio & 0x80) g.ppu_hv_latched = 0;
        return g.ppu2_mdr = v;
    case 0x04: case 0x05: case 0x06: case 0x08: case 0x09: case 0x0A:
    case 0x14: case 0x15: case 0x16: case 0x18: case 0x19: case 0x1A:
    case 0x24: case 0x25: case 0x26: case 0x28: case 0x29: case 0x2A:
        return g.ppu1_mdr;
    default: return g.mdr;
    }
}

/* The low 3 bits come back from the register's bits 8-10, which hold the
 * first write's low byte until the second write: so all 16 bits are kept
 * here, and the 10 that are used are taken when drawing. */
static void write_hofs(u32 bg, u8 v) {
    g.bghofs[bg] = (u16)((v << 8) | (g.ofs_latch & ~7) | ((g.bghofs[bg] >> 8) & 7));
    g.ofs_latch = v;
}

/* Scroll values come in two writes, low byte first, through one latch that all
 * of them share. Mode 7's registers have their own. */
static void write_vofs(u32 bg, u8 v) {
    g.bgvofs[bg] = (u16)(((v << 8) | g.ofs_latch) & 0x3FF);
    g.ofs_latch = v;
}

static s16 m7_value(u8 v) {
    s16 r = (s16)(v << 8 | g.m7_latch);
    g.m7_latch = v;
    return r;
}

/* Writes to $2100-$2133. */
static void set_reg(u32 reg, u8 v) {
    switch (reg & 0x3F) {
    case 0x00: g.inidisp = v; break;
    case 0x01: g.obsel = v; break;
    case 0x02:                                                           /* OAMADDL */
        g.oamadd = (u16)((g.oamadd & 0x8100) | v);
        g.oam_addr = (u16)((g.oamadd & 0x1FF) << 1);
        break;
    case 0x03:                                                           /* OAMADDH */
        g.oamadd = (u16)((g.oamadd & 0x00FF) | (v & 1) << 8 | (v & 0x80) << 8);
        g.oam_addr = (u16)((g.oamadd & 0x1FF) << 1);
        break;
    case 0x04:                                                       /* OAMDATA */
        if (g.oam_addr < 0x200) {
            if (!(g.oam_addr & 1)) g.oam_latch = v;
            else { g.oam[g.oam_addr - 1] = g.oam_latch; g.oam[g.oam_addr] = v; }
        } else {
            g.oam[0x200 | (g.oam_addr & 0x1F)] = v;
        }
        g.oam_addr = (g.oam_addr + 1) & 0x3FF;
        break;
    case 0x05: g.bgmode = v; break;
    case 0x06: g.mosaic = v; break;
    case 0x07: case 0x08: case 0x09: case 0x0A: /* BG1SC-BG4SC */
        g.bgsc[(reg & 0x3F) - 7] = v;
        break;
    case 0x0B: g.bgnba[0] = v; break;                                /* BG12NBA */
    case 0x0C: g.bgnba[1] = v; break;                                /* BG34NBA */
    case 0x0D: g.m7hofs = m7_value(v); write_hofs(0, v); break;      /* BG1HOFS, M7HOFS */
    case 0x0E: g.m7vofs = m7_value(v); write_vofs(0, v); break;      /* BG1VOFS, M7VOFS */
    case 0x0F: write_hofs(1, v); break;                              /* BG2 */
    case 0x10: write_vofs(1, v); break;
    case 0x11: write_hofs(2, v); break;                              /* BG3 */
    case 0x12: write_vofs(2, v); break;
    case 0x13: write_hofs(3, v); break;                              /* BG4 */
    case 0x14: write_vofs(3, v); break;
    case 0x15: g.vmain = v; break;
    case 0x16: /* VMADDL */
        g.vmaddr = (u16)((g.vmaddr & 0xFF00) | v);
        g.vram_buf = g.vram[vram_addr()];
        break;
    case 0x17: /* VMADDH */
        g.vmaddr = (u16)((g.vmaddr & 0x00FF) | v << 8);
        g.vram_buf = g.vram[vram_addr()];
        break;
    case 0x18:                                                       /* VMDATAL */
        if (vram_writable()) { u16 a = vram_addr(); g.vram[a] = (u16)((g.vram[a] & 0xFF00) | v); }
        if (!(g.vmain & 0x80)) vram_step();
        break;
    case 0x19:                                                       /* VMDATAH */
        if (vram_writable()) {
            u16 a = vram_addr();
            g.vram[a] = (u16)((g.vram[a] & 0x00FF) | v << 8);
        }
        if (g.vmain & 0x80) vram_step();
        break;
    case 0x1A: g.m7sel = v; break;
    case 0x1B: g.m7a = m7_value(v); break;
    case 0x1C: g.m7b = m7_value(v); break;
    case 0x1D: g.m7c = m7_value(v); break;
    case 0x1E: g.m7d = m7_value(v); break;
    case 0x1F: g.m7x = m7_value(v); break;
    case 0x20: g.m7y = m7_value(v); break;
    case 0x21: g.cgadd = v; g.cgadd_byte = 0; break;
    case 0x22:                                                       /* CGDATA */
        if (!g.cgadd_byte) g.cg_latch = v;
        else {
            g.cgram[g.cgadd & 0xFF] = (u16)(((v & 0x7F) << 8) | g.cg_latch);
            g.cgadd = (g.cgadd + 1) & 0xFF;
        }
        g.cgadd_byte ^= 1;
        break;
    case 0x23: g.w12sel = v; break;
    case 0x24: g.w34sel = v; break;
    case 0x25: g.wobjsel = v; break;
    case 0x26: case 0x27: case 0x28: case 0x29: g.wh[(reg & 0x3F) - 0x26] = v; break; /* WH0-WH3 */
    case 0x2A: g.wbglog = v; break;
    case 0x2B: g.wobjlog = v; break;
    case 0x2C: g.tm = v; break;
    case 0x2D: g.ts = v; break;
    case 0x2E: g.tmw = v; break;
    case 0x2F: g.tsw = v; break;
    case 0x30: g.cgwsel = v; break;
    case 0x31: g.cgadsub = v; break;
    case 0x32:                                                       /* COLDATA */
        if (v & 0x20) g.coldata[0] = v & 0x1F;
        if (v & 0x40) g.coldata[1] = v & 0x1F;
        if (v & 0x80) g.coldata[2] = v & 0x1F;
        break;
    case 0x33: g.setini = v; break;
    default: break;
    }
}

/* ---- drawing ---- */

/* A layer's pixel says by itself how it stands among the others, so the one
 * seen is simply the largest: bits 28-31 its rank (higher in front), bits
 * 16-21 one bit for its layer, as in CGADSUB (BG 1-4, objects, backdrop),
 * and bits 0-14 its BGR555 color. 0 is see-through. An object that color
 * math leaves alone (palettes 0-3) has no layer bit. */
#define PX_LAYER(l) (0x10000u << (l))
#define PX_BACKDROP PX_LAYER(5)
#define COLOR 0x7FFFu

#define PAD 8                   /* a tile may start before the line and end after it */
static u32 bg_line[4][PAD + 512 + PAD];
static u32 obj_line[PAD + 512 + PAD];
static u32 win_mask[512];       /* bit n: inside layer n's window (0-3 BG, 4 OBJ, 5 color) */
static u32 rank[12];            /* the pixel's rank bits by code (see order0) */
static u32 drawn, wide;         /* the layers drawn for this line; whether it is 512 pixels */

/* Draw order, front to back, as codes: BG n priority p = n * 2 + p, an
 * object of priority p = 8 + p. */
static const u8 order0[] = { 11, 1, 3, 10, 0, 2, 9, 5, 7, 8, 4, 6 };
static const u8 order1[] = { 11, 1, 3, 10, 0, 2, 9, 5, 8, 4 };
static const u8 order1_bg3[] = { 5, 11, 1, 3, 10, 0, 2, 9, 8, 4 };
static const u8 order2[] = { 11, 1, 10, 3, 9, 0, 8, 2 };
static const u8 order6[] = { 11, 1, 10, 9, 0, 8 };
static const u8 order7[] = { 11, 10, 9, 0, 1, 8 };
static const u8 order7_ext[] = { 11, 10, 3, 9, 0, 1, 8, 2 };

/* Turns one of these lists into rank bits for each code. */
static void set_order(const u8 *o, u32 n) {
    u32 i;
    memset(rank, 0, sizeof rank);
    for (i = 0; i < n; i++) rank[o[i]] = (n - i) << 28;
}

static u32 cgram_color(u32 i) { return g.cgram[i & 0xFF] & COLOR; }

/* Direct color: an 8-bit pixel is the color itself (BBGGGRRR), with a bit more
 * for each channel from the map entry's palette number. */
static u32 direct_color(u32 p, u32 pal) {
    u32 r = ((p & 7) << 2) | ((pal & 1) << 1);
    u32 gg = ((p >> 3 & 7) << 2) | (pal & 2);
    u32 b = ((p >> 6 & 3) << 3) | (pal & 4);
    return r | gg << 5 | b << 10;
}

/* Eight pixels of a tile's row at once, a byte each, the left one lowest.
 * spread[] turns a bitplane's byte into eight. */
static u64 spread[256];
static u32 spread_ready;

/* The table that spreads a byte's bits over eight bytes, for reading tiles. */
static void spread_init(void) {
    u32 i, k;
    for (i = 0; i < 256; i++)
        for (k = 0; k < 8; k++) spread[i] |= (u64)(i >> (7 - k) & 1) << 8 * k;
    spread_ready = 1;
}

/* A row of a tile, from the 2, 4 or 8 bitplanes at addr. */
static u64 tile_row(u32 addr, u32 bpp) {
    u64 row = 0;
    u32 k;
    for (k = 0; k < bpp; k += 2, addr += 8) {
        u32 w = g.vram[addr & 0x7FFF];
        row |= spread[w & 0xFF] << k | spread[w >> 8] << (k + 1);
    }
    return row;
}

/* The map entry for a tile position, in a map of 1, 2 or 4 screens. */
static u16 map_entry(u32 bg, u32 tx, u32 ty) {
    u32 sc = g.bgsc[bg], base = (sc & 0xFC) << 8, off = 0;
    if ((sc & 1) && (tx & 32)) off += 0x400;
    if ((sc & 2) && (ty & 32)) off += (sc & 1) ? 0x800 : 0x400;
    return g.vram[(base + off + ((ty & 31) << 5) + (tx & 31)) & 0x7FFF];
}

/* A background's mosaic block size, 1 for none. */
static u32 mosaic_size(u32 bg) { return (g.mosaic & (1u << bg)) ? (g.mosaic >> 4) + 1u : 1u; }

/* Mosaic along a line: each block shows its first pixel. */
static void mosaic_blocks(u32 *out, u32 width, u32 size) {
    u32 x, k;
    if (size > 1)
        for (x = 0; x < width; x += size)
            for (k = 1; k < size && x + k < width; k++) out[x + k] = out[x];
}

/* One background on one line, a tile's eight pixels at a time: width 256, or
 * 512 in modes 5 and 6. opt: modes 2, 4 and 6 take each column's scroll
 * values from BG3; they leave the lowest three bits, so columns and tiles
 * begin at the same pixels. */
static void draw_bg(u32 bg, u32 bpp, u32 line, u32 mode) {
    u32 *out = bg_line[bg] + PAD, width = 256u << wide;
    u32 big = (g.bgmode >> (4 + bg)) & 1, two = big | wide;          /* 16 pixels down, across */
    u32 chr = ((bg < 2 ? g.bgnba[0] >> (bg * 4) : g.bgnba[1] >> ((bg - 2) * 4)) & 0xF) << 12;
    u32 ms = mosaic_size(bg);
    u32 y = line - (line - g.mosaic_line) % ms;
    u32 opt = (mode == 2 || mode == 4 || mode == 6) && bg < 2;
    u32 pal_base = mode == 0 ? bg * 32 : 0, direct = bpp == 8 && (g.cgwsel & 1);
    u32 scroll_x = g.bghofs[bg] & 0x3FF, fine = (scroll_x << wide) & 7;
    s32 x;
    /* modes 5 and 6 show every line of the map */
    if (wide && (g.setini & 1)) y = y * 2 + g.field;
    memset(out, 0, width * 4);
    for (x = -(s32)fine; x < (s32)width; x += 8) {
        u32 hofs = scroll_x, vofs = g.bgvofs[bg], px, py, tile, tag, pal, k;
        u64 row;
        u16 e;
        if (opt) {
            u32 col = (((x < 0 ? 0 : (u32)x) >> wide) + (hofs & 7)) >> 3;
            if (col) {
                u32 otx = (col - 1) + ((g.bghofs[2] & 0x3FF) >> 3), oty = g.bgvofs[2] >> 3;
                u32 bit = bg ? 0x4000 : 0x2000;
                u16 oh = map_entry(2, otx, oty), ov = oh;
                /* one entry, for either */
                if (mode == 4) { if (oh & 0x8000) oh = 0; else ov = 0; }
                else ov = map_entry(2, otx, oty + 1);
                if (oh & bit) hofs = (oh & 0x3F8) | (hofs & 7);
                if (ov & bit) vofs = ov & 0x3FF;
            }
        }
        px = (u32)x + (hofs << wide);
        py = y + vofs;
        e = map_entry(bg, (px & ((1024u << wide) - 1)) >> (3 + two), (py & 0x3FF) >> (3 + big));
        tag = rank[bg * 2 + ((e >> 13) & 1)];
        if (!tag) continue;
        if (e & 0x4000) px = ~px;
        if (e & 0x8000) py = ~py;
        tile = (e & 0x3FF) + (px >> 3 & two) + (py >> 3 & big) * 16;
        row = tile_row(chr + (tile & 0x3FF) * bpp * 4 + (py & 7), bpp);
        if (!row) continue;
        if (e & 0x4000) row = __builtin_bswap64(row);
        tag |= PX_LAYER(bg);
        pal = (e >> 10) & 7;
        if (direct) {
            for (k = 0; k < 8; k++, row >>= 8)
                out[x + (s32)k] = row & 0xFF ? tag | direct_color(row & 0xFF, pal) : 0;
        } else {
            const u16 *color = &g.cgram[bpp == 8 ? 0 : pal_base + pal * (bpp == 2 ? 4 : 16)];
            for (k = 0; k < 8; k++, row >>= 8)
                out[x + (s32)k] = row & 0xFF ? tag | (color[row & 0xFF] & COLOR) : 0;
        }
    }
    mosaic_blocks(out, width, ms << wide);
    drawn |= 1u << bg;
}

/* How Mode 7 takes its 13-bit scroll and center values. */
static s32 sext13(s32 v) { return (v & 0x1000) ? v | ~0x1FFF : v & 0x1FFF; }
static s32 clip10(s32 v) { return (v & 0x2000) ? (v | ~0x3FF) : (v & 0x3FF); }

/* Mode 7: BG1 (and BG2 with EXTBG) on one line. */
static void draw_mode7(u32 line, u32 want_bg2) {
    u32 *out = bg_line[0] + PAD, *out2 = bg_line[1] + PAD;
    s32 a = g.m7a, b = g.m7b, c = g.m7c, d = g.m7d;
    s32 cx = sext13(g.m7x), cy = sext13(g.m7y);
    s32 ox = clip10(sext13(g.m7hofs) - cx), oy = clip10(sext13(g.m7vofs) - cy);
    u32 ms = mosaic_size(0), over = g.m7sel >> 6, direct = g.cgwsel & 1, x;
    s32 sy = (s32)(line - (line - g.mosaic_line) % ms), px, py;
    if (g.m7sel & 2) sy = 255 - sy;
    px = ((a * ox) & ~63) + ((b * oy) & ~63) + ((b * sy) & ~63) + (cx << 8);
    py = ((c * ox) & ~63) + ((d * oy) & ~63) + ((d * sy) & ~63) + (cy << 8);
    if (g.m7sel & 1) {
        px += a * 255;
        py += c * 255;
        a = -a;
        c = -c;
    }
    for (x = 0; x < 256; x++, px += a, py += c) {
        u32 X = (u32)(px >> 8), Y = (u32)(py >> 8), tile = 0, p;
        if (over < 2 || (X | Y) < 1024) tile = g.vram[(Y >> 3 & 127) * 128 + (X >> 3 & 127)] & 0xFF;
        else if (over == 2) { out[x] = out2[x] = 0; continue; }
        p = g.vram[tile * 64 + (Y & 7) * 8 + (X & 7)] >> 8;
        out[x] = p ? rank[0] | PX_LAYER(0) | (direct ? direct_color(p, 0) : cgram_color(p)) : 0;
        if (want_bg2)
            out2[x] = p & 0x7F ? rank[2 + (p >> 7)] | PX_LAYER(1) | cgram_color(p & 0x7F) : 0;
    }
    mosaic_blocks(out, 256, ms);
    if (want_bg2) mosaic_blocks(out2, 256, ms);
    drawn |= want_bg2 ? 3 : 1;
}

/* Width and height of small and large objects, for OBSEL's eight choices. */
static const u8 obj_sizes[8][4] = {
    {8,8,16,16}, {8,8,32,32}, {8,8,64,64}, {16,16,32,32},
    {16,16,64,64}, {32,32,64,64}, {16,32,32,64}, {16,32,32,32},
};

/* The objects on a line, the first in the list in front, whatever their
 * priorities: 32 at most, and 34 tiles. */
static void draw_objects(u32 line) {
    u32 *out = obj_line + PAD;
    u32 first = (g.oamadd & 0x8000) ? (g.oamadd >> 1) & 0x7F : 0;
    u32 lace = g.setini >> 1 & 1;              /* sprites at half height, a field each */
    u32 base = (g.obsel & 7) << 13, gap = (((g.obsel >> 3) & 3) + 1) << 12;
    const u8 *sizes = obj_sizes[g.obsel >> 5];
    u32 found[32], count = 0, tiles = 0, i;
    memset(out, 0, 256 * 4);
    for (i = 0; i < 128; i++) {
        u32 n = (first + i) & 127, hi = g.oam[0x200 + (n >> 2)] >> ((n & 3) * 2);
        u32 w = sizes[hi & 2], h = sizes[(hi & 2) + 1], x = g.oam[n * 4] | (hi & 1) << 8;
        if (((line - 1 - g.oam[n * 4 + 1]) & 0xFF) >= h >> lace || (x >= 256 && x + w <= 512))
            continue;
        if (count == 32) { g.stat77 |= 0x40; break; }
        found[count++] = n;
    }
    for (i = 0; i < count; i++) {
        const u8 *o = &g.oam[found[i] * 4];
        u32 hi = g.oam[0x200 + (found[i] >> 2)] >> ((found[i] & 3) * 2);
        u32 w = sizes[hi & 2], h = sizes[(hi & 2) + 1], tile = o[2], attr = o[3],
            pal = attr >> 1 & 7;
        u32 tag = rank[8 + (attr >> 4 & 3)] | (pal >= 4 ? PX_LAYER(4) : 0);
        u32 r = (line - 1 - o[1]) & 0xFF, at, cx;
        const u16 *color = &g.cgram[128 + pal * 16];
        s32 x = o[0] - (s32)((hi & 1) << 8);
        if (lace) r = r * 2 + g.field;
        if (attr & 0x80) r = h - 1 - r;
        at = base + ((attr & 1) ? gap : 0) + (((tile >> 4) + (r >> 3)) & 15) * 256 + (r & 7);
        for (cx = 0; cx < w; cx += 8, x += 8) {
            u32 k;
            u64 row;
            if (x <= -8 || x >= 256) continue;
            if (++tiles > 34) { g.stat77 |= 0x80; return; }
            row = tile_row(at + ((tile + ((attr & 0x40 ? w - 8 - cx : cx) >> 3)) & 15) * 16, 4);
            if (attr & 0x40) row = __builtin_bswap64(row);
            for (k = 0; row; k++, row >>= 8)
                if ((row & 0xFF) && !out[x + (s32)k])
                    out[x + (s32)k] = tag | (color[row & 0xFF] & COLOR);
        }
    }
}

/* Inside a layer's window, from its 4-bit setting and 2-bit logic. */
static u32 in_window(u32 sel, u32 logic, u32 x) {
    u32 w1 = 0, w2 = 0, on1 = sel & 2, on2 = sel & 8;
    if (!on1 && !on2) return 0;
    if (on1) w1 = ((x >= g.wh[0] && x <= g.wh[1]) ? 1u : 0u) ^ (sel & 1);
    if (on2) w2 = ((x >= g.wh[2] && x <= g.wh[3]) ? 1u : 0u) ^ ((sel >> 2) & 1);
    if (!on2) return w1;
    if (!on1) return w2;
    switch (logic & 3) {
    case 0: return w1 | w2;
    case 1: return w1 & w2;
    case 2: return w1 ^ w2;
    default: return !(w1 ^ w2);
    }
}

/* The windows change only at their four edges, so the line falls into at
 * most five stretches. */
static void compute_windows(u32 from, u32 to) {
    while (from < to) {
        u32 m = in_window(g.w12sel & 15, g.wbglog, from)
            | in_window(g.w12sel >> 4, g.wbglog >> 2, from) << 1
            | in_window(g.w34sel & 15, g.wbglog >> 4, from) << 2
            | in_window(g.w34sel >> 4, g.wbglog >> 6, from) << 3
            | in_window(g.wobjsel & 15, g.wobjlog, from) << 4
            | in_window(g.wobjsel >> 4, g.wobjlog >> 2, from) << 5;
        u32 end = to, i;
        for (i = 0; i < 4; i++) {
            u32 edge = g.wh[i] + (i & 1);                       /* a right edge is still inside */
            if (edge > from && edge < end) end = edge;
        }
        for (i = from << wide; i < end << wide; i++) win_mask[i] = m;
        from = end;
    }
}

/* A screen's front pixels: the backdrop, and the layers that are on, but
 * for where their windows hide them. */
static void put_layers(u32 *out, u32 on, u32 windowed, u32 backdrop, u32 from, u32 to) {
    u32 x, l;
    for (x = from; x < to; x++) out[x] = backdrop | PX_BACKDROP;
    on &= drawn;
    for (l = 0; l < 5; l++) {
        const u32 *p = (l < 4 ? bg_line[l] : obj_line) + PAD;
        if (!(on >> l & 1)) continue;
        if (windowed >> l & 1)
            for (x = from; x < to; x++) {
                u32 v = win_mask[x] >> l & 1 ? 0 : p[x];
                out[x] = v > out[x] ? v : out[x];
            }
        else
            for (x = from; x < to; x++) out[x] = p[x] > out[x] ? p[x] : out[x];
    }
}

/* Color math, on all three channels in one number: with green moved up, each
 * has room above it for a carry (CARRY). */
#define APART(c) (((c) | (c) << 16) & 0x03E07C1Fu)
#define CARRY 0x04008020u

static void color_math(u32 *main, const u32 *sub, u32 fixed, u32 from, u32 to) {
    /* Where CGWSEL's two settings apply: 0 nowhere, 1 outside the color
     * window, 2 inside it, 3 everywhere; the second one's the other way
     * round. */
    u32 dark = g.cgwsel >> 6, off = (g.cgwsel >> 4 & 3), layers = (g.cgadsub & 0x3Fu) << 16, x;
    u32 minus = g.cgadsub & 0x80, halve = g.cgadsub & 0x40, with_sub = g.cgwsel & 2;
    u32 dark_in = dark >> 1, dark_out = dark & 1, off_in = off >> 1, off_out = off & 1;
    if (!dark && (!layers || off == 3)) return;
    for (x = from; x < to; x++) {
        u32 in = win_mask[x] >> 5 & 1, black = in ? dark_in : dark_out,
            skip = in ? off_in : off_out;
        u32 a = black ? 0 : main[x] & COLOR, b = with_sub ? sub[x] & COLOR : fixed;
        u32 half = halve && !black && !(with_sub && (sub[x] & PX_BACKDROP));
        u32 s, over;
        s32 changed = !skip && (main[x] & layers);
        if (minus) {
            s = (APART(a) | CARRY) - APART(b);
            over = s & CARRY;
            s &= over - (over >> 5);                            /* below 0: 0 */
        } else {
            s = APART(a) + APART(b);
            over = half ? 0 : s & CARRY;
            s |= over - (over >> 5);                            /* over 31: 31 */
        }
        s = (half ? s >> 1 : s) & 0x03E07C1Fu;
        main[x] = changed ? (s | s >> 16) & COLOR : a;
    }
}

/* A BGR555 color as the output's RGBA, at a brightness of 1 to 15. */
static u32 shade(u32 c, u32 level) {
    u32 r = c & 31, gg = c >> 5 & 31, b = c >> 10 & 31;
    /* 2185 / 32768: a 15th, exact here */
    r = (r << 3 | r >> 2) * level * 2185 >> 15;
    gg = (gg << 3 | gg >> 2) * level * 2185 >> 15;
    b = (b << 3 | b >> 2) * level * 2185 >> 15;
    return r | gg << 8 | b << 16 | 0xFF000000u;
}

/* Pixels from..to of a line, from its layers and the registers as they are. */
static void draw_pixels(u32 line, u32 from, u32 to) {
    static u32 main[512], sub[512];
    u32 level = g.inidisp & 15, pseudo = !wide && (g.setini & 8), x;
    u32 fixed = g.coldata[0] | g.coldata[1] << 5 | g.coldata[2] << 10;
    u32 *row = snes_framebuffer + (g.setini & 1 ? (line - 1) * 2 + g.field : line - 1) * SNES_W;
    u32 start = from << wide, end = to << wide;
    if ((g.inidisp & 0x80) || !level) {
        for (x = from * 2; x < to * 2; x++) row[x] = 0xFF000000u;
        return;
    }
    if (g.tmw | g.tsw | (g.cgwsel & 0xF0)) compute_windows(from, to);
    put_layers(main, g.tm, g.tmw, cgram_color(0), start, end);
    if (wide || pseudo || (g.cgwsel & 2)) put_layers(sub, g.ts, g.tsw, fixed, start, end);
    color_math(main, sub, fixed, start, end);
    if (wide) {
        for (x = start; x < end; x += 2) {
            row[x] = shade(sub[x], level);
            row[x + 1] = shade(main[x + 1], level);
        }
    } else if (pseudo) {
        for (x = start; x < end; x++) {
            row[x * 2] = shade(sub[x], level);
            row[x * 2 + 1] = shade(main[x], level);
        }
    } else {
        for (x = start; x < end; x++) row[x * 2] = row[x * 2 + 1] = shade(main[x], level);
    }
}

/* Draws from..to, each piece with its own registers. */
static void draw_piece(u32 line, u32 from, u32 to) {
    Mix now;
    u32 i, n = pieces.line == line ? pieces.count : 0;
    mix_get(&now);
    for (i = 0; i <= n && from < to; i++) {
        u32 end = i < n && pieces.end[i] < to ? pieces.end[i] : to;
        if (end <= from) continue;
        mix_set(i < n ? &pieces.mix[i] : &now);
        draw_pixels(line, from, end);
        from = end;
    }
    mix_set(&now);
}

/* Draws a line: the layers its mode has and its screens use, then the picture
 * made of them. */
void ppu_render_line(u32 line) {
    static const u8 bpp[8][4] = {
        {2,2,2,2}, {4,4,2,0}, {4,4,0,0}, {8,4,0,0}, {8,2,0,0}, {4,2,0,0}, {4,0,0,0}, {0,0,0,0},
    };
    u32 mode = g.bgmode & 7, used = g.tm | g.ts, i;
    if (line < 1 || line > SNES_H) return;
    pieces.drawn = 0;
    wide = mode == 5 || mode == 6;
    if (pieces.line != line && ((g.inidisp & 0x80) || !(g.inidisp & 15))) {     /* all black */
        draw_piece(line, 0, 256);
        return;
    }
    pieces.drawn = line;
    if (pieces.line == line)
        for (i = 0; i < pieces.count; i++)
            used |= pieces.mix[i].tm | pieces.mix[i].ts;
    if (!spread_ready) spread_init();
    switch (mode) {
    case 0: set_order(order0, sizeof order0); break;
    case 1:
        if (g.bgmode & 8) set_order(order1_bg3, sizeof order1_bg3);
        else set_order(order1, sizeof order1);
        break;
    case 6: set_order(order6, sizeof order6); break;
    case 7:
        if (g.setini & 0x40) set_order(order7_ext, sizeof order7_ext);
        else set_order(order7, sizeof order7);
        break;
    default: set_order(order2, sizeof order2); break;
    }
    drawn = 0;
    if (mode == 7 && (used & 3)) draw_mode7(line, (g.setini & 0x40) && (used & 2));
    for (i = 0; i < 4; i++)
        if (bpp[mode][i] && (used & (1u << i))) draw_bg(i, bpp[mode][i], line, mode);
    if (used & 0x10) {
        draw_objects(line);
        if (wide) for (i = 512; i--;) obj_line[PAD + i] = obj_line[PAD + i / 2];
        drawn |= 0x10;
    }
    draw_piece(line, 0, 256);
}
