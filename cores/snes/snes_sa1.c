/*
 * snes_sa1.c — the SA-1, a second 65C816 at 10.7 MHz in some cartridges
 * (Super Mario RPG, Kirby Super Star, Kirby's Dream Land 3, ...).
 *
 * Original code, written from public descriptions of the chip. The SA-1
 * runs the 65C816 in snes_cpu.c on its own bus. The chip also brings:
 *   - a ROM mapper: four 1 MiB blocks chosen by $2220-$2223 for both CPUs;
 *   - 2 KiB of I-RAM and the cartridge's BW-RAM (g.sram), which the SA-1
 *     can also see as a bitmap of 2- or 4-bit pixels;
 *   - interrupts and messages each way, and the SA-1's interrupt vectors in
 *     registers;
 *   - an H/V or linear timer;
 *   - a multiplier/divider with a 40-bit accumulator;
 *   - a variable-length bit reader;
 *   - DMA within the cartridge, and character conversion: bitmaps in
 *     BW-RAM or written to registers become SNES bitplane characters.
 *
 * Timing is approximate: an SA-1 access to ROM or I-RAM takes 2 master
 * cycles, to BW-RAM 4; waits for the main CPU's accesses aren't counted.
 */
#include "snes.h"

#define A g.sa1

static const u8 *sa1_rom;
static u32 sa1_rom_size, sa1_rom_mask, bw_mask, sa1_on;

/* The game's ROM and BW-RAM size; no ROM means no chip. */
void sa1_setup(const u8 *rom, u32 rom_size, u32 bwram_size) {
    sa1_rom = rom;
    sa1_rom_size = rom_size;
    sa1_rom_mask = 1;
    while (sa1_rom_mask < rom_size) sa1_rom_mask <<= 1;
    sa1_rom_mask--;
    bw_mask = bwram_size ? bwram_size - 1 : 0;
    sa1_on = rom != 0;
}

u32 sa1_cart(void) { return sa1_on; }

void sa1_reset(void) {
    A.ccnt = 0x20;                  /* the SA-1 starts held in reset */
    A.mmc[0] = 0;
    A.mmc[1] = 1;
    A.mmc[2] = 2;
    A.mmc[3] = 3;
}

/* Releasing reset starts the SA-1 at the vector in CRV. */
static void start_cpu(void) {
    Cpu *c = &A.cpu;
    memset(c, 0, sizeof *c);
    c->e = 1;
    c->p = 0x34;
    c->sp = 0x1FF;
    c->pc = A.crv;
}

/* ---- memory ---- */

/* A ROM whose size isn't a power of two repeats its top. */
static u32 rom_wrap(u32 off) {
    off &= sa1_rom_mask;
    if (off >= sa1_rom_size) off -= (sa1_rom_mask + 1) >> 1;
    return off;
}
static u8 rom_byte(u32 off) {
    off = rom_wrap(off);
    return off < sa1_rom_size ? sa1_rom[off] : 0;
}

/* ROM through the mapper. $00-$3F and $80-$BF at $8000: a LoROM view of
 * block 0-3, or of the block in CXB..FXB when its bit 7 is set; $C0-$FF:
 * a HiROM view of the blocks in CXB..FXB. */
static u32 rom_offset(u32 addr) {
    u32 bank = addr >> 16, a = addr & 0xFFFF, blk, off;
    if (bank >= 0xC0) {
        blk = A.mmc[(bank >> 4) & 3] & 7;
        off = blk << 20 | (bank & 0x0F) << 16 | a;
    } else {
        u32 i = ((bank >> 5) & 1) | ((bank >> 6) & 2);
        blk = (A.mmc[i] & 0x80) ? A.mmc[i] & 7 : i;
        off = blk << 20 | (bank & 0x1F) << 15 | (a & 0x7FFF);
    }
    return off;
}
static u8 rom_read(u32 addr) { return rom_byte(rom_offset(addr)); }

static u32 is_rom(u32 addr) {
    u32 bank = addr >> 16;
    return bank >= 0xC0 || (!(bank & 0x40) && (addr & 0x8000));
}

/* BW-RAM writes in the protected area at its start need SBWE or CBWE. */
static void bw_write(u32 off, u8 v) {
    off &= bw_mask;
    if (!(A.sbwe & 0x80) && !(A.cbwe & 0x80) && off < (0x100u << (A.bwpa & 15))) return;
    g.sram[off] = v;
}

/* The SA-1's bitmap view of BW-RAM: one 4-bit (or 2-bit) pixel a byte. */
static u8 bitmap_read(u32 p) {
    if (A.bbf & 0x80) return (u8)((g.sram[(p >> 2) & bw_mask] >> ((p & 3) * 2)) & 3);
    return (u8)((g.sram[(p >> 1) & bw_mask] >> ((p & 1) * 4)) & 15);
}

/* Work RAM seen as pixels: each address is 2 or 4 bits of a byte. */
static void bitmap_write(u32 p, u8 v) {
    u32 off, sh, m;
    if (A.bbf & 0x80) {
        off = (p >> 2) & bw_mask;
        sh = (p & 3) * 2;
        m = 3;
    } else {
        off = (p >> 1) & bw_mask;
        sh = (p & 1) * 4;
        m = 15;
    }
    bw_write(off, (u8)((g.sram[off] & ~(m << sh)) | (v & m) << sh));
}

/* ---- character conversion ---- */

/* Bits of a pixel, from $2231. */
static u32 cc_depth(void) { u32 cb = A.cdma & 3; return cb == 3 ? 0 : 8u >> cb; }

/* A line of a character: 8 pixels to I-RAM, two bitplanes side by side and
 * each further pair 16 bytes on. */
static void put_line(u32 at, const u8 *pixel, u32 depth) {
    u32 plane, i;
    for (plane = 0; plane < depth; plane++) {
        u32 bits = 0;
        for (i = 0; i < 8; i++) bits = bits * 2 + (pixel[i] >> plane & 1);
        A.iram[(at + plane / 2 * 16 + plane % 2) & 0x7FF] = (u8)bits;
    }
}

/* Type 1: the main CPU's DMA reads BW-RAM, and gets characters made from
 * the bitmap there. When it comes to a character's first byte, the whole
 * one is made in I-RAM. */
static u8 cc1_read(u32 off) {
    /* 1 << across characters */
    u32 depth = cc_depth(), size = 64u >> (A.cdma & 3), across = A.cdma >> 2 & 7;
    if (off % size == 0 && depth) {
        u32 number = ((off - A.sda) & bw_mask) / size, y, x;
        u32 first = ((number >> across) * 8 << across) * 8 + (number & ((1u << across) - 1)) * 8;
        for (y = 0; y < 8; y++) {
            u8 pixel[8];
            for (x = 0; x < 8; x++) {
                u32 bit = (first + (y * 8 << across) + x) * depth;
                pixel[x] = g.sram[(A.sda + bit / 8) & bw_mask] >> bit % 8 & ((1u << depth) - 1);
            }
            put_line(A.dda + y * 2, pixel, depth);
        }
    }
    return A.iram[(A.dda + off % size) & 0x7FF];
}

/* Type 2: the SA-1 writes a line of 8 pixels to $2240-$2247 or
 * $2248-$224F, and it goes into I-RAM, where two characters take turns. */
static void cc2_row(void) {
    u32 size = cc_depth() * 8, line = A.cc_line,
        start = size ? A.dda % 0x800 / (size * 2) * (size * 2) : 0;
    put_line(start + line / 8 * size + line % 8 * 2, &A.brf[line % 2 * 8], cc_depth());
    A.cc_line = (line + 1) % 16;
}

/* ---- the SA-1's bus without timing (DMA and the bit reader) ---- */

/* A read that takes no time, for the chip's own data stream. */
static u8 peek(u32 addr) {
    u32 bank = addr >> 16, a = addr & 0xFFFF;
    if (is_rom(addr)) return rom_read(addr);
    if ((bank & 0xF0) == 0x40) return g.sram[addr & bw_mask];
    if (!(bank & 0x40) && (a < 0x0800 || (a >= 0x3000 && a < 0x3800))) return A.iram[a & 0x7FF];
    return 0;
}

/* DMA within the cartridge, from ROM, BW-RAM or I-RAM to one of the RAMs, done
 * at once. */
static void dma_normal(void) {
    u32 i, sd = A.dcnt & 3, dd = (A.dcnt >> 2) & 1;
    for (i = 0; i < A.dtc; i++) {
        u32 s = A.sda + i, d = A.dda + i;
        u8 v = sd == 0 ? (is_rom(s & 0xFFFFFF) ? rom_read(s & 0xFFFFFF) : 0)
            : sd == 1 ? g.sram[s & bw_mask] : A.iram[s & 0x7FF];
        if (dd) bw_write(d, v); else A.iram[d & 0x7FF] = v;
    }
    A.budget -= (s32)A.dtc * 2;
    A.sa1_dma = 1;
}

/* ---- registers ---- */

/* The arithmetic unit, when MB's high byte is written: a product, a quotient
 * and remainder, or a product added to the 40-bit sum. */
static void math(void) {
    if (A.mcnt & 2) {
        s64 r = (s64)(A.mr & 0xFFFFFFFFFFull) + (s32)(s16)A.ma * (s32)(s16)A.mb;
        A.overflow = r >= (1ll << 40);
        A.mr = (u64)r & 0xFFFFFFFFFFull;
    } else if (!(A.mcnt & 1)) {
        A.mr = (u32)((s32)(s16)A.ma * (s32)(s16)A.mb);
    } else if (!A.mb) {
        A.mr = 0;
    } else {
        s32 dividend = (s16)A.ma;
        u32 divisor = A.mb;
        s32 rem = dividend % (s32)divisor;
        if (rem < 0) rem += (s32)divisor;
        A.mr = (u32)(u16)rem << 16 | (u16)((dividend - rem) / (s32)divisor);
    }
    A.mb = 0;
}

/* The bit reader: moves on by the number of bits last asked for, and shows the
 * bits from there. */
static void bits_advance(void) {
    u32 n = A.vbd & 15;
    if (!n) n = 16;
    A.vbit += n;
    A.va += A.vbit >> 3;
    A.vbit &= 7;
}

/* 16 bits of the stream, starting at any bit. */
static u32 bits_window(void) {
    u32 d = peek(A.va & 0xFFFFFF) | peek((A.va + 1) & 0xFFFFFF) << 8
        | peek((A.va + 2) & 0xFFFFFF) << 16;
    return d >> (A.vbit & 7);
}

/* The registers, $2300-$230E for reading and $2200-$225B for writing, which
 * both CPUs reach. */
static u8 reg_read(u32 a) {
    switch (a) {
    case 0x2300:
        return (u8)(A.snes_irq << 7 | (A.scnt & 0x40) | A.snes_chdma << 5 | (A.scnt & 0x1F));
    case 0x2301:
        return (u8)(A.sa1_irq << 7 | A.sa1_timer << 6 | A.sa1_dma << 5 | A.sa1_nmi << 4
            | (A.ccnt & 0x0F));
    case 0x2302: return (u8)A.th;
    case 0x2303: return (u8)(A.th >> 8);
    case 0x2304: return (u8)A.tv;
    case 0x2305: return (u8)(A.tv >> 8);
    case 0x2306: return (u8)A.mr;
    case 0x2307: return (u8)(A.mr >> 8);
    case 0x2308: return (u8)(A.mr >> 16);
    case 0x2309: return (u8)(A.mr >> 24);
    case 0x230A: return (u8)(A.mr >> 32);
    case 0x230B: return (u8)(A.overflow << 7);
    case 0x230C: return (u8)bits_window();
    case 0x230D: {
        u8 v = (u8)(bits_window() >> 8);
        if (A.vbd & 0x80) bits_advance();
        return v;
    }
    case 0x230E: return 0x23;
    default: return g.mdr;
    }
}

/* The chip's control registers, $2200-$225B. */
static void reg_write(u32 a, u8 v) {
    switch (a) {
    case 0x2200: {
        u8 was = A.ccnt;
        A.ccnt = v;
        if (v & 0x80) A.sa1_irq = 1;
        if (v & 0x10) { A.sa1_nmi = 1; if (A.cie & 0x10) A.cpu.nmi_pending = 1; }
        if ((was & 0x20) && !(v & 0x20)) start_cpu();
        break;
    }
    case 0x2201: A.sie = v; break;
    case 0x2202: if (v & 0x80) A.snes_irq = 0; if (v & 0x20) A.snes_chdma = 0; break;
    case 0x2203: A.crv = (u16)((A.crv & 0xFF00) | v); break;
    case 0x2204: A.crv = (u16)((A.crv & 0x00FF) | v << 8); break;
    case 0x2205: A.cnv = (u16)((A.cnv & 0xFF00) | v); break;
    case 0x2206: A.cnv = (u16)((A.cnv & 0x00FF) | v << 8); break;
    case 0x2207: A.civ = (u16)((A.civ & 0xFF00) | v); break;
    case 0x2208: A.civ = (u16)((A.civ & 0x00FF) | v << 8); break;
    case 0x2209: A.scnt = v; if (v & 0x80) A.snes_irq = 1; break;
    case 0x220A: A.cie = v; break;
    case 0x220B:
        if (v & 0x80) A.sa1_irq = 0;
        if (v & 0x40) A.sa1_timer = 0;
        if (v & 0x20) A.sa1_dma = 0;
        if (v & 0x10) A.sa1_nmi = 0;
        break;
    case 0x220C: A.snv = (u16)((A.snv & 0xFF00) | v); break;
    case 0x220D: A.snv = (u16)((A.snv & 0x00FF) | v << 8); break;
    case 0x220E: A.siv = (u16)((A.siv & 0xFF00) | v); break;
    case 0x220F: A.siv = (u16)((A.siv & 0x00FF) | v << 8); break;
    case 0x2210: A.tmc = v; break;
    case 0x2211: A.th = A.tv = 0; break;
    case 0x2212: A.hcnt = (u16)((A.hcnt & 0x100) | v); break;
    case 0x2213: A.hcnt = (u16)((A.hcnt & 0xFF) | (v & 1) << 8); break;
    case 0x2214: A.vcnt = (u16)((A.vcnt & 0x100) | v); break;
    case 0x2215: A.vcnt = (u16)((A.vcnt & 0xFF) | (v & 1) << 8); break;
    case 0x2220: case 0x2221: case 0x2222: case 0x2223: A.mmc[a & 3] = v; break;
    case 0x2224: A.bmaps = v; break;
    case 0x2225: A.bmap = v; break;
    case 0x2226: A.sbwe = v; break;
    case 0x2227: A.cbwe = v; break;
    case 0x2228: A.bwpa = v; break;
    case 0x2229: A.siwp = v; break;
    case 0x222A: A.ciwp = v; break;
    case 0x2230: A.dcnt = v; if (!(v & 0x20)) A.cc_line = 0; break;
    case 0x2231: A.cdma = v; if (v & 0x80) A.cc1_active = 0; break;
    case 0x2232: A.sda = (A.sda & 0xFFFF00) | v; break;
    case 0x2233: A.sda = (A.sda & 0xFF00FF) | (u32)v << 8; break;
    case 0x2234: A.sda = (A.sda & 0x00FFFF) | (u32)v << 16; break;
    case 0x2235: A.dda = (A.dda & 0xFFFF00) | v; break;
    case 0x2236:
        A.dda = (A.dda & 0xFF00FF) | (u32)v << 8;
        if (A.dcnt & 0x80) {
            if (!(A.dcnt & 0x20) && !(A.dcnt & 4)) dma_normal();
            else if ((A.dcnt & 0x30) == 0x30) { A.cc1_active = 1; A.snes_chdma = 1; }
        }
        break;
    case 0x2237:
        A.dda = (A.dda & 0x00FFFF) | (u32)v << 16;
        if ((A.dcnt & 0xA4) == 0x84) dma_normal();
        break;
    case 0x2238: A.dtc = (u16)((A.dtc & 0xFF00) | v); break;
    case 0x2239: A.dtc = (u16)((A.dtc & 0x00FF) | v << 8); break;
    case 0x223F: A.bbf = v; break;
    case 0x2250: A.mcnt = v; if (v & 2) A.mr = 0; break;
    case 0x2251: A.ma = (u16)((A.ma & 0xFF00) | v); break;
    case 0x2252: A.ma = (u16)((A.ma & 0x00FF) | v << 8); break;
    case 0x2253: A.mb = (u16)((A.mb & 0xFF00) | v); break;
    case 0x2254: A.mb = (u16)((A.mb & 0x00FF) | v << 8); math(); break;
    case 0x2258: A.vbd = v; if (!(v & 0x80)) bits_advance(); break;
    case 0x2259: A.va = (A.va & 0xFFFF00) | v; break;
    case 0x225A: A.va = (A.va & 0xFF00FF) | (u32)v << 8; break;
    case 0x225B: A.va = (A.va & 0x00FFFF) | (u32)v << 16; A.vbit = 0; break;
    default:
        if (a >= 0x2240 && a < 0x2250) {
            A.brf[a & 15] = v;
            if ((a & 7) == 7 && (A.dcnt & 0xB0) == 0xA0) cc2_row();
        }
        break;
    }
}

/* ---- the main CPU's side ---- */

/* Whether the SA-1, or its character conversion, asks the main CPU for an
 * IRQ. */
u32 sa1_snes_irq(void) {
    return (A.snes_irq && (A.sie & 0x80)) || (A.snes_chdma && (A.sie & 0x20));
}

/* The cartridge as the main CPU sees it. */
u8 sa1_snes_read(u32 addr) {
    u32 bank = addr >> 16, a = addr & 0xFFFF;
    if (!(bank & 0x40) && a < 0x8000) {
        if (a >= 0x2200 && a < 0x2400) return reg_read(a);
        if (a >= 0x3000 && a < 0x3800) return A.iram[a & 0x7FF];
        if (a >= 0x6000) {
            u32 off = ((A.bmaps & 0x1F) << 13 | (a & 0x1FFF)) & bw_mask;
            return A.cc1_active ? cc1_read(off) : g.sram[off];
        }
        return g.mdr;
    }
    if (is_rom(addr)) {
        /* The SA-1 can give the main CPU its own NMI and IRQ vectors. */
        if (bank == 0 && (A.scnt & 0x10) && (a == 0xFFEA || a == 0xFFEB))
            return (u8)(A.snv >> ((a & 1) * 8));
        if (bank == 0 && (A.scnt & 0x40) && (a == 0xFFEE || a == 0xFFEF))
            return (u8)(A.siv >> ((a & 1) * 8));
        return rom_read(addr);
    }
    if ((bank & 0xF0) == 0x40) {
        u32 off = addr & bw_mask;
        return A.cc1_active ? cc1_read(off) : g.sram[off];
    }
    return g.mdr;
}

/* What the main CPU sees of this chip and its memory. */
void sa1_snes_write(u32 addr, u8 v) {
    u32 bank = addr >> 16, a = addr & 0xFFFF;
    if (!(bank & 0x40) && a < 0x8000) {
        if (a >= 0x2200 && a < 0x2400) reg_write(a, v);
        else if (a >= 0x3000 && a < 0x3800) {
            if (A.siwp & (1u << ((a >> 8) & 7))) A.iram[a & 0x7FF] = v;
        } else if (a >= 0x6000) bw_write((A.bmaps & 0x1F) << 13 | (a & 0x1FFF), v);
        return;
    }
    if ((bank & 0xF0) == 0x40) bw_write(addr, v);
}

/* ---- cheats: where a main-CPU address leads (see emu_common.h) ---- */

/* The RAM byte at an address, or 0; and the ROM offset, or ~0. */
u8 *sa1_ram(u32 addr) {
    u32 bank = addr >> 16, a = addr & 0xFFFF;
    if ((bank & 0xF0) == 0x40) return &g.sram[addr & bw_mask];
    if (bank & 0x40) return 0;
    if (a >= 0x3000 && a < 0x3800) return &A.iram[a & 0x7FF];
    if (a >= 0x6000 && a < 0x8000)
        return &g.sram[((A.bmaps & 0x1F) << 13 | (a & 0x1FFF)) & bw_mask];
    return 0;
}

u32 sa1_rom_offset(u32 addr) {
    u32 off = is_rom(addr) ? rom_wrap(rom_offset(addr)) : ~0u;
    return off < sa1_rom_size ? off : ~0u;
}

/* ---- the SA-1 CPU's side ---- */

/* Whether the main CPU, the timer or a finished DMA interrupts the SA-1. */
u32 sa1_irq_line(void) {
    return (A.sa1_irq && (A.cie & 0x80)) || (A.sa1_timer && (A.cie & 0x40))
        || (A.sa1_dma && (A.cie & 0x20));
}

void sa1_idle(void) { A.budget -= 2; }

/* The cartridge as the SA-1 sees it. BW-RAM costs twice as much time. */
u8 sa1_read(u32 addr) {
    u32 bank = addr >> 16, a = addr & 0xFFFF;
    A.budget -= 2;
    if (is_rom(addr)) {
        /* Its interrupt vectors come from registers. */
        if (bank == 0 && a >= 0xFFEA) {
            if (a == 0xFFEA || a == 0xFFEB || a == 0xFFFA || a == 0xFFFB)
                return (u8)(A.cnv >> ((a & 1) * 8));
            if (a == 0xFFEE || a == 0xFFEF || a == 0xFFFE || a == 0xFFFF)
                return (u8)(A.civ >> ((a & 1) * 8));
            if (a == 0xFFFC || a == 0xFFFD) return (u8)(A.crv >> ((a & 1) * 8));
        }
        return rom_read(addr);
    }
    if (!(bank & 0x40)) {
        if (a < 0x0800 || (a >= 0x3000 && a < 0x3800)) return A.iram[a & 0x7FF];
        if (a >= 0x2200 && a < 0x2400) return reg_read(a);
        if (a >= 0x6000 && a < 0x8000) {
            A.budget -= 2;
            if (A.bmap & 0x80) return bitmap_read((u32)(A.bmap & 0x7F) << 13 | (a & 0x1FFF));
            return g.sram[((A.bmap & 0x1F) << 13 | (a & 0x1FFF)) & bw_mask];
        }
        return g.mdr;
    }
    if ((bank & 0xF0) == 0x40) { A.budget -= 2; return g.sram[addr & bw_mask]; }
    if ((bank & 0xF0) == 0x60) { A.budget -= 2; return bitmap_read(addr & 0xFFFFF); }
    return g.mdr;
}

/* What the chip's own CPU sees. Each access takes two cycles, and RAM more. */
void sa1_write(u32 addr, u8 v) {
    u32 bank = addr >> 16, a = addr & 0xFFFF;
    A.budget -= 2;
    if (is_rom(addr)) return;
    if (!(bank & 0x40)) {
        if (a < 0x0800 || (a >= 0x3000 && a < 0x3800)) {
            if (A.ciwp & (1u << ((a >> 8) & 7))) A.iram[a & 0x7FF] = v;
        } else if (a >= 0x2200 && a < 0x2400) {
            reg_write(a, v);
        } else if (a >= 0x6000 && a < 0x8000) {
            A.budget -= 2;
            if (A.bmap & 0x80) bitmap_write((u32)(A.bmap & 0x7F) << 13 | (a & 0x1FFF), v);
            else bw_write((A.bmap & 0x1F) << 13 | (a & 0x1FFF), v);
        }
        return;
    }
    if ((bank & 0xF0) == 0x40) { A.budget -= 2; bw_write(addr, v); }
    else if ((bank & 0xF0) == 0x60) { A.budget -= 2; bitmap_write(addr & 0xFFFFF, v); }
}

/* ---- running ---- */

/* The timer counts dots (4 master cycles): H 0-340 and the frame's lines,
 * or a linear 18-bit count. Its IRQ fires at HCNT, VCNT or both. */
static void timer_run(u32 cycles) {
    u32 hmax = (A.tmc & 0x80) ? 512 : 341, vmax = (A.tmc & 0x80) ? 512 : g.lines;
    A.tdiv += cycles;
    if (!(A.tmc & 3)) {
        u32 dots = A.tdiv >> 2;
        A.tdiv &= 3;
        dots += A.th;
        if (dots >= hmax || A.tv >= vmax) {
            A.tv = (u16)((A.tv + dots / hmax) % vmax);
            dots %= hmax;
        }
        A.th = (u16)dots;
        return;
    }
    while (A.tdiv >= 4) {
        u32 hit;
        A.tdiv -= 4;
        if (++A.th >= hmax) { A.th = 0; if (++A.tv >= vmax) A.tv = 0; }
        if ((A.tmc & 3) == 3) hit = A.th == A.hcnt && A.tv == A.vcnt;
        else if (A.tmc & 1) hit = A.th == A.hcnt;
        else hit = A.tv == A.vcnt && A.th == 0;
        if (hit) A.sa1_timer = 1;
    }
}

/* Runs the SA-1 for the time the main CPU just spent. */
void sa1_clock(u32 cycles) {
    timer_run(cycles);
    if (A.ccnt & 0x60) { A.budget = 0; return; }       /* held in reset or waiting */
    A.budget += (s32)cycles;
    while (A.budget > 0 && !(A.ccnt & 0x60)) sa1_cpu_step();
}
