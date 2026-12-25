/*
 * snes_necdsp.c — the NEC uPD77C25 inside the DSP-1, DSP-2, DSP-3 and DSP-4
 * cartridges, running the chip's own program from the user's firmware file.
 *
 * Original code, written from the chip's documented instruction set. The
 * firmware is 8 KiB: 2048 program words of 24 bits (3 bytes each, low byte
 * first), then 1024 data-ROM words of 16 bits. The halves may also come as
 * two files (6 KiB and 2 KiB). Each known file is recognized by checksum;
 * no firmware is part of this core.
 *
 * The ST010 and ST011 hold its larger sister, the uPD96050: the same
 * instructions with a 16384-word program, 2048 words of data ROM and 2048
 * words of battery-backed RAM the console can read and write too.
 *
 * The chip runs at 7.6 MHz, one instruction per clock. It only talks to the
 * console through its two registers, so it runs lazily: the master cycles
 * that pass are counted, and the chip catches up before the console reads
 * or writes a register (and every few thousand cycles, so the count stays
 * small). A wait loop that only the console can end (a jump to itself on
 * the RQM flag) skips the rest of its time, which changes nothing the
 * console can see.
 */
#include "snes.h"

#define U g.nec

/* Flags of each accumulator. */
#define F_C   0x01
#define F_Z   0x02
#define F_S0  0x04
#define F_S1  0x08
#define F_OV0 0x10
#define F_OV1 0x20

/* Status register bits. */
#define SR_RQM 0x8000
#define SR_DRS 0x1000
#define SR_DRC 0x0400

/* ---- firmware ---- */

typedef struct { const char *name; u32 prog_sum, data_sum; } Firmware;

static const Firmware known[NEC_CHIPS] = {
    { "DSP-1",  0x73AA8AC6u, 0x6E24831Du },
    { "DSP-1B", 0xB57FBFB5u, 0x4CE5EA75u },
    { "DSP-2",  0xBFFB77D6u, 0xCA04C078u },
    { "DSP-3",  0x4ABAAE80u, 0xC460F315u },
    { "DSP-4",  0xFEB5477Du, 0x640E0838u },
    { "ST010",  0x5D4EA48Eu, 0 },          /* one checksum for the whole file */
    { "ST011",  0x40096CC9u, 0 },
};

static u8 fw_prog[NEC_WIDE][NEC_PROG_BYTES];
static u8 fw_data[NEC_WIDE][NEC_DATA_BYTES];
static u8 fw_wide[NEC_CHIPS - NEC_WIDE][NEC_WIDE_BYTES];
static u8 fw_have[NEC_CHIPS];          /* bit 0: program half, bit 1: data half */

static u32 prog[16384];                /* the chip in use, decoded */
static u16 drom[2048];
static u32 nec_on, nec_select, nec_chip, nec_hz = 7600000;
static u32 wide, pc_mask = 0x7FF, rp_mask = 0x3FF, dp_mask = 0xFF;

/* The chip's RAM: 256 words inside, or the uPD96050's battery-backed 2048. */
static u16 ram_get(u32 a) {
    return wide ? (u16)(g.sram[a * 2] | g.sram[a * 2 + 1] << 8) : U.ram[a];
}
static void ram_set(u32 a, u16 v) {
    if (wide) { g.sram[a * 2] = (u8)v; g.sram[a * 2 + 1] = (u8)(v >> 8); }
    else U.ram[a] = v;
}

/* A checksum (FNV-1a), to recognize firmware files. */
static u32 fnv(const u8 *p, u32 n) {
    u32 h = 0x811C9DC5u, i;
    for (i = 0; i < n; i++) h = (h ^ p[i]) * 0x01000193u;
    return h;
}

/* What a file was taken as: a chip's whole firmware, or one half. A half's
 * name extends the whole's, so the host can tell they belong together. */
static const char *const part[NEC_WIDE][3] = {
    { "DSP-1 program", "DSP-1 data", "DSP-1" },
    { "DSP-1B program", "DSP-1B data", "DSP-1B" },
    { "DSP-2 program", "DSP-2 data", "DSP-2" },
    { "DSP-3 program", "DSP-3 data", "DSP-3" },
    { "DSP-4 program", "DSP-4 data", "DSP-4" },
};

/* Takes one firmware file: a whole 8 KiB firmware, or its program or data
 * half. Returns what it was taken as, or 0 when the file isn't one it
 * knows. */
const char *nec_add_firmware(const u8 *p, u32 size) {
    u32 c;
    if (size == NEC_WIDE_BYTES) {
        u32 sum = fnv(p, size);
        for (c = NEC_WIDE; c < NEC_CHIPS; c++) {
            if (sum != known[c].prog_sum) continue;
            memcpy(fw_wide[c - NEC_WIDE], p, size);
            fw_have[c] = 3;
            return known[c].name;
        }
        return 0;
    }
    for (c = 0; c < NEC_WIDE; c++) {
        u32 hit = 0;
        if (size == NEC_PROG_BYTES + NEC_DATA_BYTES && fnv(p, NEC_PROG_BYTES) == known[c].prog_sum
            && fnv(p + NEC_PROG_BYTES, NEC_DATA_BYTES) == known[c].data_sum)
            hit = 3;
        else if (size == NEC_PROG_BYTES && fnv(p, size) == known[c].prog_sum) hit = 1;
        else if (size == NEC_DATA_BYTES && fnv(p, size) == known[c].data_sum) hit = 2;
        if (!hit) continue;
        if (hit & 1) memcpy(fw_prog[c], p, NEC_PROG_BYTES);
        if (hit & 2) memcpy(fw_data[c], hit == 3 ? p + NEC_PROG_BYTES : p, NEC_DATA_BYTES);
        fw_have[c] |= (u8)hit;
        return part[c][hit - 1];
    }
    return 0;
}

u32 nec_has(u32 chip) { return chip < NEC_CHIPS && fw_have[chip] == 3; }
const char *nec_chip_name(u32 chip) { return chip < NEC_CHIPS ? known[chip].name : ""; }

/* Picks the chip for this game (or none: chip >= NEC_CHIPS) and where its
 * status register is (the address bit that selects it). */
void nec_setup(u32 chip, u32 select) {
    u32 i;
    nec_on = chip < NEC_CHIPS && fw_have[chip] == 3;
    nec_chip = chip;
    nec_select = select;
    wide = nec_on && chip >= NEC_WIDE;
    pc_mask = wide ? 0x3FFF : 0x7FF;
    rp_mask = wide ? 0x7FF : 0x3FF;
    dp_mask = wide ? 0x7FF : 0xFF;
    nec_hz = !wide ? 7600000 : chip == NEC_WIDE ? 11000000 : 15000000;
    if (!nec_on) return;
    if (wide) {
        const u8 *p = fw_wide[chip - NEC_WIDE];
        for (i = 0; i < 16384; i++, p += 3) prog[i] = p[0] | (u32)p[1] << 8 | (u32)p[2] << 16;
        for (i = 0; i < 2048; i++, p += 2) drom[i] = (u16)(p[0] | p[1] << 8);
        return;
    }
    for (i = 0; i < 2048; i++)
        prog[i] = fw_prog[chip][3 * i] | (u32)fw_prog[chip][3 * i + 1] << 8
            | (u32)fw_prog[chip][3 * i + 2] << 16;
    for (i = 0; i < 1024; i++)
        drom[i] = (u16)(fw_data[chip][2 * i] | fw_data[chip][2 * i + 1] << 8);
}

u32 nec_active(void) { return nec_on; }
/* For save states: which firmware runs (0 none), so a state isn't loaded
 * into a session running other code. */
u32 nec_firmware_id(void) { return nec_on ? known[nec_chip].prog_sum : 0; }

/* ---- the processor ---- */

/* Writes a value to the register an instruction names. */
static void load(u16 v, u32 dst) {
    switch (dst) {
    case 0: break;
    case 1: U.a = v; break;
    case 2: U.b = v; break;
    case 3: U.tr = v; break;
    case 4: U.dp = (u16)(v & dp_mask); break;
    case 5: U.rp = (u16)(v & rp_mask); break;
    case 6: U.dr = v; U.sr |= SR_RQM; break;
    case 7: U.sr = (u16)((U.sr & ~0x6F83u) | (v & 0x6F83u)); break;
    case 8: case 9: U.so = v; break;
    case 10: U.k = v; break;
    case 11: U.k = v; U.l = drom[U.rp]; break;
    case 12: U.l = v; U.k = ram_get(U.dp | 0x40); break;
    case 13: U.l = v; break;
    case 14: U.trb = v; break;
    default: ram_set(U.dp, v); break;
    }
}

/* The arithmetic part of an instruction: accumulator A or B with RAM, the bus,
 * or half of the last product. */
static void alu(u32 op, u16 idb) {
    u32 psel = (op >> 20) & 3, fn = (op >> 16) & 15, asl = (op >> 15) & 1;
    u16 p, q = asl ? U.b : U.a, r = 0;
    u8 f = asl ? U.fb : U.fa, c = (asl ? U.fa : U.fb) & F_C, nf;
    switch (psel) {
    case 0: p = ram_get(U.dp); break;
    case 1: p = idb; break;
    case 2: p = U.m; break;
    default: p = U.n; break;
    }
    switch (fn) {
    case 1: r = q | p; break;
    case 2: r = q & p; break;
    case 3: r = q ^ p; break;
    case 4: r = (u16)(q - p); break;
    case 5: r = (u16)(q + p); break;
    case 6: r = (u16)(q - p - c); break;
    case 7: r = (u16)(q + p + c); break;
    case 8: p = 1; r = (u16)(q - 1); break;
    case 9: p = 1; r = (u16)(q + 1); break;
    case 10: r = (u16)~q; break;
    case 11: r = (u16)((q >> 1) | (q & 0x8000)); break;
    case 12: r = (u16)((q << 1) | c); break;
    case 13: r = (u16)((q << 2) | 3); break;
    case 14: r = (u16)((q << 4) | 15); break;
    default: r = (u16)((q << 8) | (q >> 8)); break;
    }
    nf = (u8)((r == 0 ? F_Z : 0) | (r & 0x8000 ? F_S0 : 0));
    /* S1 follows S0 until an overflow is pending (OV1), then holds. */
    nf |= f & F_OV1 ? f & F_S1 : (r & 0x8000 ? F_S1 : 0);
    if (fn >= 4 && fn <= 9) {
        u16 ovf = (u16)((q ^ r) & (p ^ ((fn & 1) ? r : q)) & 0x8000);
        u32 ov0 = ovf != 0, ov1 = (f & F_OV1) != 0, s0 = (nf & F_S0) != 0, s1 = (nf & F_S1) != 0;
        if (ov0) nf |= F_OV0;
        if (((q ^ p ^ r) ^ ovf) & 0x8000) nf |= F_C;
        if (ov0 && ov1 ? s0 == s1 : ov0 || ov1) nf |= F_OV1;
    } else if (fn == 11) {
        if (q & 1) nf |= F_C;
    } else if (fn == 12) {
        if (q & 0x8000) nf |= F_C;
    }
    if (asl) {
        U.b = r;
        U.fb = nf;
    } else {
        U.a = r;
        U.fa = nf;
    }
}

/* An OP instruction does several things at once: arithmetic, a move from one
 * register to another, and steps of the RAM and ROM pointers. */
static void exec_op(u32 op) {
    u32 dpl = (op >> 13) & 3, dphm = (op >> 9) & 15, rpdcr = (op >> 8) & 1;
    u32 src = (op >> 4) & 15, dst = op & 15;
    u16 idb;
    switch (src) {
    case 0: idb = U.trb; break;
    case 1: idb = U.a; break;
    case 2: idb = U.b; break;
    case 3: idb = U.tr; break;
    case 4: idb = U.dp; break;
    case 5: idb = U.rp; break;
    case 6: idb = drom[U.rp]; break;
    case 7: idb = (u16)(0x8000 - ((U.fa & F_S1) ? 1 : 0)); break;
    case 8: idb = U.dr; U.sr |= SR_RQM; break;
    case 9: idb = U.dr; break;
    case 10: idb = U.sr; break;
    case 11: case 12: idb = U.si; break;
    case 13: idb = U.k; break;
    case 14: idb = U.l; break;
    default: idb = ram_get(U.dp); break;
    }
    if ((op >> 16) & 15) alu(op, idb);
    load(idb, dst);
    if (dst != 4) {
        switch (dpl) {
        case 1: U.dp = (u16)((U.dp & ~0x0Fu) | ((U.dp + 1) & 0x0F)); break;
        case 2: U.dp = (u16)((U.dp & ~0x0Fu) | ((U.dp - 1) & 0x0F)); break;
        case 3: U.dp &= 0xFFF0; break;
        }
        U.dp ^= (u16)(dphm << 4);
    }
    if (rpdcr && dst != 5) U.rp = (u16)((U.rp - 1u) & rp_mask);
}

/* One instruction. Returns 1 when the chip is in a wait loop that only the
 * console can end. */
static u32 step(void) {
    u32 at = U.pc, op = prog[at], idle = 0;
    s32 prod;
    U.pc = (u16)((at + 1) & pc_mask);
    switch (op >> 22) {
    case 0: exec_op(op); break;
    case 1:
        exec_op(op);
        U.sp = (U.sp - 1) & 15;
        U.pc = (u16)(U.stack[U.sp] & pc_mask);
        break;
    case 2: {
        u32 cond = (op >> 13) & 0x1FF, na = (op >> 2) & 0x7FF, take;
        u8 fa = U.fa, fb = U.fb;
        /* The uPD96050 adds two bank bits, and jumps and calls that name the
         * program's upper half; the rest stay in the half they are in. */
        if (wide) na |= (op & 3) << 11 | (cond < 0x100 ? at & 0x2000 : (cond & 1) << 13);
        switch (cond) {
        case 0x000: U.pc = (u16)(U.so & pc_mask); take = 0; break;
        case 0x080: take = !(fa & F_C); break;
        case 0x082: take = (fa & F_C) != 0; break;
        case 0x084: take = !(fb & F_C); break;
        case 0x086: take = (fb & F_C) != 0; break;
        case 0x088: take = !(fa & F_Z); break;
        case 0x08A: take = (fa & F_Z) != 0; break;
        case 0x08C: take = !(fb & F_Z); break;
        case 0x08E: take = (fb & F_Z) != 0; break;
        case 0x090: take = !(fa & F_OV0); break;
        case 0x092: take = (fa & F_OV0) != 0; break;
        case 0x094: take = !(fb & F_OV0); break;
        case 0x096: take = (fb & F_OV0) != 0; break;
        case 0x098: take = !(fa & F_OV1); break;
        case 0x09A: take = (fa & F_OV1) != 0; break;
        case 0x09C: take = !(fb & F_OV1); break;
        case 0x09E: take = (fb & F_OV1) != 0; break;
        case 0x0A0: take = !(fa & F_S0); break;
        case 0x0A2: take = (fa & F_S0) != 0; break;
        case 0x0A4: take = !(fb & F_S0); break;
        case 0x0A6: take = (fb & F_S0) != 0; break;
        case 0x0A8: take = !(fa & F_S1); break;
        case 0x0AA: take = (fa & F_S1) != 0; break;
        case 0x0AC: take = !(fb & F_S1); break;
        case 0x0AE: take = (fb & F_S1) != 0; break;
        case 0x0B0: take = (U.dp & 0x0F) == 0; break;
        case 0x0B1: take = (U.dp & 0x0F) != 0; break;
        case 0x0B2: take = (U.dp & 0x0F) == 0x0F; break;
        case 0x0B3: take = (U.dp & 0x0F) != 0x0F; break;
        case 0x0BC: take = !(U.sr & SR_RQM); idle = take && na == at; break;
        case 0x0BE: take = (U.sr & SR_RQM) != 0; idle = take && na == at; break;
        case 0x100: case 0x101: take = 1; break;
        case 0x140: case 0x141:
            U.stack[U.sp] = (u16)U.pc;
            U.sp = (U.sp + 1) & 15;
            take = 1;
            break;
        default: take = 0; break;            /* serial-port waits and unused codes */
        }
        if (take) U.pc = (u16)na;
        break;
    }
    default: load((u16)(op >> 6), op & 15); break;
    }
    prod = (s32)(s16)U.k * (s16)U.l;
    U.m = (u16)(prod >> 15);
    U.n = (u16)((u32)prod << 1);
    return idle;
}

/* Runs the chip for the master cycles counted so far. */
static void catch_up(void) {
    u64 t = (u64)U.pending * nec_hz + U.frac;
    u32 n = (u32)(t / g.master);
    U.frac = (u32)(t % g.master);
    U.pending = 0;
    while (n--) if (step()) break;
}

/* Master cycles passing. */
void nec_clock(u32 n) {
    U.pending += n;
    if (U.pending >= 4096) catch_up();
}

/* ---- the console's side: data register and status register ---- */

/* Reads the status, or a byte of the data register: 8 or 16 bits as the chip
 * has set (DRC), low byte first (DRS says which is next). Taking the last one
 * clears RQM, which tells the chip. */
u8 nec_read(u32 addr) {
    catch_up();
    if (addr & nec_select) return (u8)(U.sr >> 8);
    if (U.sr & SR_DRC) { U.sr &= ~SR_RQM; return (u8)U.dr; }
    if (!(U.sr & SR_DRS)) { U.sr |= SR_DRS; return (u8)U.dr; }
    U.sr &= (u16)~(SR_DRS | SR_RQM);
    return (u8)(U.dr >> 8);
}

/* The data register, whole or half at a time as the chip asks. */
void nec_write(u32 addr, u8 v) {
    catch_up();
    if (addr & nec_select) return;                   /* the status register is read-only */
    if (U.sr & SR_DRC) {
        U.dr = (u16)((U.dr & 0xFF00) | v);
        U.sr &= ~SR_RQM;
        return;
    }
    if (!(U.sr & SR_DRS)) {
        U.dr = (u16)((U.dr & 0xFF00) | v);
        U.sr |= SR_DRS;
        return;
    }
    U.dr = (u16)((U.dr & 0x00FF) | v << 8);
    U.sr &= (u16)~(SR_DRS | SR_RQM);
}

u8 nec_ram_read(u32 addr) { catch_up(); return g.sram[addr & (NEC_WIDE_RAM - 1)]; }
void nec_ram_write(u32 addr, u8 v) { catch_up(); g.sram[addr & (NEC_WIDE_RAM - 1)] = v; }

/* Values from a save state that index the chip's memories. */
u32 nec_state_ok(const Nec *n) {
    return n->pc <= pc_mask && n->sp <= 15 && n->dp <= dp_mask && n->rp <= rp_mask;
}
