/*
 * gba_mem.c — the memory map, I/O registers, DMA, timers, interrupts, the
 * keypad and cartridge save memory (SRAM, flash and EEPROM).
 *
 * What it knows of the hardware comes from GBATEK, and its exact timing from
 * what the public test programs expect.
 */
#include "gba.h"

static u32 pc_in_bios(void) { return g.cpu.r[15] < 0x4008; }

/* -------------------------------------------------------------- timings */

/* WAITCNT's choices for the first access of a run. */
static const u8 rom_n[4] = { 4, 3, 2, 8 };

/* Cycles for one access, for the table below. */
static u32 access_cycles(u32 region, u32 width, u32 seq) {
    switch (region) {
    case 0x02: return width == 32 ? 6 : 3;
    case 0x05: case 0x06: return width == 32 ? 2 : 1;
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: {
        u32 ws = (region - 8) >> 1, n, s;
        n = rom_n[(g.waitcnt >> (2 + ws * 3)) & 3];
        if (ws == 0) s = (g.waitcnt & 0x10) ? 1 : 2;
        else if (ws == 1) s = (g.waitcnt & 0x80) ? 1 : 4;
        else s = (g.waitcnt & 0x400) ? 1 : 8;
        return width == 32 ? 2 + (seq ? s : n) + s : 1 + (seq ? s : n);
    }
    case 0x0E: case 0x0F: return 1 + rom_n[g.waitcnt & 3];
    default: return 1;
    }
}

static u8 waits[2][2][256];         /* by sequential, 32-bit, and address bits 24-31 */
void wait_table(void) {
    u32 region, seq;
    for (seq = 0; seq < 2; seq++)
        for (region = 0; region < 256; region++) {
            waits[seq][0][region] = (u8)access_cycles(region, 16, seq);
            waits[seq][1][region] = (u8)access_cycles(region, 32, seq);
        }
}

static inline u32 mem_cycles(u32 addr, u32 width, u32 seq) {
    return waits[seq != 0][width == 32][addr >> 24];
}

/* ---------------------------------------------------------------- time
 *
 * Every bus access and internal cycle of the CPU, and every DMA access, adds
 * its cycles to `due`. The rest of the console (picture, timers, sound,
 * interrupts) catches up when something in it is about to happen (`horizon`
 * cycles after it was last brought up to date) and whenever its registers are
 * used, so nothing can tell that it ran late. Neither value needs saving:
 * `due` is 0 between frames and `horizon` follows from the state. */
static u32 due, horizon, dma_go;
u32 oc_percent = 100, oc_frac;
/* Something the CPU began takes effect within a few cycles: a transfer about
 * to start, an interrupt on its way. The overclock waits meanwhile, or the CPU
 * gets further than on the console: Golden Sun 2 and both Mario sports games
 * have DMA copy code to the stack and jump into it, and would arrive before
 * the copy. Follows from the state, like horizon. */
static u32 settling;
u32 bios_running;
u32 loop_seen;                      /* see "Waiting loops" below */
static void timers_run(u32 cycles);

#define IRQ_DELAY 3                 /* cycles from an interrupt's cause to the CPU's IRQ line */
#define WAKE_DELAY 2                /* and from its flag in IF to waking from halt */

/* Waiting loops. A game often waits for an interrupt by running a few
 * instructions round and round. If the CPU comes back to the same place with
 * every register, the prefetch and the bus as they were, and meanwhile no
 * event came, nothing was written, and nothing read that changes without an
 * event, then each further round must go the same way until the next event: so
 * as many rounds as fit before it are counted without being run. loop_seen is
 * set by whatever breaks that proof. None of this is machine state: forgetting
 * it only costs time. The idea of skipping such loops is an old one; mGBA
 * finds them by reading the game's code, this by watching it run. */
static struct { u32 at, ready, when, r[16], cpsr, frac, pf[4], bus; } round_;

/* A read that could change by itself ends the search. */
static inline void loop_read(u32 addr) {
    u32 region = addr >> 24, off = addr & 0xFFFFFF;
    if (region < 16 && (0x1FECu >> region & 1)) return;             /* memory */
    if (region == 4
        && ((off >= 4 && off < 8) || (off & ~3u) == 0x130 || (off >= 0x200 && off < 0x20A)))
        return;
    loop_seen = 1;                                                  /* a timer, a chip, open bus */
}

static u32 cpu_stalled;                 /* DMA has the bus and the CPU waits for it */

/* Whether an enabled interrupt is waiting, as halt sees it (whatever IME says)
 * and as the CPU does: a mask of eight cycles, for the histories. */
static u32 wake_wanted(void) { return (g.ie & g.if_) ? 0xFF : 0; }
static u32 irq_wanted(void) { return (g.ime & 1) && (g.ie & (g.if_ | g.if_next)) ? 0xFF : 0; }

static const u8 timer_shift[4] = { 0, 6, 8, 10 };

/* Finds how long nothing will happen. */
void time_plan(void) {
    u32 i;
    horizon = ppu_next_event();
    if (g.wake_hist != wake_wanted() || (!cpu_stalled && g.irq_hist != irq_wanted())) horizon = 1;
    if (g.if_next) horizon = 1;
    settling = horizon == 1;
    dma_go = 0;
    for (i = 0; i < 4; i++) {
        GBATimer *t = &g.timer[i];
        if (g.dma[i].pending) settling = 1;
        if (g.dma[i].pending == 1) dma_go |= 1u << i;
        else if (g.dma[i].pending && g.dma[i].pending - 1u < horizon)
            horizon = g.dma[i].pending - 1u;
        if (t->written) horizon = settling = 1;
        if (!(t->cnt & 0x80) || (i && (t->cnt & 0x04))) continue;
        if (i < 2 || (t->cnt & 0x40) || (i < 3 && (g.timer[i + 1].cnt & 0x84) == 0x84)) {
            u32 c = t->hold + ((0x10000u - t->counter) << timer_shift[t->cnt & 3]) - t->sub;
            if (c < horizon) horizon = c;
        }
    }
    horizon = link_horizon(horizon);
}

/* Cycles the CPU has used that the rest hasn't seen yet. */
u32 time_due(void) { return due; }

/* Moves everything but the CPU on by n cycles, in which nothing happens before
 * the last. */
static void advance(u32 n) {
    u32 i, want = wake_wanted(), line = irq_wanted();
    u16 raised = g.if_next;
    g.if_next = 0;
    g.clock += n;
    g.wake_hist = (u8)(n >= 8 ? want : (u32)g.wake_hist << n | (want & ((1u << n) - 1)));
    if (!cpu_stalled)
        g.irq_hist = (u8)(n >= 8 ? line : (u32)g.irq_hist << n | (line & ((1u << n) - 1)));
    for (i = 0; i < 4; i++) if (g.dma[i].pending > 1) g.dma[i].pending = (u8)(g.dma[i].pending - n);
    timers_run(n);
    ppu_run(n);
    apu_owed += n;
    gpio_run(n);
    g.eeprom_busy = g.eeprom_busy > n ? g.eeprom_busy - n : 0;
    g.cycles_run += n;
    g.if_ |= raised;
}

/* Passes on the time due, one event at a time. */
void time_sync(void) {
    while (due) {
        u32 n = due < horizon ? due : horizon;
        if (n == horizon) loop_seen = 1;    /* something may happen now */
        due -= n;
        advance(n);
        time_plan();
    }
}

static void tick(u32 n) { due += n; if (due >= horizon) time_sync(); }

u32 cpu_awake(void) { return g.wake_hist >> (WAKE_DELAY - 1) & 1; }
u32 cpu_irq_line(u32 more) { return g.irq_hist >> (IRQ_DELAY - 1 + more) & 1; }

/* ----------------------------------------------------------- the CPU's bus
 *
 * With the cartridge's prefetch buffer on (WAITCNT bit 14), the cartridge
 * goes on reading the halfwords after the last opcode fetch whenever the CPU
 * isn't using it, up to 8 of them, and the CPU gets those in one cycle. Once
 * full, or at a 128 KiB edge, it stops; once those are used, the CPU's next
 * fetch starts a new run. */

static u32 is_rom(u32 addr) { return addr >= 0x08000000 && addr < 0x0E000000; }

/* A run of accesses to the cartridge is broken at each 128 KiB. */
static u32 rom_edge(u32 addr) { return !(addr & 0x1FFFE); }

/* n cycles in which the CPU doesn't use the cartridge. */
static void prefetch_run(u32 n) {
    g.pf_ahead = 1;
    if (!g.pf_left) return;
    while (n >= g.pf_left) {
        n -= g.pf_left;
        g.pf_count++;
        if (g.pf_count >= 8 || !(g.waitcnt & 0x4000) || rom_edge(g.pf_head + g.pf_count * 2u)) {
            g.pf_left = 0;
            return;
        }
        g.pf_left = mem_cycles(g.pf_head, 16, 1);
    }
    g.pf_left -= n;
}

/* Another use of the cartridge ends it: a cycle late, if a halfword was just
 * arriving. */
static u32 prefetch_stop(void) {
    u32 late = g.pf_left == 1;
    g.pf_head = g.pf_left = g.pf_count = 0;
    return late;
}

/* The CPU's time, as against DMA's. */
static void cpu_tick(u32 n) {
    prefetch_run(n);
    if (oc_percent > 100 && !settling) {    /* overclock: the CPU's time shrinks */
        oc_frac += n * 100;
        n = oc_frac / oc_percent;
        oc_frac -= n * oc_percent;
        if (!n) return;
    }
    tick(n);
}

static u32 dma_service(u32 busy);

/* n internal cycles: DMA can run meanwhile. */
void bus_idle(u32 n) {
    while (n) {
        if (dma_go) {
            u32 took = dma_service(n);
            n -= took < n ? took : n;
        } else {                        /* as many as are certain to pass without DMA */
            u32 k = due < horizon ? horizon - due : 1;
            if (k > n) k = n;
            cpu_tick(k);
            n -= k;
        }
    }
}

static void bus_begin(void) {
    if (dma_go) dma_service(0);
}

/* The time of one access by the CPU. */
static void bus_wait(u32 addr, u32 width, u32 seq) {
    u32 n = 0;
    bus_begin();
    if (g.pf_head && addr >= 0x08000000 && addr < 0x10000000) n = prefetch_stop();
    cpu_tick(mem_cycles(addr, width, seq && !(is_rom(addr) && rom_edge(addr))) + n);
}

/* The CPU's reads, writes and instruction fetches, each with its time. */
u32 bus_read(u32 addr, u32 width, u32 seq) {
    u32 v;
    loop_read(addr);
    bus_wait(addr, width, seq);
    v = width == 32 ? mem_read32(addr) : width == 16 ? mem_read16(addr) : mem_read8(addr);
    /* What this leaves on the bus (open_bus). */
    if (width == 32) { g.open_value = v; g.bus_last = 1; }
    else { g.open_value = addr; g.bus_last = 2; }
    return v;
}

void bus_write(u32 addr, u32 v, u32 width, u32 seq) {
    loop_seen = 1;
    bus_wait(addr, width, seq);
    g.open_value = width == 32 ? v
        : width == 16 ? (v & 0xFFFF) * 0x10001u
        : (v & 0xFF) * 0x01010101u;
    g.bus_last = 1;
    if (width == 32) mem_write32(addr, v);
    else if (width == 16) mem_write16(addr, v);
    else mem_write8(addr, v);
}

/* An instruction may already be waiting in the cartridge's read-ahead. */
void bus_fetch(u32 addr, u32 width, u32 seq) {
    u32 half = width >> 4, n = 0, ahead;
    bus_begin();
    ahead = g.pf_ahead;
    if (g.bus_last) seq = 0;            /* data or DMA broke the run */
    g.bus_last = 0;
    if (!is_rom(addr)) { cpu_tick(mem_cycles(addr, width, seq)); return; }
    if (rom_edge(addr)) seq = 0;
    if (g.pf_head == addr && (g.pf_count || g.pf_left)) {
        /* When the prefetch has never been ahead of the CPU, a branch to the
           halfword it is just starting on begins a new run. */
        if (seq || ahead || g.pf_count || g.pf_left != mem_cycles(addr, 16, 1)) {
            if (g.pf_count >= half) cpu_tick(1);
            else while (g.pf_count < half) {
                if (!g.pf_left) g.pf_left = mem_cycles(addr, 16, 0);
                cpu_tick(g.pf_left);
            }
            g.pf_count = (u8)(g.pf_count - half);
            g.pf_head += half * 2;
            g.pf_ahead = (u8)ahead;
            return;
        }
    } else if (g.pf_head) n = prefetch_stop();
    cpu_tick(mem_cycles(addr, width, seq) + n);
    g.pf_head = g.pf_left = g.pf_count = g.pf_ahead = 0;
    if (g.waitcnt & 0x4000) {
        g.pf_head = addr + half * 2;
        g.pf_left = mem_cycles(g.pf_head, 16, !rom_edge(g.pf_head));
    }
}

/* The CPU has just jumped back to `at`. */
void loop_back(u32 at) {
    u32 now = g.clock + due, i, same, took;
    u32 pf[4] = { g.pf_head, g.pf_left, (u32)g.pf_count << 1 | g.pf_ahead, g.bus_last };
    if (loop_seen || round_.at != at) {
        loop_seen = 0;
        round_.at = at;
        round_.ready = 0;
        return;
    }
    same = round_.ready && round_.cpsr == g.cpu.cpsr && round_.frac == oc_frac
        && round_.bus == g.open_value && !dma_go;
    for (i = 0; same && i < 16; i++) same = round_.r[i] == g.cpu.r[i];
    for (i = 0; same && i < 4; i++) same = round_.pf[i] == pf[i];
    took = now - round_.when;
    if (same && took && due + took < horizon) {
        u32 more = (horizon - 1 - due) / took * took;
        due += more;
        now += more;
    }
    round_.when = now;
    if (same) return;
    round_.ready = 1;
    round_.cpsr = g.cpu.cpsr;
    round_.frac = oc_frac;
    round_.bus = g.open_value;
    for (i = 0; i < 16; i++) round_.r[i] = g.cpu.r[i];
    for (i = 0; i < 4; i++) round_.pf[i] = pf[i];
}

/* While the CPU sleeps, DMA still runs. */
void bus_sleep(void) {
    u32 n;
    if (dma_go) { dma_service(0xFFFFFFFFu); return; }
    n = horizon - due;
    prefetch_run(n);
    tick(n);
}

/* Halt: an interrupt that is already pending still takes the usual delay.
 * Stop is the console's sleep: no sound, and only a button (or the cable or
 * the cartridge) ends it. */
void cpu_halt(u32 stop) {
    loop_seen = 1;
    g.cpu.halted = stop ? 2 : 1;
    g.wake_hist = 0;
}

/* ---------------------------------------------------------- interrupts */

/* A cause shows in IF one cycle later. */
void irq_raise(u32 bits) { g.if_next |= (u16)bits; }

/* The keypad's interrupt: any of the chosen keys, or all of them. */
void keypad_check(void) {
    u16 cnt = io16(0x132);
    u32 mask = cnt & 0x3FF;
    if (!(cnt & 0x4000) || !mask) return;
    if (cnt & 0x8000) { if ((g.keys & mask) == mask) irq_raise(IRQ_KEYPAD); }
    else if (g.keys & mask) irq_raise(IRQ_KEYPAD);
}

/* Whether Stop ends. The buttons chosen in KEYCNT end it even with the
 * keypad's interrupt switched off there: Spyro: Season of Ice and Cabbage
 * Patch Kids sleep that way. */
u32 cpu_stop_over(void) {
    u32 cnt = io16(0x132), mask = cnt & 0x3FF, held = g.keys & mask;
    if (g.ie & g.if_ & (IRQ_SERIAL | IRQ_KEYPAD | IRQ_CART)) return 1;
    return (g.ie & IRQ_KEYPAD) && held && (!(cnt & 0x8000) || held == mask);
}

/* -------------------------------------------------------------- timers */

static void timer_add(u32 i, u32 n);

/* A timer came round: its interrupt, the sound, and the next timer if it counts
 * these. */
static void timer_overflow(u32 i) {
    GBATimer *t = &g.timer[i];
    if (t->cnt & 0x40) irq_raise(IRQ_TIMER0 << i);
    if (i < 2) apu_timer_overflow(i);
    if (i < 3) {
        GBATimer *next = &g.timer[i + 1];
        if ((next->cnt & 0x80) && (next->cnt & 0x04)) timer_add(i + 1, 1);
    }
}

/* Adds n counts to a timer, with a reload, an interrupt and a sound sample
 * at each overflow. */
static void timer_add(u32 i, u32 n) {
    GBATimer *t = &g.timer[i];
    while (n) {
        u32 to_overflow = 0x10000u - t->counter;
        if (n < to_overflow) { t->counter = (u16)(t->counter + n); return; }
        n -= to_overflow;
        t->counter = t->reload;
        timer_overflow(i);
    }
}

/* n cycles for a timer that counts them. */
static void timer_count(u32 i, u32 n) {
    GBATimer *t = &g.timer[i];
    u32 s, ticks;
    if (!(t->cnt & 0x80) || (i && (t->cnt & 0x04))) return;
    if (t->hold) {
        u32 h = t->hold < n ? t->hold : n;
        t->hold -= h;
        n -= h;
    }
    s = timer_shift[t->cnt & 3];
    t->sub += n;
    ticks = t->sub >> s;
    t->sub &= (1u << s) - 1;
    if (ticks) timer_add(i, ticks);
}

/* A write to a timer's registers takes effect a cycle later. A timer that is
 * started loads its reload value and counts from one more cycle later; the
 * prescaler runs all the time, so the first tick comes when that wraps. */
#define TIMER_START 1
static void timer_settings(u32 i) {
    GBATimer *t = &g.timer[i];
    t->reload = t->next_reload;
    if ((t->next_cnt & 0x80) && !(t->cnt & 0x80)) {
        if (t->counter == 0xFFFF && !(t->next_cnt & 3) && (t->next_cnt & 0x40))
            irq_raise(IRQ_TIMER0 << i);     /* one last tick */
        t->counter = t->reload;
        t->hold = TIMER_START;
        t->sub = (g.clock + TIMER_START) & ((1u << timer_shift[t->next_cnt & 3]) - 1);
    }
    t->cnt = t->next_cnt;
}

static void timer_write(u32 i, u32 control, u32 v) {
    GBATimer *t = &g.timer[i];
    if (!t->written) {
        t->next_reload = t->reload;
        t->next_cnt = t->cnt;
        t->written = 1;
    }
    if (control) t->next_cnt = (u16)(v & 0xC7);
    else t->next_reload = (u16)v;
}

static void timers_run(u32 cycles) {
    u32 i;
    for (i = 0; i < 4; i++) timer_count(i, cycles);
    for (i = 0; i < 4; i++) if (g.timer[i].written) { g.timer[i].written = 0; timer_settings(i); }
}

/* ----------------------------------------------------------------- DMA */

static u32 dma_base(u32 ch) { return 0xB0 + ch * 12; }

/* The EEPROM's size can't be read from the cartridge, but the length of the
 * game's first request to it tells. */
static void eeprom_size_from_dma(u32 count) {
    if (g.save_type != SAVE_EEPROM || g.eeprom_bits) return;
    if (count == 9 || count == 73) g.eeprom_bits = 6;
    else if (count == 17 || count == 81) g.eeprom_bits = 14;
}

#define DMA_START 2                 /* cycles from the trigger to asking for the bus */

/* A count of 0 is the largest. */
static u32 dma_unit_count(u32 ch) {
    u32 c = io16(dma_base(ch) + 8);
    return ch == 3 ? (c ? c : 0x10000u) : ((c & 0x3FFF) ? (c & 0x3FFF) : 0x4000u);
}

/* The cartridge is given an address at the start of a run and counts on from
 * there by itself, whichever way DMA's own address goes; the time each access
 * takes follows DMA's address. */
static u32 dma_rom, dma_edge;

static void dma_tick(u32 n);

/* The time one transfer access takes. In ROM it stops the read-ahead, and
 * counts on from the first address by itself. Returns the address read. */
static u32 dma_access(u32 addr, u32 width, u32 seq) {
    u32 n = 0, at = addr & ~(width / 8 - 1);
    if (addr >= 0x08000000) {
        if (g.pf_head) n = prefetch_stop();
        if (is_rom(addr)) {
            if (!seq || dma_edge) dma_rom = at;
            if (dma_edge) seq = 0;
            at = dma_rom;
            dma_rom += width / 8;
            dma_edge = rom_edge(addr + width / 8);
        }
    }
    dma_tick(n + mem_cycles(addr, width, seq));
    return at;
}

/* Moves one unit; seq if this channel moved the last one too. Returns 1 when
 * the block is finished. */
static u32 dma_unit(u32 ch, u32 seq) {
    GBADma *d = &g.dma[ch];
    u32 cnt = d->cnt, timing = (cnt >> 12) & 3, word = (cnt >> 10) & 1;
    u32 src_ctl = (cnt >> 7) & 3, dst_ctl = (cnt >> 5) & 3, width, at;
    s32 step;
    if ((ch == 1 || ch == 2) && timing == 3) {
        if (!d->running) d->count = 4;
        word = 1;
        dst_ctl = 2;
    }
    width = word ? 32 : 16;
    step = word ? 4 : 2;
    if (!d->running && ch == 3 && (d->dst >> 24) == 0x0D) eeprom_size_from_dma(d->count);
    d->running = 1;
    if (!seq) dma_edge = 1;
    at = dma_access(d->src, width, seq);
    if (d->src >= 0x02000000) d->latch = word ? mem_read32(at) : mem_read16(at) * 0x10001u;
    at = dma_access(d->dst, width, seq);
    if (word) mem_write32(at, d->latch);
    else mem_write16(at, (d->latch >> ((d->dst & 2) * 8)) & 0xFFFF);
    g.open_value = d->latch;
    g.bus_last = 1;
    if (src_ctl == 0) d->src += (u32)step;
    else if (src_ctl == 1) d->src -= (u32)step;
    if (dst_ctl == 0 || dst_ctl == 3) d->dst += (u32)step;
    else if (dst_ctl == 1) d->dst -= (u32)step;
    return --d->count == 0;
}

/* The end of a transfer: its interrupt, and whether it waits for a next
 * time. */
static void dma_finish(u32 ch) {
    GBADma *d = &g.dma[ch];
    u32 cnt = d->cnt, timing = (cnt >> 12) & 3;
    d->pending = d->running = 0;
    if (cnt & 0x4000) irq_raise(IRQ_DMA0 << ch);
    if ((cnt & 0x0200) && timing != 0) {
        /* Repeat: reload the count, and the destination if asked. */
        d->count = dma_unit_count(ch);
        if (((cnt >> 5) & 3) == 3 && !((ch == 1 || ch == 2) && timing == 3))
            d->dst = io32(dma_base(ch) + 4) & (ch == 3 ? 0x0FFFFFFFu : 0x07FFFFFFu);
    } else {
        d->cnt &= 0x7FFF;
        g.io[dma_base(ch) + 11] &= 0x7F;
    }
}

/* DMA takes the bus before the CPU's next access and keeps it until every
 * waiting channel is done; a lower-numbered channel goes first, even in the
 * middle of another's block. One cycle passes each time the bus changes
 * hands. The CPU can go on for the busy cycles it needs no bus for (without
 * end while it sleeps); once it waits, it doesn't notice interrupts until DMA
 * is done. Returns the cycles taken. */
static u32 cpu_busy;                    /* cycles the CPU can go on without the bus */

/* A cycle of a transfer, during which the CPU may finish work that doesn't
 * need the bus. */
static void dma_tick(u32 n) {
    prefetch_run(n);
    if (!cpu_stalled) {
        if (n < cpu_busy) cpu_busy -= n;
        else {
            tick(cpu_busy);
            n -= cpu_busy;
            time_sync();
            cpu_stalled = 1;
            time_plan();
        }
    }
    tick(n);
}

/* Runs the waiting transfers, channel 0 first, and returns the time they
 * took from the CPU, which was busy for `busy` cycles of its own. */
static u32 dma_service(u32 busy) {
    u32 last = 4, from = g.clock + due;
    loop_seen = 1;
    cpu_busy = busy;
    dma_tick(1);
    do {
        while (dma_go) {
            u32 ch = 0, done;
            while (!(dma_go & (1u << ch))) ch++;
            if (!(g.dma[ch].cnt & 0x8000)) {            /* stopped meanwhile */
                g.dma[ch].pending = g.dma[ch].running = 0;
                done = 1;
            } else if ((done = dma_unit(ch, ch == last)) != 0) dma_finish(ch);
            last = done ? 4 : ch;
            if (!done) continue;
            time_sync();
            time_plan();
        }
        dma_tick(1);
        if (dma_go) dma_tick(1);        /* DMA wants it back before the CPU got it */
    } while (dma_go);
    if (cpu_stalled) {
        time_sync();
        cpu_stalled = 0;
        time_plan();
    }
    return g.clock + due - from;
}

/* Starts the channels that wait for this event. */
static void dma_request(u32 ch, u32 wait) {
    if (!g.dma[ch].pending) g.dma[ch].pending = (u8)(wait + 1);
}

/* Starts the channels that wait for this moment: 1 is V-Blank, 2 H-Blank. */
void dma_trigger(u32 timing) {
    u32 ch;
    for (ch = 0; ch < 4; ch++) {
        GBADma *d = &g.dma[ch];
        if ((d->cnt & 0x8000) && ((d->cnt >> 12) & 3) == timing) dma_request(ch, DMA_START);
    }
}

/* A sound FIFO is half empty. */
void dma_fifo_request(u32 fifo) {
    u32 ch;
    u32 target = fifo ? 0x040000A4u : 0x040000A0u;
    for (ch = 1; ch <= 2; ch++) {
        GBADma *d = &g.dma[ch];
        if ((d->cnt & 0x8000) && ((d->cnt >> 12) & 3) == 3 && d->dst == target) {
            dma_request(ch, DMA_START + 1);
            return;
        }
    }
}

/* Turning a channel on copies its addresses and count to the ones it works
 * with. */
static void dma_control_write(u32 ch, u16 v) {
    GBADma *d = &g.dma[ch];
    u32 b = dma_base(ch);
    u16 old = d->cnt;
    d->cnt = v;
    if ((v & 0x8000) && !(old & 0x8000)) {
        d->src = io32(b) & (ch == 0 ? 0x07FFFFFFu : 0x0FFFFFFFu);
        d->dst = io32(b + 4) & (ch == 3 ? 0x0FFFFFFFu : 0x07FFFFFFu);
        d->count = dma_unit_count(ch);
        d->pending = d->running = 0;
        if (((v >> 12) & 3) == 0) dma_request(ch, DMA_START);
    } else if (!(v & 0x8000) && !d->running) d->pending = 0;
}

/* -------------------------------------------------------- save memory */

/* Bytes of the game's own save data, before any clock bytes. EEPROM is
 * always 8 KiB here (see the README). */
u32 save_data_size(void) {
    switch (g.save_type) {
    case SAVE_SRAM: return 0x8000;
    case SAVE_FLASH64: return 0x10000;
    case SAVE_FLASH128: return 0x20000;
    case SAVE_EEPROM: return 0x2000;
    default: return 0;
    }
}

/* Which save chip: Nintendo's library for each leaves its name in the ROM. */
void save_detect(void) {
    static const struct {
        const char *id;
        u32 len, type;
    } ids[] = {
        {"EEPROM_V", 8, SAVE_EEPROM},
        {"SRAM_V", 6, SAVE_SRAM},
        {"SRAM_F_V", 8, SAVE_SRAM},
        {"FLASH_V", 7, SAVE_FLASH64},
        {"FLASH512_V", 10, SAVE_FLASH64},
        {"FLASH1M_V", 9, SAVE_FLASH128},
    };
    u32 pos, k;
    g.save_type = SAVE_NONE;
    for (pos = 0; pos + 12 <= gba_rom_size; pos += 4) {
        for (k = 0; k < sizeof ids / sizeof ids[0]; k++) {
            if (gba_rom[pos] == (u8)ids[k].id[0]
                && memcmp(gba_rom + pos, ids[k].id, ids[k].len) == 0) {
                g.save_type = ids[k].type;
                return;
            }
        }
    }
    if (cart_locked) g.save_type = SAVE_SRAM;       /* these don't say so */
}

/* ---- Vast Fame's cartridges (unlicensed: Digimon Rury, Digimon Sapphire)
 * guard against copying in two ways, described by the authors of mGBA:
 * - Writes to the save memory go nowhere until a five-byte key at $FFF8 opens
 *   its lock and a mode is written to $FFFE; another key closes it. The mode
 *   scrambles the address (bits 0-1) and value (bits 2-3, and bit 7) of each
 *   write. Reads are plain, and the games check what ended up where.
 * - Past the end of the ROM, each 64 KB answers with a sum on its address. */
void cart_detect(void) {
    static const u8 start[16] = {
        0xB4, 0, 0x9F, 0xE5, 0x99, 0x10, 0xA0, 0xE3, 0, 0x10, 0xC0, 0xE5, 0xAC, 0, 0x9F, 0xE5};
    static const u8 flush[4] = { 0x9D, 0x20, 0xFE, 0x09 };
    cart_locked = gba_rom_size >= 0x16C && gba_rom_size < 0x2000000
        && memcmp(gba_rom + 0x15C, start, 16) == 0;
    cart_prints = 0;
    for (u32 at = 0; at + 4 <= gba_rom_size && !cart_prints; at += 4)
        cart_prints = memcmp(gba_rom + at, flush, 4) == 0;
}

static void lock_write(u32 addr, u32 v) {
    /* For each mode, the bit of the address written that gives bits 0, 1, 2
     * ... */
    static const u8 from[3][15] = {
        { 6, 2, 12, 13, 0, 4, 11, 5, 3, 7, 10, 8, 1, 9, 14 },
        { 4, 8, 1, 3, 14, 10, 2, 12, 9, 0, 6, 11, 5, 13, 7 },
        { 10, 11, 5, 9, 7, 6, 8, 1, 13, 14, 4, 2, 12, 3, 0 },
    };
    static const u8 open[5] = { 0x99, 2, 5, 2, 3 }, shut[5] = { 0x99, 3, 0x62, 2, 0x56 };
    u32 turn, i, to = 0;
    addr &= 0xFFFF;
    v &= 0xFF;
    if (addr >= 0xFFF8 && addr <= 0xFFFC) g.lock_seen[addr - 0xFFF8] = (u8)v;
    if (addr == 0xFFFC && memcmp(g.lock_seen, open, 5) == 0) g.lock_open = 1;
    if (addr == 0xFFFC && memcmp(g.lock_seen, shut, 5) == 0) g.lock_open = 0;
    if (addr == 0xFFFE && g.lock_open) { g.lock_mode = (u8)v; g.lock_set = 1; }
    if (!g.lock_set) return;
    if (g.lock_mode & 3) {
        for (i = 0; i < 15; i++) to |= (addr >> from[(g.lock_mode & 3) - 1][i] & 1) << i;
        addr = to;
    }
    turn = (g.lock_mode >> 2 & 3) * 2;              /* the value turns by 0, 2, 4 or 6 bits */
    v = (v >> (8 - turn) | v << turn) & 0xFF;
    g.save[addr & 0x7FFF] = (u8)(g.lock_mode & 0x80 ? v ^ 0xAA : v);
}

/* What the addresses past the end of the ROM answer. */
static u32 lock_answer(u32 addr) {
    static const u16 flip[4] = { 0xAAAA, 0x5555, 0xF0F0, 0x0F0F };
    u32 block = addr >> 16 & 31, low = addr & 0xFFFE, half = addr >> 1 & 0xFFFF;
    u32 mixed = low >> 2 | (addr & 2) << 14 | (addr >> 2 & 0x4000);
    if (block < 2) return half;
    if (block < 4) return low + (block & 1);
    if (block < 6) return 0xFFFF - low - (block & 1);
    if (block < 8) return (low ^ 0xAAAA) + (block & 1);
    if (block < 10) return ((low ^ 0x5555) - (block & 1)) & 0xFFFF;
    if (block < 12) return mixed;
    if (block < 14) return 0xFFFF - mixed;
    if (block < 18) return mixed ^ flip[(block - 14) >> 1];
    if (block < 20) return (block & 1 ? 0x7FFF : 0xFFFF) - (low >> 1);
    if (block < 28) return half ^ flip[(block - 20) >> 1];
    return half ^ (block < 30 ? 0xFF00 : 0x00FF);
}

/* The flash chip, or in ID mode its maker and model. */
static u32 flash_read(u32 addr) {
    addr &= 0xFFFF;
    if (g.flash_mode == 1 && addr < 2) {
        if (g.save_type == SAVE_FLASH128) return addr ? 0x13 : 0x62;   /* Sanyo */
        return addr ? 0x1B : 0x32;                                     /* Panasonic */
    }
    return g.save[g.flash_bank * 0x10000u + addr];
}

/* Commands are three writes: AAh to 5555h, 55h to 2AAAh, the command to
 * 5555h. */
static void flash_write(u32 addr, u32 v) {
    addr &= 0xFFFF;
    v &= 0xFF;
    if (g.flash_mode == 3) {
        g.save[g.flash_bank * 0x10000u + addr] = (u8)v;
        g.flash_mode = 0;
        return;
    }
    if (g.flash_mode == 4 && addr == 0) {
        g.flash_bank = v & 1;
        g.flash_mode = 0;
        return;
    }
    if (g.flash_state == 0) {
        if (addr == 0x5555 && v == 0xAA) g.flash_state = 1;
        else if (v == 0xF0) g.flash_mode = 0;
        return;
    }
    if (g.flash_state == 1) { g.flash_state = (addr == 0x2AAA && v == 0x55) ? 2 : 0; return; }
    g.flash_state = 0;
    if (g.flash_mode == 2) {
        if (addr == 0x5555 && v == 0x10)
            memset(g.save, 0xFF, g.save_type == SAVE_FLASH128 ? 0x20000 : 0x10000);
        else if (v == 0x30)
            memset(g.save + g.flash_bank * 0x10000u + (addr & 0xF000), 0xFF, 0x1000);
        g.flash_mode = 0;
        return;
    }
    if (addr != 0x5555) return;
    switch (v) {
    case 0x90: g.flash_mode = 1; break;
    case 0xF0: g.flash_mode = 0; break;
    case 0x80: g.flash_mode = 2; break;
    case 0xA0: g.flash_mode = 3; break;
    case 0xB0: if (g.save_type == SAVE_FLASH128) g.flash_mode = 4; break;
    default: break;
    }
}

/* EEPROM: a serial chip reached one bit at a time through bit 0 of 16-bit
 * accesses (normally by DMA). States: 0 command, 1 address, 2 data,
 * 3 end bit, 4 reading out. */
static u32 eeprom_width(void) { return g.eeprom_bits ? g.eeprom_bits : 14; }

/* The EEPROM is spoken to one bit at a time: a command, an address, and for
 * a write 64 bits of data. */
static void eeprom_write(u32 bit) {
    bit &= 1;
    switch (g.eeprom_state) {
    case 0:
        g.eeprom_buffer = (g.eeprom_buffer << 1) | bit;
        if (++g.eeprom_count == 2) {
            g.eeprom_state = (g.eeprom_buffer & 3) >= 2 ? 1 : 0;
            g.eeprom_addr = (u32)(g.eeprom_buffer & 1);   /* 1 = read, 0 = write */
            g.eeprom_buffer = 0;
            g.eeprom_count = 0;
        }
        break;
    case 1:
        g.eeprom_buffer = (g.eeprom_buffer << 1) | bit;
        if (++g.eeprom_count == eeprom_width()) {
            u32 reading = g.eeprom_addr;
            g.eeprom_addr = (u32)(g.eeprom_buffer & 0x3FF) | (reading << 31);
            g.eeprom_buffer = 0;
            g.eeprom_count = 0;
            g.eeprom_state = reading ? 3 : 2;
        }
        break;
    case 2:
        g.eeprom_buffer = (g.eeprom_buffer << 1) | bit;
        if (++g.eeprom_count == 64) g.eeprom_state = 3;
        break;
    case 3: {
        u32 block = g.eeprom_addr & 0x3FF, i;
        if (g.eeprom_bits == 6) block &= 0x3F;
        if (g.eeprom_addr >> 31) {
            g.eeprom_state = 4;
            g.eeprom_read_pos = 0;
            g.eeprom_addr = block;
        } else {
            for (i = 0; i < 8; i++) g.save[block * 8 + i] = (u8)(g.eeprom_buffer >> (56 - i * 8));
            g.eeprom_busy = EEPROM_STORE + due;     /* the time due hasn't been counted off yet */
            g.eeprom_state = 0;
        }
        g.eeprom_buffer = 0;
        g.eeprom_count = 0;
        break;
    }
    default:
        break;
    }
}

/* Four bits of nothing, then the block's 64, highest first. Otherwise 1 for
 * ready, or 0 while it stores a block. Games wait for that, and BattleBots
 * counts on it: it holds its music back during a write, and would crash if
 * the first V-Blank came between two of them. */
static u32 eeprom_read(void) {
    if (g.eeprom_state != 4) return g.eeprom_busy <= due;
    {
        u32 pos = g.eeprom_read_pos++, bit = 0;
        if (pos >= 4) {
            u32 n = pos - 4;
            bit = (g.save[g.eeprom_addr * 8 + (n >> 3)] >> (7 - (n & 7))) & 1;
        }
        if (g.eeprom_read_pos >= 68) g.eeprom_state = 0;
        return bit;
    }
}

/* Where the EEPROM answers: the last ROM area, or only its end if the ROM is
 * large. */
static u32 is_eeprom(u32 addr) {
    if (g.save_type != SAVE_EEPROM || (addr >> 24) != 0x0D) return 0;
    return gba_rom_size <= 0x1000000 || addr >= 0x0DFFFF00;
}

static u32 save_read8(u32 addr) {
    if (g.gpio_features & GPIO_TILT) return tilt_read(addr);
    if (g.save_type == SAVE_SRAM) return g.save[addr & 0x7FFF];
    if (g.save_type == SAVE_FLASH64 || g.save_type == SAVE_FLASH128) return flash_read(addr);
    return 0xFF;
}

static void save_write8(u32 addr, u32 v) {
    if (g.gpio_features & GPIO_TILT) { tilt_write(addr, v); return; }
    if (cart_locked) lock_write(addr, v);
    else if (g.save_type == SAVE_SRAM) g.save[addr & 0x7FFF] = (u8)v;
    else if (g.save_type == SAVE_FLASH64 || g.save_type == SAVE_FLASH128) flash_write(addr, v);
}

/* ------------------------------------------------------------------- I/O */

/* Registers that can't be read (scroll and affine values, window sizes,
 * mosaic, brightness, FIFOs, DMA addresses) and addresses with none show what
 * is on the bus. A few with none read as 0, as the DMA counts do. */
static u32 io_unreadable(u32 off) {
    if (off < 0x60) return (off >= 0x10 && off < 0x48) || off == 0x4C || off == 0x4E || off >= 0x54;
    if (off < 0xB0) return off == 0x8C || off == 0x8E || off >= 0xA0;
    if (off < 0xE0) return (off - 0xB0) % 12 < 8;
    if (off < 0x110) return off < 0x100;
    if (off < 0x120 || (off >= 0x12C && off < 0x130)) return 1;
    if (off < 0x160)
        return off == 0x138 || off == 0x13A || (off >= 0x144 && off < 0x150) || off == 0x15C
            || off == 0x15E;
    if (off >= 0x200 && off < 0x20C) return 0;
    return off != 0x300 && off != 0x302;
}
static u32 open_bus(void);

/* The hardware registers as the game reads them. Those that change by
 * themselves are worked out here. */
static u32 io_read16(u32 off) {
    if (off >= 0x400) return (open_bus() >> ((off & 2) * 8)) & 0xFFFF;
    time_sync();
    switch (off) {
    case 0x006: return g.vcount;
    case 0x100: case 0x104: case 0x108: case 0x10C: return g.timer[(off - 0x100) >> 2].counter;
    case 0x130: return ~g.keys & 0x3FF;
    case 0x200: return g.ie;
    case 0x202: return g.if_;
    case 0x204: return g.waitcnt;
    case 0x208: return g.ime;
    default: break;
    }
    if (io_unreadable(off)) return (open_bus() >> ((off & 2) * 8)) & 0xFFFF;
    if (off >= 0x60 && off < 0xB0) return apu_io_read(off);
    if (off >= 0xB0 && off < 0xE0 && (off - 0xB0) % 12 == 8) return 0;
    if (off == 0x302 || off == 0x206 || off == 0x20A) return 0;
    if (off >= 0x120 && off < 0x136) return link_read(off, io16(off));
    return io16(off);
}

/* A write to an affine background's start point acts on the next line drawn. */
static void latch_affine(u32 off) {
    u32 bg = off >= 0x38;
    s32 x = (s32)(io32(bg ? 0x38 : 0x28) << 4) >> 4, y = (s32)(io32(bg ? 0x3C : 0x2C) << 4) >> 4;
    if (off == 0x28 || off == 0x2A || off == 0x38 || off == 0x3A) g.bg_ref_x[bg] = x;
    else g.bg_ref_y[bg] = y;
}

/* Only the registers that do more than hold a value are named. */
static void io_write16_now(u32 off, u32 v) {
    v &= 0xFFFF;
    if (off >= 0x400) return;
    switch (off) {
    case 0x004:
        v = (io16(0x004) & 0x0007) | (v & 0xFFF8);
        break;
    case 0x006: case 0x130:
        return;
    case 0x202:
        g.if_ &= (u16)~v; g.if_next &= (u16)~v;
        return;
    case 0x200: g.ie = (u16)v; break;
    case 0x204: g.waitcnt = (u16)(v & 0x5FFF); wait_table(); break;
    case 0x208: g.ime = (u16)(v & 1); break;
    case 0x300:
        /* POSTFLG and HALTCNT: only code in the BIOS reaches them */
        if (!pc_in_bios() && !bios_running) return;
        g.postflg |= (u8)(v & 1);
        g.io[0x300] = g.postflg;
        g.io[0x301] = (u8)(v >> 8);
        cpu_halt(v & 0x8000);
        return;
    case 0x120: case 0x122: case 0x124: case 0x126: case 0x128: case 0x12A: case 0x134:
        v = link_write(off, v);
        break;
    default: break;
    }
    ppu_before_write(off, v);
    if (off >= 0x60 && off < 0xB0) apu_sync();
    if (off >= 0x100 && off < 0x110) timer_write((off - 0x100) >> 2, off & 2, v);
    g.io[off] = (u8)v;
    g.io[off + 1] = (u8)(v >> 8);
    if (off >= 0x28 && off < 0x40 && (off < 0x30 || off >= 0x38)) latch_affine(off);
    else if (off >= 0x60 && off < 0xB0) apu_io_write(off, v);
    else if (off == 0xBA || off == 0xC6 || off == 0xD2 || off == 0xDE)
        dma_control_write((off - 0xBA) / 12, (u16)v);
    else if (off == 0x132) keypad_check();
}

/* A byte written to a register. Most take it as half of a halfword. */
static void io_write8_now(u32 off, u32 v) {
    v &= 0xFF;
    if (off >= 0x400) return;
    if (off == 0x300 || off == 0x301) {
        if (!pc_in_bios() && !bios_running) return;
        if (off == 0x301) { g.io[0x301] = (u8)v; cpu_halt(v & 0x80); }
        else { g.postflg |= (u8)(v & 1); g.io[0x300] = g.postflg; }
        return;
    }
    if (off == 0x202 || off == 0x203) {
        g.if_ &= (u16)~(v << ((off & 1) * 8));
        g.if_next &= (u16)~(v << ((off & 1) * 8));
        return;
    }
    if (off >= 0xA0 && off < 0xA8) { apu_io_write(off | 0x1000, v); return; }   /* FIFO byte */
    {
        /* Change one byte of the halfword as last written. */
        u32 half = off & ~1u, cur = io16(half);
        if (half >= 0x90 && half < 0xA0) cur = apu_io_read(half);
        if (off & 1) cur = (cur & 0x00FF) | (v << 8);
        else cur = (cur & 0xFF00) | v;
        io_write16_now(half, cur);
    }
}

static void io_write16(u32 off, u32 v) {
    time_sync();
    io_write16_now(off, v);
    time_plan();
}
static void io_write8(u32 off, u32 v) {
    time_sync();
    io_write8_now(off, v);
    time_plan();
}

/* The registers as the BIOS leaves them. */
void io_reset(void) {
    memset(g.io, 0, sizeof g.io);
    g.io[0x000] = 0x80;              /* forced blank until the game sets up the screen */
    g.io[0x020 + 1] = 0x01;          /* BG2PA = 1.0 */
    g.io[0x026 + 1] = 0x01;          /* BG2PD = 1.0 */
    g.io[0x030 + 1] = 0x01;          /* BG3PA */
    g.io[0x036 + 1] = 0x01;          /* BG3PD */
    g.io[0x088 + 1] = 0x02;          /* SOUNDBIAS = 0x200 */
    g.io[0x134 + 1] = 0x80;          /* RCNT */
    link_reset();
    g.ie = g.if_ = g.ime = g.waitcnt = 0;
}

/* -------------------------------------------------------------- the map */

/* The cartridge: ROM, the port near its start, EEPROM, and what is past the
 * end. */
static u32 rom_read16(u32 addr) {
    u32 off = addr & 0x01FFFFFE;
    if (is_eeprom(addr)) return eeprom_read();
    if (off < 0xCA && gpio_readable(addr)) return gpio_read16(addr);
    off = cart_banked ? bank_offset(off) : off & gba_rom_mask;
    if (off < gba_rom_size && off + 1 < gba_rom_size)
        return (u32)gba_rom[off] | (u32)gba_rom[off + 1] << 8;
    if (cart_locked) return lock_answer(addr & 0x1FFFFE);
    /* Nintendo's development cartridges let a program print through the end
     * of the address space. One left in (Diddy Kong Pilot) waits for its
     * buffer to empty, then calls the routine that empties it: ours is
     * always empty, and the routine returns (bx lr). */
    if (cart_prints && off >= 0x1FE20F8 && off < 0x1FE2100) return 0;
    if (cart_prints && off == 0x1FE209C) return 0x4770;
    return (addr >> 1) & 0xFFFF;    /* past the end: the address bus shows through */
}

/* Unmapped reads see what was last on the bus: the value of the last data or
 * DMA access if no opcode was fetched since, else that opcode. The memories
 * with a 32-bit bus put the whole word there, the others a halfword twice.
 * A Thumb opcode fills half of a 32-bit bus; the other half still holds the
 * one before it. */
static u32 open_bus(void) {
    u32 v = g.cpu.pipe[1], old = g.cpu.pipe[0], region = g.cpu.r[15] >> 24;
    if (g.bus_last == 1) return g.open_value;
    if (g.bus_last == 2) {
        u32 a = g.open_value, from = a >> 24;
        g.bus_last = 0;
        if (from == 3 || from == 7) { g.open_value = mem_read32(a & ~3u); g.bus_last = 1; }
        else if (from == 2 || from == 5 || from == 6 || (from >= 8 && from < 0x0D)) {
            g.open_value = mem_read16(a & ~1u) * 0x10001u;
            g.bus_last = 1;
        }
        if (g.bus_last) return g.open_value;
    }
    if (!(g.cpu.cpsr & 0x20)) return v;
    v &= 0xFFFF; old &= 0xFFFF;
    if (region == 3) return g.cpu.r[15] & 2 ? old | v << 16 : v | old << 16;
    if ((region == 0 || region == 7) && (g.cpu.r[15] & 2)) return old | v << 16;
    return v * 0x10001u;
}

static u32 bitmap_mode(void) { return (g.io[0] & 7) >= 3; }

/* Video memory is 96 KiB, and its last 32 repeat to fill 128; in the bitmap
 * modes the first half of that repeat has nothing in it (returns 0). */
static u32 vram_offset(u32 addr, u32 *o) {
    *o = addr & 0x1FFFF;
    if (*o < 0x18000) return 1;
    if (bitmap_mode() && *o < 0x1C000) return 0;
    *o -= 0x8000;
    return 1;
}

/* Word accesses use the word-aligned address; only the save chips (8-bit
 * bus) see the exact byte. */
u32 mem_read32(u32 addr) {
    if ((addr >> 24) < 0x0E) addr &= ~3u;
    switch (addr >> 24) {
    case 0x00:                          /* the BIOS: only its own code can read it */
        if (addr < 0x4000) {
            u32 a = addr & ~3u;
            if (pc_in_bios()) return (u32)gba_bios[a] | (u32)gba_bios[a + 1] << 8 |
                                    (u32)gba_bios[a + 2] << 16 | (u32)gba_bios[a + 3] << 24;
            return g.cpu.last_bios_opcode;
        }
        return open_bus();
    case 0x02: {
        u32 o = addr & 0x3FFFC;
        return (u32)g.ewram[o] | (u32)g.ewram[o + 1] << 8 | (u32)g.ewram[o + 2] << 16
            | (u32)g.ewram[o + 3] << 24;
    }
    case 0x03: {
        u32 o = addr & 0x7FFC;
        return (u32)g.iwram[o] | (u32)g.iwram[o + 1] << 8 | (u32)g.iwram[o + 2] << 16
            | (u32)g.iwram[o + 3] << 24;
    }
    case 0x04: { u32 o = addr & 0x00FFFFFC; return io_read16(o) | io_read16(o + 2) << 16; }
    case 0x05: case 0x06: case 0x07: return mem_read16(addr) | mem_read16(addr + 2) << 16;
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D:
        return rom_read16(addr) | rom_read16(addr + 2) << 16;
    case 0x0E: case 0x0F: return save_read8(addr) * 0x01010101u;
    default: return open_bus();
    }
}

u32 mem_read16(u32 addr) {
    switch (addr >> 24) {
    case 0x00:
        if (addr < 0x4000) {
            u32 a = addr & ~1u;
            if (pc_in_bios()) return (u32)gba_bios[a] | (u32)gba_bios[a + 1] << 8;
            return (g.cpu.last_bios_opcode >> ((addr & 2) * 8)) & 0xFFFF;
        }
        return (open_bus() >> ((addr & 2) * 8)) & 0xFFFF;
    case 0x02: { u32 o = addr & 0x3FFFE; return (u32)g.ewram[o] | (u32)g.ewram[o + 1] << 8; }
    case 0x03: { u32 o = addr & 0x7FFE; return (u32)g.iwram[o] | (u32)g.iwram[o + 1] << 8; }
    case 0x04: return io_read16(addr & 0x00FFFFFE);
    case 0x05: { u32 o = addr & 0x3FE; return (u32)g.palette[o] | (u32)g.palette[o + 1] << 8; }
    case 0x06: {
        u32 o;
        if (!vram_offset(addr & ~1u, &o)) return 0;
        return (u32)g.vram[o] | (u32)g.vram[o + 1] << 8;
    }
    case 0x07: { u32 o = addr & 0x3FE; return (u32)g.oam[o] | (u32)g.oam[o + 1] << 8; }
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: return rom_read16(addr);
    case 0x0E: case 0x0F: return save_read8(addr) * 0x0101u;
    default: return (open_bus() >> ((addr & 2) * 8)) & 0xFFFF;
    }
}

u32 mem_read8(u32 addr) {
    switch (addr >> 24) {
    case 0x02: return g.ewram[addr & 0x3FFFF];
    case 0x03: return g.iwram[addr & 0x7FFF];
    case 0x0E: case 0x0F: return save_read8(addr);
    default: return (mem_read16(addr & ~1u) >> ((addr & 1) * 8)) & 0xFF;
    }
}

void mem_write32(u32 addr, u32 v) {
    if ((addr >> 24) < 0x0E) addr &= ~3u;
    switch (addr >> 24) {
    case 0x02: {
        u32 o = addr & 0x3FFFC;
        g.ewram[o] = (u8)v; g.ewram[o + 1] = (u8)(v >> 8);
        g.ewram[o + 2] = (u8)(v >> 16); g.ewram[o + 3] = (u8)(v >> 24);
        return;
    }
    case 0x03: {
        u32 o = addr & 0x7FFC;
        g.iwram[o] = (u8)v; g.iwram[o + 1] = (u8)(v >> 8);
        g.iwram[o + 2] = (u8)(v >> 16); g.iwram[o + 3] = (u8)(v >> 24);
        return;
    }
    case 0x04: {
        u32 o = addr & 0x00FFFFFC;
        if (o == 0xA0 || o == 0xA4) {   /* FIFO: four samples at once */
            u32 i;
            time_sync();
            for (i = 0; i < 4; i++) apu_io_write((o + i) | 0x1000, (v >> (i * 8)) & 0xFF);
            return;
        }
        io_write16(o, v & 0xFFFF);
        io_write16(o + 2, v >> 16);
        return;
    }
    case 0x05: case 0x06: case 0x07: case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C:
    case 0x0D:
        mem_write16(addr, v & 0xFFFF);
        mem_write16(addr + 2, v >> 16);
        return;
    case 0x0E: case 0x0F: save_write8(addr, (v >> ((addr & 3) * 8)) & 0xFF); return;
    default: return;
    }
}

void mem_write16(u32 addr, u32 v) {
    switch (addr >> 24) {
    case 0x02: {
        u32 o = addr & 0x3FFFE;
        g.ewram[o] = (u8)v;
        g.ewram[o + 1] = (u8)(v >> 8);
        return;
    }
    case 0x03: {
        u32 o = addr & 0x7FFE;
        g.iwram[o] = (u8)v;
        g.iwram[o + 1] = (u8)(v >> 8);
        return;
    }
    case 0x04: {
        u32 o = addr & 0x00FFFFFE;
        if (o >= 0xA0 && o < 0xA8) {
            time_sync();
            apu_io_write(o | 0x1000, v & 0xFF);
            apu_io_write((o + 1) | 0x1000, (v >> 8) & 0xFF);
            return;
        }
        io_write16(o, v);
        return;
    }
    case 0x05: {
        u32 o = addr & 0x3FE;
        g.palette[o] = (u8)v;
        g.palette[o + 1] = (u8)(v >> 8);
        return;
    }
    case 0x06: {
        u32 o;
        if (!vram_offset(addr & ~1u, &o)) return;
        g.vram[o] = (u8)v; g.vram[o + 1] = (u8)(v >> 8);
        return;
    }
    case 0x07: {
        u32 o = addr & 0x3FE;
        g.oam[o] = (u8)v;
        g.oam[o + 1] = (u8)(v >> 8);
        return;
    }
    case 0x08:
        if (cart_banked) bank_write(addr, v);
        else gpio_write16(addr, v);
        return;
    case 0x0D: if (is_eeprom(addr)) eeprom_write(v); return;
    case 0x0E: case 0x0F: save_write8(addr, (v >> ((addr & 1) * 8)) & 0xFF); return;
    default: return;
    }
}

void mem_write8(u32 addr, u32 v) {
    v &= 0xFF;
    switch (addr >> 24) {
    case 0x02: g.ewram[addr & 0x3FFFF] = (u8)v; return;
    case 0x03: g.iwram[addr & 0x7FFF] = (u8)v; return;
    case 0x04: io_write8(addr & 0x00FFFFFF, v); return;
    case 0x05: {
        u32 o = addr & 0x3FE;
        g.palette[o] = g.palette[o + 1] = (u8)v;
        return;
    }
    case 0x06: {
        /* Byte writes reach background VRAM as a doubled halfword; object
         * VRAM ignores them. */
        u32 o;
        if (!vram_offset(addr & ~1u, &o) || o >= (bitmap_mode() ? 0x14000u : 0x10000u)) return;
        g.vram[o] = g.vram[o + 1] = (u8)v;
        return;
    }
    case 0x0E: case 0x0F: save_write8(addr, v); return;
    default: return;   /* OAM and ROM ignore byte writes */
    }
}
