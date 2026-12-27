/*
 * gba_link.c — the link cable to a second Game Boy Advance.
 *
 * The other console is another instance of this core. The player runs the two
 * in turns, a short while each (emu_link_run), and carries the data across
 * (see player/js/link.js and docs/CORE_INTERFACE.md). A transfer is exchanged
 * whole, when it ends.
 *
 * Of the port's modes, multi-player (which nearly every game uses) and the
 * 8- and 32-bit normal ones work. UART, the GameCube's JOY bus and the plain
 * lines do nothing, nor does anything without a cable. What it knows of the
 * hardware comes from GBATEK.
 */
#include "gba.h"

enum { SIOMULTI = 0x120, SIOCNT = 0x128, SIOSEND = 0x12A, RCNT = 0x134 };
enum { MODE_8 = 8, MODE_MULTI = 16, MODE_32 = 32, MODE_NONE = 0 };   /* named by their bits */

/* What a console shows the other between transfers (emu_link_lines). */
enum { LINE_OUT = 1, LINE_MULTI = 2, LINE_BUSY = 4 };

static u32 link_end;            /* 0 no cable; 1 the parent's end, 2 the child's */
static u32 link_until;          /* when this console's turn ends */
static u32 link_base;           /* the cycles of the frames before this one */
static u32 frame_open;          /* a frame has begun and not ended */
static u32 link_busy, link_from, link_to;   /* a transfer: the clocking side has its end too */
static u32 link_due;            /* ours has ended: the data must come across */
static u32 link_out;            /* what we send in it */
static u32 link_seen;           /* the other console's lines */

/* Cycles since the cable went in. It wraps around: only differences count. */
static u32 link_now(void) { return link_base + (frame_open ? g.cycles_run : 0); }

static void put16(u32 off, u32 v) {
    g.io[off] = (u8)v;
    g.io[off + 1] = (u8)(v >> 8);
}

static u32 mode(void) {
    static const u8 modes[4] = { MODE_8, MODE_32, MODE_MULTI, MODE_NONE };
    return io16(RCNT) & 0x8000 ? MODE_NONE : modes[io16(SIOCNT) >> 12 & 3];
}

/* The cycles a transfer takes. In multi-player mode each console sends 16 bits
 * with a start and a stop bit, and then the line stays quiet for a moment, as
 * no third console answers. */
static u32 duration(void) {
    static const u16 bit[4] = { 1748, 437, 291, 146 };      /* 9600 to 115200 a second */
    u32 cnt = io16(SIOCNT), bits = mode();
    if (bits == MODE_MULTI) return (2 * 18 + 5) * bit[cnt & 3];
    return bits * (cnt & 2 ? 8 : 64);
}

/* What this console would send now. */
static u32 outgoing(void) { return mode() == MODE_32 ? io32(SIOMULTI) : io16(SIOSEND); }

/* How long until something about the link happens, for time_plan. */
u32 link_horizon(u32 most) {
    u32 now = link_now();
    s32 left;
    if (!link_end) return most;
    left = (s32)(link_until - now);
    if (link_busy && link_to != link_from && (s32)(link_to - now) < left)
        left = (s32)(link_to - now);
    if (left < 1) return 1;
    return (u32)left < most ? (u32)left : most;
}

/* The registers whose bits show the cable's lines. */
u32 link_read(u32 off, u32 v) {
    u32 child = link_end == 2;
    if (!link_end) return v;
    if (off == SIOCNT && mode() == MODE_MULTI)
        return (v & 0xFF83) | child << 2 | (link_seen & LINE_MULTI) << 2 | child << 4;
    if (off == SIOCNT && mode() != MODE_NONE)
        return (v & ~4u) | (child ? (link_seen & LINE_OUT) << 2 : 0);
    if (off == RCNT && mode() == MODE_MULTI)
        return (v & ~15u) | !link_busy | (link_seen & LINE_MULTI) | child << 2 | 8;
    return v;
}

/* A write to one of the port's registers: returns what is stored. The bits
 * that show the lines are left to link_read. */
u32 link_write(u32 off, u32 v) {
    u32 old = io16(off), was = mode(), clocks;
    if (!link_end) return v;
    if (off == SIOSEND && link_busy && was == MODE_MULTI && link_end == 2
        && link_now() - link_from < duration() / 2)
        link_out = v;                       /* the child's turn to send hasn't come yet */
    if (off != SIOCNT && off != RCNT) return v;
    put16(off, v);
    if (mode() != was) {
        link_busy = 0;
        if (off == RCNT) return v;
        old &= ~0x80u;
        if (mode() == MODE_MULTI && link_end == 2) v &= ~0x80u;
    }
    if (off == RCNT) return v;
    if (mode() == MODE_MULTI) {
        if (link_busy || link_end == 2) v = (v & ~0x80u) | (old & 0x80);
        clocks = link_end == 1;
    } else {
        if (!(v & 0x80)) link_busy = 0;     /* given up */
        clocks = v & 1;
    }
    if (mode() != MODE_NONE && clocks && (v & 0x80) && !link_busy) {
        link_busy = 1;
        link_from = link_now();
        link_to = link_from + duration();
        link_out = outgoing();
        if (mode() == MODE_MULTI) memset(g.io + SIOMULTI, 0xFF, 8);
    }
    return v;
}

/* A transfer ends here. In multi-player mode both consoles then hold what each
 * sent; in the others, what came. There the cable only carries data from the
 * first console to the second: the first's input is wired to ground. */
static void link_take(u32 value) {
    u32 cnt = io16(SIOCNT);
    if (link_end == 1 && mode() != MODE_MULTI) value = 0;
    if (mode() == MODE_MULTI) {
        put16(SIOMULTI, link_end == 1 ? link_out : value);
        put16(SIOMULTI + 2, link_end == 1 ? value : link_out);
    } else if (mode() == MODE_32) {
        put16(SIOMULTI, value & 0xFFFF);
        put16(SIOMULTI + 2, value >> 16);
    } else put16(SIOSEND, value & 0xFF);
    put16(SIOCNT, cnt & ~0x80u);
    link_busy = 0;
    if (cnt & 0x4000) irq_raise(IRQ_SERIAL);
    loop_seen = 1;
    time_plan();
}

/* The power went off and on, so nothing is under way any more. */
void link_reset(void) { link_busy = link_due = 0; }

/* The cable goes in (1 or 2: which end) or out (0), between frames. */
EMU_EXPORT void emu_link_plug(u32 end) {
    if (link_busy) link_take(0xFFFFFFFF);   /* it was pulled out in the middle of a transfer */
    /* What the game began without a cable never got anywhere. */
    if (mode() == MODE_MULTI || (io16(SIOCNT) & 1)) g.io[SIOCNT] &= 0x7F;
    link_end = end;
    link_base = frame_open = link_seen = 0;
    link_reset();
}

EMU_EXPORT u32 emu_link_time(void) { return link_now(); }

/* How far one console may run ahead of the other: at most the length of a
 * transfer, or it could miss one. */
EMU_EXPORT u32 emu_link_slice(void) {
    u32 n = mode() == MODE_NONE ? 1024 : duration();
    return n < 1024 ? n : 1024;
}

/* Runs for about this many cycles, beginning a frame if none is open. Stops
 * early at the frame's end (returns 1) or with a transfer due (2, or 3 for
 * both). */
EMU_EXPORT u32 emu_link_run(u32 cycles) {
    u32 ended = 0;
    if (link_due) return 2;
    link_until = link_now() + cycles;
    if (!frame_open) { frame_open = 1; gba_frame_begin(); }
    else time_plan();
    while (!ended && !link_due) {
        u32 now;
        cpu_step();
        ended = gba_frame_over();
        now = link_now() + time_due();
        if (link_busy && link_to != link_from && (s32)(now - link_to) >= 0) link_due = 1;
        if ((s32)(now - link_until) >= 0) break;
    }
    time_sync();
    if (ended) {
        gba_frame_end();
        link_base += g.cycles_run;
        frame_open = 0;
    }
    return ended | link_due << 1;
}

EMU_EXPORT u32 emu_link_sent(void) { return link_out; }
EMU_EXPORT u32 emu_link_bits(void) { return mode(); }

/* The other console's transfer, of this many bits, ends with this data.
 * Returns ours. A console in another mode, or not ready, takes no part: in
 * normal mode its line shows the level the game left it at. */
EMU_EXPORT u32 emu_link_answer(u32 bits, u32 value) {
    u32 cnt = io16(SIOCNT);
    if (mode() != bits || (bits != MODE_MULTI && (cnt & 1))) return 0xFFFFFFFF;
    if (bits == MODE_MULTI) {
        if (!link_busy) link_out = outgoing();
    } else {
        if (!(cnt & 0x80)) return cnt & 8 ? 0xFFFFFFFF : 0;
        link_out = outgoing();
    }
    link_take(value);
    return link_out;
}

/* Our transfer ends with the other's data. */
EMU_EXPORT void emu_link_finish(u32 value) {
    if (!link_due) return;
    link_due = 0;
    if (link_busy) link_take(value);
}

/* What the other console can see of this one between transfers. */
EMU_EXPORT u32 emu_link_lines(void) {
    u32 m = mode(), lines = 0;
    if (m == MODE_MULTI) lines = LINE_OUT | LINE_MULTI;
    else if (m == MODE_NONE || (io16(SIOCNT) & 8)) lines = LINE_OUT;
    if (link_busy && link_end == 1 && m == MODE_MULTI) lines |= LINE_BUSY;
    return lines;
}

/* The other's lines have changed. A child is busy from the moment the parent
 * begins. */
EMU_EXPORT void emu_link_see(u32 lines) {
    u32 begins = lines & ~link_seen & LINE_BUSY;
    link_seen = lines;
    loop_seen = 1;
    if (!begins || link_end != 2 || mode() != MODE_MULTI) return;
    link_busy = 1;
    link_from = link_to = link_now();       /* the same: the parent says when it ends */
    link_out = outgoing();
    memset(g.io + SIOMULTI, 0xFF, 8);
    put16(SIOCNT, io16(SIOCNT) | 0x80);
}
