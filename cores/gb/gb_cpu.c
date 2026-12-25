/*
 * gb_cpu.c — the Sharp SM83 CPU. Every bus access and internal step is one
 * M-cycle (cpu_read / cpu_write / cpu_idle), in the hardware's order, so the
 * rest of the machine sees accesses at the right time.
 */
#include "gb.h"

/* The flags in F: zero, subtract, half carry and carry. */
#define FZ 0x80
#define FN 0x40
#define FH 0x20
#define FC 0x10

/* The register pairs. */
static u16 BC(void) { return (u16)(g.b << 8 | g.c); }
static u16 DE(void) { return (u16)(g.d << 8 | g.e); }
static u16 HL(void) { return (u16)(g.h << 8 | g.l); }
static void setBC(u16 v) { g.b = (u8)(v >> 8); g.c = (u8)v; }
static void setDE(u16 v) { g.d = (u8)(v >> 8); g.e = (u8)v; }
static void setHL(u16 v) { g.h = (u8)(v >> 8); g.l = (u8)v; }

/* The byte at the program counter, and the next two for a word. */
static u8 fetch(void) {
    u8 v = cpu_read(g.pc);
    if (g.halt_bug) g.halt_bug = 0;   /* HALT bug: PC fails to advance once */
    else g.pc++;
    return v;
}

static u16 fetch16(void) {
    u8 lo = fetch();
    u8 hi = fetch();
    return (u16)(hi << 8 | lo);
}

static void push16(u16 v) {
    g.sp--; cpu_write(g.sp, (u8)(v >> 8));
    g.sp--; cpu_write(g.sp, (u8)v);
}

static u16 pop16(void) {
    u8 lo = cpu_read(g.sp++);
    u8 hi = cpu_read(g.sp++);
    return (u16)(hi << 8 | lo);
}

/* The eight operands of an opcode's three bits: B C D E H L (HL) A. */
static u8 get_r(int i) {
    switch (i) {
    case 0: return g.b;
    case 1: return g.c;
    case 2: return g.d;
    case 3: return g.e;
    case 4: return g.h;
    case 5: return g.l;
    case 6: return cpu_read(HL());
    default: return g.a;
    }
}

static void set_r(int i, u8 v) {
    switch (i) {
    case 0: g.b = v; break;
    case 1: g.c = v; break;
    case 2: g.d = v; break;
    case 3: g.e = v; break;
    case 4: g.h = v; break;
    case 5: g.l = v; break;
    case 6: cpu_write(HL(), v); break;
    default: g.a = v; break;
    }
}

/* 16-bit register pairs as encoded in opcodes: BC, DE, HL, SP */
static u16 get_rp(int i) { return i == 0 ? BC() : i == 1 ? DE() : i == 2 ? HL() : g.sp; }
static void set_rp(int i, u16 v) {
    if (i == 0) setBC(v);
    else if (i == 1) setDE(v);
    else if (i == 2) setHL(v);
    else g.sp = v;
}

/* The conditions of a jump: NZ, Z, NC, C. */
static int cond(int c) {
    switch (c) {
    case 0: return !(g.f & FZ); case 1: return (g.f & FZ) != 0;
    case 2: return !(g.f & FC); default: return (g.f & FC) != 0;
    }
}

/* ---- ALU ---- */
/* ADD ADC SUB SBC AND XOR OR CP, in the opcodes' order. */
static void alu(int op, u8 v) {
    u8 a = g.a, carry = (g.f & FC) ? 1 : 0;
    u32 r;
    switch (op) {
    case 0: case 1: /* ADD, ADC */
        if (op == 0) carry = 0;
        r = (u32)a + v + carry;
        g.f = (u8)(((r & 0xFF) == 0 ? FZ : 0) | (((a & 0xF) + (v & 0xF) + carry) > 0xF ? FH : 0)
            | (r > 0xFF ? FC : 0));
        g.a = (u8)r;
        break;
    case 2: case 3: case 7: /* SUB, SBC, CP */
        if (op != 3) carry = 0;
        r = (u32)a - v - carry;
        g.f = (u8)(((r & 0xFF) == 0 ? FZ : 0) | FN | ((a & 0xF) < (v & 0xF) + carry ? FH : 0)
            | ((u32)a < (u32)v + carry ? FC : 0));
        if (op != 7) g.a = (u8)r;
        break;
    case 4: g.a = a & v; g.f = (u8)((g.a ? 0 : FZ) | FH); break;
    case 5: g.a = a ^ v; g.f = g.a ? 0 : FZ; break;
    default: g.a = a | v; g.f = g.a ? 0 : FZ; break;
    }
}

static u8 inc8(u8 v) {
    u8 r = (u8)(v + 1);
    g.f = (u8)((g.f & FC) | (r ? 0 : FZ) | ((v & 0xF) == 0xF ? FH : 0));
    return r;
}

static u8 dec8(u8 v) {
    u8 r = (u8)(v - 1);
    g.f = (u8)((g.f & FC) | (r ? 0 : FZ) | FN | ((v & 0xF) == 0 ? FH : 0));
    return r;
}

/* ADD HL,rr. Z stays; H is the carry out of bit 11. */
static void add_hl(u16 v) {
    u16 hl = HL();
    u32 r = (u32)hl + v;
    g.f = (u8)((g.f & FZ) | (((hl & 0xFFF) + (v & 0xFFF)) > 0xFFF ? FH : 0)
        | (r > 0xFFFF ? FC : 0));
    setHL((u16)r);
    cpu_idle();
}

/* SP + signed immediate; flags come from the low byte as an unsigned add. */
static u16 sp_plus(u8 imm) {
    u16 r = (u16)(g.sp + (s8)imm);
    g.f = (u8)((((g.sp & 0xF) + (imm & 0xF)) > 0xF ? FH : 0)
        | (((g.sp & 0xFF) + imm) > 0xFF ? FC : 0));
    return r;
}

/* Makes the last sum or difference decimal again. */
static void daa(void) {
    u8 a = g.a, adj = 0, carry = (g.f & FC) != 0;
    if (!(g.f & FN)) {
        if ((g.f & FH) || (a & 0xF) > 9) adj |= 0x06;
        if (carry || a > 0x99) { adj |= 0x60; carry = 1; }
        a = (u8)(a + adj);
    } else {
        if (g.f & FH) adj |= 0x06;
        if (carry) adj |= 0x60;
        a = (u8)(a - adj);
    }
    g.a = a;
    g.f = (u8)((a ? 0 : FZ) | (g.f & FN) | (carry ? FC : 0));
}

/* ---- CB-prefixed instructions ---- */
static void cb(void) {
    u8 op = fetch();
    int r = op & 7, bit = (op >> 3) & 7;
    u8 v = get_r(r), c, res;
    switch (op >> 6) {
    case 0:
        switch (bit) {
        case 0: c = v >> 7; res = (u8)(v << 1 | c); break;                       /* RLC */
        case 1: c = v & 1; res = (u8)(v >> 1 | c << 7); break;                   /* RRC */
        case 2: c = v >> 7; res = (u8)(v << 1 | ((g.f & FC) ? 1 : 0)); break;    /* RL */
        case 3: c = v & 1; res = (u8)(v >> 1 | ((g.f & FC) ? 0x80 : 0)); break;  /* RR */
        case 4: c = v >> 7; res = (u8)(v << 1); break;                           /* SLA */
        case 5: c = v & 1; res = (u8)((v >> 1) | (v & 0x80)); break;             /* SRA */
        case 6: c = 0; res = (u8)(v << 4 | v >> 4); break;                       /* SWAP */
        default: c = v & 1; res = v >> 1; break;                                 /* SRL */
        }
        g.f = (u8)((res ? 0 : FZ) | (c ? FC : 0));
        set_r(r, res);
        break;
    case 1: /* BIT */
        g.f = (u8)((g.f & FC) | FH | ((v >> bit) & 1 ? 0 : FZ));
        break;
    case 2: set_r(r, (u8)(v & ~(1 << bit))); break; /* RES */
    default: set_r(r, (u8)(v | (1 << bit))); break; /* SET */
    }
}

/* ---- Interrupts ---- */
/* Pushes PC and jumps to the handler of the first interrupt that is both asked
 * for and enabled. Takes five M-cycles. */
static void dispatch_interrupt(void) {
    u8 pending;
    int bit;
    /* EI; HALT with an interrupt already pending: HALT hits the HALT bug,
       then the interrupt is taken at once. The address pushed is the HALT
       itself, so it runs again after the handler returns. The handler's own
       first byte is read normally. (Game & Watch Gallery 3, Final Fantasy
       Legend and others depend on this.) */
    if (g.halt_bug) { g.halt_bug = 0; g.pc--; }
    cpu_idle();
    cpu_idle();
    g.sp--; cpu_write(g.sp, (u8)(g.pc >> 8));
    /* The vector is chosen after the high byte is pushed: that push can
       overwrite IE ($FFFF) and cancel the interrupt. */
    pending = g.ie & g.iflag & 0x1F;
    g.sp--; cpu_write(g.sp, (u8)g.pc);
    if (pending) {
        for (bit = 0; !(pending & (1 << bit)); bit++) {}
        g.iflag &= (u8)~(1 << bit);
        g.pc = (u16)(0x40 + bit * 8);
    } else {
        g.pc = 0;
    }
    g.ime = 0;
    cpu_idle();
}

/* Power on. Games tell the consoles apart by the registers the boot ROM
 * leaves. */
void cpu_reset(void) {
    g.ime = 0;
    g.ime_pending = 0;
    g.halted = 0;
    g.halt_bug = 0;
    g.stopped = 0;
    g.sp = 0xFFFE; g.pc = 0x0100;
    if (gm.boot) {
        g.a = g.f = g.b = g.c = g.d = g.e = g.h = g.l = 0;
        g.sp = 0; g.pc = 0;
    } else if (gm.hw && !g.cgb) {
        /* A Nintendo game's title checksum, which the boot ROM looked the
           colors up by, is left in B. */
        u32 i;
        const u8 *r = gb_rom;
        g.b = 0;
        if (r[0x14B] == 0x01 || (r[0x14B] == 0x33 && r[0x144] == '0' && r[0x145] == '1'))
            for (i = 0x134; i < 0x144; i++) g.b = (u8)(g.b + r[i]);
        g.a = 0x11;
        g.f = 0x80;
        g.c = 0x00;
        g.d = 0x00;
        g.e = 0x08;
        if (g.b == 0x43 || g.b == 0x58) {
            g.h = 0x99;
            g.l = 0x1A;
        } else {
            g.h = 0x00;
            g.l = 0x7C;
        }
    } else if (g.cgb) {
        g.a = 0x11;
        g.f = 0x80;
        g.b = 0x00;
        g.c = 0x00;
        g.d = 0xFF;
        g.e = 0x56;
        g.h = 0x00;
        g.l = 0x0D;
    } else {
        g.a = 0x01;
        g.f = 0xB0;
        g.b = 0x00;
        g.c = 0x13;
        g.d = 0x00;
        g.e = 0xD8;
        g.h = 0x01;
        g.l = 0x4D;
    }
    if (gm.sgb) {                             /* how a game knows a Super Game Boy */
        g.f = 0x00;
        g.b = 0x00;
        g.c = 0x14;
        g.d = 0x00;
        g.e = 0x00;
        g.h = 0xC0;
        g.l = 0x60;
    }
    if (gm.hw == HW_AGB && !gm.boot) {      /* the Advance's boot ROM adds 1 to B */
        g.b++;
        g.f = (u8)((g.b ? 0 : 0x80) | ((g.b & 15) ? 0 : 0x20));
    }
}

static void execute(u8 op);

/* One instruction, one interrupt, or a wait. */
void cpu_step(void) {
    if (g.hdma_request) hdma_service();
    if (g.stopped == 2) { cpu_idle(); return; }       /* locked by an illegal opcode */
    if (g.stopped) {                                    /* STOP: wait for a button */
        cpu_idle();
        if (g.buttons) g.stopped = 0;
        return;
    }
    if (g.halted) {
        if (g.ie & g.iflag & 0x1F) cpu_idle(); else cpu_sleep();
        if (!(g.ie & g.iflag & 0x1F)) return;
        g.halted = 0;
    }
    if (g.ime && (g.ie & g.iflag & 0x1F)) {
        dispatch_interrupt();
        return;
    }
    execute(fetch());
    /* EI takes effect after the instruction that follows it. */
    if (g.ime_pending && --g.ime_pending == 0) g.ime = 1;
}

/* Opcodes with a register in their bits are handled in rows. The rest are named
 * beside them. */
static void execute(u8 op) {
    u8 v;
    u16 w;
    switch (op) {
    case 0x00: break;                                               /* NOP */
    case 0x01: case 0x11: case 0x21: case 0x31: /* LD rr,nn */
        set_rp(op >> 4, fetch16());
        break;
    case 0x02: cpu_write(BC(), g.a); break; /* LD (rr),A and LD A,(rr); HL can step */
    case 0x12: cpu_write(DE(), g.a); break;
    case 0x22:
        w = HL();
        cpu_write(w, g.a);
        setHL((u16)(w + 1));
        break;
    case 0x32:
        w = HL();
        cpu_write(w, g.a);
        setHL((u16)(w - 1));
        break;
    case 0x0A: g.a = cpu_read(BC()); break;
    case 0x1A: g.a = cpu_read(DE()); break;
    case 0x2A:
        w = HL();
        g.a = cpu_read(w);
        setHL((u16)(w + 1));
        break;
    case 0x3A:
        w = HL();
        g.a = cpu_read(w);
        setHL((u16)(w - 1));
        break;
    case 0x03: case 0x13: case 0x23: case 0x33: /* INC rr */
        set_rp(op >> 4, (u16)(get_rp(op >> 4) + 1));
        cpu_idle();
        break;
    case 0x0B: case 0x1B: case 0x2B: case 0x3B: /* DEC rr */
        set_rp(op >> 4, (u16)(get_rp(op >> 4) - 1));
        cpu_idle();
        break;
    case 0x09: case 0x19: case 0x29: case 0x39: /* ADD HL,rr */
        add_hl(get_rp(op >> 4));
        break;
    case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C:
        /* INC r */
        set_r(op >> 3, inc8(get_r(op >> 3))); break;
    case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D:
        /* DEC r */
        set_r(op >> 3, dec8(get_r(op >> 3))); break;
    case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E:
        /* LD r,n */
        v = fetch(); set_r(op >> 3, v); break;
    case 0x07: /* RLCA */
        v = g.a >> 7;
        g.a = (u8)(g.a << 1 | v);
        g.f = v ? FC : 0;
        break;
    case 0x0F: /* RRCA */
        v = g.a & 1;
        g.a = (u8)(g.a >> 1 | v << 7);
        g.f = v ? FC : 0;
        break;
    case 0x17: /* RLA */
        v = g.a >> 7;
        g.a = (u8)(g.a << 1 | ((g.f & FC) ? 1 : 0));
        g.f = v ? FC : 0;
        break;
    case 0x1F: /* RRA */
        v = g.a & 1;
        g.a = (u8)(g.a >> 1 | ((g.f & FC) ? 0x80 : 0));
        g.f = v ? FC : 0;
        break;
    case 0x08: /* LD (nn),SP */
        w = fetch16();
        cpu_write(w, (u8)g.sp);
        cpu_write((u16)(w + 1), (u8)(g.sp >> 8));
        break;
    case 0x10:                                                      /* STOP */
        fetch();
        time_settle();
        if (g.cgb && (g.key1 & 1)) {
            g.double_speed ^= 1;
            g.key1 = g.double_speed ? 0x80 : 0;
            g.div = 0;
        } else {
            g.stopped = 1;
            g.div = 0;
        }
        break;
    case 0x18: /* JR */
        v = fetch();
        g.pc = (u16)(g.pc + (s8)v);
        cpu_idle();
        break;
    case 0x20: case 0x28: case 0x30: case 0x38:                     /* JR cc */
        v = fetch();
        if (cond((op >> 3) & 3)) { g.pc = (u16)(g.pc + (s8)v); cpu_idle(); }
        break;
    case 0x27: daa(); break;
    case 0x2F: g.a = (u8)~g.a; g.f |= FN | FH; break; /* CPL */
    case 0x37: g.f = (u8)((g.f & FZ) | FC); break; /* SCF */
    case 0x3F: g.f = (u8)((g.f & FZ) | ((g.f & FC) ? 0 : FC)); break; /* CCF */
    case 0x76:                                                      /* HALT */
        if (!g.ime && (g.ie & g.iflag & 0x1F)) g.halt_bug = 1;
        else g.halted = 1;
        break;
    case 0xC0: case 0xC8: case 0xD0: case 0xD8:                     /* RET cc */
        cpu_idle();
        if (cond((op >> 3) & 3)) { g.pc = pop16(); cpu_idle(); }
        break;
    case 0xC9: g.pc = pop16(); cpu_idle(); break; /* RET */
    case 0xD9: /* RETI */
        g.pc = pop16();
        cpu_idle();
        g.ime = 1;
        g.ime_pending = 0;
        break;
    case 0xC1: setBC(pop16()); break; /* POP, PUSH */
    case 0xD1: setDE(pop16()); break;
    case 0xE1: setHL(pop16()); break;
    case 0xF1:
        w = pop16();
        g.a = (u8)(w >> 8);
        g.f = (u8)(w & 0xF0);
        break;
    case 0xC5: cpu_idle(); push16(BC()); break;
    case 0xD5: cpu_idle(); push16(DE()); break;
    case 0xE5: cpu_idle(); push16(HL()); break;
    case 0xF5: cpu_idle(); push16((u16)(g.a << 8 | g.f)); break;
    case 0xC2: case 0xCA: case 0xD2: case 0xDA:                     /* JP cc */
        w = fetch16();
        if (cond((op >> 3) & 3)) { g.pc = w; cpu_idle(); }
        break;
    case 0xC3: /* JP */
        w = fetch16();
        g.pc = w;
        cpu_idle();
        break;
    case 0xE9: g.pc = HL(); break; /* JP HL */
    case 0xC4: case 0xCC: case 0xD4: case 0xDC:                     /* CALL cc */
        w = fetch16();
        if (cond((op >> 3) & 3)) {
            cpu_idle();
            push16(g.pc);
            g.pc = w;
        }
        break;
    case 0xCD: /* CALL */
        w = fetch16();
        cpu_idle();
        push16(g.pc);
        g.pc = w;
        break;
    case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF:
        /* RST */
        cpu_idle();
        push16(g.pc);
        g.pc = (u16)(op & 0x38);
        break;
    case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6: case 0xFE:
        /* alu A,n */
        alu((op >> 3) & 7, fetch()); break;
    case 0xCB: cb(); break;
    /* LDH and LD between A and an address: $FF00 + n, $FF00 + C, nn. */
    case 0xE0: v = fetch(); cpu_write((u16)(0xFF00 | v), g.a); break;
    case 0xF0: v = fetch(); g.a = cpu_read((u16)(0xFF00 | v)); break;
    case 0xE2: cpu_write((u16)(0xFF00 | g.c), g.a); break;
    case 0xF2: g.a = cpu_read((u16)(0xFF00 | g.c)); break;
    case 0xEA: w = fetch16(); cpu_write(w, g.a); break;
    case 0xFA: w = fetch16(); g.a = cpu_read(w); break;
    case 0xE8: /* ADD SP,e */
        v = fetch();
        g.sp = sp_plus(v);
        cpu_idle();
        cpu_idle();
        break;
    case 0xF8: /* LD HL,SP+e */
        v = fetch();
        setHL(sp_plus(v));
        cpu_idle();
        break;
    case 0xF9: g.sp = HL(); cpu_idle(); break; /* LD SP,HL */
    case 0xF3: g.ime = 0; g.ime_pending = 0; break; /* DI */
    case 0xFB: if (!g.ime && !g.ime_pending) g.ime_pending = 2; break; /* EI */
    case 0xD3: case 0xDB: case 0xDD: case 0xE3: case 0xE4: case 0xEB: case 0xEC: case 0xED:
    case 0xF4: case 0xFC: case 0xFD:
        g.stopped = 2;                                              /* illegal: the CPU locks up */
        emu_note("illegal-opcode", ((u32)(u16)(g.pc - 1) << 8) | op);   /* address, opcode */
        break;
    case 0x40:                                                      /* LD B,B */
        /* test ROMs' "finished" signal */
        if (!gb_debug_ld_b_b++) {
            gb_debug_snapshot[0] = g.b; gb_debug_snapshot[1] = g.c; gb_debug_snapshot[2] = g.d;
            gb_debug_snapshot[3] = g.e; gb_debug_snapshot[4] = g.h; gb_debug_snapshot[5] = g.l;
        }
        break;
    default:
        /* LD r,r' */
        if (op >= 0x40 && op < 0x80) { set_r((op >> 3) & 7, get_r(op & 7)); break; }
        alu((op >> 3) & 7, get_r(op & 7));                          /* 0x80-0xBF: alu A,r */
        break;
    }
}
