/*
 * snes_fx.c — the Super FX (GSU-1 and GSU-2), a RISC graphics CPU in some
 * cartridges (Star Fox, Yoshi's Island, Doom, ...).
 *
 * Original code, written from public descriptions of the chip. The GSU runs
 * the cartridge's own code from ROM, its RAM or its 512-byte cache, and
 * draws into a bitmap in its RAM laid out as SNES characters, which the
 * game then copies to VRAM. It has 16 registers (R15 the program counter),
 * one-byte prefixes that pick the source and destination registers and the
 * instruction variant, and a one-byte pipeline: the byte after a jump or
 * branch runs before the jump takes effect.
 *
 * Timing is in master cycles, approximate: a byte from the cache takes 1 or
 * 2 (21 or 10.7 MHz), one from ROM or RAM 5 or 6. The GSU's RAM is g.sram.
 */
#include "snes.h"

#define F g.fx

static const u8 *fx_rom;
static u32 fx_rom_size, fx_rom_mask, fx_ram_mask, fx_on;

/* The game's ROM and the size of the GSU's RAM; no ROM means no chip. */
void fx_setup(const u8 *rom, u32 rom_size, u32 ram_size) {
    fx_rom = rom;
    fx_rom_size = rom_size;
    fx_rom_mask = 1;
    while (fx_rom_mask < rom_size) fx_rom_mask <<= 1;
    fx_rom_mask--;
    fx_ram_mask = ram_size ? ram_size - 1 : 0;
    fx_on = rom && ram_size;
}

u32 fx_cart(void) { return fx_on; }

/* CLSR: 10.7 MHz instead of 21.4. */
static u32 slow(void) { return !(F.clsr & 1); }

/* ROM as the GSU sees it: a size that isn't a power of two repeats its top. */
static u8 rom_at(u32 off) {
    off &= fx_rom_mask;
    if (off >= fx_rom_size) off -= (fx_rom_mask + 1) >> 1;
    return off < fx_rom_size ? fx_rom[off] : 0;
}

/* The GSU's bus: ROM in a LoROM and a HiROM view, and its RAM. */
static u8 mem_read(u32 bank, u32 a) {
    bank &= 0x7F;
    F.budget -= slow() ? 6 : 5;
    if (bank < 0x40) return rom_at((bank << 15) | (a & 0x7FFF));
    if (bank < 0x60) return rom_at(((bank & 0x1F) << 16) | a);
    if (bank == 0x70 || bank == 0x71) return g.sram[(((bank & 1) << 16) | a) & fx_ram_mask];
    return 0;
}

/* RAM in the bank RAMBR gives. */
static u8 ram_read(u32 a) {
    F.budget -= slow() ? 6 : 5;
    return g.sram[(((u32)F.rambr << 16) | (a & 0xFFFF)) & fx_ram_mask];
}

static void ram_write(u32 a, u8 v) {
    F.budget -= slow() ? 6 : 5;
    g.sram[(((u32)F.rambr << 16) | (a & 0xFFFF)) & fx_ram_mask] = v;
}

static void flush_cache(void) { memset(F.valid, 0, sizeof F.valid); }

/* An instruction byte: from the cache when R15 is in its window. */
static u8 fetch(u16 a) {
    u16 off = (u16)(a - F.cbr);
    if (off < 512) {
        if (!F.valid[off >> 4]) {
            u32 line = off & 0x1F0u, i;
            for (i = 0; i < 16; i++) F.cache[line + i] = mem_read(F.pbr, (u16)(F.cbr + line + i));
            F.valid[off >> 4] = 1;
        }
        F.budget -= slow() ? 2 : 1;
        return F.cache[off];
    }
    return mem_read(F.pbr, a);
}

/* The next operand byte, through the pipeline. */
static u8 pipe(void) {
    u8 v = F.pipeline;
    F.r[15]++;
    F.pipeline = fetch(F.r[15]);
    F.r15mod = 0;
    return v;
}

/* Writes a register. R14 also reads the ROM byte it points at, for GETB and
 * GETC; R15 jumps. */
static void set_r(u32 n, u16 v) {
    F.r[n] = v;
    if (n == 14) F.rombuf = mem_read(F.rombr, v);
    if (n == 15) F.r15mod = 1;
}

/* The source register, the destination register, the sign and zero flags, and
 * an instruction's end, which puts the prefixes back to R0 and no variant. */
static u16 sr(void) { return F.r[F.sreg]; }
static void dr(u16 v) { set_r(F.dreg, v); }
static void sz(u16 v) { F.s = (v & 0x8000) != 0; F.z = v == 0; }
static void done(void) { F.alt1 = F.alt2 = F.b = 0; F.sreg = F.dreg = 0; }

/* What COLOR and GETC make of a value: it may use the upper half as the
 * lower one, or leave the upper half of the old color. */
static u8 color(u8 v) {
    u32 low = F.por & 4 ? v >> 4 : v & 15;
    return F.por & 12 ? (u8)((F.colr & 0xF0) | low) : v;
}

/* ---- the bitmap: characters in GSU RAM ---- */

/* The bitmap is 32 tiles across and 16, 20 or 24 down, numbered down each
 * column, or four squares of 16 x 16 numbered along each row, as sprites
 * are. A tile holds its lines as two bitplanes at a time. */

/* Bits of a pixel. */
static u32 depth(void) { static const u8 planes[4] = { 2, 4, 4, 8 }; return planes[F.scmr & 3]; }

/* Where in RAM the first byte of a tile's line is, by tile column and line. */
static u32 line_at(u32 column, u32 y) {
    u32 down = y >> 3, layout = (F.scmr >> 2 & 1) + (F.scmr >> 4 & 2), tile;
    if (layout == 3 || (F.por & 0x10)) {
        u32 square = (down >> 4) * 2 + (column >> 4);
        tile = square * 256 + (down & 15) * 16 + (column & 15);
    } else {
        tile = column * (16 + 4 * layout) + down;
    }
    return F.scbr * 1024u + tile * depth() * 8 + (y & 7) * 2;
}

/* The byte of each plane after the first: next to it, or in the next pair. */
static u32 next_plane(u32 a, u32 plane) { return a + (plane & 1 ? 15 : 1); }

/* The time of a RAM access. */
static void ram_cycle(void) { F.budget -= slow() ? 6 : 5; }

/* Writes a waiting row out. If some of its pixels weren't plotted, theirs
 * are read first, which costs as much again. */
static void write_row(FxRow *w) {
    u32 planes = depth(), a = line_at(w->place & 31, (w->place >> 5) & 255), p, i;
    if (!w->drawn) return;
    for (p = 0; p < planes; p++) {
        u8 *ram = &g.sram[a & 0xFFFF & fx_ram_mask];
        u32 bits = 0;
        for (i = 8; i--;) bits = bits << 1 | (w->color[i] >> p & 1);
        if (w->drawn != 0xFF) ram_cycle();
        ram_cycle();
        *ram = (u8)(*ram ^ ((*ram ^ bits) & w->drawn));
        a = next_plane(a, p);
    }
    w->drawn = 0;
}

/* The row being plotted is finished with: it waits, and the one that was
 * waiting goes to RAM. */
static void next_row(void) {
    write_row(&F.row[1]);
    F.row[1] = F.row[0];
    F.row[0].drawn = 0;
}

static void write_rows(void) { write_row(&F.row[1]); write_row(&F.row[0]); }

/* PLOT: a pixel in the color COLR, with the choices of the plot option register
 * (POR): bit 0 draws color 0 too, 1 dithers, 3 keeps the upper half fixed. */
static void plot(u8 x, u8 y) {
    FxRow *w = &F.row[0];
    u32 deep = depth() == 8, c = F.colr, bit = 7 - (x & 7), place = y * 32u + x / 8;
    /* two colors, dithered */
    if (!deep && (F.por & 2)) c = (x + y) & 1 ? c >> 4 : c & 15;
    /* color 0 isn't drawn */
    if (!(F.por & 1) && !(c & (deep && !(F.por & 8) ? 0xFF : 0x0F))) return;
    if (place != w->place) { next_row(); w->place = (u16)place; }
    w->color[bit] = (u8)c;
    w->drawn |= (u8)(1u << bit);
    if (w->drawn == 0xFF) next_row();
}

/* RPIX: a pixel's color, read back from RAM. */
static u8 rpix(u8 x, u8 y) {
    u32 planes = depth(), a, p, c = 0;
    write_rows();
    a = line_at(x >> 3, y);
    for (p = 0; p < planes; p++) {
        c |= (u32)(g.sram[a & 0xFFFF & fx_ram_mask] >> (7 - (x & 7)) & 1) << p;
        ram_cycle();
        a = next_plane(a, p);
    }
    return (u8)c;
}

/* ---- instructions ---- */

/* STOP: the bitmap is written out, and the CPU gets an IRQ unless CFGR masks
 * it. */
static void stop(void) {
    write_rows();
    if (!(F.cfgr & 0x80)) F.irq = 1;
    F.go = 0;
    F.pipeline = 0x01;                                 /* NOP */
    done();
}

/* Branches add a signed byte; the instruction after them still runs. */
static void branch(u32 cond) {
    s8 d = (s8)pipe();
    if (cond) set_r(15, (u16)(F.r[15] + d));
}

/* Runs one instruction. ALT1 and ALT2 before it choose among up to four
 * variants, and with WITH before them TO and FROM become moves. */
static void exec(u8 op) {
    u32 n = op & 15, alt = (u32)F.alt1 | (u32)F.alt2 << 1;
    switch (op >> 4) {
    case 0x0:
        switch (op) {
        case 0x00: stop(); return;                                   /* STOP */
        case 0x01: done(); return;                                   /* NOP */
        case 0x02:                                     /* CACHE */
            if (F.cbr != (F.r[15] & 0xFFF0)) { F.cbr = F.r[15] & 0xFFF0; flush_cache(); }
            done(); return;
        case 0x03: { /* LSR */
            u16 v = sr();
            F.cy = v & 1;
            v >>= 1;
            dr(v);
            sz(v);
            done();
            return;
        }
        case 0x04: {                                   /* ROL */
            u16 s = sr(), v = (u16)((s << 1) | F.cy);
            F.cy = s >> 15;
            dr(v);
            sz(v);
            done();
            return;
        }
        case 0x05: branch(1); return;                                /* BRA */
        case 0x06: branch((F.s ^ F.ov) == 0); return;  /* BGE */
        case 0x07: branch((F.s ^ F.ov) != 0); return;  /* BLT */
        case 0x08: branch(!F.z); return;                             /* BNE */
        case 0x09: branch(F.z); return;                              /* BEQ */
        case 0x0A: branch(!F.s); return;                             /* BPL */
        case 0x0B: branch(F.s); return;                              /* BMI */
        case 0x0C: branch(!F.cy); return;                            /* BCC */
        case 0x0D: branch(F.cy); return;                             /* BCS */
        case 0x0E: branch(!F.ov); return;                            /* BVC */
        default:   branch(F.ov); return;                             /* BVS */
        }
    case 0x1:                                          /* TO / MOVE */
        if (!F.b) { F.dreg = (u8)n; return; }
        set_r(n, sr()); done(); return;
    case 0x2:                                          /* WITH */
        F.sreg = F.dreg = (u8)n; F.b = 1; return;
    case 0x3:
        if (n < 12) {                                  /* STW / STB (Rn) */
            u16 v = sr();
            F.ramaddr = F.r[n];
            ram_write(F.ramaddr, (u8)v);
            if (!F.alt1) ram_write(F.ramaddr ^ 1, (u8)(v >> 8));
            done(); return;
        }
        switch (op) {
        case 0x3C: {                                   /* LOOP */
            u16 v = (u16)(F.r[12] - 1);
            F.r[12] = v; sz(v);
            if (v) set_r(15, F.r[13]);
            done(); return;
        }
        case 0x3D: F.b = 0; F.alt1 = 1; return;                      /* ALT1 */
        case 0x3E: F.b = 0; F.alt2 = 1; return;                      /* ALT2 */
        default:   F.b = 0; F.alt1 = F.alt2 = 1; return;             /* ALT3 */
        }
    case 0x4:
        if (n < 12) {                                  /* LDW / LDB (Rn) */
            u16 v;
            F.ramaddr = F.r[n];
            v = ram_read(F.ramaddr);
            if (!F.alt1) v |= (u16)(ram_read(F.ramaddr ^ 1) << 8);
            dr(v); done(); return;
        }
        switch (op) {
        case 0x4C:                                                   /* PLOT, RPIX */
            if (!F.alt1) { plot((u8)F.r[1], (u8)F.r[2]); F.r[1]++;
            } else {
                u8 v = rpix((u8)F.r[1], (u8)F.r[2]);
                dr(v);
                sz(v);
            }
            done(); return;
        case 0x4D: { /* SWAP */
            u16 s = sr(), v = (u16)((s >> 8) | (s << 8));
            dr(v);
            sz(v);
            done();
            return;
        }
        case 0x4E:                                                   /* COLOR, CMODE */
            if (!F.alt1) F.colr = color((u8)sr()); else F.por = (u8)sr();
            done(); return;
        default: { /* NOT */
            u16 v = (u16)~sr();
            dr(v);
            sz(v);
            done();
            return;
        }
        }
    case 0x5: {                                        /* ADD / ADC */
        u32 s = sr(), o = (alt & 2) ? n : F.r[n], r = s + o + ((alt & 1) ? F.cy : 0);
        F.ov = ((~(s ^ o) & (o ^ r)) & 0x8000) != 0;
        F.cy = r >= 0x10000;
        dr((u16)r);
        sz((u16)r);
        done();
        return;
    }
    case 0x6: {                                        /* SUB / SBC / SUB # / CMP */
        u32 s = sr(), o = alt == 2 ? n : F.r[n];
        s32 r = (s32)s - (s32)o - (alt == 1 ? !F.cy : 0);
        F.ov = (((s ^ o) & (s ^ (u32)r)) & 0x8000) != 0;
        F.cy = r >= 0;
        sz((u16)r);
        if (alt != 3) dr((u16)r);
        done(); return;
    }
    case 0x7:
        if (op == 0x70) {                              /* MERGE */
            u16 v = (u16)((F.r[7] & 0xFF00) | (F.r[8] >> 8));
            dr(v);
            F.ov = (v & 0xC0C0) != 0; F.s = (v & 0x8080) != 0;
            F.cy = (v & 0xE0E0) != 0; F.z = (v & 0xF0F0) != 0;
            done(); return;
        } else {                                       /* AND / BIC */
            u16 o = (alt & 2) ? (u16)n : F.r[n], v;
            if (alt & 1) o = (u16)~o;
            v = sr() & o;
            dr(v);
            sz(v);
            done();
            return;
        }
    case 0x8: {                                        /* MULT / UMULT */
        u16 o = (alt & 2) ? (u16)n : F.r[n], v;
        if (alt & 1) v = (u16)((u8)sr() * (u8)o);
        else v = (u16)((s8)(u8)sr() * (s8)(u8)o);
        dr(v); sz(v);
        if (!(F.cfgr & 0x20)) F.budget -= slow() ? 2 : 1;
        done(); return;
    }
    case 0x9:
        switch (op) {
        case 0x90:                                     /* SBK */
            ram_write(F.ramaddr, (u8)sr());
            ram_write(F.ramaddr ^ 1, (u8)(sr() >> 8));
            done(); return;
        case 0x91: case 0x92: case 0x93: case 0x94:    /* LINK */
            F.r[11] = (u16)(F.r[15] + n); done(); return;
        case 0x95: { /* SEX */
            u16 v = (u16)(s16)(s8)(u8)sr();
            dr(v);
            sz(v);
            done();
            return;
        }
        case 0x96: {                                   /* ASR / DIV2 */
            u16 s = sr(), v = (u16)((s16)s >> 1);
            F.cy = s & 1;
            if (F.alt1 && s == 0xFFFF) v = 0;
            dr(v);
            sz(v);
            done();
            return;
        }
        case 0x97: {                                   /* ROR */
            u16 s = sr(), v = (u16)((F.cy << 15) | (s >> 1));
            F.cy = s & 1;
            dr(v);
            sz(v);
            done();
            return;
        }
        case 0x9E: { /* LOB */
            u16 v = sr() & 0xFF;
            dr(v);
            F.s = (v & 0x80) != 0;
            F.z = v == 0;
            done();
            return;
        }
        case 0x9F: {                                   /* FMULT / LMULT */
            s32 r = (s32)(s16)sr() * (s32)(s16)F.r[6];
            if (F.alt1) F.r[4] = (u16)r;
            dr((u16)(r >> 16));
            F.s = (r & 0x80000000) != 0; F.cy = (r >> 15) & 1; F.z = (u16)(r >> 16) == 0;
            F.budget -= (F.cfgr & 0x20 ? 3 : 7) * (slow() ? 2 : 1);
            done(); return;
        }
        default:                                       /* JMP / LJMP R8-R13 */
            if (!F.alt1) set_r(15, F.r[n]);
            else {
                F.pbr = (u8)(F.r[n] & 0x7F);
                set_r(15, sr());
                F.cbr = F.r[15] & 0xFFF0;
                flush_cache();
            }
            done(); return;
        }
    case 0xA:
        if (F.alt1) {                                  /* LMS Rn, (yy) */
            u16 v;
            F.ramaddr = (u16)(pipe() << 1);
            v = (u16)(ram_read(F.ramaddr) | ram_read(F.ramaddr ^ 1) << 8);
            set_r(n, v);
        } else if (F.alt2) {                           /* SMS (yy), Rn */
            F.ramaddr = (u16)(pipe() << 1);
            ram_write(F.ramaddr, (u8)F.r[n]);
            ram_write(F.ramaddr ^ 1, (u8)(F.r[n] >> 8));
        } else {                                       /* IBT */
            set_r(n, (u16)(s16)(s8)pipe());
        }
        done(); return;
    case 0xB:                                          /* FROM / MOVES */
        if (!F.b) { F.sreg = (u8)n; return; }
        {
            u16 v = F.r[n];
            dr(v);
            F.ov = (v & 0x80) != 0; sz(v);
            done(); return;
        }
    case 0xC:
        if (op == 0xC0) {                              /* HIB */
            u16 v = sr() >> 8;
            dr(v);
            F.s = (v & 0x80) != 0;
            F.z = v == 0;
            done();
            return;
        } else {                                       /* OR / XOR */
            u16 o = (alt & 2) ? (u16)n : F.r[n], v = (alt & 1) ? sr() ^ o : sr() | o;
            dr(v);
            sz(v);
            done();
            return;
        }
    case 0xD:
        /* INC */
        if (op != 0xDF) {
            u16 v = (u16)(F.r[n] + 1);
            set_r(n, v);
            sz(v);
            done();
            return;
        }
        if (!F.alt2) F.colr = color(F.rombuf);         /* GETC */
        else if (!F.alt1) F.rambr = (u8)(sr() & 1);    /* RAMB */
        else F.rombr = (u8)(sr() & 0x7F);              /* ROMB */
        done(); return;
    case 0xE:
        /* DEC */
        if (op != 0xEF) {
            u16 v = (u16)(F.r[n] - 1);
            set_r(n, v);
            sz(v);
            done();
            return;
        }
        switch (alt) {                                 /* GETB, GETBH, GETBL, GETBS */
        case 0: dr(F.rombuf); break;
        case 1: dr((u16)((F.rombuf << 8) | (sr() & 0xFF))); break;
        case 2: dr((u16)((sr() & 0xFF00) | F.rombuf)); break;
        default: dr((u16)(s16)(s8)F.rombuf); break;
        }
        done(); return;
    default:
        if (F.alt1) {                                  /* LM Rn, (xx) */
            u16 a = pipe(), v;
            a |= (u16)(pipe() << 8);
            F.ramaddr = a;
            v = (u16)(ram_read(a) | ram_read(a ^ 1) << 8);
            set_r(n, v);
        } else if (F.alt2) {                           /* SM (xx), Rn */
            u16 a = pipe();
            a |= (u16)(pipe() << 8);
            F.ramaddr = a;
            ram_write(a, (u8)F.r[n]);
            ram_write(a ^ 1, (u8)(F.r[n] >> 8));
        } else {                                       /* IWT */
            u16 v = pipe();
            v |= (u16)(pipe() << 8);
            set_r(n, v);
        }
        done(); return;
    }
}

/* Runs the GSU for the master cycles the CPU just spent. */
void fx_clock(u32 cycles) {
    if (!F.go) return;
    F.budget += (s32)cycles;
    while (F.budget > 0 && F.go) {
        u8 op = F.pipeline;
        F.pipeline = fetch(F.r[15]);
        F.r15mod = 0;
        exec(op);
        if (!F.r15mod) F.r[15]++;
    }
    if (!F.go) F.budget = 0;
}

/* ---- the CPU's side: registers at $3000-$32FF ---- */

/* The status flag register. */
static u16 sfr(void) {
    return (u16)(F.z << 1 | F.cy << 2 | F.s << 3 | F.ov << 4 | F.go << 5 |
                 F.alt1 << 8 | F.alt2 << 9 | F.il << 10 | F.ih << 11 | F.b << 12 | F.irq << 15);
}

/* $3000-$301F the registers, $3030-$303F control, $3100-$32FF the cache. */
u8 fx_read(u32 a) {
    a &= 0xFFFF;
    if (a >= 0x3100 && a < 0x3300) return F.cache[a - 0x3100];
    if (a >= 0x3000 && a < 0x3020) return (u8)(F.r[(a >> 1) & 15] >> ((a & 1) * 8));
    switch (a) {
    case 0x3030: return (u8)sfr();
    case 0x3031: {
        u8 v = (u8)(sfr() >> 8);
        F.irq = 0;
        return v;
    }
    case 0x3034: return F.pbr;
    case 0x3036: return F.rombr;
    case 0x303B: return 0x04;                          /* version */
    case 0x303C: return F.rambr;
    case 0x303E: return (u8)F.cbr;
    case 0x303F: return (u8)(F.cbr >> 8);
    default: return g.mdr;
    }
}

/* A game fills the cache itself or not, sets the registers, and starts the GSU
 * by writing R15's high byte. */
void fx_write(u32 a, u8 v) {
    a &= 0xFFFF;
    if (a >= 0x3100 && a < 0x3300) {
        F.cache[a - 0x3100] = v;
        if ((a & 15) == 15) F.valid[((a - 0x3100) >> 4) & 31] = 1;
        return;
    }
    if (a >= 0x3000 && a < 0x3020) {
        u32 n = (a >> 1) & 15;
        if (a & 1) F.r[n] = (u16)((F.r[n] & 0xFF) | v << 8);
        else F.r[n] = (u16)((F.r[n] & 0xFF00) | v);
        if (n == 14) F.rombuf = mem_read(F.rombr, F.r[14]);
        if (a == 0x301F) {
            F.go = 1;
            F.budget = 0;
            F.pipeline = 0x01;
        }
        return;
    }
    switch (a) {
    case 0x3030: {
        u8 was = F.go;
        F.z = (v >> 1) & 1;
        F.cy = (v >> 2) & 1;
        F.s = (v >> 3) & 1;
        F.ov = (v >> 4) & 1;
        F.go = (v >> 5) & 1;
        if (was && !F.go) { F.cbr = 0; flush_cache(); }
        break;
    }
    case 0x3031:
        F.alt1 = v & 1;
        F.alt2 = (v >> 1) & 1;
        F.il = (v >> 2) & 1;
        F.ih = (v >> 3) & 1;
        F.b = (v >> 4) & 1; F.irq = (v >> 7) & 1;
        break;
    case 0x3033: F.bramr = v & 1; break;
    case 0x3034: F.pbr = v & 0x7F; flush_cache(); break;
    case 0x3037: F.cfgr = v; break;
    case 0x3038: F.scbr = v; break;
    case 0x3039: F.clsr = v & 1; break;
    case 0x303A: F.scmr = v; break;
    default: break;
    }
}

/* While the GSU runs with ROM access (SCMR RON), the CPU reads these
 * instead of ROM: its interrupt vectors then point into work RAM. */
u8 fx_rom_vector(u32 addr) {
    static const u8 vec[16] = { 0x00, 0x01, 0x00, 0x01, 0x04, 0x01, 0x00, 0x01,
                                0x00, 0x01, 0x08, 0x01, 0x00, 0x01, 0x0C, 0x01 };
    return vec[addr & 15];
}
