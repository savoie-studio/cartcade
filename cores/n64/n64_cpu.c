/*
 * n64_cpu.c — the VR4300, the Nintendo 64's main processor.
 *
 * An interpreter. An instruction takes one cycle, plus what the console is
 * known to add: multiplies, divides and the floating point unit, waiting for
 * the value of the load just before, exceptions, and memory. The caches are
 * kept as the list of lines they hold, only for their timing: what they hold
 * is always what is in memory. Addresses are the 32 bits every game uses.
 */
#include "n64.h"

/* The TLB, flattened: for each 4 KiB page the physical page | 1, or 0.
 * Rebuilt from g.tlb whenever that changes. */
static u32 map_r[1 << 20], map_w[1 << 20];
static u32 fetch_page = 0xFFFFFFFFu;    /* the page code is running in */
static u32 fetch_line = 0xFFFFFFFFu;    /* the line of the instruction cache it is in */
static u32 fetch_phys, fetch_cached;
static const u8 *fetch_ptr;
static u32 trapped;                     /* an exception was taken by a helper */
static s32 trap_time;                   /* and how long that took */

/* Whether an address is RDRAM seen through KSEG0 or KSEG1. */
#define DIRECT(a) (((a) & (s64)0xFFFFFFFFDF800000ull) == (s64)0xFFFFFFFF80000000ull)

/* Bits of the Status register: interrupts on, handling an exception or an
 * error, 32 full floating point registers, coprocessor 1 on. */
#define ST_IE 1u
#define ST_EXL 2u
#define ST_ERL 4u
#define ST_FR 0x04000000u
#define ST_CU1 0x20000000u

/* Extra time in cycles, from what nemu64-test measured on a console, except
 * those marked, which are estimates. */
#define T_LINE_CODE 43          /* filling a line of the instruction cache, 32 bytes */
#define T_LINE_DATA 41          /* and of the data cache, 16 bytes */
#define T_UNCACHED 32           /* a read past the caches */
/* the same from the cartridge: estimate, two halfwords at the usual bus
 * settings */
#define T_CART 166
/* A write under way, and one of a data cache line; four can wait their turn.
 * Worked out from the time a console takes to clear a megabyte: 25.7 ms with
 * uncached 64-bit writes, 49.8 with cached ones (n64brew.dev, MIPS
 * Interface). */
#define T_WRITE 18
#define T_WRITE_LINE 29
#define T_EXCEPTION 3

/* A write goes on by itself. The processor waits only if four are waiting. */
static void write_queued(s32 time) {
    const s64 t = g.now * 32 - g.left;
    s64 wait;
    if (g.writes_end < t) g.writes_end = t;
    g.writes_end += time * cpu_cost;
    wait = g.writes_end - t - 4 * T_WRITE * cpu_cost;
    if (wait > 0) g.left -= (s32)wait;
}

/* A read waits for the writes before it. */
static void read_waits(s32 time) {
    const s64 wait = g.writes_end - (g.now * 32 - g.left);
    if (wait > 0) g.left -= (s32)wait;
    g.left -= time * cpu_cost;
}

/* Data that isn't in the cache: writes the old line back if it was changed, and
 * reads the new one. */
static __attribute__((noinline)) void data_miss(u32 *line, u32 want) {
    const u32 old = *line;
    /* a little longer while the video chip reads too */
    read_waits(T_LINE_DATA + ((g.vi[0] & 3) != 0));
    if ((old & 3) == 3) write_queued(T_WRITE_LINE);
    *line = want;
}

/* Data at a physical address in RDRAM: the time beyond the instruction's
 * own. */
static inline void data_time(u32 a, u32 p, u32 store) {
    if (a >> 29 == 5) { if (store) write_queued(T_WRITE); else read_waits(T_UNCACHED); }
    else {
        u32 *line = &g.dcache[a >> 4 & 511], want = (p & 0x7FFFF0) | 1 | store << 1;
        if ((*line | store << 1) == want || *line == (want | 2)) *line |= store << 1;
        else data_miss(line, want);
    }
}

/* Whether an interrupt is due and allowed. */
u32 cpu_int_pending(void) {
    return (g.cp0_status & 7) == ST_IE && (g.cp0_status & g.cp0_cause & 0xFF00);
}

/* Takes an exception: remembers where the program was (or the branch, if in its
 * delay slot) and goes to the handler. */
static void exception(u32 code, u32 at, u32 vector) {
    if (code == 4 || code == 5 || code == 10) emu_note("CPU fault at", at);
    if (!(g.cp0_status & ST_EXL)) {
        if (at == g.slot) { g.cp0_epc = (u64)(s64)(s32)g.branch; g.cp0_cause |= 0x80000000u; }
        else { g.cp0_epc = (u64)(s64)(s32)at; g.cp0_cause &= 0x7FFFFFFFu; }
    } else vector = 0x180;
    g.cp0_cause = (g.cp0_cause & ~0x3000007Cu) | code << 2;
    g.cp0_status |= ST_EXL;
    g.pc = ((g.cp0_status & 0x00400000u) ? 0xBFC00200u : 0x80000000u) + vector;
    g.npc = g.pc + 4;
    g.slot = 1;                                         /* none */
    /* Those found while decoding are a cycle sooner. */
    trap_time = (T_EXCEPTION + (code < 8 || code > 11)) * cpu_cost;
    g.left -= trap_time;
    trapped = 1;
}

static u32 cur_pc;      /* the instruction a helper is working for */

/* Files the address that failed where the handler looks for it. */
static void bad_address(u64 a) {
    g.cp0_badvaddr = a;
    g.cp0_context = (g.cp0_context & ~0x7FFFF0ull) | ((u32)a >> 13) << 4;
    g.cp0_xcontext = (g.cp0_xcontext & ~0x1FFFFFFF0ull) | (a >> 13 & 0x7FFFFFF) << 4
        | (a >> 62) << 31;
}

/* A misaligned address, or one no program may use. */
static void address_error(u64 a, u32 store) {
    bad_address(a);
    exception(store ? 5 : 4, cur_pc, 0x180);
}

/* An address that isn't 32 bits, extended by sign. In 64-bit mode there are
 * windows straight to memory; the rest isn't imitated. */
static u32 wide_address(s64 a, u32 store) {
    if ((a & (s64)0xC7FFFFFFE0000000ull) == (s64)0x8000000000000000ull && (g.cp0_status & 0x80))
        return 0xA0000000u | (u32)a;
    address_error((u64)a, store);
    return 0;
}

/* An address the TLB doesn't map: works out which exception it is. */
static void tlb_fault(u32 a, u32 store) {
    u32 i, code = store ? 3 : 2, vec = (g.cp0_status & ST_EXL) ? 0x180 : 0;
    bad_address((u64)(s64)(s32)a);
    for (i = 0; i < 32; i++) {
        TlbEntry *t = &g.tlb[i];
        u32 m = ~(t->mask | 0x1FFF), lo;
        if ((t->hi & m) != (a & m)
            || (!(t->lo0 & t->lo1 & 1) && (t->hi & 0xFF) != (g.cp0_hi & 0xFF)))
            continue;
        lo = a & ((t->mask | 0x1FFF) + 1) >> 1 ? t->lo1 : t->lo0;
        vec = 0x180;                                    /* there, but not valid */
        if (store && (lo & 2)) code = 1;                /* or not writable */
        break;
    }
    g.cp0_hi = (g.cp0_hi & 0xFF) | (a & 0xFFFFE000u);
    g.cp0_hi_top = a >> 31 ? 0xC00000FFu : 0;
    exception(code, cur_pc, vec);
}

/* Puts one TLB entry's two halves into the flat maps. */
static void tlb_apply(const TlbEntry *t) {
    u32 half = ((t->mask | 0x1FFF) + 1) >> 1, base = t->hi & ~(t->mask | 0x1FFF), k, p;
    if (!(t->lo0 & t->lo1 & 1) && (t->hi & 0xFF) != (g.cp0_hi & 0xFF)) return;
    for (k = 0; k < 2; k++) {
        u32 lo = k ? t->lo1 : t->lo0, v = base + k * half, phys = (lo << 6) & 0xFFFFF000u;
        if (!(lo & 2)) continue;
        for (p = 0; p < half; p += 4096) {
            map_r[(v + p) >> 12] = (phys + p) | 1;
            map_w[(v + p) >> 12] = (lo & 4) ? (phys + p) | 1 : 0;
        }
    }
}

/* Takes them out again. */
static void tlb_remove(const TlbEntry *t) {
    u32 size = (t->mask | 0x1FFF) + 1, base = t->hi & ~(size - 1), p;
    if (base >= 0x80000000u && base < 0xC0000000u) return;
    for (p = 0; p < size; p += 4096) map_r[(base + p) >> 12] = map_w[(base + p) >> 12] = 0;
}

/* Makes the maps anew: KSEG0 and KSEG1, which are always there, and the TLB. */
void cpu_tlb_rebuild(void) {
    u32 i;
    memset(map_r, 0, sizeof map_r);
    memset(map_w, 0, sizeof map_w);
    for (i = 0x80000; i < 0xC0000; i++) map_r[i] = map_w[i] = ((i << 12) & 0x1FFFF000u) | 1;
    for (i = 0; i < 32; i++)
        if (!((g.tlb[i].hi & 0xC0000000u) == 0x80000000u)) tlb_apply(&g.tlb[i]);
    fetch_page = fetch_line = 0xFFFFFFFFu;
}

void cpu_state_loaded(void) {
    /* States from before these were kept may have stopped in a delay slot. */
    if (!g.slot) g.slot = g.npc != g.pc + 4 ? g.pc : 1;
    if (!g.branch) g.branch = g.slot - 4;
    cpu_tlb_rebuild();
    trapped = 0;
}

/* TLBWI and TLBWR: an entry takes the values in the registers. */
static void tlb_write(u32 i) {
    TlbEntry *t = &g.tlb[i & 31];
    u32 k;
    tlb_remove(t);
    /* its bits go in pairs, and the upper one counts */
    k = g.cp0_pagemask & 0x01554000u;
    t->mask = k | k >> 1;
    t->hi = g.cp0_hi & ~t->mask;
    g.tlb_top[i & 31] = g.cp0_hi_top;
    t->lo0 = g.cp0_lo0 & 0x03FFFFFFu;
    t->lo1 = g.cp0_lo1 & 0x03FFFFFFu;
    /* The old entry may have hidden others that overlapped it. */
    for (k = 0; k < 32; k++)
        if ((g.tlb[k].hi & 0xC0000000u) != 0x80000000u) tlb_apply(&g.tlb[k]);
    fetch_page = fetch_line = 0xFFFFFFFFu;
}

/* ---- memory, off the fast path ---- */

static __attribute__((noinline)) u32 read_word(u32 a) {     /* the aligned word */
    u32 m = map_r[a >> 12], p;
    if (!m) { tlb_fault(a, 0); return 0; }
    p = (m & 0xFFFFF000u) | (a & 0xFFC);
    if (p < N64_RAM) { data_time(a, p, 0); return RAM32(p); }
    read_waits(p >= 0x10000000u && p < 0x1FC00000u ? T_CART : T_UNCACHED);
    /* The cartridge starts at the halfword asked for. */
    if ((a & 2) && p >= 0x10000000u && p < 0x1FC00000u)
        return io_read(p) << 16 | io_read(p + 4) >> 16;
    return io_read(p);
}

/* A 64-bit read, which costs what one read does in RDRAM. */
static __attribute__((noinline)) u64 read_dword(u32 a) {
    u32 hi = read_word(a), lo;
    if (trapped) return 0;
    if (map_r[a >> 12] < N64_RAM) {                     /* one read of the bus */
        const s32 left = g.left;
        lo = read_word(a + 4);
        g.left = left;
    } else lo = read_word(a + 4);
    return (u64)hi << 32 | lo;
}

/* A write of 1, 2, 4 or 8 bytes. Outside RDRAM the RCP takes a whole word
 * whatever the size: the bus carries the value shifted to its place. */
static __attribute__((noinline)) void write_any(u32 a, u64 v, u32 bytes) {
    u32 m = map_w[a >> 12], p;
    if (!m) { tlb_fault(a, 1); return; }
    p = (m & 0xFFFFF000u) | (a & 0xFFF);
    if (p < N64_RAM) {
        data_time(a, p, 1);
        switch (bytes) {
        case 1: RAM8(p) = (u8)v; if (p & 1) NINTH16(p, (u32)v); break;
        case 2: RAM16(p) = (u16)v; NINTH16(p, (u32)v); break;
        case 4: RAM32(p) = (u32)v; NINTH32(p, (u32)v); break;
        default:
            RAM32(p) = (u32)(v >> 32);
            NINTH32(p, (u32)(v >> 32));
            RAM32(p + 4) = (u32)v;
            NINTH32(p + 4, (u32)v);
        }
        return;
    }
    write_queued(T_WRITE);
    switch (bytes) {
    case 1: io_write(p & ~3u, (u32)v << (8 * (3 - (p & 3)))); break;
    case 2: io_write(p & ~3u, (u32)v << (8 * (2 - (p & 2)))); break;
    case 4: io_write(p, (u32)v); break;
    default: io_write(p, (u32)(v >> 32)); if (p >= 0x05000000u) io_write(p + 4, (u32)v);
    }
}

/* Part of a word (SWL, SWR): only RDRAM has byte lanes. */
static void write_masked(u32 a, u32 v, u32 mask) {
    u32 m = map_w[a >> 12], p;
    if (!m) { tlb_fault(a, 1); return; }
    p = (m & 0xFFFFF000u) | (a & 0xFFC);
    if (p < N64_RAM) {
        data_time(a, p, 1);
        v = (RAM32(p) & ~mask) | (v & mask);
        RAM32(p) = v;
        NINTH32(p, v);
    } else io_write(p, v & mask);
}

/* ---- coprocessor 0 ---- */

/* Count goes up every second cycle. */
static u32 count_now(void) { return g.count_base + (u32)((time_now() + g.count_half) >> 1); }

/* Sets the timer for when Count reaches Compare. */
static void compare_schedule(void) {
    u32 d = g.cp0_compare - count_now();
    set_event(EV_COMPARE,
        ((((time_now() + g.count_half) >> 1) + (d ? (s64)d : 0x100000000ll)) << 1) - g.count_half);
}

/* MFC0 and DMFC0: Random is worked out from the time, not kept. */
static u64 cp0_read(u32 n) {
    switch (n) {
    case 0: return g.cp0_index;                             /* Index */
    case 1: {                                               /* Random */
        u32 top = g.cp0_wired < 32 ? 31 : 63, span = top < 63 ? 32 - g.cp0_wired : 64;
        return top - (u32)((u64)(time_now() - g.wired_at) % span);
    }
    case 2: return g.cp0_lo0;                               /* EntryLo0 */
    case 3: return g.cp0_lo1;                               /* EntryLo1 */
    case 4: return g.cp0_context;                           /* Context */
    case 5: return g.cp0_pagemask;                          /* PageMask */
    case 6: return g.cp0_wired;                             /* Wired */
    case 8: return g.cp0_badvaddr;                          /* BadVAddr */
    case 9: return count_now();                             /* Count */
    case 10: return (u64)g.cp0_hi_top << 32 | g.cp0_hi;     /* EntryHi */
    case 11: return (u64)(s64)(s32)g.cp0_compare;           /* Compare */
    case 12: return g.cp0_status;                           /* Status */
    case 13: return (u64)(s64)(s32)g.cp0_cause;             /* Cause */
    case 14: return g.cp0_epc;                              /* EPC */
    case 15: return 0xB22;                                  /* PRId */
    case 16: return (u64)(s64)(s32)g.cp0_config;            /* Config */
    case 17: return g.cp0_lladdr;                           /* LLAddr */
    case 18: return g.cp0_watchlo;                          /* WatchLo */
    case 19: return g.cp0_watchhi;                          /* WatchHi */
    case 20: return g.cp0_xcontext;                         /* XContext */
    case 28: return g.cp0_taglo;                            /* TagLo */
    case 26: return g.cp0_parity;                           /* Parity Error */
    case 30: return g.cp0_error_epc;                        /* ErrorEPC */
    case 27: case 29: return 0;                             /* Cache Error, TagHi */
    }
    return (u64)g.cp0_last_top << 32 | g.cp0_last;                   /* 7, 21 to 25 and 31 */
}

/* MTC0 and DMTC0. The bits that can't be changed are masked out. */
static void cp0_write(u32 n, u64 v64) {
    u32 v = (u32)v64;
    g.cp0_last = v;
    g.cp0_last_top = (u32)(v64 >> 32);
    switch (n) {
    case 0: g.cp0_index = v & 0x8000003Fu; break;           /* Index */
    case 2: g.cp0_lo0 = v & 0x3FFFFFFFu; break;             /* EntryLo0 */
    case 3: g.cp0_lo1 = v & 0x3FFFFFFFu; break;             /* EntryLo1 */
    case 4: /* Context */
        g.cp0_context = (v64 & ~0x7FFFFFull) | (g.cp0_context & 0x7FFFFFull);
        break;
    case 5: g.cp0_pagemask = v & 0x01FFE000u; break;        /* PageMask */
    case 6: g.cp0_wired = v & 0x3F; g.wired_at = time_now() + 2; break; /* Wired */
    case 9:                                                 /* Count */
        /* The boot code clears Count, then spends about a third of a second
         * setting up RDRAM. That part is skipped (see boot() in n64_core.c),
         * but some games go wrong if they seem to start too soon. */
        if ((cur_pc & 0xFFFFF000u) == 0xA4000000u) v += 16000000;
        g.count_half = (u32)time_now() & 1;                 /* it starts afresh */
        g.count_base = v - (u32)((time_now() + g.count_half) >> 1);
        compare_schedule();
        end_slice();
        break;
    case 10: {                                              /* EntryHi */
        u32 old = g.cp0_hi;
        g.cp0_hi = v & 0xFFFFE0FFu;
        g.cp0_hi_top = (u32)(v64 >> 32) & 0xC00000FFu;
        if ((old ^ v) & 0xFF) {
            u32 i;
            for (i = 0; i < 32; i++)            /* only entries of one address space care */
                if (!(g.tlb[i].lo0 & g.tlb[i].lo1 & 1) && ((g.tlb[i].lo0 | g.tlb[i].lo1) & 2)) {
                    cpu_tlb_rebuild();
                    break;
                }
        }
        break;
    }
    case 11:                                                /* Compare */
        g.cp0_compare = v;
        g.cp0_cause &= ~0x8000u;
        compare_schedule();
        end_slice();
        break;
    case 12: g.cp0_status = v & 0xFF57FFFFu; end_slice(); break; /* Status */
    case 13: g.cp0_cause = (g.cp0_cause & ~0x300u) | (v & 0x300); end_slice(); break; /* Cause */
    case 14: g.cp0_epc = v64; break;                        /* EPC */
    case 16: g.cp0_config = (g.cp0_config & ~0x0F00800Fu) | (v & 0x0F00800Fu); break; /* Config */
    case 17: g.cp0_lladdr = v; break;                       /* LLAddr */
    case 18: g.cp0_watchlo = v & ~4u; break;                /* WatchLo */
    case 19: g.cp0_watchhi = v & 0xF; break;                /* WatchHi */
    case 20: /* XContext */
        g.cp0_xcontext = (v64 & ~0x1FFFFFFFFull) | (g.cp0_xcontext & 0x1FFFFFFFFull);
        break;
    case 26: g.cp0_parity = v & 0xFF; break;                /* Parity Error */
    case 28: g.cp0_taglo = v; break;                        /* TagLo */
    case 30: g.cp0_error_epc = v64; break;                  /* ErrorEPC */
    default: break;
    }
}

/* The instructions of coprocessor 0, the system control unit. */
static void cop0(u32 ins) {
    u32 rs = (ins >> 21) & 31, rt = (ins >> 16) & 31, rd = (ins >> 11) & 31, i;
    switch (rs) {
    case 0: g.r[rt] = (s64)(s32)(u32)cp0_read(rd); return;  /* MFC0 */
    case 1: g.r[rt] = (s64)cp0_read(rd); return;            /* DMFC0 */
    case 4: case 5: /* both send all 64 bits */
        g.left -= cpu_cost;
        cp0_write(rd, (u64)g.r[rt]);
        return;
    case 2: case 6: case 8: return;                         /* known, but do nothing */
    }
    if (rs < 16 || (ins & 63) == 16) { exception(10, cur_pc, 0x180); return; }
    switch (ins & 63) {
    case 1: {                                               /* TLBR */
        TlbEntry *t = &g.tlb[g.cp0_index & 31];
        u32 global = t->lo0 & t->lo1 & 1;
        g.cp0_pagemask = t->mask;
        g.cp0_hi = t->hi;
        g.cp0_hi_top = g.tlb_top[g.cp0_index & 31];
        g.cp0_lo0 = (t->lo0 & ~1u) | global;
        g.cp0_lo1 = (t->lo1 & ~1u) | global;
        return;
    }
    case 2: tlb_write(g.cp0_index); return;                 /* TLBWI */
    case 6: tlb_write((u32)cp0_read(1)); return;            /* TLBWR */
    case 8:                                                 /* TLBP */
        g.cp0_index = 0x80000000u;
        for (i = 0; i < 32; i++) {
            TlbEntry *t = &g.tlb[i];
            u32 m = ~(t->mask | 0x1FFF);
            if ((t->hi & m) == (g.cp0_hi & m) && g.tlb_top[i] == g.cp0_hi_top
                && ((t->lo0 & t->lo1 & 1) || (t->hi & 0xFF) == (g.cp0_hi & 0xFF))) {
                g.cp0_index = i;
                break;
            }
        }
        return;
    case 24:                                                /* ERET */
        if (g.cp0_status & ST_ERL) { g.pc = (u32)g.cp0_error_epc; g.cp0_status &= ~ST_ERL; }
        else { g.pc = (u32)g.cp0_epc; g.cp0_status &= ~ST_EXL; }
        g.npc = g.pc + 4;
        g.slot = 1;
        g.llbit = 0;
        g.left -= cpu_cost;
        end_slice();
        return;
    }
}

/* ---- coprocessor 1 ---- */

/* A register's bits as a number, single and double. */
typedef union {
    u32 u;
    s32 i;
    float f;
} W;
typedef union {
    u64 u;
    s64 i;
    double f;
} D;

/* With FR clear, odd registers are the upper halves of the even ones. */
static inline u32 *fw(u32 n) {
    u32 *w = (u32 *)g.f;
    return (g.cp0_status & ST_FR) ? w + n * 2 : w + (n & ~1u) * 2 + (n & 1);
}
static inline u64 *fd(u32 n) { return &g.f[(g.cp0_status & ST_FR) ? n : n & ~1u]; }

/* Files the outcome of an instruction in FCSR. Returns 1 if it becomes an
 * exception, and the instruction then has no result. */
static u32 fp_trap(u32 cause) {
    g.fcr31 = (g.fcr31 & ~0x3F000u) | cause << 12;
    if (cause & (FP_REFUSED | (g.fcr31 >> 7 & 31))) { exception(15, cur_pc, 0x180); return 1; }
    g.fcr31 |= cause << 2;
    return 0;
}

/* C.cond: the four bits of cond are unordered is true, equal is true, less is
 * true, and complain about a quiet "not a number" as well. */
static void compare(double a, double b, u32 cond, u32 quiet) {
    u32 un = a != a || b != b;
    if (fp_trap(un && ((cond & 8) || quiet) ? FP_INVALID : 0)) return;
    g.fcr31 &= ~0x800000u;
    if ((un && (cond & 1)) || (!un && (((cond & 2) && a == b) || ((cond & 4) && a < b))))
        g.fcr31 |= 0x800000u;
}

/* Numbers that need no work: nothing, infinities and those that are none, and
 * for a multiply powers of two. */
static u32 fp_easy(u64 a, u32 wide) {
    const u32 e = wide ? (u32)(a >> 52) & 0x7FF : (u32)(a >> 23) & 0xFF;
    return !e || e == (wide ? 0x7FF : 0xFF);
}
/* Refused at a glance: from 2^32 up. A word too large but below that isn't. */
static u32 fp_too_big(u64 a, u32 wide, u32 to_long) {
    return to_long || fp_easy(a, wide)
        || (wide ? (a >> 52 & 0x7FF) >= 1023 + 32 : (a >> 23 & 0xFF) >= 127 + 32);
}
/* A power of two (its fraction is 0). */
static u32 fp_power(u64 a, u32 wide) { return !(wide ? a & 0xFFFFFFFFFFFFFull : a & 0x7FFFFF); }
/* The extra cycles of add, subtract, multiply, divide and square root. */
static s32 fp_time(u32 fn, u64 a, u64 b, u32 wide) {
    static const u8 time[2][5] = { { 2, 2, 4, 28, 28 }, { 2, 2, 7, 57, 57 } };
    if (fp_easy(a, wide) || (fn != 4 && fp_easy(b, wide))) return 1;
    if (fn == 2 && (fp_power(a, wide) || fp_power(b, wide))) return 1;
    if (fn == 4 && a >> (wide ? 63 : 31) & 1) return 1;
    return time[wide][fn];
}

/* Returns the extra cycles it took. Results fill the whole 64-bit register.
 * With FR clear, only the first operand is taken from the even one. */
static s32 cop1(u32 ins) {
    u32 rs = (ins >> 21) & 31, ft = (ins >> 16) & 31, fs = (ins >> 11) & 31, d = (ins >> 6) & 31,
        fn = ins & 63, cause = 0;
    u64 a, b, v;
    if (!(g.cp0_status & ST_CU1)) {
        exception(11, cur_pc, 0x180);
        g.cp0_cause |= 0x10000000u;
        return 0;
    }
    switch (rs) {
    case 0: g.r[ft] = (s64)(s32)*fw(fs); return 0;          /* MFC1 */
    case 1: g.r[ft] = (s64)*fd(fs); return 0;               /* DMFC1 */
    case 2: g.r[ft] = fs == 31 ? (s64)(s32)g.fcr31 : fs == 0 ? 0xA00 : 0; return 0; /* CFC1 */
    case 4: *fw(fs) = (u32)g.r[ft]; return 0;               /* MTC1 */
    case 5: *fd(fs) = (u64)g.r[ft]; return 0;               /* DMTC1 */
    case 6:                                                 /* CTC1 */
        if (fs == 31) {
            g.fcr31 = (u32)g.r[ft] & 0x0183FFFFu;
            if ((g.fcr31 >> 12 & 63) & (FP_REFUSED | (g.fcr31 >> 7 & 31)))
                exception(15, cur_pc, 0x180);
        }
        return 0;
    }
    a = g.f[(g.cp0_status & ST_FR) ? fs : fs & ~1u];
    b = g.f[ft];
    switch (rs) {
    case 16:                                                /* single precision */
        if (fn < 5) {
            u32 r = fp_op32(fn, (u32)a, (u32)b, g.fcr31, &cause);
            if (!fp_trap(cause)) g.f[d] = r;
            return fp_time(fn, (u32)a, (u32)b, 0);
        }
        if (fn >= 48) {
            W x, y;
            x.u = (u32)a; y.u = (u32)b;
            compare(x.f, y.f, fn & 15,
                (x.f != x.f && (x.u & 0x400000u)) || (y.f != y.f && (y.u & 0x400000u)));
            return 0;
        }
        break;
    case 17:                                                /* double precision */
        if (fn < 5) {
            v = fp_op64(fn, a, b, g.fcr31, &cause);
            if (!fp_trap(cause)) g.f[d] = v;
            return fp_time(fn, a, b, 1);
        }
        if (fn >= 48) {
            D x, y;
            x.u = a; y.u = b;
            compare(x.f, y.f, fn & 15,
                (x.f != x.f && (a & 0x8000000000000ull))
                    || (y.f != y.f && (b & 0x8000000000000ull)));
            return 0;
        }
        break;
    case 20: case 21:                                       /* whole numbers: CVT.S, CVT.D */
        if (fn == 32 || fn == 33) {
            v = fp_from_int(rs == 20 ? (s64)(s32)(u32)a : (s64)a, fn & 1, g.fcr31, &cause);
            if (!fp_trap(cause)) g.f[d] = v;
            return (cause & FP_REFUSED) || !(rs == 20 ? (u32)a : a) ? 1 : 4;
        }
        /* fall through */
    default: fp_trap(FP_REFUSED); return fn < 16 || (fn & ~5u) == 32;
    }
    if (rs == 16) a = (u32)a;
    switch (fn) {
    case 5: case 7: v = fp_sign(a, rs & 1, fn == 7, &cause); break; /* ABS, NEG */
    case 6: g.f[d] = g.f[(g.cp0_status & ST_FR) ? fs : fs & ~1u]; return 0; /* MOV */
    case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15:
        /* ROUND, TRUNC, CEIL, FLOOR to .L, .W */
        v = (u64)fp_to_int(a, rs & 1, fn < 12, fn & 3, &cause);
        if (!fp_trap(cause)) g.f[d] = fn < 12 ? v : (u32)v;
        return (cause & FP_REFUSED) && fp_too_big(a, rs & 1, fn < 12) ? 1 : 4;
    case 36: case 37:                                       /* CVT.W, CVT.L */
        v = (u64)fp_to_int(a, rs & 1, fn & 1, g.fcr31 & 3, &cause);
        if (!fp_trap(cause)) g.f[d] = fn & 1 ? v : (u32)v;
        return (cause & FP_REFUSED) && fp_too_big(a, rs & 1, fn & 1) ? 1 : 4;
    case 32: case 33:                                       /* CVT.S, CVT.D */
        if ((fn & 1) == (rs & 1)) { fp_trap(FP_REFUSED); return 0; }
        v = fp_resize(a, fn & 1, g.fcr31, &cause);
        break;
    default: fp_trap(FP_REFUSED); return 0;
    }
    if (!fp_trap(cause)) g.f[d] = v;
    return fn == 32;
}

/* There is no coprocessor 2, only something that keeps the last value sent. */
static void cop2(u32 ins) {
    u32 rs = (ins >> 21) & 31, rt = (ins >> 16) & 31;
    if (!(g.cp0_status & 0x40000000u)) exception(11, cur_pc, 0x180);
    else if (rs == 0 || rs == 2) { g.r[rt] = (s64)(s32)(u32)g.cp2; return; }
    else if (rs == 1) { g.r[rt] = (s64)g.cp2; return; }
    else if (rs >= 4 && rs <= 6) { g.cp2 = (u64)g.r[rt]; return; }
    else exception(10, cur_pc, 0x180);
    g.cp0_cause |= 0x20000000u;
}

/* ---- multiply and divide ---- */

/* DMULT and DMULTU: 64 by 64 bits gives 128, from four smaller products. */
static void dmult(u64 a, u64 b, u32 is_signed) {
    u64 a0 = (u32)a, a1 = a >> 32, b0 = (u32)b, b1 = b >> 32;
    u64 p0 = a0 * b0, p1 = a0 * b1, p2 = a1 * b0, p3 = a1 * b1;
    u64 mid = (p0 >> 32) + (u32)p1 + (u32)p2;
    u64 hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
    if (is_signed) {
        if ((s64)a < 0) hi -= b;
        if ((s64)b < 0) hi -= a;
    }
    g.lo = (s64)(mid << 32 | (u32)p0);
    g.hi = (s64)hi;
}

/* Loads and stores of the part of a word or doubleword on one side of an
 * address, which games use in pairs to reach a misaligned one. */
static void unaligned(u32 op, u32 a, u32 rt) {
    u32 sh = (a & 3) * 8;
    switch (op) {
    case 34: {                                              /* LWL */
        u32 v = read_word(a);
        if (!trapped) g.r[rt] = (s64)(s32)(v << sh | ((u32)g.r[rt] & ((1u << sh) - 1)));
        break;
    }
    case 38: {                                              /* LWR */
        u32 v = read_word(a), s = 24 - sh;
        if (trapped) break;
        if (!s) g.r[rt] = (s64)(s32)v;
        else g.r[rt] = (s64)(((u64)g.r[rt] & ~(u64)(0xFFFFFFFFu >> s)) | v >> s);
        break;
    }
    case 42: write_masked(a, (u32)g.r[rt] >> sh, 0xFFFFFFFFu >> sh); break;     /* SWL */
    case 46: write_masked(a, (u32)g.r[rt] << (24 - sh), 0xFFFFFFFFu << (24 - sh)); break; /* SWR */
    case 26: case 27: {                                     /* LDL, LDR */
        u64 v = read_dword(a & ~7u), r = (u64)g.r[rt];
        u32 s = (a & 7) * 8;
        if (trapped) break;
        if (op == 26) g.r[rt] = (s64)(v << s | (r & ((1ull << s) - 1)));
        else { s = 56 - s; g.r[rt] = (s64)(v >> s | (s ? r & ~(~0ull >> s) : 0)); }
        break;
    }
    case 44: case 45: {                                     /* SDL, SDR */
        u64 v = read_dword(a & ~7u), r = (u64)g.r[rt], m;
        u32 s = (a & 7) * 8;
        if (trapped) break;
        if (op == 44) { m = ~0ull >> s; r >>= s;
        } else {
            s = 56 - s;
            m = ~0ull << s;
            r <<= s;
        }
        write_any(a & ~7u, (v & ~m) | (r & m), 8);
        break;
    }
    }
}

/* ---- the caches' own instruction ---- */

/* CACHE. The operation's low two bits say which cache, the others what to do
 * with the line: drop it, write it back, or both. */
static void cache_op(u32 op, u32 a) {
    const u32 m = map_r[a >> 12], p = (m & 0xFFFFF000u) | (a & 0xFFF);
    u32 *line;
    if (!(op & 3)) {                                        /* instructions */
        line = &g.icache[a >> 5 & 511];
        g.left -= (op == 4 || op == 8 ? 6 : 5) * cpu_cost;
        if (op == 20) { *line = (p & ~31u) | 1; read_waits(T_LINE_CODE); }
        else if (!op || op == 8 || (op == 16 && *line == ((p & ~31u) | 1))) *line = 0;
        fetch_line = 0xFFFFFFFFu;
        return;
    }
    if ((op & 3) != 1) return;                              /* there are only two */
    line = &g.dcache[a >> 4 & 511];
    g.left -= (op == 13 ? 6 : op == 5 || op == 9 ? 5 : 4) * cpu_cost;
    if (op == 13) {
        if ((*line & 3) == 3 && (*line & ~3u) != (p & ~15u)) write_queued(T_WRITE_LINE);
        *line = (p & ~15u) | 3;
    } else if (op == 9) *line = 0;
    else if (op == 1 || (op > 13 && (*line & ~3u) == (p & ~15u))) {
        if (op != 17 && (*line & 3) == 3) write_queued(T_WRITE_LINE);
        *line = op == 25 ? *line & ~2u : 0;
    }
}

/* ---- the interpreter ---- */

static u32 fetch_word;                  /* an instruction from outside RDRAM */

/* Another page: 1 if it is in RDRAM. If not, fetch_word is the instruction. */
static u32 fetch_slow(u32 pc) {
    u32 m = map_r[pc >> 12], p;
    if (!m || (pc & 3)) {
        if (pc & 3) address_error((u64)(s64)(s32)pc, 0);
        else tlb_fault(pc, 0);
        return 0;
    }
    p = m & 0xFFFFF000u;
    if (p < N64_RAM) {
        fetch_page = pc & 0xFFFFF000u;
        fetch_line = 0xFFFFFFFFu;
        fetch_ptr = g.ram + p;
        fetch_phys = p;
        fetch_cached = pc >> 29 != 5;
        return 1;
    }
    /* The boot code runs from the RSP's memory. */
    fetch_page = 0xFFFFFFFFu;
    g.left -= (p >= 0x10000000u ? T_CART : T_UNCACHED) * cpu_cost;
    fetch_word = io_read(p | (pc & 0xFFC));
    return 0;
}

/* The fields of the instruction in hand. */
#define RS ((ins >> 21) & 31)
#define RT ((ins >> 16) & 31)
#define RD ((ins >> 11) & 31)
#define SA ((ins >> 6) & 31)
#define IMM ((s32)(s16)ins)
#define ADDR (r[RS] + IMM)
#define NEAR(a) ((a) == (s64)(s32)(a))          /* an address of 32 bits */
/* cpu_run() keeps the program counter and the time in local variables: put
 * away before a helper that uses g's, and taken up again after it. */
#define OUT_ (g.pc = pc, g.npc = npc, g.slot = slot, g.branch = branch, g.left = left, cur_pc = at)
#define IN_ (pc = g.pc, npc = g.npc, slot = g.slot, branch = g.branch, left = g.left)
/* Whether instruction n has the register `reg` in one of its fields. */
static inline u32 names(u32 n, u32 reg) {
    const u32 op = n >> 26;
    /* In the floating point unit's, one of the fields isn't a register of
     * ours. */
    return ((n >> 21 & 31) == reg && op != 17)
        || ((n >> 16 & 31) == reg && op != 49 && op != 53 && op != 57 && op != 61);
}
/* The instruction at pc runs next, whatever happens: normally the one after
 * this, or, in another jump's delay slot, the first one it leads to. NEXT
 * opens a block with it, if it is in the page at hand. */
#define NEXT(ins2) \
    if (!((pc ^ fetch_page) & 0xFFFFF003u)) { \
        const u32 ins2 = *(const u32 *)(fetch_ptr + (pc & 0xFFF));
/* It waits a cycle for the value just loaded if it names the register,
 * whether or not it uses it. */
#define USED(reg) do { \
        const u32 at_ = (reg); \
        if (at_) { NEXT(n) if (names(n, at_)) left -= cycle; } } \
    } while (0)
/* The same for the floating point unit's own instructions. */
#define USED_F(reg) \
    do { \
        const u32 at_ = (reg); \
        NEXT(n) \
            if (n >> 26 == 17 && (n >> 21 & 31) >= 16 \
                    && ((n >> 11 & 31) == at_ || (n >> 16 & 31) == at_)) \
                left -= cycle; \
        } \
    } while (0)
/* Branches. After one, the next instruction (the delay slot) still runs. */
#define DELAY (slot = pc, branch = at)
#define BRANCH(c) do { DELAY; if (c) { npc = pc + ((u32)IMM << 2); \
        if (npc == at && left > 0 && idle_slot(at)) left = 0; } } while (0)
/* These skip the delay slot when the branch isn't taken. */
#define LIKELY(c) \
    do { \
        if (c) { \
            DELAY; \
            npc = pc + ((u32)IMM << 2); \
        } else { \
            pc = npc; \
            npc += 4; \
            left -= cycle; \
        } \
    } while (0)
/* Raises an exception. */
#define TRAP(code) do { OUT_; exception(code, at, 0x180); IN_; } while (0)

/* A branch to itself with nothing in the delay slot waits for an
 * interrupt: the rest of the slice can be skipped. */
static u32 idle_slot(u32 at) {
    u32 m = map_r[at >> 12];
    m = (m & 0xFFFFF000u) + (at & 0xFFF) + 4;
    return m < N64_RAM && RAM32(m) == 0;
}


/* Runs instructions until the time in g.left is used up. `at` is the address of
 * the one running, `pc` of the next and `npc` of the one after. */
void cpu_run(s32 cost) {
    s64 *const r = g.r;
    u32 pc = g.pc, npc = g.npc, slot = g.slot, branch = g.branch;
    s32 left = g.left;
    const s32 cycle = cost;
    while (left > 0) {
        const u32 at = pc;
        u32 ins;
        pc = npc;
        npc += 4;
        left -= cost;
        r[0] = 0;
        if (!((at ^ fetch_line) & 0xFFFFFFE3u)) ins = *(const u32 *)(fetch_ptr + (at & 0xFFF));
        else {
            u32 in_ram = 1;
            if ((at ^ fetch_page) & 0xFFFFF003u) {
                OUT_; in_ram = fetch_slow(at); IN_;
                if (trapped) { trapped = 0; continue; }
            }
            if (!in_ram) ins = fetch_word;
            else {
                if (fetch_cached) {
                    const u32 want = fetch_phys | (at & 0xFE0) | 1;
                    u32 *line = &g.icache[at >> 5 & 511];
                    if (*line != want) {
                        *line = want;
                        g.left = left;
                        read_waits(T_LINE_CODE);
                        left = g.left;
                    }
                    fetch_line = at & ~31u;
                } else left -= T_UNCACHED * cycle;
                ins = *(const u32 *)(fetch_ptr + (at & 0xFFF));
            }
        }
        switch (ins >> 26) {
        case 0:
            switch (ins & 63) {
            case 0: r[RD] = (s64)(s32)((u32)r[RT] << SA); break; /* SLL */
            case 2: r[RD] = (s64)(s32)((u32)r[RT] >> SA); break; /* SRL */
            case 3: r[RD] = (s64)(s32)(r[RT] >> SA); break; /* SRA */
            case 4: r[RD] = (s64)(s32)((u32)r[RT] << (r[RS] & 31)); break; /* SLLV */
            case 6: r[RD] = (s64)(s32)((u32)r[RT] >> (r[RS] & 31)); break; /* SRLV */
            case 7: r[RD] = (s64)(s32)(r[RT] >> (r[RS] & 31)); break; /* SRAV */
            case 8: DELAY; npc = (u32)r[RS]; break;         /* JR */
            case 9: { /* JALR */
                u32 t = (u32)r[RS];
                DELAY;
                r[RD] = (s64)(s32)(pc + 4);
                npc = t;
                break;
            }
            case 12: TRAP(8); break;                        /* SYSCALL */
            case 13: TRAP(9); break;                        /* BREAK */
            case 15: break;                                 /* SYNC */
            case 16: r[RD] = g.hi; break;                   /* MFHI */
            case 17: g.hi = r[RS]; break;                   /* MTHI */
            case 18: r[RD] = g.lo; break;                   /* MFLO */
            case 19: g.lo = r[RS]; break;                   /* MTLO */
            case 20: r[RD] = (s64)((u64)r[RT] << (r[RS] & 63)); break; /* DSLLV */
            case 22: r[RD] = (s64)((u64)r[RT] >> (r[RS] & 63)); break; /* DSRLV */
            case 23: r[RD] = r[RT] >> (r[RS] & 63); break;  /* DSRAV */
            case 24: { /* MULT: 35 bits of the second count, and all of the first */
                s64 p = (s64)((u64)r[RS] * (u64)((s64)((u64)r[RT] << 29) >> 29));
                g.lo = (s32)p;
                g.hi = (s32)(p >> 32);
                left -= 4 * cycle;
                break;
            }
            case 25: {                                      /* MULTU */
                u64 p = (u64)(u32)r[RS] * (u32)r[RT];
                g.lo = (s32)p;
                g.hi = (s32)(p >> 32);
                left -= 4 * cycle;
                break;
            }
            case 26: {                                      /* DIV */
                s32 a = (s32)r[RS], b = (s32)r[RT];
                if (!b) { g.lo = a < 0 ? 1 : -1; g.hi = a; }
                else if (b == -1) { g.lo = (s32)(0u - (u32)a); g.hi = 0; }
                else { g.lo = a / b; g.hi = a % b; }
                left -= 36 * cycle;
                break;
            }
            case 27: {                                      /* DIVU */
                u32 a = (u32)r[RS], b = (u32)r[RT];
                if (!b) { g.lo = -1; g.hi = (s32)a; }
                else { g.lo = (s32)(a / b); g.hi = (s32)(a % b); }
                left -= 36 * cycle;
                break;
            }
            case 28: dmult((u64)r[RS], (u64)r[RT], 1); left -= 7 * cycle; break; /* DMULT */
            case 29: dmult((u64)r[RS], (u64)r[RT], 0); left -= 7 * cycle; break; /* DMULTU */
            case 30: {                                      /* DDIV */
                s64 a = r[RS], b = r[RT];
                if (!b) { g.lo = a < 0 ? 1 : -1; g.hi = a; }
                else if (b == -1) { g.lo = (s64)(0ull - (u64)a); g.hi = 0; }
                else { g.lo = a / b; g.hi = a % b; }
                left -= 68 * cycle;
                break;
            }
            case 31: {                                      /* DDIVU */
                u64 a = (u64)r[RS], b = (u64)r[RT];
                if (!b) { g.lo = -1; g.hi = (s64)a; }
                else { g.lo = (s64)(a / b); g.hi = (s64)(a % b); }
                left -= 68 * cycle;
                break;
            }
            case 32: {                                      /* ADD */
                s32 v;
                if (__builtin_add_overflow((s32)r[RS], (s32)r[RT], &v)) TRAP(12); else r[RD] = v;
                break;
            }
            case 33: r[RD] = (s64)(s32)((u32)r[RS] + (u32)r[RT]); break; /* ADDU */
            case 34: {                                      /* SUB */
                s32 v;
                if (__builtin_sub_overflow((s32)r[RS], (s32)r[RT], &v)) TRAP(12); else r[RD] = v;
                break;
            }
            case 35: r[RD] = (s64)(s32)((u32)r[RS] - (u32)r[RT]); break; /* SUBU */
            case 36: r[RD] = r[RS] & r[RT]; break;          /* AND */
            case 37: r[RD] = r[RS] | r[RT]; break;          /* OR */
            case 38: r[RD] = r[RS] ^ r[RT]; break;          /* XOR */
            case 39: r[RD] = ~(r[RS] | r[RT]); break;       /* NOR */
            case 42: r[RD] = r[RS] < r[RT]; break;          /* SLT */
            case 43: r[RD] = (u64)r[RS] < (u64)r[RT]; break; /* SLTU */
            case 44: {                                      /* DADD */
                s64 v;
                if (__builtin_add_overflow(r[RS], r[RT], &v)) TRAP(12); else r[RD] = v;
                break;
            }
            case 46: {                                      /* DSUB */
                s64 v;
                if (__builtin_sub_overflow(r[RS], r[RT], &v)) TRAP(12); else r[RD] = v;
                break;
            }
            case 45: r[RD] = (s64)((u64)r[RS] + (u64)r[RT]); break; /* DADDU */
            case 47: r[RD] = (s64)((u64)r[RS] - (u64)r[RT]); break; /* DSUBU */
            case 48: if (r[RS] >= r[RT]) TRAP(13); break;   /* TGE */
            case 49: if ((u64)r[RS] >= (u64)r[RT]) TRAP(13); break; /* TGEU */
            case 50: if (r[RS] < r[RT]) TRAP(13); break;    /* TLT */
            case 51: if ((u64)r[RS] < (u64)r[RT]) TRAP(13); break; /* TLTU */
            case 52: if (r[RS] == r[RT]) TRAP(13); break;   /* TEQ */
            case 54: if (r[RS] != r[RT]) TRAP(13); break;   /* TNE */
            case 56: r[RD] = (s64)((u64)r[RT] << SA); break; /* DSLL */
            case 58: r[RD] = (s64)((u64)r[RT] >> SA); break; /* DSRL */
            case 59: r[RD] = r[RT] >> SA; break;            /* DSRA */
            case 60: r[RD] = (s64)((u64)r[RT] << (SA + 32)); break; /* DSLL32 */
            case 62: r[RD] = (s64)((u64)r[RT] >> (SA + 32)); break; /* DSRL32 */
            case 63: r[RD] = r[RT] >> (SA + 32); break;     /* DSRA32 */
            default: emu_note("cpu: unknown instruction", ins); TRAP(10); break;
            }
            break;
        case 1: {
            s64 v = r[RS];
            switch (RT) {
            case 0: BRANCH(v < 0); break;                   /* BLTZ */
            case 1: BRANCH(v >= 0); break;                  /* BGEZ */
            case 2: LIKELY(v < 0); break;                   /* BLTZL */
            case 3: LIKELY(v >= 0); break;                  /* BGEZL */
            case 8: if (v >= (s64)IMM) TRAP(13); break;     /* TGEI */
            case 9: if ((u64)v >= (u64)(s64)IMM) TRAP(13); break; /* TGEIU */
            case 10: if (v < (s64)IMM) TRAP(13); break;     /* TLTI */
            case 11: if ((u64)v < (u64)(s64)IMM) TRAP(13); break; /* TLTIU */
            case 12: if (v == (s64)IMM) TRAP(13); break;    /* TEQI */
            case 14: if (v != (s64)IMM) TRAP(13); break;    /* TNEI */
            case 16: r[31] = (s64)(s32)(pc + 4); BRANCH(v < 0); break; /* BLTZAL */
            case 17: r[31] = (s64)(s32)(pc + 4); BRANCH(v >= 0); break; /* BGEZAL */
            case 18: r[31] = (s64)(s32)(pc + 4); LIKELY(v < 0); break; /* BLTZALL */
            case 19: r[31] = (s64)(s32)(pc + 4); LIKELY(v >= 0); break; /* BGEZALL */
            default: TRAP(10); break;
            }
            break;
        }
        case 2: case 3:                                     /* J, JAL */
            if (ins >> 26 == 3) r[31] = (s64)(s32)(pc + 4);
            DELAY;
            npc = (pc & 0xF0000000u) | (ins & 0x03FFFFFFu) << 2;
            if (npc == at && left > 0 && idle_slot(at)) left = 0;
            break;
        case 4: BRANCH(r[RS] == r[RT]); break;              /* BEQ */
        case 5: BRANCH(r[RS] != r[RT]); break;              /* BNE */
        case 6: BRANCH(r[RS] <= 0); break;                  /* BLEZ */
        case 7: BRANCH(r[RS] > 0); break;                   /* BGTZ */
        case 8: {                                           /* ADDI */
            s32 v;
            if (__builtin_add_overflow((s32)r[RS], IMM, &v)) TRAP(12); else r[RT] = v;
            break;
        }
        case 9: r[RT] = (s64)(s32)((u32)r[RS] + (u32)IMM); break; /* ADDIU */
        case 10: r[RT] = r[RS] < (s64)IMM; break;           /* SLTI */
        case 11: r[RT] = (u64)r[RS] < (u64)(s64)IMM; break; /* SLTIU */
        case 12: r[RT] = r[RS] & (ins & 0xFFFF); break;     /* ANDI */
        case 13: r[RT] = r[RS] | (ins & 0xFFFF); break;     /* ORI */
        case 14: r[RT] = r[RS] ^ (ins & 0xFFFF); break;     /* XORI */
        case 15: r[RT] = (s64)(s32)(ins << 16); break;      /* LUI */
        case 16: /* coprocessor 0 */
            OUT_;
            cop0(ins);
            IN_;
            trapped = 0;
            if (RS < 2) USED(RT);
            break;
        case 17:                                            /* coprocessor 1 */
            if (RS == 8) {
                if (!(g.cp0_status & ST_CU1) || RT > 3) {
                    OUT_;
                    cop1(ins);
                    IN_;
                    trapped = 0;
                    break;
                }
                {
                    u32 c = ((g.fcr31 >> 23) & 1) == (RT & 1);
                    if (RT & 2) LIKELY(c); else BRANCH(c);
                }
                break;
            }
            {
                s32 extra;
                g.pc = pc;
                g.npc = npc;
                g.slot = slot;
                g.branch = branch;
                cur_pc = at;
                extra = cop1(ins);
                left -= extra * cycle;
                if (trapped) {
                    trapped = 0;
                    left -= trap_time;
                    pc = g.pc;
                    npc = g.npc;
                    slot = g.slot;
                    branch = g.branch;
                } else if (RS >= 16 && (ins & 63) < 48) USED_F(SA);
            }
            break;
        case 18: /* coprocessor 2 */
            OUT_;
            cop2(ins);
            IN_;
            trapped = 0;
            break;
        case 20: LIKELY(r[RS] == r[RT]); break;             /* BEQL */
        case 21: LIKELY(r[RS] != r[RT]); break;             /* BNEL */
        case 22: LIKELY(r[RS] <= 0); break;                 /* BLEZL */
        case 23: LIKELY(r[RS] > 0); break;                  /* BGTZL */
        case 24: {                                          /* DADDI */
            s64 v;
            if (__builtin_add_overflow(r[RS], (s64)IMM, &v)) TRAP(12); else r[RT] = v;
            break;
        }
        case 25: r[RT] = (s64)((u64)r[RS] + (u64)(s64)IMM); break; /* DADDIU */
        /* LDL, LDR, LWL, LWR, SWL, SDL, SDR, SWR */
        case 26: case 27: case 34: case 38: case 42: case 44: case 45: case 46:
        {
            s64 full = ADDR;
            u32 a = (u32)full;
            OUT_;
            if (!NEAR(full)) a = wide_address(full, ins >> 26 >= 40);
            if (!trapped) unaligned(ins >> 26, a, RT);
            IN_; trapped = 0;
            if (ins >> 26 < 40) USED(RT);
            break;
        }

/* The time for data in RDRAM: the usual case, a line the cache holds, is
 * quickest. */
#define DATA(a, full, store) do { \
        const u32 need_ = ((a) & 0x7FFFF0) | 1 | (store) << 1; \
        if ((u32)(full) >> 29 == 5 \
                || (g.dcache[(a) >> 4 & 511] & (0x7FFFF1 | (store) << 1)) != need_) { \
            g.left = left; data_time((u32)(full), a, store); left = g.left; } } while (0)
/* A load of so many bytes: `fast` from RDRAM directly, `slow` through the TLB
 * or from anywhere else. */
#define LOAD(bytes, fast, slow) { \
            s64 full = ADDR; \
            u32 a = (u32)full; \
            if (a & (bytes - 1)) { OUT_; address_error((u64)full, 0); IN_; trapped = 0; break; } \
            if (DIRECT(full)) { a &= 0x7FFFFF; DATA(a, full, 0); r[RT] = fast; } \
            else { \
                s64 v = 0; \
                OUT_; \
                if (!NEAR(full)) a = wide_address(full, 0); \
                if (!trapped) v = slow; \
                IN_; \
                if (trapped) trapped = 0; else r[RT] = v; \
            } \
            USED(RT); \
            break; }
        case 32: LOAD(1, (s64)(s8)RAM8(a), (s64)(s8)(read_word(a) >> (8 * (3 - (a & 3))))) /* LB */
        case 33: /* LH */
            LOAD(2, (s64)(s16)RAM16(a), (s64)(s16)(read_word(a) >> (8 * (2 - (a & 2)))))
        case 35: LOAD(4, (s64)(s32)RAM32(a), (s64)(s32)read_word(a)) /* LW */
        case 36: LOAD(1, (s64)RAM8(a), (s64)(u8)(read_word(a) >> (8 * (3 - (a & 3))))) /* LBU */
        case 37: LOAD(2, (s64)RAM16(a), (s64)(u16)(read_word(a) >> (8 * (2 - (a & 2))))) /* LHU */
        case 39: LOAD(4, (s64)RAM32(a), (s64)read_word(a))  /* LWU */
        case 55: LOAD(8, (s64)((u64)RAM32(a) << 32 | RAM32(a + 4)), (s64)read_dword(a)) /* LD */

/* The same for a store of `value`. */
#define STORE(bytes, fast, value) { \
            s64 full = ADDR; \
            u32 a = (u32)full; \
            if (a & (bytes - 1)) { OUT_; address_error((u64)full, 1); IN_; trapped = 0; break; } \
            if (DIRECT(full)) { a &= 0x7FFFFF; DATA(a, full, 1); fast; } \
            else { \
                OUT_; \
                if (!NEAR(full)) a = wide_address(full, 1); \
                if (!trapped) write_any(a, (u64)(value), bytes); \
                IN_; trapped = 0; \
            } \
            break; }
        case 40: /* SB */
            STORE(
                1,
                {
                    RAM8(a) = (u8)r[RT];
                    if (a & 1) NINTH16(a, (u32)r[RT]);
                },
                r[RT])
        case 41: STORE(2, { RAM16(a) = (u16)r[RT]; NINTH16(a, (u32)r[RT]); }, r[RT]) /* SH */
        case 43: /* SW */
            STORE(
                4,
                {
                    u32 v = (u32)r[RT];
                    RAM32(a) = v;
                    NINTH32(a, v);
                },
                r[RT])
        case 63:                                            /* SD */
            STORE(8, { u32 v = (u32)((u64)r[RT] >> 32); u32 w = (u32)r[RT];
                       RAM32(a) = v; NINTH32(a, v);
                       RAM32(a + 4) = w; NINTH32(a + 4, w); }, r[RT])
        case 47:                                            /* CACHE */
            if (ADDR & 3) {
                s64 full = ADDR;
                OUT_;
                address_error((u64)full, 0);
                IN_;
            } else {
                OUT_;
                cache_op(RT, (u32)ADDR);
                IN_;
            }
            break;
        case 48:                                            /* LL */
        case 52: {                                          /* LLD */
            s64 full = ADDR, v = 0;
            u32 a = (u32)full;
            OUT_;
            if (a & (ins >> 26 == 48 ? 3 : 7)) address_error((u64)full, 0);
            else if (!NEAR(full)) a = wide_address(full, 0);
            if (!trapped) v = ins >> 26 == 48 ? (s64)(s32)read_word(a) : (s64)read_dword(a);
            if (!trapped) {
                r[RT] = v;
                g.llbit = 1;
                g.cp0_lladdr = (map_r[a >> 12] & 0xFFFFF000u) >> 4 | (a & 0xFFF) >> 4;
            }
            IN_; trapped = 0;
            USED(RT);
            break;
        }
        case 56: case 60:                                   /* SC, SCD */
            if (g.llbit) {
                s64 full = ADDR;
                u32 a = (u32)full;
                OUT_;
                if (a & (ins >> 26 == 56 ? 3 : 7)) address_error((u64)full, 1);
                else if (!NEAR(full)) a = wide_address(full, 1);
                if (!trapped) write_any(a, (u64)r[RT], ins >> 26 == 56 ? 4 : 8);
                IN_;
                if (trapped) { trapped = 0; break; }
            }
            r[RT] = g.llbit;
            g.llbit = 0;
            break;
        case 49: case 53: case 57: case 61: {               /* LWC1, LDC1, SWC1, SDC1 */
            s64 full = ADDR;
            u32 a = (u32)full, op = ins >> 26, wide = op & 4;
            if (!(g.cp0_status & ST_CU1)) {
                TRAP(11);
                g.cp0_cause |= 0x10000000u;
                trapped = 0;
                break;
            }
            if (a & (wide ? 7 : 3)) {
                OUT_;
                address_error((u64)full, op >= 57);
                IN_;
                trapped = 0;
                break;
            }
            if (DIRECT(full)) {
                a &= 0x7FFFFF;
                DATA(a, full, op >= 57);
                if (op == 49) *fw(RT) = RAM32(a);
                else if (op == 53) *fd(RT) = (u64)RAM32(a) << 32 | RAM32(a + 4);
                else if (op == 57) {
                    u32 v = *fw(RT);
                    RAM32(a) = v;
                    NINTH32(a, v);
                } else {
                    u64 v = *fd(RT);
                    u32 v0 = (u32)(v >> 32), v1 = (u32)v;
                    RAM32(a) = v0;
                    NINTH32(a, v0);
                    RAM32(a + 4) = v1;
                    NINTH32(a + 4, v1);
                }
                if (op < 57) USED_F(RT);
                break;
            }
            OUT_;
            if (!NEAR(full)) a = wide_address(full, op >= 57);
            if (trapped) ;
            else if (op == 49) { u32 v = read_word(a); if (!trapped) *fw(RT) = v; }
            else if (op == 53) { u64 v = read_dword(a); if (!trapped) *fd(RT) = v; }
            else if (op == 57) write_any(a, *fw(RT), 4);
            else write_any(a, *fd(RT), 8);
            IN_; trapped = 0;
            break;
        }
        default: emu_note("cpu: unknown instruction", ins); TRAP(10); break;
        }
        trapped = 0;
    }
    r[0] = 0;
    g.pc = pc;
    g.npc = npc;
    g.slot = slot;
    g.branch = branch;
    g.left = left;
}

/* Between slices: takes an interrupt that is due. */
void cpu_interrupt(void);
void cpu_interrupt(void) {
    if (!cpu_int_pending()) return;
    /* The instruction about to run has not started. If it is in a delay
     * slot, the branch before it must run again. */
    exception(0, g.pc, 0x180);
    trapped = 0;
}

/* The registers as the console's startup leaves them. */
void cpu_reset(void) {
    u32 i;
    for (i = 0; i < 32; i++) {
        g.tlb[i].hi = 0x80000000u;
        g.tlb[i].lo0 = g.tlb[i].lo1 = 0;
        g.tlb[i].mask = 0;
    }
    g.cp0_status = 0x34000000u;
    g.cp0_config = 0x7006E463u;
    g.cp0_context = 0;
    g.cp0_epc = g.cp0_error_epc = g.cp0_badvaddr = 0xFFFFFFFFFFFFFFFFull;
    g.fcr31 = 0;
    g.slot = 1;
    trapped = 0;
    cpu_tlb_rebuild();
}
