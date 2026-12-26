/*
 * vb_mem.c — the memory map, and the small devices on it: timer, controller,
 * link port and the setting for the cartridge's speed.
 */
#include "vb.h"

const u8 *vb_rom;
u32 vb_rom_mask;

/* Extra cycles for each 16 bits read or written, by the top of the address.
 * The cartridge's are its own setting; the others are estimates. */
u8 vb_wait[8];

void vb_wait_table(void) {
    u32 i;
    for (i = 0; i < 8; i++) vb_wait[i] = 1;
    vb_wait[0] = 3;
    vb_wait[4] = vb.waits & 2 ? 1 : 2;
    vb_wait[7] = vb.waits & 1 ? 1 : 2;
}

/* ---- Timer ----
 * It counts down on every tick of 20 us, or on every fifth. */

enum { TIM_ON = 1, TIM_CLEAR = 4, TIM_INT = 8, TIM_FAST = 16 };

/* Reaching zero raises the interrupt; staying there doesn't. */
static void timer_set(u16 v) {
    u32 was = vb.tim_count;
    vb.tim_count = v;
    if (v) return;
    vb.tim_zero = 1;
    if (was && vb.tim_ctrl & TIM_INT) vb.tim_irq = 1;
}

static void timer_count(void) {
    timer_set((u16)(vb.tim_count ? vb.tim_count - 1u : vb.tim_reload));
}

void vb_timer_tick(void) {
    vb.tick_at += 400;
    vb.tim_tick = (u8)(vb.tim_tick == 4 ? 0 : vb.tim_tick + 1);
    if (vb.tim_ctrl & TIM_ON && (vb.tim_ctrl & TIM_FAST || !vb.tim_tick)) timer_count();
}

static void timer_reload(u16 v) {
    vb.tim_reload = v;
    vb.tim_tick = 0;
    vb.tick_at = vb.now + 400;
    if (vb.tim_ctrl & TIM_ON) timer_set(v); else vb.tim_count = v;
}

static void timer_control(u32 v) {
    u32 was = vb.tim_ctrl;
    vb.tim_ctrl = (u8)(v & (TIM_ON | TIM_INT | TIM_FAST));
    if (was & TIM_ON && !(was & TIM_FAST) && v & TIM_FAST && vb.tim_tick) timer_count();
    if (!(v & TIM_INT)) vb.tim_irq = 0;
    /* The clearing bit does nothing while the count stands at zero, nor in
     * the write that stops the timer. */
    if (v & TIM_CLEAR && (vb.tim_count ? !(was & TIM_ON) || v & TIM_ON : !(was & TIM_ON))) {
        vb.tim_zero = 0;
        vb.tim_irq = 0;
    }
}

/* ---- Controller ----
 * The console clocks the 16 buttons in by itself, or the game does. */

void vb_pad_done(void) {
    vb.pad_at = VB_NEVER;
    vb.pad_read = vb.pad;
}

static void pad_control(u32 v) {
    if (v & 1) vb.pad_at = VB_NEVER;
    else if (v & 4 && vb.pad_at == VB_NEVER) vb.pad_at = vb.now + 512 * (VB_MS / 1000);
    if (v & 0x20) {
        vb.pad_clocks = 0;
    } else if (v & 0x10 && !(vb.pad_ctrl & 0x10) && vb.pad_clocks < 16) {
        if (++vb.pad_clocks == 16) vb.pad_read = vb.pad;
    }
    vb.pad_ctrl = (u8)(v & 0xB1);
}

/* ---- Link port ----
 * Nothing is ever connected. With the console's own clock a transfer still
 * runs, and receives only ones. */

void vb_link_done(void) {
    vb.link_at = VB_NEVER;
    vb.link_ctrl &= 0xFD;
    vb.link_in = 0xFF;
    if (!(vb.link_ctrl & 0x80)) vb.link_irq |= 1;
    vb.link_signal = (u8)((vb.link_signal & 0xFB)
        | (vb.link_signal >> 3 & vb.link_signal >> 1 & 1) << 2);
    if (!(vb.link_signal & 0x80) && !((vb.link_signal >> 4 ^ vb.link_signal >> 2) & 1))
        vb.link_irq |= 2;
}

static void link_control(u32 v) {
    vb.link_ctrl = (u8)((v & 0x90) | (vb.link_ctrl & 2) | (v & 4 ? 2 : 0));
    if (v & 0x80) vb.link_irq &= 2;
    if (vb.link_ctrl & 0x10) vb.link_at = VB_NEVER;             /* the other side's clock */
    else if (vb.link_ctrl & 2 && vb.link_at == VB_NEVER) vb.link_at = vb.now + 160 * 20;
}

/* ---- The registers, one byte in each four ---- */

static u32 device_read(u32 a) {
    switch (a & 0x3F) {
    case 0x00: return vb.link_ctrl | 0x6D;
    case 0x04: return vb.link_signal | 0x60u | (vb.link_signal >> 1 & 1);
    case 0x08: return vb.link_out;
    case 0x0C: return vb.link_in;
    case 0x10: return vb.pad_read & 0xFF;
    case 0x14: return vb.pad_read >> 8;
    case 0x18: return vb.tim_count & 0xFF;
    case 0x1C: return vb.tim_count >> 8;
    case 0x20: return vb.tim_ctrl | 0xE4u | (u32)vb.tim_zero << 1;
    case 0x24: return vb.waits | 0xFCu;
    case 0x28: return vb.pad_ctrl | 0x4Cu | (vb.pad_at != VB_NEVER ? 2 : 0);
    default: return 0;
    }
}

static void device_write(u32 a, u32 v) {
    v &= 0xFF;
    switch (a & 0x3F) {
    case 0x00: link_control(v); break;
    case 0x04:
        vb.link_signal = (u8)((v & 0x9A) | (vb.link_signal & 4));
        if (v & 0x80) vb.link_irq &= 1;
        break;
    case 0x08: vb.link_out = (u8)v; break;
    case 0x18: timer_reload((u16)((vb.tim_reload & 0xFF00) | v)); break;
    case 0x1C: timer_reload((u16)((vb.tim_reload & 0xFF) | v << 8)); break;
    case 0x20: timer_control(v); break;
    case 0x24: vb.waits = (u8)(v & 3); vb_wait_table(); break;
    case 0x28: pad_control(v); break;
    default: break;
    }
    vb_until = 0;
}

/* ---- The map ----
 * Eight areas of 16 MiB, repeated over the whole address space. */

u32 vb_read16(u32 a) {
    a &= 0x07FFFFFE;
    switch (a >> 24) {
    case 0: return vb_vip_read(a);
    case 2: return device_read(a);
    case 5: return get16(vb.wram + (a & 0xFFFF));
    case 6: return get16(vb.save + (a & (sizeof vb.save - 1)));
    case 7: return get16(vb_rom + (a & vb_rom_mask));
    default: return 0;
    }
}

u32 vb_read8(u32 a) {
    if ((a >> 24 & 7) == 2) return device_read(a);
    return vb_read16(a) >> (a & 1) * 8 & 0xFF;
}

u32 vb_read32(u32 a) { return vb_read16(a) | vb_read16(a + 2) << 16; }

void vb_write16(u32 a, u32 v) {
    a &= 0x07FFFFFE;
    switch (a >> 24) {
    case 0: vb_vip_write(a, v & 0xFFFF); break;
    case 1: vb_vsu_write(a, v); break;
    case 2: device_write(a, v); break;
    case 5: put16(vb.wram + (a & 0xFFFF), v); break;
    case 6:
        put16(vb.save + (a & (sizeof vb.save - 1)), v);
        break;
    default: break;
    }
}

void vb_write8(u32 a, u32 v) {
    a &= 0x07FFFFFF;
    switch (a >> 24) {
    case 0:
        /* The picture chip's registers always take 16 bits. */
        if ((a & 0x7E000) == 0x5E000) vb_vip_write(a & ~1u, a & 1 ? v << 8 & 0xFF00 : v & 0xFFFF);
        else {
            u32 old = vb_vip_read(a & ~1u);
            vb_vip_write(a & ~1u, a & 1 ? (old & 0xFF) | (v << 8 & 0xFF00)
                : (old & 0xFF00) | (v & 0xFF));
        }
        break;
    case 1: vb_vsu_write(a, v); break;
    case 2: device_write(a, v); break;
    case 5: vb.wram[a & 0xFFFF] = (u8)v; break;
    case 6:
        vb.save[a & (sizeof vb.save - 1)] = (u8)v;
        break;
    default: break;
    }
}

void vb_write32(u32 a, u32 v) {
    vb_write16(a, v & 0xFFFF);
    vb_write16(a + 2, v >> 16);
}
