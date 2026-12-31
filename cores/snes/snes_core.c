/*
 * snes_core.c — the Super Nintendo core for Cartcade.
 *
 * Original code. Reads the cartridge header to find the memory map, the
 * battery RAM size and the region, then runs the console a frame at a time.
 * Of the extra chips some cartridges carry, the Super FX (snes_fx.c), the
 * SA-1 (snes_sa1.c), the DSP-1 (snes_dsp1.c), the DSP-1 to DSP-4 with the
 * user's firmware (snes_necdsp.c), the Cx4 (snes_cx4.c), the S-DD1
 * (snes_sdd1.c), the SPC7110 (snes_spc7110.c), the clocks (snes_rtc.c) and
 * the ST018 with the user's firmware (snes_st018.c) are supported; games
 * with the others are refused, by name.
 */
#include "snes.h"
#include "../common/emu_core.h"

/* raise only when a value's meaning changes (docs/CORE_INTERFACE.md) */
#define SNES_STATE_VERSION 6
#define SNES_STATE_VERSION_OLDEST 6

SNES g;

/* All machine state is in `g`, and a save state is a copy of it. Every other
 * changeable variable in cores/snes is listed here with the reason it isn't
 * machine state (read by tests/snes_state_coverage.py):
 *   rom_buf rom_data rom_len rom_hash cart_map_mode cart_sram cart_battery
 *   cart_pal cart_fx cart_sa1 cart_dsp cart_cx4 cart_obc1 dsp_chip dsp_select
 *   cx4_rom cx4_rom_size cx4_rom_p2 cx4_user cx4_user_on bios_buf bios_label
 *   fw_prog fw_data fw_have prog drom nec_on nec_select nec_chip nec_lle
 *   page_kind page_off page_at chips rom rom_size sram_mask fx_rom fx_rom_size
 *   fx_rom_mask fx_ram_mask fx_on sa1_rom sa1_rom_size sa1_rom_mask bw_mask
 *   sa1_on normal_speed wanted
 *                          the game file, and the memory map and facts
 *                          derived from it at load; checked on state load
 *   kind at sp_rom sp_size arm_rom arm_have arm_on clock_on_board arm_on_board
 *   cart_spc cart_arm snes_clock_held
 *                          likewise, for the clocks, SPC7110 and ST018;
 *                          snes_clock_held is a host setting (fast forward)
 *   ev_pos ev_kind
 *                          the next timing event, recomputed from g
 *   loaded state_buf state_new state_max wram_scratch pending_input info
 *                          adapter bookkeeping, buffers, input the host
 *                          sets before every frame, and the frame rate
 *                          set from the region at load
 *   snes_framebuffer snes_frame_height snes_interlaced pieces snes_audio
 *   snes_audio_frames
 *                          output, rewritten every frame
 *   snes_channel_volume channel_names overclock oc_pct oc_frac oc_hold scope_on
 *   scope_buttons scope_x scope_y gun_line gun_dot tap_on tap_keys mouse_port
 *   mouse_buttons
 *                          host audio, speed and accessory settings, aim and
 *                          pads (set before every frame), fixed names, and
 *                          overclock remainders, cleared as a frame starts
 *   wrap0 cp on_sa1
 *                          scratch within one CPU instruction: which CPU
 *                          (main or SA-1) runs it
 *   bg_line obj_line win_mask rank drawn wide main sub spread spread_ready
 *   gauss gauss_ready
 *                          scratch buffers within one line, and tables
 *                          computed once
 *   msg need part
 *                          the text of the last refusal; fixed names
 *   in_hdma
 *                          set and cleared around one HDMA byte
 *   cpu_cycle
 *                          length of the CPU cycle being run, set before each use
 *   debug_regs debug_info debug_trace debug_smp_trace
 *                          test-tool output only
 * SNES_STATE_EXCLUDED:
 *   kind at sp_rom sp_size arm_rom arm_have arm_on clock_on_board arm_on_board
 *   snes_clock_held cart_spc cart_arm rom_buf rom_data rom_len rom_hash cart_map_mode cpu_cycle
 *   latch_board sd_rom sd_size fw_wide nec_hz wide pc_mask rp_mask dp_mask
 *   cart_sdd1 in_hdma cart_sram cart_battery cart_pal cart_fx cart_sa1 cart_dsp
 *   cart_cx4 cart_obc1 dsp_chip dsp_select cx4_rom cx4_rom_size cx4_rom_p2
 *   cx4_user cx4_user_on bios_buf bios_label fw_prog fw_data fw_have prog drom
 *   nec_on nec_select nec_chip nec_lle page_kind page_off page_at chips rom
 *   rom_size sram_mask fx_rom fx_rom_size fx_rom_mask fx_ram_mask fx_on sa1_rom
 *   sa1_rom_size sa1_rom_mask bw_mask sa1_on cp on_sa1 ev_pos ev_kind loaded
 *   state_buf state_new state_max wram_scratch pending_input info
 *   snes_framebuffer snes_frame_height snes_interlaced pieces snes_audio
 *   snes_audio_frames snes_channel_volume channel_names overclock oc_pct
 *   tap_on tap_keys mouse_port mouse_buttons wanted
 *   oc_frac oc_hold scope_on scope_buttons scope_x scope_y gun_line gun_dot
 *   normal_speed wrap0 bg_line obj_line win_mask rank need part drawn wide main
 *   sub spread spread_ready gauss gauss_ready msg debug_regs debug_info debug_trace
 *   debug_smp_trace
 */

static EmuInfo info = {
    EMU_API_VERSION, sizeof(EmuInfo),
    "snes", "Super Nintendo", "1.0.0", "sfc,smc",
    SNES_W, SNES_H * 2,                                 /* twice the lines when interlaced */
    SNES_MASTER_NTSC, SNES_LINE * SNES_LINES_NTSC,     /* 60.10 frames per second */
    4, 7,                                               /* 512-wide output of an 8:7 picture */
    SNES_AUDIO_RATE,
    EMU_BTN_UP | EMU_BTN_DOWN | EMU_BTN_LEFT | EMU_BTN_RIGHT | EMU_BTN_A | EMU_BTN_B |
        EMU_BTN_X | EMU_BTN_Y | EMU_BTN_L | EMU_BTN_R | EMU_BTN_START | EMU_BTN_SELECT,
    5,                             /* 3 to 5 only with a multitap */
    EMU_BIOS_OPTIONAL,             /* the Cx4's data ROM, used by Mega Man X2 and X3 */
};

/* The game file, what its header says about the cartridge, and buffers. */
static u8 *rom_buf;
static const u8 *rom_data;
static u32 rom_len;
static u32 loaded;
static u32 rom_hash[2];
static u32 overclock = 100, normal_speed, wanted;
static u32 cart_map_mode, cart_sram, cart_battery, cart_pal;
static u32 cart_fx, cart_sa1, cart_dsp, cart_cx4, cart_obc1, dsp_chip, cart_sdd1, cart_spc,
    cart_arm;
static u32 pending_input[5];
static u8 *state_buf;
static SNES *state_new;          /* a state being loaded, until it is checked */
static u32 state_max;
static u8 *wram_scratch;

EMU_EXPORT const EmuInfo *emu_info(void) { return &info; }

/* The optional "BIOS" files are chip firmware, offered one after another
 * (the host may call emu_bios_buffer and emu_load_bios once per file):
 * - the Cx4 chip's 3 KiB data ROM. Mega Man X2 and X3 add up its bytes at
 *   boot and expect 054336h, so that sum, with the table's first two
 *   entries, tells a good file. Big-endian dumps are turned round. Without
 *   one, the computed table in snes_cx4_table.h is used.
 * - the DSP-1, DSP-1B, DSP-2, DSP-3 or DSP-4 firmware (8 KiB, or its 6 KiB
 *   program and 2 KiB data halves), recognized by checksum in
 *   snes_necdsp.c. DSP-2, 3 and 4 games need theirs; DSP-1 games run the
 *   chip's own program when one is offered, and computed commands without.
 * - the ST010 or ST011 firmware (52 KiB), which their games need.
 * - the ST018 firmware (160 KiB, or its 128 KiB program and 32 KiB data
 *   halves), which its game needs.
 * A rejected file leaves the core as if it had not been offered. */
#define CX4_DATA_SIZE 3072
#define BIOS_MAX ARM_FIRMWARE_BYTES
static u8 *bios_buf;
static const char *bios_label;

EMU_EXPORT u8 *emu_bios_buffer(u32 size) {
    if (size != CX4_DATA_SIZE && size != NEC_PROG_BYTES && size != NEC_DATA_BYTES &&
        size != NEC_PROG_BYTES + NEC_DATA_BYTES && size != NEC_WIDE_BYTES &&
        size != ARM_FIRMWARE_BYTES && size != 0x20000 && size != 0x8000) {
        emu_fail(EMU_ERR_BIOS,
            "This isn't a chip file this core knows: the Cx4 data ROM is 3 KiB, "
            "and DSP firmware is 8 KiB (or 6 KiB and 2 KiB halves), ST010 and ST011 firmware is 52 "
            "KiB, "
            "and ST018 firmware is 160 KiB (or 128 KiB and 32 KiB halves).");
        return 0;
    }
    if (!bios_buf) bios_buf = (u8 *)emu_alloc(BIOS_MAX);
    if (!bios_buf) emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    return bios_buf;
}

/* What the last accepted file was, for the host to show. */
EMU_EXPORT const char *emu_bios_label(void) { return bios_label ? bios_label : ""; }

/* Takes the file in the buffer, if it is one of those above. */
EMU_EXPORT s32 emu_load_bios(u32 size) {
    u32 i, sum = 0;
    u8 t;
    if (loaded) return emu_fail(EMU_ERR_BIOS, "Load chip files before the game.");
    if (!bios_buf || size > BIOS_MAX) return emu_fail(EMU_ERR_BIOS, "No chip file was offered.");
    if (size != CX4_DATA_SIZE) {
        const char *name = size == NEC_WIDE_BYTES || size < 0x8000
            ? nec_add_firmware(bios_buf, size)
            : arm_add_firmware(bios_buf, size);
        if (!name)
            return emu_fail(EMU_ERR_BIOS,
                "This file isn't DSP-1, DSP-1B, DSP-2, DSP-3, DSP-4, ST010, ST011 "
                "or ST018 firmware this core knows: its checksum doesn't match.");
        bios_label = name;
        return EMU_OK;
    }
    for (i = 0; i < CX4_DATA_SIZE; i++) sum += bios_buf[i];
    /* big-endian: entry 1 reads 80 00 00 */
    if (bios_buf[3] == 0x80 && bios_buf[5] == 0x00)
        for (i = 0; i < CX4_DATA_SIZE; i += 3) {
            t = bios_buf[i];
            bios_buf[i] = bios_buf[i + 2];
            bios_buf[i + 2] = t;
        }
    if (sum != 0x054336 || bios_buf[0] != 0xFF || bios_buf[1] != 0xFF || bios_buf[2] != 0xFF ||
        bios_buf[3] != 0x00 || bios_buf[4] != 0x00 || bios_buf[5] != 0x80)
        return emu_fail(
            EMU_ERR_BIOS, "This file isn't the Cx4 data ROM: its checksum doesn't match.");
    cx4_set_table(bios_buf);
    bios_label = "Cx4 data ROM";
    return EMU_OK;
}

EMU_EXPORT u8 *emu_rom_buffer(u32 size) {
    if (loaded) { emu_fail(EMU_ERR_ROM, "A game is already loaded."); return 0; }
    if (size < 0x8000 || size > SNES_ROM_MAX + 512) {
        emu_fail(EMU_ERR_ROM, "The file is too small or too large to be a Super Nintendo game.");
        return 0;
    }
    rom_buf = (u8 *)emu_alloc(size);
    if (!rom_buf) emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    return rom_buf;
}

/* ---- the cartridge header ---- */

/* Where the header is on LoROM, HiROM and ExHiROM cartridges. */
static const u32 header_base[3] = { 0x7FC0, 0xFFC0, 0x40FFC0 };

/* How much the header at a candidate address looks real. */
static s32 header_score(u32 mode) {
    u32 b = header_base[mode], map, reset, cksum, comp, i, op, off;
    s32 s = 0;
    if (b + 0x40 > rom_len) return -100;
    map = rom_data[b + 0x15];
    cksum = rom_data[b + 0x1E] | rom_data[b + 0x1F] << 8;
    comp = rom_data[b + 0x1C] | rom_data[b + 0x1D] << 8;
    reset = rom_data[b + 0x3C] | rom_data[b + 0x3D] << 8;
    if ((cksum ^ comp) == 0xFFFF) s += 4;
    if ((map & 0xE0) == 0x20 && (map & 0x0F) == (mode == 0 ? 0u : mode == 1 ? 1u : 5u)) s += 3;
    if (map == 0x23 && mode == 0) s += 3;                   /* SA-1: a LoROM-like map */
    if (reset < 0x8000) return s - 8;
    s += 2;
    off = mode == 0 ? (reset & 0x7FFF) : mode == 1 ? reset : 0x400000 + reset;
    if (off < rom_len) {
        op = rom_data[off];
        if (op == 0x78 || op == 0x18 || op == 0x38 || op == 0x9C || op == 0x4C || op == 0x5C ||
            op == 0xC2 || op == 0xE2 || op == 0xAD || op == 0xAE || op == 0xA9 || op == 0x20 ||
            op == 0x22 || op == 0xA2 || op == 0xEA) s += 2;
        else if (op == 0x00 || op == 0xFF || op == 0xDB) s -= 4;
    }
    for (i = 0; i < 21; i++) {
        u8 c = rom_data[b + i];
        if (c < 0x20 || c > 0x7E) { s -= 1; break; }
    }
    return s;
}

/* Whether the header's title starts with this name. */
static u32 title_is(u32 b, const char *name) {
    u32 i;
    for (i = 0; name[i]; i++)
        if (rom_data[b + i] != (u8)name[i]) return 0;
    return 1;
}

/* The extra chip's name, from the upper half of the header's type byte. */
static const char *chip_name(u32 type) {
    switch (type >> 4) {
    case 0x0: return "a DSP";
    case 0x1: return "Super FX";
    case 0x2: return "OBC1";
    case 0x3: return "SA-1";
    case 0x5: return "S-RTC clock";
    case 0xE: return "Super Game Boy or Satellaview";
    default: return "an unknown one";
    }
}

/* Everything as when the console is switched on. */
#define OVERCLOCK_WAIT 600              /* frames, see emu_set_overclock */
static void power_on(void) {
    u32 i;
    memset(&g, 0, sizeof g);
    g.master = cart_pal ? SNES_MASTER_PAL : SNES_MASTER_NTSC;
    g.lines = cart_pal ? SNES_LINES_PAL : SNES_LINES_NTSC;
    g.wrio = 0xFF;
    g.mdr = 0;
    /* The DMA registers start as all ones. Super Soccer switches on channels
     * it never set up (it reads $420C, which can't be read), and as zeros
     * they would write to the screen's brightness. */
    for (i = 0; i < 8; i++) {
        Dma *d = &g.dma[i];
        d->dmap = d->bbad = d->a1b = d->dasb = d->ntrl = d->unused = 0xFF;
        d->a1t = d->das = d->a2a = 0xFFFF;
    }
    g.oc_wait = OVERCLOCK_WAIT;
    ppu_reset();
    apu_reset();
    timing_reset();
    sa1_reset();
    sdd1_reset();
    spc_reset();
    arm_power();
    cpu_reset();
}

/* Loads the game in the buffer: finds its header, works out the board (memory
 * map, RAM, battery, chips, region) and switches the console on. */
EMU_EXPORT s32 emu_load_rom(u32 size) {
    u32 i, best = 0, b, type, sram_kb, no_header, st01x = 0, clock;
    s32 best_score = -1000;
    u64 h = 1469598103934665603ull;
    if (loaded) return emu_fail(EMU_ERR_ROM, "A game is already loaded.");
    if (!rom_buf)
        return emu_fail(EMU_ERR_ROM, "The file is too small to be a Super Nintendo game.");
    /* Copier dumps start with a 512-byte header of their own. */
    rom_data = rom_buf;
    rom_len = size;
    if ((size & 0x3FF) == 0x200) { rom_data += 0x200; rom_len -= 0x200; }
    if (rom_len < 0x8000 || rom_len > SNES_ROM_MAX)
        return emu_fail(
            EMU_ERR_ROM, "The file is too small or too large to be a Super Nintendo game.");
    for (i = 0; i < 3; i++) {
        s32 sc = header_score(i);
        if (sc > best_score) { best_score = sc; best = i; }
    }
    /* SPC7110 boards have a map mode of their own ($3A) with HiROM's header,
     * whatever a large file has at ExHiROM's. */
    cart_spc = rom_len >= 0x200000 && rom_data[0xFFD5] == 0x3A &&
               (rom_data[0xFFD6] == 0xF5 || rom_data[0xFFD6] == 0xF9);
    if (cart_spc) { best = 1; best_score = 0; }
    if (best_score < 0)
        return emu_fail(EMU_ERR_ROM,
            "This doesn't look like a Super Nintendo game (no cartridge header found).");
    b = header_base[best];
    type = rom_data[b + 0x16];
    /* Some unlicensed games have code or text where the header belongs: only
     * the reset vector is right. They are plain cartridges, whatever the
     * type byte happens to be. */
    no_header = (rom_data[b + 0x15] & 0xE0) != 0x20 &&
                ((rom_data[b + 0x1C] | rom_data[b + 0x1D] << 8) ^
                 (rom_data[b + 0x1E] | rom_data[b + 0x1F] << 8)) != 0xFFFF;
    if (no_header) {
        type = 0;
        /* Some are dumps of the console's whole address space: each 32 KiB
         * twice, and all of it twice again. Fold them to the real ROM. */
        if (best == 0 && !(rom_len & 0xFFFF)) {
            u32 doubled = 1;
            for (i = 0; i < rom_len && doubled; i += 0x10000)
                doubled = !memcmp(rom_data + i, rom_data + i + 0x8000, 0x8000);
            if (doubled) {
                for (i = 0; i < rom_len; i += 0x10000)
                    memmove(rom_buf + (rom_data - rom_buf) + i / 2, rom_data + i, 0x8000);
                rom_len /= 2;
                while (rom_len > 0x10000 && !memcmp(rom_data, rom_data + rom_len / 2, rom_len / 2))
                    rom_len /= 2;
            }
        }
    }
    cart_sdd1 = (type >> 4) == 4 && (type & 0x0F) >= 3 && best == 0;
    /* Types 0-2 are ROM, RAM and battery only; from 3 up a chip is present.
     * The Super FX (types $13-$1A, in a LoROM-like map) is supported. */
    cart_fx = (type >> 4) == 1 && (type & 0x0F) >= 3 && best == 0;
    cart_sa1 = (type >> 4) == 3 && (type & 0x0F) >= 3 && best == 0;
    /* The DSP types ($03-$05) on LoROM or HiROM boards. DSP-2, 3 and 4
     * carts give the same type as the DSP-1; they are told apart by name
     * (Pilotwings has the first DSP-1, the other DSP-1 games the DSP-1B).
     * SD Gundam GX's name is in half-width katakana. */
    dsp_chip = NEC_CHIPS;
    /* the ST011's game is smaller */
    st01x = type == 0xF6 && best == 0 ? (rom_data[b + 0x17] >= 10 ? 5 : 6) : 0;
    if (st01x || ((type >> 4) == 0 && (type & 0x0F) >= 3 && (type & 0x0F) <= 5 && best < 2)) {
        u32 want = st01x ? st01x
            : title_is(b, "DUNGEON MASTER")                                           ? 2
            : title_is(b, "SD\xB6\xDE\xDD\xC0\xDE\xD1GX")                               ? 3
            : title_is(b, "TOP GEAR 3000") || title_is(b, "THE PLANETS CHAMP TG3000") ? 4
            : title_is(b, "PILOTWINGS")                                               ? 0
            : 1;
        if (want <= 1) {
            cart_dsp = 1;
            dsp_chip = nec_has(want) ? want : nec_has(want ^ 1) ? want ^ 1 : NEC_CHIPS;
        } else if (nec_has(want)) {
            cart_dsp = 1;
            dsp_chip = want;
        } else {
            static char need[120];
            const char *pre = "This game needs the ",
                       *post = " firmware file. Add it in the BIOS panel.";
            u32 n = 0, k;
            const char *nm = nec_chip_name(want);
            for (k = 0; pre[k]; k++) need[n++] = pre[k];
            for (k = 0; nm[k]; k++) need[n++] = nm[k];
            for (k = 0; post[k]; k++) need[n++] = post[k];
            need[n] = 0;
            return emu_fail(EMU_ERR_ROM, need);
        }
    } else cart_dsp = 0;
    /* Cx4: a custom-chip type ($F3) whose extended header names chip $10. */
    cart_cx4 = (type >> 4) == 0xF && (type & 0x0F) >= 3 && best == 0 &&
               rom_data[b + 0x1A] == 0x33 && rom_data[b - 1] == 0x10;
    /* OBC1: type $25 (ROM, RAM, battery and chip 2) on a LoROM board. */
    cart_obc1 = type == 0x25 && best == 0;
    /* ST018: the same custom-chip type as the SPC7110's, with chip $02
     * named. */
    cart_arm = type == 0xF5 && best == 0 && rom_data[b + 0x1A] == 0x33 && rom_data[b - 1] == 2;
    if (cart_arm && !arm_ready())
        return emu_fail(
            EMU_ERR_ROM, "This game needs the ST018 firmware file. Add it in the BIOS panel.");
    clock = type == 0x55 && best ? RTC_SHARP : cart_spc && type == 0xF9 ? RTC_EPSON : RTC_NONE;
    if ((type & 0x0F) >= 3 && !cart_spc && !cart_arm && !clock && !cart_fx && !cart_sa1 && !cart_dsp
        && !cart_cx4 && !cart_obc1 && !cart_sdd1) {
        static char msg[160];
        const char *name = chip_name(type);
        const char *pre = "This game uses an extra chip in its cartridge (";
        const char *post = "), which this core doesn't support yet.";
        u32 n = 0, k;
        for (k = 0; pre[k]; k++) msg[n++] = pre[k];
        for (k = 0; name[k]; k++) msg[n++] = name[k];
        for (k = 0; post[k]; k++) msg[n++] = post[k];
        msg[n] = 0;
        return emu_fail(EMU_ERR_ROM, msg);
    }
    sram_kb = no_header ? 3 : rom_data[b + 0x18];
    cart_sram = sram_kb && sram_kb <= 7 ? 1024u << sram_kb : 0;
    cart_battery = cart_sram
        && ((type & 0x0F) == 2 || ((cart_dsp || cart_sdd1) && (type & 0x0F) == 5) || no_header);
    if (st01x) { cart_sram = NEC_WIDE_RAM; cart_battery = 1; }
    if (cart_spc || cart_arm || clock) {
        if (!cart_sram || cart_spc) cart_sram = 0x2000;
        cart_battery = 1;
    }
    cart_map_mode = best;
    if (cart_fx) {
        /* The GSU's RAM: its size is in the extended header ($xxBD) when
         * there is one; the first boards (Star Fox) have 32 KiB. The battery
         * keeps all of it. */
        u32 ext = rom_data[b + 0x1A] == 0x33 ? rom_data[b - 0x03] : 0;
        cart_sram = ext && ext <= 7 ? 1024u << ext
            : rom_data[b + 0x16] == 0x13 ? 0x8000u
            : 0x10000u;
        cart_battery = (type & 0x0F) == 5 || (type & 0x0F) == 0xA;
        cart_map_mode = 3;
    }
    if (cart_sa1) {
        /* BW-RAM: the header's RAM size; type $35 has a battery. */
        if (!cart_sram) cart_sram = 0x2000;
        cart_battery = (type & 0x0F) == 5;
        cart_map_mode = 4;
    }
    fx_setup(cart_fx ? rom_data : 0, rom_len, cart_fx ? cart_sram : 0);
    sa1_setup(cart_sa1 ? rom_data : 0, rom_len, cart_sa1 ? cart_sram : 0);
    {
        u32 c = no_header ? 1 : rom_data[b + 0x19];
        cart_pal = (c >= 0x02 && c <= 0x0C) || c == 0x11;
    }
    info.fps_num = cart_pal ? SNES_MASTER_PAL : SNES_MASTER_NTSC;
    info.fps_den = SNES_LINE * (cart_pal ? SNES_LINES_PAL : SNES_LINES_NTSC);
    for (i = 0; i < size; i++) h = (h ^ rom_buf[i]) * 1099511628211ull;
    rom_hash[0] = (u32)h;
    rom_hash[1] = (u32)(h >> 32);
    rtc_setup(clock, cart_sram);
    arm_setup(cart_arm);
    cart_map(rom_data, rom_len, cart_map_mode, cart_sram);
    spc_setup(cart_spc ? rom_data : 0, rom_len);
    if (cart_spc) cart_map_spc7110(rom_len > 0x600000);
    cx4_setup(cart_cx4 ? rom_data : 0, cart_cx4 ? rom_len : 0);
    if (cart_cx4) cart_map_cx4();
    if (cart_obc1) cart_map_obc1();
    sdd1_setup(cart_sdd1 ? rom_data : 0, rom_len);
    if (cart_sdd1) cart_map_sdd1();
    if (no_header && best == 0) cart_map_latch();
    if (cart_dsp)
        cart_map_dsp(st01x ? 4
        : cart_map_mode == 1 ? 1
        : rom_len > 0x100000 ? 3
        : 2,
            cart_sram != 0, dsp_chip);
    if (st01x) cart_map_st01x();
    state_max = emu_state_size_for((u32)sizeof(SNES) + (u32)sizeof rom_hash + 8, 4)
        + emu_layout_room();
    state_buf = (u8 *)emu_alloc(state_max);
    state_new = (SNES *)emu_alloc(sizeof(SNES));
    wram_scratch = (u8 *)emu_alloc(sizeof g.wram + sizeof g.sram);
    if (!state_buf || !state_new || !wram_scratch)
        return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    power_on();
    wanted = title_is(b, "MARIOPAINT") ? EMU_DEV_MOUSE
        : title_is(b, "SUPER SCOPE 6") || title_is(b, "YOSHI'S SAFARI")
            || title_is(b, "BATTLE CLASH") || title_is(b, "METAL COMBAT")
            || title_is(b, "BAZOOKA BLITZKRIEG") || title_is(b, "X ZONE") ? EMU_DEV_GUN
        : EMU_DEV_PAD;
    normal_speed = title_is(b, "Aero the Acro-Bat  ") || title_is(b, "CHESTER CHEETAH WILD,")
        || title_is(b, "INTERNATIONAL.CRICKET");
    loaded = 1;
    return EMU_OK;
}

/* Power keeps only the battery RAM; the reset button also keeps work RAM,
 * as the console does. */
EMU_EXPORT void emu_reset(u32 hard) {
    if (!loaded) return;
    memcpy(wram_scratch, g.wram, sizeof g.wram);
    memcpy(wram_scratch + sizeof g.wram, g.sram, sizeof g.sram);
    power_on();
    if (!hard) memcpy(g.wram, wram_scratch, sizeof g.wram);
    memcpy(g.sram, wram_scratch + sizeof g.wram, sizeof g.sram);
}

EMU_EXPORT void emu_set_input(u32 port, u32 buttons) {
    if (port < 5) pending_input[port] = buttons;
}

/* Virtual pad -> the SNES pad's 16 bits, as the console reads them. */
static u32 snes_buttons(u32 b) {
    u32 out = 0;
    if ((b & (EMU_BTN_UP | EMU_BTN_DOWN)) == (EMU_BTN_UP | EMU_BTN_DOWN))
        b &= ~(EMU_BTN_UP | EMU_BTN_DOWN);
    if ((b & (EMU_BTN_LEFT | EMU_BTN_RIGHT)) == (EMU_BTN_LEFT | EMU_BTN_RIGHT))
        b &= ~(EMU_BTN_LEFT | EMU_BTN_RIGHT);
    if (b & EMU_BTN_B) out |= 0x8000;
    if (b & EMU_BTN_Y) out |= 0x4000;
    if (b & EMU_BTN_SELECT) out |= 0x2000;
    if (b & EMU_BTN_START) out |= 0x1000;
    if (b & EMU_BTN_UP) out |= 0x0800;
    if (b & EMU_BTN_DOWN) out |= 0x0400;
    if (b & EMU_BTN_LEFT) out |= 0x0200;
    if (b & EMU_BTN_RIGHT) out |= 0x0100;
    if (b & EMU_BTN_A) out |= 0x0080;
    if (b & EMU_BTN_X) out |= 0x0040;
    if (b & EMU_BTN_L) out |= 0x0020;
    if (b & EMU_BTN_R) out |= 0x0010;
    return out;
}

/* A Super Scope in port 2 instead of a pad (a host setting, like a cable;
 * not in save states). emu_set_pointer gives where it points, in output
 * pixels (x < 0 or off the picture: pointing away), and its buttons:
 * 1 Fire, 2 Cursor, 4 the Turbo switch (on), 8 Pause. It sends 8 bits, Fire
 * first, then reads as 1s (as bsnes): Fire (0 when pointing away), Cursor,
 * Turbo, Pause, 0, 0, Offscreen, 0 (noise). */
static u32 scope_on, scope_buttons;
static s32 scope_x = -1, scope_y = -1;

/* What is in a port instead of a pad, by the numbers of emu_common.h: a mouse
 * in either, a Super Scope or a multitap in the second. For a mouse
 * emu_set_pointer gives how far it moved since the last frame (picture dots,
 * right and down) and its buttons: 1 left, 2 right. */
EMU_EXPORT void emu_set_device(u32 port, u32 kind) {
    if (port > 1) return;
    if (kind == EMU_DEV_MOUSE) {
        if (mouse_port != port + 1) scope_x = scope_y = 0;
        mouse_port = port + 1;
    } else if (mouse_port == port + 1) mouse_port = 0;
    if (port == 0) return;
    scope_on = kind == EMU_DEV_GUN;
    tap_on = kind == EMU_DEV_MORE_PADS;
}
/* What the loaded game needs to be played at all: a mouse, a Super Scope, or
 * just pads. */
EMU_EXPORT u32 emu_wanted_device(void) { return wanted; }

EMU_EXPORT void emu_set_pointer(s32 x, s32 y, u32 buttons) {
    scope_x = x; scope_y = y; scope_buttons = buttons;
}

/* The Super Scope's 8 bits, in a pad's place; also where the beam will meet
 * it. */
static u32 scope_word(void) {
    s32 x = scope_x / 2, y = scope_y >> snes_interlaced;
    u32 off = x < 0 || y < 0 || x >= 256 || y >= (s32)snes_frame_height, b = scope_buttons;
    gun_line = off ? 0 : (u32)y + 1;
    gun_dot = off ? 0 : (u32)x + 24;
    return (b & 1 && !off ? 0x8000u : 0) | (b & 2 ? 0x4000u : 0) | (b & 4 ? 0x2000u : 0) |
           (b & 8 ? 0x1000u : 0) | (off ? 0x0200u : 0) | 0xFFu;
}

/* A movement the game hasn't read yet; it never adds up without end. */
static s16 moved(s32 d) { return (s16)(d < -127 ? -127 : d > 127 ? 127 : d); }

/* A frame ends when V-Blank starts (or after two frames' time, if it
 * never does). */
EMU_EXPORT void emu_run_frame(void) {
    u32 limit, i;
    if (!loaded) return;
    g.keys[0] = snes_buttons(pending_input[0]);
    gun_line = 0;
    g.keys[1] = scope_on ? scope_word() : snes_buttons(pending_input[1]);
    for (i = 0; i < 3; i++) tap_keys[i] = snes_buttons(pending_input[i + 2]);
    if (mouse_port) {
        g.mouse_x = moved(g.mouse_x + scope_x);
        g.mouse_y = moved(g.mouse_y + scope_y);
        mouse_buttons = scope_buttons;
        scope_x = scope_y = 0;
    }
    bus_after_load();                   /* the gun's event may have moved */
    oc_pct = g.oc_wait || normal_speed ? 100 : overclock;
    if (g.oc_wait) g.oc_wait--;
    oc_restart();
    snes_audio_frames = 0;
    g.frame_done = 0;
    g.cycles_run = 0;
    limit = 2 * SNES_LINE * g.lines;
    while (!g.frame_done && g.cycles_run < limit) cpu_step();
    apu_catch_up();
}

/* Overclock, a host setting like the channel volumes (not machine state):
 * the CPU's speed in percent, 100 to 400 (snes_mem.c). The picture, sound
 * chip, timers and cartridge chips keep their speed, so busy scenes slow
 * down less. Games that time themselves by the CPU can behave
 * differently.
 *
 * It starts 10 seconds after power-on or a reset. Many games send the sound
 * chip its program, wait a set number of loops for it to get ready, and then
 * ask for more; run faster they ask too early, and wait for the answer for
 * ever (Zombies Ate My Neighbors, B.O.B., Tuff E Nuff and others). Three do
 * something like it later too, and always run at normal speed: Aero the
 * Acro-Bat, Chester Cheetah: Wild Wild Quest and Super International
 * Cricket. */
EMU_EXPORT void emu_set_overclock(u32 percent) {
    overclock = percent < 100 ? 100 : percent > 400 ? 400 : percent;
}

EMU_EXPORT u8  *emu_video_buffer(void) { return (u8 *)snes_framebuffer; }
EMU_EXPORT u32  emu_video_width(void) { return SNES_W; }
EMU_EXPORT u32  emu_video_height(void) { return snes_frame_height << snes_interlaced; }
/* 1 while the picture has two lines where it usually has one. */
EMU_EXPORT u32  emu_video_interlaced(void) { return snes_interlaced; }
EMU_EXPORT u32  emu_video_pitch(void) { return SNES_W * 4; }
EMU_EXPORT s16 *emu_audio_buffer(void) { return snes_audio; }
EMU_EXPORT u32  emu_audio_frames(void) { return snes_audio_frames; }

/* The sound channels, whose volumes the host can set (256 is normal). */
static const char *const channel_names[8] = {
    "Voice 1", "Voice 2", "Voice 3", "Voice 4", "Voice 5", "Voice 6", "Voice 7", "Voice 8",
};
EMU_EXPORT u32 emu_audio_channel_count(void) { return 8; }
EMU_EXPORT const char *emu_audio_channel_name(u32 index) {
    return index < 8 ? channel_names[index] : "";
}
EMU_EXPORT void emu_audio_channel_volume(u32 index, u32 volume) {
    if (index < 8) snes_channel_volume[index] = (u16)(volume > 512 ? 512 : volume);
}

/* What the battery keeps: the cartridge's RAM, and after it a clock's
 * digits. */
EMU_EXPORT u8  *emu_save_ram(void) { return cart_battery ? g.sram : 0; }
EMU_EXPORT u32 emu_save_ram_size(void) {
    return cart_battery ? cart_sram + (rtc_kind() ? RTC_BYTES : 0) : 0;
}

/* Moves the cartridge's clock on by the time the game wasn't running, which
 * only the host knows. Returns 0 if the cartridge has none. */
EMU_EXPORT u32 emu_advance_clock(u32 seconds) {
    if (!loaded || !rtc_kind()) return 0;
    rtc_advance(seconds);
    return 2;
}

/* On, the cartridge's clock stands still, for fast forward: the host moves it
 * on by real time with emu_advance_clock instead. */
EMU_EXPORT void emu_hold_clock(u32 on) { snes_clock_held = on != 0; }

/* ---- save states: the whole machine is the SNES struct ---- */

EMU_EXPORT u32 emu_state_max_size(void) { return state_max; }
EMU_EXPORT u8 *emu_state_buffer(void) { return state_buf; }

/* A state holds the game's checksum and which chip files were in use, so it
 * can't be loaded where it would go wrong. */
EMU_EXPORT u32 emu_state_save(void) {
    EmuStateWriter w;
    u32 table;
    if (!loaded) { emu_fail(EMU_ERR_NOT_LOADED, "No game loaded."); return 0; }
    emu_state_begin(&w, state_buf, state_max, info.system_id, SNES_STATE_VERSION);
    emu_state_chunk(&w, "ROMH", rom_hash, sizeof rom_hash);
    table = cart_cx4 ? cx4_table_id() : 0;
    emu_state_chunk(&w, "CX4T", &table, sizeof table);
    table = nec_firmware_id();
    emu_state_chunk(&w, "NECF", &table, sizeof table);
    emu_state_chunk(&w, "SNES", &g, sizeof g);
    emu_state_layout(&w, "SNES");
    return emu_state_end(&w);
}

/* Checks a state before anything of it is used. */
EMU_EXPORT s32 emu_state_load(u32 size) {
    EmuStateReader r;
    const u8 *hash, *table, *firm;
    const SNES *s = state_new;
    u32 their_table;
    u32 i;
    s32 rc;
    if (!loaded) return emu_fail(EMU_ERR_NOT_LOADED, "No game loaded.");
    if (size > state_max) return emu_fail(EMU_ERR_STATE, "Save state is too large.");
    rc = emu_state_open(&r, state_buf, size, info.system_id);
    if (rc) return rc;
    rc = emu_state_version(&r, SNES_STATE_VERSION_OLDEST, SNES_STATE_VERSION);
    if (rc) return rc;
    hash = emu_state_need(&r, "ROMH", sizeof rom_hash);
    table = emu_state_need(&r, "CX4T", 4);
    firm = emu_state_need(&r, "NECF", 4);
    if (!hash || !table || !firm) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (memcmp(hash, rom_hash, sizeof rom_hash) != 0)
        return emu_fail(EMU_ERR_STATE, "Save state is for a different game.");
    memcpy(&their_table, table, 4);
    if (their_table != (cart_cx4 ? cx4_table_id() : 0))
        return emu_fail(EMU_ERR_STATE,
            their_table ? "Save state was made with the Cx4 data ROM file; none is loaded now."
            : "Save state was made with the computed Cx4 table; a data ROM file is "
              "loaded now.");
    memcpy(&their_table, firm, 4);
    if (their_table != nec_firmware_id())
        return emu_fail(EMU_ERR_STATE,
            their_table
                ? "Save state was made running the DSP chip's firmware file; it isn't in use now."
                : "Save state was made without the DSP chip's firmware file; one is in use now.");
    rc = emu_state_values(&r, "SNES", state_new, sizeof g);
    if (rc) return rc;
    /* Values used as array indexes or sizes must be in range. */
    if (s->lines != g.lines || s->master != g.master || s->v > s->lines || s->h >= 2 * SNES_LINE
        || s->wram_addr > 0x1FFFF || s->oam_addr > 0x3FF || s->apu.fir_pos > 7 || s->fx.sreg > 15
        || s->fx.dreg > 15 || !spc_state_ok(&s->spc) || !rtc_state_ok(&s->rtc)
        || !arm_state_ok(&s->arm) || !nec_state_ok(&s->nec) || !sdd1_state_ok(&s->sdd1)
        || s->dsp.state > 2 || s->dsp.in_n > 7 || s->dsp.in_i > 7 || s->dsp.out_n > 4
        || s->dsp.out_i > 4 || (s->dsp.state == 1 && s->dsp.in_i >= s->dsp.in_n)
        || (s->dsp.state == 2 && s->dsp.out_i >= s->dsp.out_n))
        return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    for (i = 0; i < 8; i++)
        if (s->apu.v[i].buf_pos > 11 || s->apu.v[i].brr_offset > 9 || s->apu.v[i].env_mode > 3)
            return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    memcpy(&g, state_new, sizeof g);
    bus_after_load();
    return EMU_OK;
}

/* ---- test tools only ---- */
static u32 debug_info[16];
/* PPU and timing facts, for tracing: INIDISP, BGMODE, TM, TS, NMITIMEN,
 * HDMAEN, the line, and the CPU's waiting/stopped state. */
EMU_EXPORT u32 *snes_debug_info(void) {
    debug_info[0] = g.inidisp;
    debug_info[1] = g.bgmode;
    debug_info[2] = g.tm;
    debug_info[3] = g.ts;
    debug_info[4] = g.nmitimen; debug_info[5] = g.hdma_en; debug_info[6] = g.v;
    debug_info[7] = g.cpu.waiting | g.cpu.stopped << 1;
    debug_info[8] = g.cgwsel | (u32)g.cgadsub << 8 | (u32)g.tmw << 16 | (u32)g.tsw << 24;
    debug_info[9] = g.w12sel | (u32)g.w34sel << 8 | (u32)g.wobjsel << 16 | (u32)g.wbglog << 24;
    debug_info[10] = g.wh[0] | (u32)g.wh[1] << 8 | (u32)g.wh[2] << 16 | (u32)g.wh[3] << 24;
    debug_info[11] = g.bgsc[0] | (u32)g.bgsc[1] << 8 | (u32)g.bgnba[0] << 16
        | (u32)g.bgnba[1] << 24;
    debug_info[12] = g.coldata[0] | (u32)g.coldata[1] << 8 | (u32)g.coldata[2] << 16
        | (u32)g.setini << 24;
    debug_info[13] = g.bghofs[0] | (u32)g.bgvofs[0] << 16;
    debug_info[14] = g.cgram[0] | (u32)g.cgram[1] << 16;
    debug_info[15] = g.vram[0x1000] | (u32)g.mosaic << 16;
    return debug_info;
}

/* ---- Cheats (see emu_common.h): work RAM, then the cartridge's RAM in
 * the pieces its board maps, then the SA-1's own RAM ---- */

/* How much of the cartridge's RAM the board shows in one place, and how many
 * such pieces there are. */
static u32 sram_piece(void) {
    if (cart_sa1 || cart_fx) return cart_sram > 0x10000 && cart_fx ? 0x10000 : cart_sram;
    if (cart_map_mode == 0 && !cart_obc1) return cart_sram < 0x8000 ? cart_sram : 0x8000;
    return cart_sram < 0x2000 ? cart_sram : 0x2000;
}
static u32 sram_pieces(void) {
    return cart_sram ? (cart_sram + sram_piece() - 1) / sram_piece() : 0;
}

EMU_EXPORT u32 emu_ram_count(void) { return loaded ? 1 + sram_pieces() + (cart_sa1 ? 1 : 0) : 0; }

EMU_EXPORT u32 emu_ram_address(u32 i) {
    if (i == 0) return 0x7E0000;
    if (i > sram_pieces()) return 0x003000;
    i--;
    if (cart_sa1) return 0x400000;
    if (cart_obc1 || cart_spc) return 0x006000;
    return (i << 16)
        + (cart_fx || cart_map_mode == 0 ? 0x700000
        : cart_map_mode == 1 ? 0x206000
        : 0xA06000);
}

EMU_EXPORT u32 emu_ram_size(u32 i) {
    return i == 0 ? sizeof g.wram : i > sram_pieces() ? sizeof g.sa1.iram : sram_piece();
}

EMU_EXPORT u8 *emu_ram_find(u32 address) { return loaded ? bus_ram(address) : 0; }

/* A cheat that changes a byte of the ROM, if it holds what the code expects. */
EMU_EXPORT u32 emu_rom_patch(u32 address, u32 value, s32 compare) {
    u32 off;
    if (!loaded) return 0;
    off = bus_rom_offset(address);
    if (off >= rom_len || (compare >= 0 && rom_data[off] != (u32)compare)) return 0;
    return emu_patch_byte(rom_buf + (rom_data - rom_buf) + off, value);
}
