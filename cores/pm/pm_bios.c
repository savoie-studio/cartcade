/*
 * pm_bios.c — stands in for the console's BIOS when there is no BIOS file:
 * games start at once, as the real one leaves the machine for them, and the
 * calls they make are done here.
 *
 * Original code, from pokemon-mini.net's list of calls and from what changes
 * in the machine when games use them.
 */
#include "pm.h"

/* What the calls below are named on that page. */
enum {
    CALL_SUSPEND = 0x21, CALL_SHUT_DOWN = 0x24,
    CALL_SET_CONTRAST = 0x26, CALL_CHANGE_CONTRAST = 0x27, CALL_USE_CONTRAST = 0x28,
    CALL_GET_CONTRAST = 0x29, CALL_TRY_CONTRAST = 0x2A,
    CALL_SCREEN_ON = 0x2B, CALL_SCREEN_START = 0x2C, CALL_SCREEN_OFF = 0x2D,
    CALL_IS_CARTRIDGE_IN = 0x3D, CALL_SET_RATE = 0x3F, CALL_GET_RATE = 0x40,
    CALL_IS_MANY_GAMES = 0x41, CALL_FLASH_LIGHT = 0x4C
};

/* The machine as a game finds it. */
void pm_boot(void) {
    pm.cpu.r[BA] = 0xFFFF;
    pm.cpu.sp = 0x2000;
    pm.cpu.sc = 0x80;
    pm.cpu.pc = 0x2102;
    pm.system[0] = 0x7F;                /* the usual contrast, and both buses on */
    pm.system[1] = 0x20;
    pm.system[2] |= 0xDC;
    pm.battery = 8;
    pm.priority[1] = 0x30;
    pm.priority[2] = 2;
    pm.enabled[1] = 2;
    pm.io_out = 0x32;
    pm.io_data = 0x20;
    pm.rate = 7;
    pm.other[4] = 0xFF;
    pm.other[6] = pm.other[7] = 1;
    pm_write(0x2008, 1);                /* the clock runs, and the save says so */
    pm.lcd.on = 1;
    pm.lcd.contrast = 0x1F;
}

/* The contrast that stays is kept in the first register too. */
static void keep_contrast(u32 value) {
    pm.system[0] = (u8)((pm.system[0] & 3) | (value & 0x3F) << 2);
    pm.lcd.contrast = value & 0x3F;
}

static void set_zero(u32 on) { pm.cpu.sc = (u8)((pm.cpu.sc & ~SC_Z) | (on ? SC_Z : 0)); }

void pm_bios_call(u32 number) {
    u8 *a = (u8 *)&pm.cpu.r[BA];
    u32 kept = pm.system[0] >> 2, time = 150;
    switch (number) {
    case CALL_SUSPEND: pm.asleep = PM_SUSPENDED; pm.lcd.on = 0; break;
    case CALL_SHUT_DOWN: pm.asleep = PM_OFF; pm.lcd.on = 0; break;
    case CALL_SET_CONTRAST: keep_contrast(*a); time = 500; break;
    case CALL_CHANGE_CONTRAST:
        if (pm.cpu.sc & SC_Z ? kept == 0 : kept == 0x3F) { *a = 0xFF; break; }
        keep_contrast(pm.cpu.sc & SC_Z ? kept - 1 : kept + 1);
        *a = 0;
        time = 500;
        break;
    case CALL_USE_CONTRAST: pm.lcd.contrast = (u8)kept; time = 200; break;
    case CALL_GET_CONTRAST: *a = (u8)kept; break;
    case CALL_TRY_CONTRAST: pm.lcd.contrast = *a & 0x3F; time = 200; break;
    case CALL_SCREEN_ON: pm.lcd.on = 1; break;
    case CALL_SCREEN_START:
        pm_lcd_reset();
        pm.lcd.on = 1;
        pm.lcd.contrast = (u8)kept;
        break;
    case CALL_SCREEN_OFF: pm.lcd.on = 0; break;
    case CALL_IS_CARTRIDGE_IN: set_zero(0); break;
    case CALL_SET_RATE: pm_write(0x2081, (pm.rate & 1u) | (*a & 7u) << 1); break;
    case CALL_GET_RATE: *a = pm.rate >> 1 & 7; break;
    case CALL_IS_MANY_GAMES: set_zero(1); break;
    case CALL_FLASH_LIGHT:              /* nothing is there to see it */
        time = (pm.cpu.r[BA] >> 8) * 16u + 40;
        break;
    default: emu_note("BIOS call", number); break;
    }
    pm.now += (s32)time;
    if (pm.asleep) pm_until = pm.now;
}
