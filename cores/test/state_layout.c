/* Written by tools/write_state_layout.mjs from the saved structs. Don't edit. */
#include "../common/emu_common.h"

static const char mach_now[] =
    "44\n"
    "u4 0 frame\n"
    "s4 4 box_x\n"
    "s4 8 box_y\n"
    "u4 12 rom_sum\n"
    "u4 16 bios_sum\n"
    "u4 20 tone_phase\n"
    "u4 24 noise_phase\n"
    "u4 28 noise_lfsr\n"
    "u4*2 32 input\n"
    "u4 40 prev_input0\n";

const EmuLayout emu_layouts[] = {
    {"MACH", mach_now, mach_now},
    {"", 0, 0},
};
const u32 emu_layout_base_version = 2;
const char emu_layout_renames[] =
    "";
