/*
 * snes_cx4.c — the Cx4, the processor in Mega Man X2 and X3's cartridges.
 *
 * Original code. The Cx4 is a Hitachi HG51B169: a small processor with
 * 24-bit registers that runs code from the game ROM, 256 instructions to a
 * page. The CPU reaches it at $6000-$7FFF in banks $00-$3F and $80-$BF:
 * its 3 KiB of RAM at $6000-$6BFF, its ports at $7F40-$7F7F, and its
 * registers R0-R15 at $7F80-$7FAF, three bytes each. The only thing built
 * into the chip is a table of 1024 constants (reciprocals, square roots and
 * trigonometry), which snes_cx4_table.h makes from the formulas that
 * describe it (tests/cx4_table.py).
 *
 * The game sets the program's base address ($7F49-$7F4B) and page
 * ($7F4D-$7F4E), then writes the start address to $7F4F. The program runs
 * to its STOP here and now; the chip then reads as busy for about as many
 * master cycles as it took, so the game's wait on $7F5E bit 6 still waits.
 * $7F47 copies bytes from the game ROM to the chip's RAM. The instruction
 * set is as publicly documented, checked against the games' own programs.
 */
#include "snes.h"
#include "snes_cx4_table.h"

#define X g.cx4
#define M24 0xFFFFFFu

static const u8 *cx4_rom;           /* the game ROM, for code and data reads */
static u32 cx4_rom_size, cx4_rom_p2;
static u32 cx4_user[1024];          /* the chip's data ROM from the user's file */
static u32 cx4_user_on;             /* 1 when cx4_user replaces the computed table */

/* Takes the chip's data ROM from a 3 KiB file: 1024 entries of 3 bytes,
 * low byte first, already checked by the caller. */
void cx4_set_table(const u8 *b) {
    u32 i;
    for (i = 0; i < 1024; i++)
        cx4_user[i] = b[i * 3] | (u32)b[i * 3 + 1] << 8 | (u32)b[i * 3 + 2] << 16;
    cx4_user_on = 1;
}

u32 cx4_table_id(void) { return cx4_user_on; }

/* The game's ROM; none means no chip. */
void cx4_setup(const u8 *rom, u32 size) {
    cx4_rom = rom;
    cx4_rom_size = size;
    for (cx4_rom_p2 = 1; cx4_rom_p2 * 2 <= size; cx4_rom_p2 *= 2) {}
}

/* A byte of the game ROM by its offset in the file, mirrored as the
 * LoROM board does when the size isn't a power of two. */
static u8 rom_byte(u32 i) {
    if (!cx4_rom_size) return 0;
    if (i >= cx4_rom_size) {
        i &= 2 * cx4_rom_p2 - 1;
        if (i >= cx4_rom_size) i = cx4_rom_p2 + (i - cx4_rom_p2) % (cx4_rom_size - cx4_rom_p2);
    }
    return cx4_rom[i];
}

/* A LoROM address as an offset in the ROM. */
static u32 lorom(u32 addr) { return ((addr >> 16) & 0x7F) * 0x8000u + (addr & 0x7FFF); }

/* The ports hold 24-bit addresses and 16-bit lengths, low byte first. */
static u32 port24(u32 i) { return X.io[i] | (u32)X.io[i + 1] << 8 | (u32)X.io[i + 2] << 16; }
static u32 port16(u32 i) { return X.io[i] | (u32)X.io[i + 1] << 8; }

/* ---- the processor ---- */

/* Numbers a program can name as an operand. */
static const u32 constants[16] = {
    0x000000, 0xFFFFFF, 0x00FF00, 0xFF0000, 0x00FFFF, 0xFFFF00, 0x800000, 0x7FFFFF,
    0x008000, 0x007FFF, 0xFF7FFF, 0xFFFF7F, 0x010000, 0xFEFFFF, 0x000100, 0x00FEFF,
};

/* A 24-bit number with its sign. */
static u32 sx24(u32 v) { return (v & 0x800000) ? v | 0xFF000000u : v; }

/* Reads and writes a register by its operand number. */
static u32 get(u32 o) {
    switch (o) {
    case 0x00: return X.a;
    case 0x01: return (u32)(X.mul >> 24) & M24;
    case 0x02: return (u32)X.mul & M24;
    case 0x03: return X.ext_dta;
    case 0x08: return X.rom_dta;
    case 0x0C: return X.ram_dta;
    case 0x13: return X.ext_ptr;
    case 0x1C: return X.ram_ptr;
    case 0x2E: return rom_byte(lorom(X.ext_ptr));     /* a byte from the game ROM */
    default:
        if (o >= 0x50 && o < 0x60) return constants[o - 0x50];
        if (o >= 0x60 && o < 0x70) return X.r[o - 0x60];
        return 0;
    }
}

/* A register by its number in the program, as it is written. */
static void put(u32 o, u32 v) {
    v &= M24;
    switch (o) {
    case 0x00: X.a = v; break;
    case 0x01: X.mul = (X.mul & M24) | (u64)v << 24; break;
    case 0x02: X.mul = (X.mul & ~(u64)M24) | v; break;
    case 0x03: X.ext_dta = v; break;
    case 0x08: X.rom_dta = v; break;
    case 0x0C: X.ram_dta = v; break;
    case 0x13: X.ext_ptr = v; break;
    case 0x1C: X.ram_ptr = v; break;
    default:
        if (o >= 0x60 && o < 0x70) X.r[o - 0x60] = v;
        break;
    }
}

/* The flags, and arithmetic that sets them. */
static void nz(u32 v) { X.n = (v >> 23) & 1; X.z = (v & M24) == 0; }

static u32 add(u32 x, u32 y) {
    u32 r = x + y;
    X.c = r > M24;
    nz(r);
    return r & M24;
}
static u32 sub(u32 x, u32 y) {
    X.c = x >= y;
    nz(x - y);
    return (x - y) & M24;
}

/* The chip's RAM; its addresses go on past the 3 KiB there is. */
static u8 ram_get(u32 i) { i &= 0xFFF; return i < 0xC00 ? X.ram[i] : 0; }
static void ram_put(u32 i, u8 v) { i &= 0xFFF; if (i < 0xC00) X.ram[i] = v; }

/* Jumps and calls stay in the page, or with bit 9 go to the page set before. */
static void jump(u32 w) {
    if (w & 0x200) X.page = X.prg_page;
    X.pc = (u8)w;
}

static void call(u32 w) {
    X.stack[X.sp & 7] = (u16)(X.page << 8 | X.pc);
    X.sp = (u8)((X.sp + 1) & 7);
    jump(w);
}

/* Runs one instruction; returns 0 at STOP. */
static u32 step(void) {
    u32 at = lorom(port24(0x09)) + ((u32)X.page * 256 + X.pc) * 2;
    u32 w = rom_byte(at) | (u32)rom_byte(at + 1) << 8;
    u32 o = w & 0xFF, ss = (w >> 8) & 3, op = o, sh, t;
    if (++X.pc == 0) X.page++;
    switch (w >> 10) {
    case 0x02: jump(w); break;                                   /* jmp */
    case 0x03: if (X.z) jump(w); break;                          /* jz */
    case 0x04: if (X.c) jump(w); break;                          /* jc */
    case 0x05: if (X.n) jump(w); break;                          /* js */
    case 0x09: {                                                 /* skip if a flag is 0 or 1 */
        u32 f = ss == 1 ? X.c : ss == 2 ? X.z : ss == 3 ? X.n : 0;
        if (ss && f == (w & 1)) { if (++X.pc == 0) X.page++; }
        break;
    }
    case 0x0A: call(w); break;                                       /* call */
    case 0x0B: if (X.z) call(w); break;                              /* call if zero */
    case 0x0C: if (X.c) call(w); break;                              /* call if carry */
    case 0x0D: if (X.n) call(w); break;                              /* call if negative */
    case 0x0F:                                                   /* ret */
        X.sp = (u8)((X.sp - 1) & 7);
        X.page = X.stack[X.sp] >> 8;
        X.pc = (u8)X.stack[X.sp];
        break;
    case 0x10: X.ext_ptr = (X.ext_ptr + 1) & M24; break;         /* inc ext_ptr */
    default: {
        u32 grp = w >> 10;
        /* odd groups take the byte as a number */
        u32 imm = grp & 1;
        u32 v = imm ? o : get(op);
        sh = ss == 0 ? X.a : ss == 1 ? X.a << 1 : ss == 2 ? X.a << 8 : X.a << 16;
        sh &= M24;
        switch (grp & ~1u) {
        case 0x12: sub(v, sh); break;                            /* cmp <op>, A */
        case 0x14: sub(sh, v); break;                            /* cmp A, <op> */
        case 0x16:                                               /* sign-extend A */
            if (imm) break;
            if (ss == 1) X.a = (u32)(s32)(s8)X.a & M24;
            else if (ss == 2) X.a = (u32)(s32)(s16)X.a & M24;
            nz(X.a);
            break;
        case 0x18:                                               /* mov A / ext_dta / page, <op> */
            if (ss == 0) X.a = v;
            else if (ss == 1) X.ext_dta = v;
            else if (ss == 3) X.prg_page = (u16)v;
            break;
        case 0x1A: { /* a RAM byte into a lane of ram_dta */
            u32 i = imm ? X.ram_ptr + o : get(op);
            if (ss < 3) X.ram_dta = (X.ram_dta & ~(0xFFu << 8 * ss)) | (u32)ram_get(i) << 8 * ss;
            break;
        }
        case 0x1C:                                               /* rom_dta = table[<op>] */
            if (!imm) X.rom_dta = (cx4_user_on ? cx4_user : cx4_table)[get(op) & 0x3FF];
            break;
        case 0x1E:                                               /* a byte of the far-jump page */
            if (w & 0x100) X.prg_page = (u16)((X.prg_page & 0x00FF) | (v & 0xFF) << 8);
            else X.prg_page = (u16)((X.prg_page & 0xFF00) | (v & 0xFF));
            break;
        case 0x20: X.a = add(sh, v); break;                          /* add */
        case 0x22: X.a = sub(v, sh); break;                          /* <op> - A */
        case 0x24: X.a = sub(sh, v); break;                          /* A - <op> */
        case 0x26: {                                             /* signed multiply */
            s64 p = (s64)(s32)sx24(X.a) * (s32)sx24(v);
            X.mul = (u64)p & 0xFFFFFFFFFFFFull;
            break;
        }
        case 0x2A: X.a = (sh ^ v) & M24; nz(X.a); break;             /* xor */
        case 0x2C: X.a = (sh & v) & M24; nz(X.a); break;             /* and */
        case 0x2E: X.a = (sh | v) & M24; nz(X.a); break;             /* or */
        case 0x30: X.a = (v & 0x1F) >= 24 ? 0 : X.a >> (v & 0x1F); nz(X.a); break; /* shift right */
    /* the same, keeping the sign */
        case 0x32:
            X.a = (u32)((s32)sx24(X.a) >> ((v & 0x1F) >= 24 ? 23 : (v & 0x1F))) & M24;
            nz(X.a);
            break;
        case 0x34:                                                   /* rotate right */
            t = (v & 0x1F) % 24;
            X.a = t ? ((X.a >> t) | (X.a << (24 - t))) & M24 : X.a;
            nz(X.a);
            break;
        case 0x36: /* shift left */
            X.a = (v & 0x1F) >= 24 ? 0 : (X.a << (v & 0x1F)) & M24;
            nz(X.a);
            break;
        case 0x38: if (!imm) put(op, X.a); break;                /* mov <op>, A */
        case 0x3A: {                                             /* a lane of ram_dta into RAM */
            u32 i = imm ? X.ram_ptr + o : get(op);
            if (ss < 3) ram_put(i, (u8)(X.ram_dta >> 8 * ss));
            break;
        }
        case 0x3C:                                               /* xchg <op>, A */
            if (!imm) {
                t = get(op);
                put(op, X.a);
                X.a = t & M24;
            }
            break;
        case 0x3E:
            if (imm) return 0;                                   /* stop */
            break;
        default: break;                                          /* nop, finish ext_dta, unused */
        }
        break;
    }
    }
    return 1;
}

/* Runs the program from the page in $7F4D-$7F4E and address pc. A program
 * that never stops is cut off after a few frames' worth of instructions. */
static void run(u8 pc) {
    u32 n = 0;
    X.page = (u16)port16(0x0D);
    X.pc = pc;
    X.sp = 0;
    while (n < 1000000 && step()) n++;
    X.busy += n + 1;
}

/* ---- the CPU's side ---- */

/* Time passes for the program that has already run. */
void cx4_clock(u32 n) { X.busy = X.busy > n ? X.busy - n : 0; }

/* The chip as the CPU sees it: RAM, ports, registers. */
u8 cx4_read(u32 addr) {
    u32 a = addr & 0x1FFF;
    if (a < 0xC00) return X.ram[a];
    if (a >= 0x1F40 && a < 0x1F80) {
        if (a == 0x1F5E) return X.busy ? 0x40 : 0x00;
        return X.io[a - 0x1F40];
    }
    if (a >= 0x1F80 && a < 0x1FB0) return (u8)(X.r[(a - 0x1F80) / 3] >> 8 * ((a - 0x1F80) % 3));
    return 0;
}

/* The game's side: RAM, the transfer's settings, what starts a program and
 * the registers. */
void cx4_write(u32 addr, u8 v) {
    u32 a = addr & 0x1FFF;
    if (a < 0xC00) { X.ram[a] = v; return; }
    if (a >= 0x1F80 && a < 0x1FB0) {
        u32 k = (a - 0x1F80) / 3, sh = 8 * ((a - 0x1F80) % 3);
        X.r[k] = (X.r[k] & ~(0xFFu << sh)) | (u32)v << sh;
        return;
    }
    if (a < 0x1F40 || a >= 0x1F80) return;
    X.io[a - 0x1F40] = v;
    switch (a) {
    case 0x1F47: {                      /* copy from the game ROM to the chip's RAM */
        u32 src = lorom(port24(0x00)), len = port16(0x03), dst = port16(0x05) - 0x6000, i;
        for (i = 0; i < len; i++) ram_put(dst + i, rom_byte(src + i));
        X.busy += len;
        break;
    }
    case 0x1F4F: run(v); break;         /* start the program */
    default: break; /* $7F48 loads a page into the chip's cache: nothing to do here */
    }
}
