/*
 * gba_bios.c — the built-in replacement for Nintendo's BIOS, used when the
 * user supplies none. Original code.
 *
 * Games call BIOS functions with SWI; with no BIOS file loaded the CPU hands
 * those here and they run in C. The only BIOS code that runs as ARM code is
 * the interrupt dispatcher at 0x18, which jumps to the handler a game puts
 * at 0x03FFFFFC, exactly as the real one does.
 */
#include "gba.h"

static s16 sin_table[256];

/* The interrupt dispatcher: at 0x18 "b 0x128", then at 0x128
 *   stmfd sp!, {r0-r3, r12, lr}
 *   mov   r0, #0x04000000
 *   add   lr, pc, #0
 *   ldr   pc, [r0, #-4]
 *   ldmfd sp!, {r0-r3, r12, lr}
 *   subs  pc, lr, #4                                                      */
static const u32 irq_stub[6] = {
    0xE92D500F, 0xE3A00301, 0xE28FE000, 0xE510F004, 0xE8BD500F, 0xE25EF004};

/* Puts an ARM instruction in the BIOS area. */
static void put32(u32 at, u32 v) {
    gba_bios[at] = (u8)v; gba_bios[at + 1] = (u8)(v >> 8);
    gba_bios[at + 2] = (u8)(v >> 16); gba_bios[at + 3] = (u8)(v >> 24);
}

/* sin(x) by its series, for the table (x in -pi..pi). */
static double series_sin(double x) {
    double term = x, sum = x;
    int i;
    for (i = 1; i < 12; i++) {
        term *= -x * x / ((2 * i) * (2 * i + 1));
        sum += term;
    }
    return sum;
}

void bios_hle_init(void) {
    u32 i;
    memset(gba_bios, 0, sizeof gba_bios);
    /* Reset vector. Power-on starts the game directly, but a game that jumps
       to 0 (some call a null function pointer, or reset on purpose) restarts
       through the BIOS reset code; here that is SoftReset: swi 0. */
    put32(0x00, 0xEF000000);
    put32(0x18, 0xEA000042);    /* b 0x128 */
    for (i = 0; i < 6; i++) put32(0x128 + i * 4, irq_stub[i]);
    /* Fetched (not run) after the dispatcher returns; games that read the
     * protected BIOS then see it, as with the real one ("ldrb r12, [lr,
     * #-2]"). */
    put32(0x144, 0xE55EC002);
    for (i = 0; i < 256; i++) {
        double a = (double)(s32)i * (6.283185307179586 / 256.0);
        double v;
        if (a > 3.141592653589793) a -= 6.283185307179586;
        v = series_sin(a) * 16384.0;
        sin_table[i] = (s16)(v < 0 ? v - 0.5 : v + 0.5);
    }
}

/* ------------------------------------------------------------- maths */

/* Whole square root, a bit at a time. */
static u32 isqrt(u32 v) {
    u32 res = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= res + bit) { v -= res + bit; res = (res >> 1) + bit; }
        else res >>= 1;
        bit >>= 2;
    }
    return res;
}

/* The console's own series for the arctangent of a 2.14 number, so that
 * results are the same to the last bit. */
static s32 arctan(s32 x) {
    static const u16 terms[8] = { 0xA9, 0x390, 0x91C, 0xFB6, 0x16AA, 0x2081, 0x3651, 0xA2F9 };
    s32 square = -((x * x) >> 14), sum = 0;
    u32 i;
    for (i = 0; i < 8; i++) sum = ((sum * square) >> 14) + terms[i];
    return (x * sum) >> 16;
}

/* The angle of (x, y), 0x10000 to the turn: from the nearer axis, so the
 * slope is at most 1. */
static u32 arctan2(s32 x, s32 y) {
    s32 wide = x < 0 ? -x : x, high = y < 0 ? -y : y;
    if (!wide && !high) return 0;
    if (wide > high || (wide == high && (x > 0 || y > 0)))
        return (u32)((x < 0 ? 0x8000 : y < 0 ? 0x10000 : 0) + arctan((y * 0x4000) / x));
    return (u32)((y < 0 ? 0xC000 : 0x4000) - arctan((x * 0x4000) / y));
}

/* 2 to the power x, for MidiKey2Freq. */
static double pow2(double x) {
    s32 whole = (s32)x;
    double frac, term = 1, sum = 1, result;
    int i;
    if ((double)whole > x) whole--;
    frac = (x - whole) * 0.6931471805599453;
    for (i = 1; i < 16; i++) { term *= frac / i; sum += term; }
    result = sum;
    for (; whole > 0; whole--) result *= 2;
    for (; whole < 0; whole++) result /= 2;
    return result;
}

/* ---------------------------------------------------- copies and fills */

/* CpuSet and CpuFastSet: copy, or fill with the first value. */
static void cpu_set(u32 src, u32 dst, u32 cnt, u32 fast) {
    u32 n = cnt & 0x1FFFFF, fill = (cnt >> 24) & 1, word = fast || ((cnt >> 26) & 1), i;
    if ((src & 0x0E000000) == 0) return;   /* the BIOS refuses to read itself */
    if (fast) n = (n + 7) & ~7u;
    if (word) {
        u32 v = mem_read32(src & ~3u);
        src &= ~3u; dst &= ~3u;
        for (i = 0; i < n; i++) {
            if (!fill) v = mem_read32(src + i * 4);
            mem_write32(dst + i * 4, v);
        }
    } else {
        u32 v = mem_read16(src & ~1u);
        src &= ~1u; dst &= ~1u;
        for (i = 0; i < n; i++) {
            if (!fill) v = mem_read16(src + i * 2);
            mem_write16(dst + i * 2, v);
        }
    }
}

/* -------------------------------------------------------- decompression */

/* Output that remembers the last 4 KiB (for LZ77 back-references) and, for
 * VRAM, writes whole halfwords. */
static u8 history[4096];
typedef struct { u32 dst, vram, pending, has, pos; } Out;

/* One byte of unpacked data. Video memory takes only halfwords, so there two
 * bytes are joined first. */
static void emit(Out *o, u32 b) {
    b &= 0xFF;
    history[o->pos++ & 4095] = (u8)b;
    if (!o->vram) { mem_write8(o->dst++, b); return; }
    if (!o->has) {
        o->pending = b;
        o->has = 1;
        return;
    }
    mem_write16(o->dst, o->pending | b << 8);
    o->dst += 2;
    o->has = 0;
}

/* Each flag bit: a byte as it is, or 3 to 18 bytes from up to 4 KiB back. */
static void lz77(u32 src, u32 dst, u32 vram) {
    u32 size = mem_read32(src & ~3u) >> 8;
    Out o = { dst, vram, 0, 0, 0 };
    src += 4;
    while (size) {
        u32 flags = mem_read8(src++), bit;
        for (bit = 0; bit < 8 && size; bit++, flags <<= 1) {
            if (flags & 0x80) {
                u32 b1 = mem_read8(src), b2 = mem_read8(src + 1), len, disp;
                src += 2;
                len = (b1 >> 4) + 3;
                disp = (((b1 & 15) << 8) | b2) + 1;
                while (len-- && size) { emit(&o, history[(o.pos - disp) & 4095]); size--; }
            } else {
                emit(&o, mem_read8(src++));
                size--;
            }
        }
    }
}

/* Run lengths: a flag byte, then one byte to repeat or several to copy. */
static void rl_uncomp(u32 src, u32 dst, u32 vram) {
    u32 size = mem_read32(src & ~3u) >> 8;
    Out o = { dst, vram, 0, 0, 0 };
    src += 4;
    while (size) {
        u32 flag = mem_read8(src++), len;
        if (flag & 0x80) {
            u32 b = mem_read8(src++);
            for (len = (flag & 0x7F) + 3; len && size; len--, size--) emit(&o, b);
        } else {
            for (len = (flag & 0x7F) + 1; len && size; len--, size--) emit(&o, mem_read8(src++));
        }
    }
}

/* Huffman codes: each bit picks a branch of the tree until a value is
 * reached. */
static void huff_uncomp(u32 src, u32 dst) {
    u32 header = mem_read32(src & ~3u), size = header >> 8, bits = header & 15;
    u32 tree = src + 5, stream = src + 4 + (mem_read8(src + 4) + 1) * 2;
    u32 node = tree, acc = 0, acc_bits = 0;
    if (bits != 4 && bits != 8) bits = 8;
    stream = (stream + 3) & ~3u;
    while (size) {
        u32 word = mem_read32(stream), i;
        stream += 4;
        for (i = 0; i < 32 && size; i++) {
            u32 bit = (word >> (31 - i)) & 1, val = mem_read8(node);
            u32 child = (node & ~1u) + (val & 0x3F) * 2 + 2 + bit;
            if (val & (bit ? 0x40 : 0x80)) {
                acc |= (mem_read8(child) & ((1u << bits) - 1)) << acc_bits;
                acc_bits += bits;
                node = tree;
                if (acc_bits == 32) {
                    mem_write32(dst, acc);
                    dst += 4;
                    acc = 0; acc_bits = 0;
                    size = size >= 4 ? size - 4 : 0;
                }
            } else {
                node = child;
            }
        }
    }
}

/* Each value was stored as the difference from the one before. */
static void diff_unfilter(u32 src, u32 dst, u32 unit16, u32 vram) {
    u32 size = mem_read32(src & ~3u) >> 8, acc = 0;
    src += 4;
    if (unit16) {
        for (; size >= 2; size -= 2, src += 2, dst += 2) {
            acc = (acc + mem_read16(src)) & 0xFFFF;
            mem_write16(dst, acc);
        }
    } else {
        Out o = { dst, vram, 0, 0, 0 };
        for (; size; size--, src++) {
            acc = (acc + mem_read8(src)) & 0xFF;
            emit(&o, acc);
        }
    }
}

/* Widens each unit of 1 to 8 bits to 1 to 32, adding an offset. */
static void bit_unpack(u32 src, u32 dst, u32 info) {
    u32 len = mem_read16(info), sw = mem_read8(info + 2), dw = mem_read8(info + 3),
        off = mem_read32(info + 4);
    u32 zero = off >> 31, acc = 0, bits = 0, i, b;
    off &= 0x7FFFFFFF;
    if (!sw || sw > 8 || !dw || dw > 32) return;
    for (i = 0; i < len; i++) {
        u32 byte = mem_read8(src + i);
        for (b = 0; b < 8; b += sw) {
            u32 v = (byte >> b) & ((1u << sw) - 1);
            if (v || zero) v += off;
            acc |= (dw == 32 ? v : v & ((1u << dw) - 1)) << bits;
            bits += dw;
            if (bits >= 32) {
                mem_write32(dst, acc);
                dst += 4;
                acc = 0; bits = 0;
            }
        }
    }
}

/* ------------------------------------------------------- affine helpers */

/* Background matrices and start points, from scale, angle and center. */
static void bg_affine_set(u32 src, u32 dst, u32 count) {
    for (; count; count--, src += 20, dst += 16) {
        s32 ox = (s32)mem_read32(src), oy = (s32)mem_read32(src + 4);
        s32 cx = (s16)mem_read16(src + 8), cy = (s16)mem_read16(src + 10);
        s32 sx = (s16)mem_read16(src + 12), sy = (s16)mem_read16(src + 14);
        u32 theta = mem_read16(src + 16) >> 8;
        s32 sn = sin_table[theta], cs = sin_table[(theta + 64) & 255];
        s32 pa = (sx * cs) >> 14, pb = -(sx * sn) >> 14, pc = (sy * sn) >> 14, pd = (sy * cs) >> 14;
        mem_write16(dst, (u32)pa & 0xFFFF);
        mem_write16(dst + 2, (u32)pb & 0xFFFF);
        mem_write16(dst + 4, (u32)pc & 0xFFFF);
        mem_write16(dst + 6, (u32)pd & 0xFFFF);
        mem_write32(dst + 8, (u32)(ox - (pa * cx + pb * cy)));
        mem_write32(dst + 12, (u32)(oy - (pc * cx + pd * cy)));
    }
}

/* Sprite matrices, off bytes between their values. */
static void obj_affine_set(u32 src, u32 dst, u32 count, u32 off) {
    for (; count; count--, src += 8, dst += off * 4) {
        s32 sx = (s16)mem_read16(src), sy = (s16)mem_read16(src + 2);
        u32 theta = mem_read16(src + 4) >> 8;
        s32 sn = sin_table[theta], cs = sin_table[(theta + 64) & 255];
        mem_write16(dst, (u32)((sx * cs) >> 14) & 0xFFFF);
        mem_write16(dst + off, (u32)(-(sx * sn) >> 14) & 0xFFFF);
        mem_write16(dst + off * 2, (u32)((sy * sn) >> 14) & 0xFFFF);
        mem_write16(dst + off * 3, (u32)((sy * cs) >> 14) & 0xFFFF);
    }
}

/* ---------------------------------------------------------- the calls */

/* Clears the memories and registers the flags ask for. */
static void register_ram_reset(u32 flags) {
    if (flags & 0x01) memset(g.ewram, 0, sizeof g.ewram);
    if (flags & 0x02) memset(g.iwram, 0, 0x7E00);
    if (flags & 0x04) memset(g.palette, 0, sizeof g.palette);
    if (flags & 0x08) memset(g.vram, 0, sizeof g.vram);
    if (flags & 0x10) memset(g.oam, 0, sizeof g.oam);
    if (flags & 0x20) memset(g.io + 0x120, 0, 0x40);
    if (flags & 0x40) {
        apu_sync();
        memset(g.io + 0x60, 0, 0x50);
        g.io[0x89] = 2;                            /* SOUNDBIAS: the middle */
        apu_reset();
    }
    if (flags & 0x80) {
        memset(g.io, 0, 0x60);
        g.io[0] = 0x80;
        g.io[0x21] = g.io[0x27] = g.io[0x31] = g.io[0x37] = 1;
    }
}

/* In intr_wait: the game's r12 was kept (not so in states of older versions). */
#define R12_KEPT 0x40000000u

/* Sleeps until an interrupt handler has set one of the flags. */
static void intr_wait(u32 discard, u32 flags) {
    u32 check = mem_read16(0x03007FF8);
    /* The real wait loop keeps 0x04000000 in r12, and some games' interrupt
       handlers use it to set the flags (strh r0, [r12, #-8]). The game's own
       r12 is kept where the BIOS puts it, on the supervisor stack, and comes
       back at the end: Blades of Thunder counts its waits in it. */
    u32 kept = ((g.cpu.cpsr & 0x1F) == MODE_SVC ? g.cpu.r[13] : g.cpu.bank_r13[BANK_SVC]) - 8;
    if (!g.cpu.intr_wait) {
        g.ime = 1;
        g.io[0x208] = 1;
        if (discard) mem_write16(0x03007FF8, check & ~flags);
        else if (check & flags) { mem_write16(0x03007FF8, check & ~(check & flags)); return; }
        g.cpu.intr_wait = flags | 0x80000000u | R12_KEPT;
        mem_write32(kept, g.cpu.r[12]);
        g.cpu.r[12] = 0x04000000;
    } else {
        u32 hit = check & g.cpu.intr_wait & 0xFFFF;
        if (hit) {
            mem_write16(0x03007FF8, check & ~hit);
            if (g.cpu.intr_wait & R12_KEPT) g.cpu.r[12] = mem_read32(kept);
            g.cpu.intr_wait = 0;
            return;
        }
    }
    /* Not yet: halt, and run this SWI again after the next interrupt. */
    cpu_halt(0);
    cpu_repeat_instruction();
}

/* Runs BIOS call `number` with its arguments in the registers. */
void bios_hle_swi(u32 number) {
    u32 *r = g.cpu.r;
    g.cpu.last_bios_opcode = 0xE3A02004;
    switch (number) {
    case 0x00: {                                   /* SoftReset */
        u32 to_ram = mem_read8(0x03007FFA);
        memset(g.iwram + 0x7E00, 0, 0x200);
        cpu_reset(1);
        cpu_branch(to_ram ? 0x02000000 : 0x08000000);
        break;
    }
    case 0x01: register_ram_reset(r[0]); break;
    case 0x02: case 0x03: cpu_halt(number == 3); break;             /* Halt, Stop */
    case 0x04: intr_wait(r[0] & 1, r[1] & 0x3FFF); break;
    case 0x05: /* VBlankIntrWait */
        r[0] = 1;
        r[1] = 1;
        intr_wait(1, 1);
        break;
    case 0x06: case 0x07: {                        /* Div, DivArm */
        s32 num = (s32)(number == 6 ? r[0] : r[1]), den = (s32)(number == 6 ? r[1] : r[0]);
        if (!den) {
            r[0] = num < 0 ? 0xFFFFFFFFu : 1;
            r[1] = (u32)num;
            r[3] = 1;
            break;
        }
        if (num == (s32)0x80000000 && den == -1) {
            r[0] = 0x80000000u;
            r[1] = 0;
            r[3] = 0x80000000u;
            break;
        }
        r[0] = (u32)(num / den);
        r[1] = (u32)(num % den);
        r[3] = (u32)((num / den) < 0 ? -(num / den) : (num / den));
        break;
    }
    case 0x08: r[0] = isqrt(r[0]); break;          /* Sqrt, ArcTan, ArcTan2, CpuSet, CpuFastSet */
    case 0x09: r[0] = (u32)arctan((s16)r[0]) & 0xFFFF; break;
    case 0x0A: r[0] = arctan2((s16)r[0], (s16)r[1]) & 0xFFFF; break;
    case 0x0B: cpu_set(r[0], r[1], r[2], 0); break;
    case 0x0C: cpu_set(r[0], r[1], r[2], 1); break;
    case 0x0D: r[0] = 0xBAAE187F; break;           /* GetBiosChecksum: the GBA BIOS's value */
    case 0x0E: bg_affine_set(r[0], r[1], r[2]); break;
    case 0x0F: obj_affine_set(r[0], r[1], r[2], r[3]); break;
    case 0x10: bit_unpack(r[0], r[1], r[2]); break;
    case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: case 0x18:
        /* The BIOS refuses a source whose start or end (start plus the
           length in the header) lies in its own area. Riviera passes
           0xFFFFFFFF, a table's end marker: the length read there wraps the
           end round to 0, so nothing is written. */
        if (!(r[0] & 0x0E000000) || !((r[0] + (mem_read32(r[0] & ~3u) >> 8)) & 0x0E000000)) break;
        if (number == 0x11) lz77(r[0], r[1], 0);
        else if (number == 0x12) lz77(r[0], r[1], 1);
        else if (number == 0x13) huff_uncomp(r[0], r[1]);
        else if (number == 0x14) rl_uncomp(r[0], r[1], 0);
        else if (number == 0x15) rl_uncomp(r[0], r[1], 1);
        else diff_unfilter(r[0], r[1], number == 0x18, number == 0x17);
        break;
    case 0x19: {                                   /* SoundBias */
        u32 bias = (io16(0x88) & ~0x3FFu) | (r[0] ? 0x200 : 0);
        apu_sync();
        g.io[0x88] = (u8)bias; g.io[0x89] = (u8)(bias >> 8);
        break;
    }
    case 0x1F: {                                   /* MidiKey2Freq */
        double freq = (double)mem_read32(r[0] + 4);
        double e = (180.0 - (double)r[1] - (double)r[2] / 256.0) / 12.0;
        r[0] = (u32)(freq / pow2(e));
        break;
    }
    default:
        /* The BIOS sound driver (0x1A-0x1E, 0x20-0x2A) and multiboot are
           not provided; games almost always bring their own driver. */
        emu_note("bios-call-missing", number);
        break;
    }
}
