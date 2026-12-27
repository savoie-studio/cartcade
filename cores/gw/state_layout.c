/* Written by tools/write_state_layout.mjs from the saved structs. Don't edit. */
#include "../common/emu_common.h"

static const char gw_now[] =
    "2008\n"
    "u2 0 pc\n"
    "u2*2 2 stack\n"
    "u1 6 acc\n"
    "u1 7 carry\n"
    "u1 8 bl\n"
    "u1 9 bm\n"
    "u1 10 op\n"
    "u1 11 high_ram\n"
    "u1 12 skip\n"
    "u1 13 halted\n"
    "u1 14 wait\n"
    "u1 15 clock_div\n"
    "u2 16 divider\n"
    "u1 18 second\n"
    "u1 19 r\n"
    "u1 20 w\n"
    "u1 21 s\n"
    "u1 22 l\n"
    "u1 23 x\n"
    "u1 24 y\n"
    "u1 25 bp\n"
    "u1 26 bleeder\n"
    "u1*9 27 out\n"
    "u1*9 36 out_next\n"
    "u1 45 mx\n"
    "u1 46 cb\n"
    "u1 47 in_sub\n"
    "u1 48 melody_on\n"
    "u1 49 melody_end\n"
    "u1 50 melody_at\n"
    "u1 51 melody_step\n"
    "u1 52 melody_phase\n"
    "u1 53 melody_count\n"
    "u1*128 54 ram\n"
    "u2*256 182 level\n"
    "u1 694 sound_level\n"
    "u4 696 sound.at\n"
    "u4 700 sound.step\n"
    "u4 704 sound.place\n"
    "u4 708 sound.started\n"
    "f4*2 712 sound.sum\n"
    "f4*2 720 sound.base\n"
    "f4*320 728 sound.past\n";

const EmuLayout emu_layouts[] = {
    {"GW  ", gw_now, gw_now},
    {"", 0, 0},
};
const u32 emu_layout_base_version = 1;
const char emu_layout_renames[] =
    "";
