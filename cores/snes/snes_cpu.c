/*
 * snes_cpu.c — the 65C816 CPU (the SNES's 5A22 core).
 *
 * Original code, from the WDC 65C816 data sheet. Every bus access goes
 * through bus_read/bus_write, which advance the clock by that access's
 * cost; internal cycles go through bus_idle (6 master cycles).
 *
 * The same code runs the SA-1's 65C816 (in SA-1 cartridges): while it
 * runs an instruction, `cp` points at its registers and its accesses go to
 * the SA-1's own bus (sa1_read, sa1_write, sa1_idle in snes_sa1.c).
 */
#include "snes.h"

static Cpu *cp = &g.cpu;        /* the CPU running now */
static u32 on_sa1;              /* 1 while the SA-1 runs an instruction */
#define C (*cp)
/* The bits of P: carry, zero, interrupts off, decimal, 8-bit index registers,
 * 8-bit accumulator, overflow, negative. */
#define F_C 0x01
#define F_Z 0x02
#define F_I 0x04
#define F_D 0x08
#define F_X 0x10
#define F_M 0x20
#define F_V 0x40
#define F_N 0x80
#define M8 (C.p & F_M)
#define X8 (C.p & F_X)

/* 1: the address being used wraps within bank 0 (direct page and stack
 * modes), so its second byte is at (address + 1) & 0xFFFF. Set by each
 * addressing mode, read only within the same instruction. */
static u32 wrap0;

/* Bus access for whichever CPU runs. rd16 and wr16 take two bytes, low
 * first. */
static u8 rd(u32 a) { return on_sa1 ? sa1_read(a & 0xFFFFFF) : bus_read(a & 0xFFFFFF); }
static void wr(u32 a, u8 v) {
    if (on_sa1) sa1_write(a & 0xFFFFFF, v);
    else bus_write(a & 0xFFFFFF, v);
}
static void io(void) { if (on_sa1) sa1_idle(); else bus_idle(); }
static u32 next_addr(u32 a) {
    return wrap0 ? (a & 0xFF0000) | ((a + 1) & 0xFFFF) : (a + 1) & 0xFFFFFF;
}
static u16 rd16(u32 a) { u8 lo = rd(a); return (u16)(lo | rd(next_addr(a)) << 8); }
static void wr16(u32 a, u16 v) { wr(a, (u8)v); wr(next_addr(a), (u8)(v >> 8)); }

/* The next bytes of the program. */
static u8 fetch(void) {
    u8 v = rd((u32)C.pb << 16 | C.pc);
    C.pc++;
    return v;
}
static u16 fetch16(void) { u8 lo = fetch(); return (u16)(lo | fetch() << 8); }
static u32 fetch24(void) { u16 lo = fetch16(); return lo | (u32)fetch() << 16; }

/* The stack, which stays in page 1 in emulation mode. */
static void push8(u8 v) {
    wr(C.sp, v);
    C.sp = C.e ? (u16)(0x100 | ((C.sp - 1) & 0xFF)) : (u16)(C.sp - 1);
}
static u8 pull8(void) {
    C.sp = C.e ? (u16)(0x100 | ((C.sp + 1) & 0xFF)) : (u16)(C.sp + 1);
    return rd(C.sp);
}
static void push16(u16 v) { push8((u8)(v >> 8)); push8((u8)v); }
static u16 pull16(void) { u8 lo = pull8(); return (u16)(lo | pull8() << 8); }

/* The instructions the 65C816 added move the stack pointer as a whole 16-bit
 * value even in emulation mode, so they can leave page 1; its high byte is
 * put back only when the instruction ends (sp_fix). */
static void push8n(u8 v) { wr(C.sp, v); C.sp--; }
static u8 pull8n(void) { C.sp++; return rd(C.sp); }
static void push16n(u16 v) { push8n((u8)(v >> 8)); push8n((u8)v); }
static u16 pull16n(void) { u8 lo = pull8n(); return (u16)(lo | pull8n() << 8); }
static void sp_fix(void) { if (C.e) C.sp = (u16)(0x100 | (C.sp & 0xFF)); }

/* Flags: N and Z from a result, and any one bit. */
static void nz8(u32 v) { C.p = (u8)((C.p & ~(F_N | F_Z)) | (v & 0x80) | ((v & 0xFF) ? 0 : F_Z)); }
static void nz16(u32 v) {
    C.p = (u8)((C.p & ~(F_N | F_Z)) | ((v >> 8) & 0x80) | ((v & 0xFFFF) ? 0 : F_Z));
}
static void set_flag(u8 f, u32 on) { C.p = on ? (u8)(C.p | f) : (u8)(C.p & ~f); }

/* Sets P. Emulation mode keeps both registers' sizes at 8 bits, and 8-bit index
 * registers lose their upper halves. */
static void set_p(u8 v) {
    C.p = v;
    if (C.e) C.p |= F_M | F_X;
    if (C.p & F_X) { C.x &= 0xFF; C.y &= 0xFF; }
}

/* ---- addressing modes: each returns a 24-bit address ---- */

/* A direct page that isn't on a page boundary costs a cycle. */
static u32 dp_extra(void) { if (C.d & 0xFF) io(); return 0; }

/* Direct page. */
static u32 am_dp(void) {
    u8 o = fetch();
    dp_extra();
    wrap0 = 1;
    return (u16)(C.d + o);
}

/* Direct page plus X or Y. */
static u32 am_dp_idx(u16 idx) {
    u8 o = fetch();
    dp_extra();
    io();
    wrap0 = 1;
    if (C.e && !(C.d & 0xFF)) return (C.d & 0xFF00) | (u8)(o + idx);
    return (u16)(C.d + o + idx);
}

/* A 16-bit pointer in the direct page. In emulation mode with the direct
 * page on a page boundary, its second byte wraps within that page. */
static u16 dp_pointer(u32 p) {
    u8 lo = rd(p);
    u32 q = (C.e && !(C.d & 0xFF)) ? (p & 0xFF00) | ((p + 1) & 0xFF) : (p + 1) & 0xFFFF;
    return (u16)(lo | rd(q) << 8);
}

/* Absolute, in the data bank. */
static u32 am_abs(void) { wrap0 = 0; return ((u32)C.db << 16) + fetch16(); }

/* Absolute plus X or Y. Writes always take the extra cycle; reads only with
 * 16-bit index registers or when the page changes. */
static u32 am_abs_idx(u16 idx, int write) {
    u16 base = fetch16();
    if (write || !X8 || ((base + idx) & 0xFF00) != (base & 0xFF00)) io();
    wrap0 = 0;
    return (((u32)C.db << 16) + base + idx) & 0xFFFFFF;
}

/* A whole 24-bit address, plain and plus X. */
static u32 am_long(void) { wrap0 = 0; return fetch24(); }
static u32 am_long_x(void) { wrap0 = 0; return (fetch24() + C.x) & 0xFFFFFF; }

/* (dp): through a pointer in the direct page. */
static u32 am_ind(void) {
    u32 p = am_dp();
    u16 ptr = dp_pointer(p);
    wrap0 = 0;
    return ((u32)C.db << 16) + ptr;
}

/* (dp,X) in emulation mode: the pointer's second byte always wraps within its
 * page, even when the direct page is not on a page boundary. */
static u32 am_ind_x(void) {
    u32 p = am_dp_idx(C.x);
    u8 lo = rd(p);
    u8 hi = rd(C.e ? (p & 0xFF00) | ((p + 1) & 0xFF) : (p + 1) & 0xFFFF);
    wrap0 = 0;
    return ((u32)C.db << 16) + (u32)(lo | hi << 8);
}

/* (dp),Y: Y is added to the pointer. */
static u32 am_ind_y(int write) {
    u32 p = am_dp();
    u16 ptr = dp_pointer(p);
    if (write || !X8 || ((ptr + C.y) & 0xFF00) != (ptr & 0xFF00)) io();
    wrap0 = 0;
    return (((u32)C.db << 16) + ptr + C.y) & 0xFFFFFF;
}

/* [dp] and [dp],Y: through a 24-bit pointer. */
static u32 am_ind_long(void) {
    u32 p = am_dp();
    u8 lo = rd(p), hi = rd((p + 1) & 0xFFFF), bank = rd((p + 2) & 0xFFFF);
    wrap0 = 0;
    return (u32)bank << 16 | hi << 8 | lo;
}

static u32 am_ind_long_y(void) { u32 a = am_ind_long(); return (a + C.y) & 0xFFFFFF; }

/* Stack relative. */
static u32 am_sr(void) {
    u8 o = fetch();
    io();
    wrap0 = 1;
    return (u16)(C.sp + o);
}

/* (sr,S),Y: through a pointer on the stack, plus Y. */
static u32 am_sr_y(void) {
    u8 o = fetch();
    u16 p, ptr;
    io();
    p = (u16)(C.sp + o);
    ptr = (u16)(rd(p) | rd((u16)(p + 1)) << 8);
    io();
    wrap0 = 0;
    return (((u32)C.db << 16) + ptr + C.y) & 0xFFFFFF;
}

/* Immediate operands are read where the program counter points. */
static u32 am_imm(u32 wide) {
    u32 a = (u32)C.pb << 16 | C.pc;
    C.pc = (u16)(C.pc + (wide ? 2 : 1));
    wrap0 = 0;
    return a;
}

/* ---- arithmetic ---- */

/* a + v + carry, for 8 or 16 bits. In decimal mode each digit is corrected
 * before the next; V is taken from the last digit before its correction. */
static u32 adc_value(u32 a, u32 v, u32 bits) {
    u32 c = C.p & F_C, sign = 1u << (bits - 1), mask = (1u << bits) - 1, r;
    if (!(C.p & F_D)) {
        r = a + v + c;
        set_flag(F_V, ~(a ^ v) & (a ^ r) & sign);
        set_flag(F_C, r > mask);
        return r & mask;
    } else {
        u32 i, carry = c;
        r = 0;
        for (i = 0; i < bits; i += 4) {
            u32 d = ((a >> i) & 0xF) + ((v >> i) & 0xF) + carry;
            if (i == bits - 4) {
                u32 t = r | (d << i);
                set_flag(F_V, ~(a ^ v) & (a ^ t) & sign);
            }
            if (d > 9) d += 6;
            carry = d > 0xF;
            r |= (d & 0xF) << i;
        }
        set_flag(F_C, carry);
        return r;
    }
}

/* a - v - borrow: the addition of v's complement, but for decimal digits, which
 * are corrected downward. */
static u32 sbc_value(u32 a, u32 v, u32 bits) {
    u32 mask = (1u << bits) - 1, sign = 1u << (bits - 1);
    v = ~v & mask;
    if (!(C.p & F_D)) return adc_value(a, v, bits);
    {
        u32 i, carry = C.p & F_C, r = 0;
        for (i = 0; i < bits; i += 4) {
            u32 d = ((a >> i) & 0xF) + ((v >> i) & 0xF) + carry;
            if (i == bits - 4) {
                u32 t = r | (d << i);
                set_flag(F_V, ~(a ^ v) & (a ^ t) & sign);
            }
            carry = d > 0xF;
            if (!carry) d -= 6;
            r |= (d & 0xF) << i;
        }
        set_flag(F_C, carry);
        return r;
    }
}

/* CMP, CPX and CPY. */
static void compare(u32 reg, u32 v, u32 wide) {
    u32 r = reg - v;
    set_flag(F_C, reg >= v);
    if (wide) nz16(r); else nz8(r);
}

/* The eight "group one" operations, on an address. */
static void group1(u32 op, u32 a) {
    u32 wide = !M8;
    u32 v;
    /* STA */
    if (op == 4) {
        if (wide) wr16(a, C.a);
        else wr(a, (u8)C.a);
        return;
    }
    v = wide ? rd16(a) : rd(a);
    switch (op) {
    case 0: v |= C.a; break;                                    /* ORA */
    case 1: v &= C.a; break;                                    /* AND */
    case 2: v ^= C.a; break;                                    /* EOR */
    case 3: v = adc_value(wide ? C.a : C.a & 0xFF, v, wide ? 16 : 8); break;    /* ADC */
    case 5: break;                                              /* LDA */
    case 6: compare(wide ? C.a : C.a & 0xFF, v, wide); return;  /* CMP */
    default: v = sbc_value(wide ? C.a : C.a & 0xFF, v, wide ? 16 : 8); break;   /* SBC */
    }
    if (wide) { C.a = (u16)v; nz16(v); }
    else { C.a = (u16)((C.a & 0xFF00) | (v & 0xFF)); nz8(v); }
}

/* BIT. With an immediate operand only Z changes. */
static void bit_op(u32 a, int imm) {
    u32 v = M8 ? rd(a) : rd16(a);
    u32 sign = M8 ? 0x80 : 0x8000;
    set_flag(F_Z, !(v & C.a & (M8 ? 0xFF : 0xFFFF)));
    if (!imm) { set_flag(F_N, v & sign); set_flag(F_V, v & (sign >> 1)); }
}

/* Read-modify-write instructions: the operation, then memory or A as its place.
 * Sixteen bits are written back high byte first. */
enum { R_ASL, R_ROL, R_LSR, R_ROR, R_INC, R_DEC, R_TSB, R_TRB };

/* Instructions that read, change and write back: the change itself with its
 * flags, then the three steps in memory, and on A. */
static u32 rmw_value(u32 kind, u32 v, u32 wide) {
    u32 sign = wide ? 0x8000 : 0x80, mask = wide ? 0xFFFF : 0xFF, c = C.p & F_C;
    switch (kind) {
    case R_ASL: set_flag(F_C, v & sign); v = (v << 1) & mask; break;
    case R_ROL: set_flag(F_C, v & sign); v = ((v << 1) | c) & mask; break;
    case R_LSR: set_flag(F_C, v & 1); v >>= 1; break;
    case R_ROR: set_flag(F_C, v & 1); v = (v >> 1) | (c ? sign : 0); break;
    case R_INC: v = (v + 1) & mask; break;
    case R_DEC: v = (v - 1) & mask; break;
    case R_TSB: set_flag(F_Z, !(v & C.a & mask)); return (v | C.a) & mask;
    default:    set_flag(F_Z, !(v & C.a & mask)); return v & ~C.a & mask;
    }
    if (wide) nz16(v); else nz8(v);
    return v;
}

static void rmw(u32 kind, u32 a) {
    if (M8) {
        u8 v = rd(a);
        io();
        wr(a, (u8)rmw_value(kind, v, 0));
    } else {
        u16 v = rd16(a);
        io();
        v = (u16)rmw_value(kind, v, 1);
        wr(next_addr(a), (u8)(v >> 8));
        wr(a, (u8)v);
    }
}

static void rmw_a(u32 kind) {
    io();
    if (M8) C.a = (u16)((C.a & 0xFF00) | rmw_value(kind, C.a & 0xFF, 0));
    else C.a = (u16)rmw_value(kind, C.a, 1);
}

/* LDX and LDY, STX and STY, STZ. */
static void load_index(u16 *r, u32 a) {
    if (X8) { *r = rd(a); nz8(*r); }
    else { *r = rd16(a); nz16(*r); }
}

static void store_index(u16 r, u32 a) { if (X8) wr(a, (u8)r); else wr16(a, r); }

static void store_zero(u32 a) { if (M8) wr(a, 0); else wr16(a, 0); }

/* Taken branches cost a cycle, and one more in emulation mode when the page
 * changes. */
static void branch(u32 cond) {
    s8 o = (s8)fetch();
    if (cond) {
        u16 t = (u16)(C.pc + o);
        io();
        if (C.e && (t & 0xFF00) != (C.pc & 0xFF00)) io();
        C.pc = t;
    }
}

/* Goes to an interrupt handler, by the vector for the mode. In emulation mode
 * P's bit 4 on the stack tells BRK from an IRQ. */
static void interrupt(u16 vec_native, u16 vec_emu, u32 brk) {
    u16 v;
    if (!C.e) push8(C.pb);
    push16(C.pc);
    push8(C.e ? (u8)(brk ? C.p | 0x10 : C.p & ~0x10) : C.p);
    C.p = (u8)((C.p | F_I) & ~F_D);
    C.pb = 0;
    v = C.e ? vec_emu : vec_native;
    C.pc = (u16)(rd(v) | rd(v + 1u) << 8);
}

void cpu_nmi(void) { C.nmi_pending = 1; }

void cpu_reset(void) {
    C.e = 1;
    C.p = 0x34;
    C.sp = 0x1FF;
    C.d = 0;
    C.db = 0;
    C.pb = 0;
    C.x &= 0xFF;
    C.y &= 0xFF;
    C.waiting = C.stopped = C.nmi_pending = C.int_delay = 0;
    C.pc = (u16)(rd(0xFFFC) | rd(0xFFFD) << 8);
}

/* Register to register, in the size of the one written. */
static void transfer_index(u16 *dst, u16 src) {
    io();
    if (X8) { *dst = src & 0xFF; nz8(*dst); }
    else { *dst = src; nz16(*dst); }
}

static void transfer_to_a(u16 src) {
    io();
    if (M8) { C.a = (u16)((C.a & 0xFF00) | (src & 0xFF)); nz8(src); }
    else { C.a = src; nz16(src); }
}

/* INX, INY, DEX and DEY. */
static void inc_index(u16 *r, int d) {
    io();
    if (X8) { *r = (u8)(*r + d); nz8(*r); }
    else { *r = (u16)(*r + d); nz16(*r); }
}

/* MVN and MVP, one byte: the instruction repeats itself by moving the program
 * counter back until A runs out. */
static void block_move(int step) {
    u8 dst = fetch(), src = fetch();
    u8 v;
    C.db = dst;
    v = rd((u32)src << 16 | C.x);
    wr((u32)dst << 16 | C.y, v);
    io();
    io();
    if (X8) { C.x = (u8)(C.x + step); C.y = (u8)(C.y + step); }
    else { C.x = (u16)(C.x + step); C.y = (u16)(C.y + step); }
    if (C.a--) C.pc = (u16)(C.pc - 3);
}

/* Runs one instruction, after its first byte was fetched. */
static void run_op(u32 op) {
    /* Group one: ORA AND EOR ADC STA LDA CMP SBC (and BIT #). */
    switch (op & 0x1F) {
    case 0x01: group1(op >> 5, am_ind_x()); return;
    case 0x03: group1(op >> 5, am_sr()); return;
    case 0x05: group1(op >> 5, am_dp()); return;
    case 0x07: group1(op >> 5, am_ind_long()); return;
    case 0x09: if (op == 0x89) bit_op(am_imm(!M8), 1); else group1(op >> 5, am_imm(!M8)); return;
    case 0x0D: group1(op >> 5, am_abs()); return;
    case 0x0F: group1(op >> 5, am_long()); return;
    case 0x11: group1(op >> 5, am_ind_y(op == 0x91)); return;
    case 0x12: group1(op >> 5, am_ind()); return;
    case 0x13: group1(op >> 5, am_sr_y()); return;
    case 0x15: group1(op >> 5, am_dp_idx(C.x)); return;
    case 0x17: group1(op >> 5, am_ind_long_y()); return;
    case 0x19: group1(op >> 5, am_abs_idx(C.y, op == 0x99)); return;
    case 0x1D: group1(op >> 5, am_abs_idx(C.x, op == 0x9D)); return;
    case 0x1F: group1(op >> 5, am_long_x()); return;
    default: break;
    }

    switch (op) {
    /* read-modify-write */
    case 0x06: rmw(R_ASL, am_dp()); break;
    case 0x0E: rmw(R_ASL, am_abs()); break;
    case 0x16: rmw(R_ASL, am_dp_idx(C.x)); break;
    case 0x1E: rmw(R_ASL, am_abs_idx(C.x, 1)); break;
    case 0x0A: rmw_a(R_ASL); break;
    case 0x26: rmw(R_ROL, am_dp()); break;
    case 0x2E: rmw(R_ROL, am_abs()); break;
    case 0x36: rmw(R_ROL, am_dp_idx(C.x)); break;
    case 0x3E: rmw(R_ROL, am_abs_idx(C.x, 1)); break;
    case 0x2A: rmw_a(R_ROL); break;
    case 0x46: rmw(R_LSR, am_dp()); break;
    case 0x4E: rmw(R_LSR, am_abs()); break;
    case 0x56: rmw(R_LSR, am_dp_idx(C.x)); break;
    case 0x5E: rmw(R_LSR, am_abs_idx(C.x, 1)); break;
    case 0x4A: rmw_a(R_LSR); break;
    case 0x66: rmw(R_ROR, am_dp()); break;
    case 0x6E: rmw(R_ROR, am_abs()); break;
    case 0x76: rmw(R_ROR, am_dp_idx(C.x)); break;
    case 0x7E: rmw(R_ROR, am_abs_idx(C.x, 1)); break;
    case 0x6A: rmw_a(R_ROR); break;
    case 0xE6: rmw(R_INC, am_dp()); break;
    case 0xEE: rmw(R_INC, am_abs()); break;
    case 0xF6: rmw(R_INC, am_dp_idx(C.x)); break;
    case 0xFE: rmw(R_INC, am_abs_idx(C.x, 1)); break;
    case 0x1A: rmw_a(R_INC); break;
    case 0xC6: rmw(R_DEC, am_dp()); break;
    case 0xCE: rmw(R_DEC, am_abs()); break;
    case 0xD6: rmw(R_DEC, am_dp_idx(C.x)); break;
    case 0xDE: rmw(R_DEC, am_abs_idx(C.x, 1)); break;
    case 0x3A: rmw_a(R_DEC); break;
    case 0x04: rmw(R_TSB, am_dp()); break;
    case 0x0C: rmw(R_TSB, am_abs()); break;
    case 0x14: rmw(R_TRB, am_dp()); break;
    case 0x1C: rmw(R_TRB, am_abs()); break;

    /* BIT */
    case 0x24: bit_op(am_dp(), 0); break;
    case 0x2C: bit_op(am_abs(), 0); break;
    case 0x34: bit_op(am_dp_idx(C.x), 0); break;
    case 0x3C: bit_op(am_abs_idx(C.x, 0), 0); break;

    /* index registers */
    case 0xA0: load_index(&C.y, am_imm(!X8)); break;                 /* LDY */
    case 0xA4: load_index(&C.y, am_dp()); break;
    case 0xAC: load_index(&C.y, am_abs()); break;
    case 0xB4: load_index(&C.y, am_dp_idx(C.x)); break;
    case 0xBC: load_index(&C.y, am_abs_idx(C.x, 0)); break;
    case 0xA2: load_index(&C.x, am_imm(!X8)); break;                 /* LDX */
    case 0xA6: load_index(&C.x, am_dp()); break;
    case 0xAE: load_index(&C.x, am_abs()); break;
    case 0xB6: load_index(&C.x, am_dp_idx(C.y)); break;
    case 0xBE: load_index(&C.x, am_abs_idx(C.y, 0)); break;
    case 0x84: store_index(C.y, am_dp()); break;                     /* STY */
    case 0x8C: store_index(C.y, am_abs()); break;
    case 0x94: store_index(C.y, am_dp_idx(C.x)); break;
    case 0x86: store_index(C.x, am_dp()); break;                     /* STX */
    case 0x8E: store_index(C.x, am_abs()); break;
    case 0x96: store_index(C.x, am_dp_idx(C.y)); break;
    case 0xC0: { /* CPY */
        u32 a = am_imm(!X8);
        compare(C.y, X8 ? rd(a) : rd16(a), !X8);
        break;
    }
    case 0xC4: {
        u32 a = am_dp();
        compare(C.y, X8 ? rd(a) : rd16(a), !X8);
        break;
    }
    case 0xCC: {
        u32 a = am_abs();
        compare(C.y, X8 ? rd(a) : rd16(a), !X8);
        break;
    }
    case 0xE0: { /* CPX */
        u32 a = am_imm(!X8);
        compare(C.x, X8 ? rd(a) : rd16(a), !X8);
        break;
    }
    case 0xE4: {
        u32 a = am_dp();
        compare(C.x, X8 ? rd(a) : rd16(a), !X8);
        break;
    }
    case 0xEC: {
        u32 a = am_abs();
        compare(C.x, X8 ? rd(a) : rd16(a), !X8);
        break;
    }

    /* STZ */
    case 0x64: store_zero(am_dp()); break;
    case 0x74: store_zero(am_dp_idx(C.x)); break;
    case 0x9C: store_zero(am_abs()); break;
    case 0x9E: store_zero(am_abs_idx(C.x, 1)); break;

    /* branches */
    case 0x10: branch(!(C.p & F_N)); break;                          /* BPL */
    case 0x30: branch(C.p & F_N); break;                             /* BMI */
    case 0x50: branch(!(C.p & F_V)); break;                          /* BVC */
    case 0x70: branch(C.p & F_V); break;                             /* BVS */
    case 0x90: branch(!(C.p & F_C)); break;                          /* BCC */
    case 0xB0: branch(C.p & F_C); break;                             /* BCS */
    case 0xD0: branch(!(C.p & F_Z)); break;                          /* BNE */
    case 0xF0: branch(C.p & F_Z); break;                             /* BEQ */
    case 0x80: branch(1); break;                                     /* BRA */
    case 0x82: { /* BRL */
        u16 o = fetch16();
        io();
        C.pc = (u16)(C.pc + o);
        break;
    }

    /* jumps and calls */
    case 0x4C: C.pc = fetch16(); break;                              /* JMP */
    case 0x5C: { /* JML */
        u32 t = fetch24();
        C.pc = (u16)t;
        C.pb = (u8)(t >> 16);
        break;
    }
    case 0x6C: { /* JMP (a) */
        u16 p = fetch16();
        C.pc = (u16)(rd(p) | rd((u16)(p + 1)) << 8);
        break;
    }
    case 0x7C: {                                                     /* JMP (a,X) */
        u16 p = (u16)(fetch16() + C.x);
        io();
        C.pc = (u16)(rd((u32)C.pb << 16 | p) | rd((u32)C.pb << 16 | (u16)(p + 1)) << 8);
        break;
    }
    case 0xDC: {                                                     /* JML [a] */
        u16 p = fetch16();
        u8 lo = rd(p), hi = rd((u16)(p + 1));
        C.pb = rd((u16)(p + 2));
        C.pc = (u16)(lo | hi << 8);
        break;
    }
    case 0x20: { /* JSR */
        u16 t = fetch16();
        io();
        push16((u16)(C.pc - 1));
        C.pc = t;
        break;
    }
    case 0x22: {                                                     /* JSL */
        u16 t = fetch16();
        u8 bank;
        push8n(C.pb);
        io();
        bank = fetch();
        push16n((u16)(C.pc - 1));
        sp_fix();
        C.pc = t;
        C.pb = bank;
        break;
    }
    case 0xFC: {                                                     /* JSR (a,X) */
        u16 t = fetch16();
        u16 p;
        push16n((u16)(C.pc - 1));
        sp_fix();
        io();
        p = (u16)(t + C.x);
        C.pc = (u16)(rd((u32)C.pb << 16 | p) | rd((u32)C.pb << 16 | (u16)(p + 1)) << 8);
        break;
    }
    case 0x60: /* RTS */
        io();
        io();
        C.pc = (u16)(pull16() + 1);
        io();
        break;
    case 0x6B: /* RTL */
        io();
        io();
        C.pc = (u16)(pull16n() + 1);
        C.pb = pull8n();
        sp_fix();
        break;
    case 0x40:                                                       /* RTI */
        io(); io();
        set_p(pull8());
        C.pc = pull16();
        if (!C.e) C.pb = pull8();
        break;
    case 0x00: fetch(); interrupt(0xFFE6, 0xFFFE, 1); break;         /* BRK */
    case 0x02: fetch(); interrupt(0xFFE4, 0xFFF4, 1); break;         /* COP */

    /* stack */
    case 0x48: /* PHA */
        io();
        if (M8) push8((u8)C.a);
        else push16(C.a);
        break;
    case 0xDA: /* PHX */
        io();
        if (X8) push8((u8)C.x);
        else push16(C.x);
        break;
    case 0x5A: /* PHY */
        io();
        if (X8) push8((u8)C.y);
        else push16(C.y);
        break;
    case 0x08: io(); push8(C.p); break;                              /* PHP */
    case 0x8B: io(); push8(C.db); break;                             /* PHB */
    case 0x4B: io(); push8(C.pb); break;                             /* PHK */
    case 0x0B: /* PHD */
        io();
        push16n(C.d);
        sp_fix();
        break;
    case 0x68:                                                       /* PLA */
        io(); io();
        if (M8) { C.a = (u16)((C.a & 0xFF00) | pull8()); nz8(C.a); }
        else { C.a = pull16(); nz16(C.a); }
        break;
    case 0xFA: /* PLX */
        io();
        io();
        if (X8) {
            C.x = pull8();
            nz8(C.x);
        } else {
            C.x = pull16();
            nz16(C.x);
        }
        break;
    case 0x7A: /* PLY */
        io();
        io();
        if (X8) {
            C.y = pull8();
            nz8(C.y);
        } else {
            C.y = pull16();
            nz16(C.y);
        }
        break;
    case 0x28: /* PLP */
        io();
        io();
        set_p(pull8());
        break;
    case 0xAB: /* PLB */
        io();
        io();
        C.db = pull8n();
        sp_fix();
        nz8(C.db);
        break;
    case 0x2B: /* PLD */
        io();
        io();
        C.d = pull16n();
        sp_fix();
        nz16(C.d);
        break;
    case 0xF4: push16n(fetch16()); sp_fix(); break;                  /* PEA */
    case 0xD4: { /* PEI */
        u32 p = am_dp();
        push16n(rd16(p));
        sp_fix();
        break;
    }
    case 0x62: { /* PER */
        u16 o = fetch16();
        io();
        push16n((u16)(C.pc + o));
        sp_fix();
        break;
    }

    /* transfers */
    case 0xAA: transfer_index(&C.x, C.a); break;                     /* TAX */
    case 0xA8: transfer_index(&C.y, C.a); break;                     /* TAY */
    case 0xBA: transfer_index(&C.x, C.sp); break;                    /* TSX */
    case 0x9B: transfer_index(&C.y, C.x); break;                     /* TXY */
    case 0xBB: transfer_index(&C.x, C.y); break;                     /* TYX */
    case 0x8A: transfer_to_a(C.x); break;                            /* TXA */
    case 0x98: transfer_to_a(C.y); break;                            /* TYA */
    case 0x9A: io(); C.sp = C.e ? (u16)(0x100 | (C.x & 0xFF)) : C.x; break; /* TXS */
    case 0x5B: /* TCD */
        io();
        C.d = C.a;
        nz16(C.d);
        break;
    case 0x7B: /* TDC */
        io();
        C.a = C.d;
        nz16(C.a);
        break;
    case 0x1B: io(); C.sp = C.e ? (u16)(0x100 | (C.a & 0xFF)) : C.a; break; /* TCS */
    case 0x3B: /* TSC */
        io();
        C.a = C.sp;
        nz16(C.a);
        break;
    case 0xEB: /* XBA */
        io();
        io();
        C.a = (u16)(C.a >> 8 | C.a << 8);
        nz8(C.a);
        break;

    /* increments */
    case 0xE8: inc_index(&C.x, 1); break;                            /* INX */
    case 0xC8: inc_index(&C.y, 1); break;                            /* INY */
    case 0xCA: inc_index(&C.x, -1); break;                           /* DEX */
    case 0x88: inc_index(&C.y, -1); break;                           /* DEY */

    /* flags */
    case 0x18: io(); C.p &= (u8)~F_C; break;                         /* CLC */
    case 0x38: io(); C.p |= F_C; break;                              /* SEC */
    case 0x58: io(); C.p &= (u8)~F_I; break;                         /* CLI */
    case 0x78: io(); C.p |= F_I; break;                              /* SEI */
    case 0xD8: io(); C.p &= (u8)~F_D; break;                         /* CLD */
    case 0xF8: io(); C.p |= F_D; break;                              /* SED */
    case 0xB8: io(); C.p &= (u8)~F_V; break;                         /* CLV */
    case 0xC2: { /* REP */
        u8 v = fetch();
        io();
        set_p((u8)(C.p & ~v));
        break;
    }
    case 0xE2: { /* SEP */
        u8 v = fetch();
        io();
        set_p((u8)(C.p | v));
        break;
    }
    case 0xFB: {                                                     /* XCE */
        u8 c = C.p & F_C;
        io();
        set_flag(F_C, C.e);
        C.e = c;
        if (C.e) { C.sp = (u16)(0x100 | (C.sp & 0xFF)); set_p(C.p); }
        break;
    }

    /* the rest */
    case 0x54: block_move(1); break;                                 /* MVN */
    case 0x44: block_move(-1); break;                                /* MVP */
    case 0xEA: io(); break;                                          /* NOP */
    case 0x42: emu_note("wdm", fetch()); break;                      /* WDM */
    case 0xCB: /* WAI */
        io();
        io();
        C.waiting = 1;
        break;
    case 0xDB: /* STP */
        io();
        io();
        C.stopped = 1;
        emu_note("cpu-stopped", 0);
        break;
    default: io(); break;   /* every opcode is defined; not reached */
    }
}

/* The last TRACE_LEN instruction addresses with their P, for test tools;
 * the count is at [TRACE_LEN]. */
#define TRACE_LEN 256
static u32 debug_trace[TRACE_LEN + 1];

/* One step of the main CPU: a waiting DMA, an interrupt, or an instruction. */
void cpu_step(void) {
    u32 op, was_i;
    debug_trace[debug_trace[TRACE_LEN]++ & (TRACE_LEN - 1)] = (u32)C.p << 24 | (u32)C.pb << 16
        | C.pc;
    if (g.mdma_en) { dma_resume(); return; }
    if (C.stopped) { bus_skip(); return; }
    if (C.waiting) {
        if (!C.nmi_pending && !cpu_irq_line()) { bus_skip(); return; }
        C.waiting = 0;
        io();
    }
    if (C.int_delay & 1) C.int_delay = 0;
    else if (C.nmi_pending) {
        C.nmi_pending = C.int_delay = 0;
        io(); io();
        interrupt(0xFFEA, 0xFFFA, 0);
        return;
    }
    else if (cpu_irq_line() && !((C.p ^ C.int_delay << 1) & F_I)) {
        C.int_delay = 0;
        oc_irq();                       /* overclock: the handler at normal speed */
        io(); io();
        interrupt(0xFFEE, 0xFFFE, 0);
        return;
    }
    C.int_delay = 0;

    was_i = C.p & F_I;
    op = fetch();
    run_op(op);
    /* The CPU looks for interrupts just before an instruction's last cycle.
     * CLI, SEI, PLP, REP and SEP change the I flag in that cycle, so the next
     * look still goes by the old one: a handler that ends with CLI and RTI has
     * returned before the next IRQ (Marko's Magic Football needs it). */
    if ((op == 0x58 || op == 0x78 || op == 0x28 || op == 0xC2 || op == 0xE2)
        && was_i != (C.p & F_I)) C.int_delay |= 2;
    if (C.nmi_pending && !C.waiting && bus_nmi_late()) C.int_delay |= 1;
}

/* One SA-1 instruction, or its wait. Called from the main clock (tick),
 * which may be in the middle of a main CPU instruction: so the running
 * CPU and the addressing scratch are put back afterwards. */
void sa1_cpu_step(void) {
    Cpu *was = cp;
    u32 side = on_sa1, w = wrap0;
    cp = &g.sa1.cpu;
    on_sa1 = 1;
    if (C.stopped || (C.waiting && !C.nmi_pending && !sa1_irq_line())) {
        g.sa1.budget = 0;
    } else {
        if (C.waiting) { C.waiting = 0; io(); }
        if (C.nmi_pending) {
            C.nmi_pending = 0;
            io(); io();
            interrupt(0xFFEA, 0xFFFA, 0);
        } else if (sa1_irq_line() && !(C.p & F_I)) {
            io(); io();
            interrupt(0xFFEE, 0xFFFE, 0);
        } else {
            run_op(fetch());
        }
    }
    cp = was;
    on_sa1 = side;
    wrap0 = w;
}

/* ---- test tools ---- */
EMU_EXPORT u32 *snes_debug_trace(void) { return debug_trace; }
EMU_EXPORT u32 snes_debug_peek(u32 addr) { return bus_peek(addr); }

static u32 debug_regs[8];
EMU_EXPORT u32 *snes_debug_regs(void) {
    debug_regs[0] = C.a;
    debug_regs[1] = C.x;
    debug_regs[2] = C.y;
    debug_regs[3] = C.sp;
    debug_regs[4] = C.d; debug_regs[5] = (u32)C.pb << 16 | C.pc; debug_regs[6] = C.db;
    debug_regs[7] = C.p | (u32)C.e << 8;
    return debug_regs;
}
