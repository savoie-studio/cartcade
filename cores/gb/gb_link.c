/*
 * gb_link.c — the link cable to a second Game Boy.
 *
 * The other console is another instance of this core. The player runs the two
 * in turns, a short while each (emu_link_run), and carries the bytes across
 * (see player/js/link.js and docs/CORE_INTERFACE.md). A transfer is exchanged
 * whole, when its last bit is due.
 *
 * What it knows of the hardware comes from Pan Docs ("Serial Data Transfer").
 * That doesn't say what a console that isn't listening answers, or one that
 * sends by its own clock: 0 and $FF are what SameBoy gives.
 */
#include "gb.h"

u32 link_on;                    /* a cable is in, with a console at the other end */
static u32 link_until;          /* when this console's turn ends */
static u32 link_base;           /* the dots of the frames before this one */
static u32 frame_open;          /* a frame has begun and not ended */
static u32 link_due;            /* our transfer's last bit is due: the byte must come across */
static u8 link_out;             /* the byte our transfer sends */

/* Dots since the cable went in. It wraps around: only differences count. */
static u32 link_now(void) { return link_base + (frame_open ? g.frame_dots : 0); }

/* How long until this console's turn ends, for count_quiet in gb_bus.c. */
u32 link_dots_left(void) {
    s32 left = (s32)(link_until - link_now());
    return left > 0 ? (u32)left : 0;
}

/* The game began a transfer with its own clock. */
void link_begin(void) { link_out = g.sb; link_due = 0; }

/* The last bit is due. Returns 0 if no cable is in. */
u32 link_wait(void) {
    link_due = link_on;
    return link_on;
}
u32 link_waiting(void) { return link_due; }

/* A transfer ends here with this byte. */
static void link_take(u8 value) {
    time_settle();
    g.sb = value;
    g.sc &= 0x7F;
    g.serial_bits = 0;
    g.iflag |= INT_SERIAL;
}

/* The power went off and on, so nothing is under way any more. */
void link_reset(void) { link_due = 0; }

/* The cable goes in (1 or 2: which end) or out (0), between frames. */
EMU_EXPORT void emu_link_plug(u32 end) {
    if (link_due) link_take(0xFF);          /* it was pulled out in the middle of a byte */
    link_on = end != 0;
    link_due = 0;
    link_base = 0;
    frame_open = 0;
}

EMU_EXPORT u32 emu_link_time(void) { return link_now(); }

/* How far one console may run ahead of the other: at most the length of a
 * byte, or it could miss one. */
EMU_EXPORT u32 emu_link_slice(void) { return g.cgb && (g.sc & 2) ? 64 : 512; }

/* Runs for about this many dots, beginning a frame if none is open. Stops
 * early at the frame's end (returns 1) or with a transfer due (2, or 3 for
 * both). */
EMU_EXPORT u32 emu_link_run(u32 dots) {
    u32 ended = 0;
    if (link_due) return 2;
    link_until = link_now() + dots;
    if (!frame_open) { gb_frame_begin(); frame_open = 1; }
    time_settle();                          /* the turn's end is new to count_quiet */
    while (!ended && !link_due) {
        cpu_step();
        ended = gb_frame_over();
        if ((s32)(link_until - link_now() - time_owed()) <= 0) break;
    }
    time_settle();
    if (ended) {
        gb_frame_end();
        link_base += g.frame_dots;
        frame_open = 0;
    }
    return ended | link_due << 1;
}

/* The byte our finished transfer sends. */
EMU_EXPORT u32 emu_link_sent(void) { return link_out; }
EMU_EXPORT u32 emu_link_bits(void) { return 8; }

/* The other console's transfer ends with this byte. Returns ours: a console
 * that isn't listening holds the line low, and one that is sending by its own
 * clock takes no part. */
EMU_EXPORT u32 emu_link_answer(u32 bits, u32 value) {
    u8 ours = g.sb;
    (void)bits;
    if ((g.sc & 0x81) == 0x81) return 0xFF;
    if (!(g.sc & 0x80)) return 0;
    link_take((u8)value);
    return ours;
}

/* Our transfer ends with the other's byte. */
EMU_EXPORT void emu_link_finish(u32 value) {
    if (!link_due) return;
    link_due = 0;
    link_take((u8)value);
}

/* The Game Boy's cable has no lines that a game can see between bytes. */
EMU_EXPORT u32 emu_link_lines(void) { return 0; }
EMU_EXPORT void emu_link_see(u32 lines) { (void)lines; }
