/*
 * pm_mem.c — the memory map, the registers at 0x2000, the interrupts, and
 * the port with the save memory and the motor.
 */
#include "pm.h"

u32 pm_irq_level;

/* --------------------------------------------------------- interrupts */

/* Numbers 3 to 0x1F (docs: "IRQ $03"): which of the four registers has each
 * one's bits, which bit, and its group. */
static u32 irq_register(u32 n) {
    return n < 0x0B ? 0 : n < 0x0F || n == 0x13 || n == 0x14 ? 1 : n < 0x15 || n > 0x1C ? 3 : 2;
}
static u32 irq_bit(u32 n) {
    switch (irq_register(n)) {
    case 0: return 0x0A - n;
    case 1: return n < 0x0F ? 0x10 - n : 0x14 - n;
    case 2: return 0x1C - n;
    default: return n < 0x13 ? 0x16 - n : 0x1F - n;
    }
}
static u32 irq_priority(u32 n) {
    static const u8 *const p = pm.priority;
    if (n < 0x0B) return p[0] >> ((0x0A - n) / 2 * 2) & 3;
    if (n < 0x0F) return p[1] >> 6;
    if (n < 0x13) return p[2] & 3;
    return n < 0x15 ? p[1] >> 4 & 3 : n < 0x1D ? p[1] >> 2 & 3 : p[1] & 3;
}

/* Whether an interrupt that comes now would do something. */
static u32 irq_wanted(u32 n) {
    return irq_priority(n) && pm.enabled[irq_register(n)] >> irq_bit(n) & 1;
}

void pm_irq_update(void) {
    u32 n, level = 0;
    if (pm.active[0] & pm.enabled[0] || pm.active[1] & pm.enabled[1]
        || pm.active[2] & pm.enabled[2] || pm.active[3] & pm.enabled[3])
        for (n = 3; n < 0x20; n++)
            if (pm.active[irq_register(n)] >> irq_bit(n) & 1 && irq_wanted(n)
                && irq_priority(n) > level)
                level = irq_priority(n);
    pm_irq_level = level;
}

u32 pm_irq_waiting(void) {
    u32 n;
    for (n = 3; n < 0x1F; n++)
        if (pm.active[irq_register(n)] >> irq_bit(n) & 1 && irq_wanted(n)
            && irq_priority(n) == pm_irq_level) break;
    return n;
}

void pm_raise(u32 number) {
    pm.active[irq_register(number)] |= (u8)(1u << irq_bit(number));
    pm_irq_update();
}

/* ------------------------------------------------- the serial EEPROM */

/* A 24LC64 on two lines. The console changes the data line while the clock
 * is high only to start or stop; otherwise each clock carries one bit, and
 * each ninth one the receiver's "got it" (low). */
enum { SERIAL_IDLE, SERIAL_CONTROL, SERIAL_HIGH, SERIAL_LOW, SERIAL_WRITE, SERIAL_READ };

/* A byte from the console is complete. Returns whether the chip takes it. */
static u32 serial_byte(PmSerial *s) {
    switch (s->stage) {
    case SERIAL_CONTROL:
        if ((s->shift & 0xF0) != 0xA0) { s->stage = SERIAL_IDLE; return 0; }
        s->stage = s->shift & 1 ? SERIAL_READ : SERIAL_HIGH;
        return 1;
    case SERIAL_HIGH:
        s->at = (u16)((s->shift << 8 | (s->at & 0xFF)) & (PM_EEPROM - 1));
        s->stage = SERIAL_LOW;
        return 1;
    case SERIAL_LOW:
        s->at = (u16)((s->at & 0xFF00) | s->shift);
        s->stage = SERIAL_WRITE;
        return 1;
    case SERIAL_WRITE:                  /* stays within a page of 32 bytes */
        pm.save[s->at] = s->shift;
        s->at = (u16)((s->at & ~31u) | ((s->at + 1u) & 31u));
        return 1;
    default:
        return 0;
    }
}

static void serial_rise(PmSerial *s) {
    if (s->stage == SERIAL_IDLE) return;
    if (s->bits < 8) {
        if (s->stage != SERIAL_READ) s->shift = (u8)(s->shift << 1 | s->data);
    } else if (s->stage == SERIAL_READ && s->data && s->answer) {
        s->stage = SERIAL_IDLE;         /* the console has had enough */
    }
    s->bits++;
}

static void serial_fall(PmSerial *s) {
    if (s->stage == SERIAL_IDLE) { s->answer = 1; return; }
    if (s->bits == 8 && s->stage != SERIAL_READ) {
        s->answer = !serial_byte(s);
        /* the byte to read comes after this answer */
        s->shift = 0;
        return;
    }
    if (s->bits >= 9) {
        s->bits = 0;
        if (s->stage == SERIAL_READ) {
            s->shift = pm.save[s->at];
            s->at = (u16)((s->at + 1) & (PM_EEPROM - 1));
        }
    }
    s->answer = s->stage == SERIAL_READ && s->bits < 8 ? s->shift >> (7 - s->bits) & 1 : 1;
}

static void serial_lines(u32 clock, u32 data) {
    PmSerial *s = &pm.serial;
    if (s->clock && clock && s->data != data) {
        s->data = (u8)data;
        s->bits = 0;
        s->answer = 1;
        s->stage = data ? SERIAL_IDLE : SERIAL_CONTROL;
        /* the clock's fall after a start isn't the end of a bit */
        return;
    }
    s->data = (u8)data;
    if (clock == s->clock) return;
    s->clock = (u8)clock;
    if (clock) serial_rise(s);
    else serial_fall(s);
}

/* ----------------------------------------------------------- the port */

enum { IO_DATA_LINE = 4, IO_CLOCK_LINE = 8, IO_MOTOR = 0x10 };

/* Pins that nothing drives are pulled up. */
static void port_changed(void) {
    u32 lines = pm.io_data | ~(u32)pm.io_out;
    u32 motor = pm.io_data & pm.io_out & IO_MOTOR;
    serial_lines(lines & IO_CLOCK_LINE ? 1 : 0, lines & IO_DATA_LINE ? 1 : 0);
    if (motor && pm.motor_since == PM_NEVER) pm.motor_since = pm.now;
    if (!motor && pm.motor_since != PM_NEVER) {
        pm_motor_time += pm.now - pm.motor_since;
        pm.motor_since = PM_NEVER;
    }
}

/* The infrared receiver sees no light. */
static u8 port_read(void) {
    u32 in = 0xC0 | IO_CLOCK_LINE | (pm.serial.answer && pm.serial.data ? IO_DATA_LINE : 0);
    return (u8)((pm.io_data & pm.io_out) | (in & ~(u32)pm.io_out));
}

/* ---------------------------------------------------------- the clock */

/* The seconds are kept with the save, as the console's battery keeps them:
 * three bytes, whether they run (1) and are right (2), and a mark. */
u32 pm_seconds(void) {
    const u8 *p = pm.save + PM_EEPROM;
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16;
}
void pm_set_seconds(u32 value) {
    u8 *p = pm.save + PM_EEPROM;
    p[0] = (u8)value;
    p[1] = (u8)(value >> 8);
    p[2] = (u8)(value >> 16);
}
static void clock_flags(void) {
    u8 *p = pm.save + PM_EEPROM;
    p[3] = (u8)(pm.seconds_on | (pm.system[2] & 2));
    memcpy(p + 4, "PMRT", 4);
}

/* ------------------------------------------------------ the registers */

/* The timers' registers start at 0x30, 0x38 and 0x48. */
static PmTimer *timer_at(u32 r) {
    return r >= 0x48 ? &pm.timer[2] : &pm.timer[r >> 3 & 1];
}

static u8 byte_of(u32 value, u32 r) { return (u8)(r & 1 ? value >> 8 : value); }
static void set_byte(u16 *word, u32 r, u32 value) {
    *word = (u16)(r & 1 ? (*word & 0xFF) | value << 8 : (*word & 0xFF00) | value);
}

static u8 timer_read(u32 r) {
    PmTimer *t = timer_at(r);
    switch (r & 7) {
    case 0: case 1: return t->control[r & 1];
    case 2: case 3: return byte_of(t->preset, r);
    case 4: case 5: return byte_of(t->pivot, r);
    default: pm_time_sync(); return byte_of(t->count, r);
    }
}
static void timer_write(u32 r, u32 value) {
    PmTimer *t = timer_at(r);
    pm_time_sync();
    switch (r & 7) {
    case 0: case 1: pm_timer_control((u32)(t - pm.timer), r & 1, value); break;
    case 2: case 3: set_byte(&t->preset, r, value); break;
    case 4: case 5: set_byte(&t->pivot, r, value); break;
    default: break;
    }
}

static u8 register_read(u32 r) {
    if ((r >= 0x30 && r < 0x40) || (r >= 0x48 && r < 0x50)) return timer_read(r);
    switch (r) {
    case 0x00: case 0x01: case 0x02: return pm.system[r];
    case 0x08: return pm.seconds_on;
    case 0x09: case 0x0A: case 0x0B:
        pm_time_sync();
        return pm.save[PM_EEPROM + r - 9];
    case 0x10: return pm.battery;       /* bit 5 would say that it is low */
    case 0x18: case 0x1A: case 0x1C: return pm.timer[(r - 0x18) / 2].scale;
    case 0x19: case 0x1B: case 0x1D: return pm.timer[(r - 0x19) / 2].source;
    case 0x20: case 0x21: case 0x22: return pm.priority[r - 0x20];
    case 0x23: case 0x24: case 0x25: case 0x26: return pm.enabled[r - 0x23];
    case 0x27: case 0x28: case 0x29: case 0x2A:
        pm_time_sync();
        return pm.active[r - 0x27];
    case 0x40: return pm.clock256_on;
    case 0x41: pm_time_sync(); return pm.clock256;
    case 0x44: case 0x45: case 0x46: case 0x47: return pm.other[r - 0x44];
    case 0x50: case 0x51: return pm.other[r - 0x4C];
    case 0x52: return (u8)~pm.keys;
    case 0x53: return 0;                /* a cartridge is in */
    case 0x54: case 0x55: return pm.other[r - 0x4E];
    case 0x60: return pm.io_out;
    case 0x61: return port_read();
    case 0x62: return pm.other[8];
    case 0x70: return pm.mute;
    case 0x71: return pm.volume;
    case 0x80: return pm.mode;
    case 0x81: return pm.rate;
    case 0x82: case 0x83: case 0x84: return (u8)(pm.map_at >> (r - 0x82) * 8);
    case 0x85: return pm.map_y;
    case 0x86: return pm.map_x;
    case 0x87: case 0x88: case 0x89: return (u8)(pm.sprites_at >> (r - 0x87) * 8);
    case 0x8A: return (u8)(1 + pm.now / PM_TICK);
    case 0xFE: case 0xFF: return pm_lcd_read();
    default: break;
    }
    if ((r > 0x8A && r < 0x90) || (r >= 0xF0 && r < 0xF8)) return 0;
    return pm.bus;
}

/* Puts a byte into a 24-bit base address. */
static void set_base(u32 *base, u32 which, u32 value, u32 mask) {
    *base = ((*base & ~(0xFFu << which * 8)) | value << which * 8) & mask;
}

static void register_write(u32 r, u32 value) {
    u8 v = (u8)value;
    if ((r >= 0x30 && r < 0x40) || (r >= 0x48 && r < 0x50)) {
        timer_write(r, value);
        return;
    }
    switch (r) {
    case 0x00: case 0x01: case 0x02: pm.system[r] = v; clock_flags(); break;
    case 0x08:
        pm_time_sync();
        pm.seconds_on = v & 1;
        if (v & 2) { pm_set_seconds(0); pm.wait_second = PM_CLOCK; }
        clock_flags();
        break;
    case 0x10: pm.battery = v & 0x1F; break;
    case 0x18: case 0x1A: case 0x1C: pm_time_sync(); pm_timer_scale((r - 0x18) / 2, value); break;
    case 0x19: pm_time_sync(); pm.timer[0].source = v & 0x33; break;
    case 0x1B: case 0x1D: pm_time_sync(); pm.timer[(r - 0x19) / 2].source = v & 3; break;
    case 0x20: case 0x21: case 0x22: pm.priority[r - 0x20] = v; pm_irq_update(); break;
    case 0x23: case 0x24: case 0x25: case 0x26: pm.enabled[r - 0x23] = v; pm_irq_update(); break;
    case 0x27: case 0x28: case 0x29: case 0x2A:
        pm_time_sync();
        pm.active[r - 0x27] &= (u8)~v;
        pm_irq_update();
        break;
    case 0x40:
        pm_time_sync();
        pm.clock256_on = v & 1;
        if (v & 2) { pm.clock256 = 0; pm.wait256 = PM_CLOCK / 256; }
        break;
    case 0x44: case 0x45: case 0x46: case 0x47: pm.other[r - 0x44] = v; break;
    case 0x50: case 0x51: pm.other[r - 0x4C] = v; break;
    case 0x54: case 0x55: pm.other[r - 0x4E] = v; break;
    case 0x60: pm.io_out = v; port_changed(); break;
    case 0x61: pm.io_data = v; port_changed(); break;
    case 0x62: pm.other[8] = v; break;
    case 0x70: pm_time_sync(); pm.mute = v & 7; break;
    case 0x71: pm_time_sync(); pm.volume = v & 7; break;
    case 0x80: pm.mode = v & 0x3F; pm_scroll(); break;
    case 0x81: pm.rate = (u8)((pm.rate & 0xF0) | (v & 0x0F)); break;
    case 0x82: case 0x83: case 0x84: set_base(&pm.map_at, r - 0x82, value, 0x1FFFF8); break;
    case 0x85: pm.map_y = v & 0x7F; pm_scroll(); break;
    case 0x86: pm.map_x = v & 0x7F; pm_scroll(); break;
    case 0x87: case 0x88: case 0x89: set_base(&pm.sprites_at, r - 0x87, value, 0x1FFFC0); break;
    case 0xFE: pm_lcd_command(value); break;
    case 0xFF: pm_lcd_write(value); break;
    default: break;
    }
    pm_until = pm.now;                  /* what comes next may have changed */
}

/* --------------------------------------------------------- the memory */

u8 pm_peek(u32 address) {
    if (address < 0x1000) return pm_bios[address];
    if (address < 0x2000) return pm.ram[address & 0xFFF];
    if (address < 0x2100) return 0;
    return pm_rom[address & pm_rom_mask];
}

/* Cartridges have 21 address lines: their first 0x2100 bytes can only be
 * seen higher up. */
u8 pm_read(u32 address) {
    if (address < 0x2100 && address >= 0x2000) return pm.bus = register_read(address & 0xFF);
    return pm.bus = pm_peek(address);
}

void pm_write(u32 address, u32 value) {
    if (address >= 0x1000 && address < 0x2000) pm.ram[address & 0xFFF] = (u8)value;
    else if (address >= 0x2000 && address < 0x2100) register_write(address & 0xFF, value);
}
