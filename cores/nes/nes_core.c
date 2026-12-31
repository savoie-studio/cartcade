/*
 * nes_core.c — the NES system core for Cartcade.
 *
 * Wraps the console (src/nes.c, compiled in this same translation unit so
 * its file-level state is reachable) in the shared core interface
 * (../common/emu_core.h). README.md in this folder has its history.
 */
#include "src/nes.c"
#include "../common/emu_common.h"

/* raise only when a value's meaning changes (docs/CORE_INTERFACE.md) */
#define NES_STATE_VERSION 17
#define NES_STATE_VERSION_OLDEST 17
#define NES_FPS_NUM 39375000u   /* NTSC: 60.0988 frames per second */
#define NES_FPS_DEN 655171u
#define PAL_FPS_NUM 53203425u   /* 50.0070 */
#define PAL_FPS_DEN 1063920u
#define NES_PORTS 4         /* 3 and 4 only with a Four Score */

static EmuInfo info = {
    EMU_API_VERSION, sizeof(EmuInfo),
    "nes", "NES", "1.0.0", "nes,fds",
    SCREEN_W, SCREEN_H,
    NES_FPS_NUM, NES_FPS_DEN,
    8, 7,                       /* NTSC pixels are slightly wide */
    SAMPLE_RATE,
    EMU_BTN_UP | EMU_BTN_DOWN | EMU_BTN_LEFT | EMU_BTN_RIGHT |
        EMU_BTN_A | EMU_BTN_B | EMU_BTN_START | EMU_BTN_SELECT,
    NES_PORTS,
    EMU_BIOS_OPTIONAL,          /* only disks need it */
};

/* ------------------------------------------------------- machine state
 * Every variable in src/nes.c that affects future frames. Anything not
 * listed here must be in NES_STATE_EXCLUDED with the reason, and
 * tests/nes_state_coverage.py fails the build check if a variable is in
 * neither list. */
#define NES_STATE(X) \
    /* cartridge identity (restored for completeness; checked via ROMH) */ \
    X(rom_len) X(prg_banks) X(chr_banks) X(mapper_id) X(is_chr_ram) X(bus_conflict) \
    X(mapper71_mirror_decode) X(mmc3_variant) X(mmc3_acc_prescaler) X(mmc1_serom) \
    X(mapper34_nina) X(chr_ram_1k) X(rc168_hold) \
    X(m232_block) X(m232_aladdin) X(fcg_direct) \
    X(rc168_protect) X(rc168_counter) \
    \
    X(fcg_eeprom) X(fcg_chr) X(fcg_irq_enabled) X(fcg_counter) X(fcg_latch) \
    X(ee_data) X(ee_scl) X(ee_sda) X(ee_mode) X(ee_k) X(ee_shift) X(ee_addr) X(ee_out) X(ee_ack) \
    X(ee_next) X(m234_regs) X(m228_addr) X(m228_ram) X(vrc4_chr) X(m389_regs) X(mmc3_a001) \
    X(m529_prg) X(fcg_board) X(fcg_ram_en) X(ss_prg) X(ss_chr) X(ss_ram) X(ss_irq_ctrl) \
    X(ss_reload) X(ss_counter) X(s4_chr) X(s4_nt) X(s4_ctrl) X(s4_prg) X(m12_outer) X(m41_outer) \
    X(m46_regs) X(rambo_tls) X(m156_chr) X(m156_prg) X(m105_state) X(m105_counter) X(m173_p) \
    X(m173_r) X(m173_s) X(m173_inv) X(m173_inc) X(m173_out) X(m253_prg) X(m253_vlock) \
    X(m47_block) X(outer_regs) X(chr_off) X(vrc4_ctrl) X(s3_counter) X(s3_ctrl) X(mmc6_mode) \
    X(mmc1_ram_mode) X(mmc5_ram_config) X(mmc5_save_size) \
    /* mappers */ \
    X(mirror_mode) X(chr_bank) X(prg_bank) \
    X(mmc1_shift) X(mmc1_control) X(mmc1_chr0) X(mmc1_chr1) X(mmc1_prg) X(mmc1_a12) \
    X(cpu_data_bus) \
    X(mmc1_last_valid) X(mmc1_last_bus_cycle) \
    X(mmc3_select) X(mmc3_regs) X(mmc3_latch) X(mmc3_counter) X(mmc3_reload) X(mmc3_enabled) \
    X(mmc3_low_m2) X(mmc3_a12) X(mmc3_spr_bits) X(mmc3_spr_valid) X(mmc3_prerender_bits) \
    X(mmc6_protect) \
    X(n163_save) X(n163_banks) X(n163_prg) X(n163_addr) X(n163_control) X(n163_irq_enable) \
    X(n163_audio_cycle) X(n163_audio_channel) X(n163_irq_counter) X(n163_audio_sample) \
    X(rambo_regs) X(rambo_mode) X(rambo_prescaler) X(rambo_delay) X(rambo_low) \
    X(fme_regs) X(fme_select) X(fme_counter) X(mapper_irq) \
    X(mmc2_chr) X(mmc2_latch) \
    X(mmc5_prg_mode) X(mmc5_chr_mode) X(mmc5_prg) X(mmc5_nt) X(mmc5_exmode) X(mmc5_fill) \
    X(mmc5_fillattr) X(mmc5_prot1) X(mmc5_prot2) X(mmc5_chr) X(mmc5_split_ctrl) \
    X(mmc5_split_scroll) \
    X(mmc5_split_bank) X(mmc5_upper) X(mmc5_lastchr) X(mmc5_chr_context) X(mmc5_exram) \
    X(mmc5_irq_target) X(mmc5_irq_enable) X(mmc5_irq_pending) X(mmc5_inframe) X(mmc5_mult) \
    X(mmc5_pulse) X(mmc5_pcm_control) X(mmc5_pcm_level) X(mmc5_pcm_irq) X(mmc5_audio_frame) \
    X(vrc6_chr) X(vrc6_prg16) X(vrc6_prg8) X(vrc6_b003) X(vrc6_irq_latch) X(vrc6_irq_counter) \
    X(vrc6_irq_control) X(vrc6_irq_prescaler) X(vrc6_sound) X(vrc6_audio_control) X(vrc6_phase) \
    X(vrc6_saw_acc) X(vrc6_timer) \
    X(vrc7_prg) X(vrc7_chr) X(vrc7_ctrl) X(vrc7_addr) X(vrc7_div) X(vrc7_irq_latch) \
    X(vrc7_irq_counter) X(vrc7_irq_control) X(vrc7_irq_prescaler) X(vrc7_audio_sample) \
    X(s5b_select) X(s5b_regs) X(s5b_on) X(s5b_div) X(s5b_timer) X(s5b_env_timer) X(s5b_high) \
    X(s5b_noise_timer) X(s5b_env_at) X(s5b_noise) X(s5b_middle) X(s5b_out) \
    /* the disk system */ \
    X(fds_enable) X(fds_control) X(fds_ext) X(fds_timer_reload) X(fds_timer) \
    X(fds_timer_control) X(fds_timer_irq) X(fds_byte_flag) X(fds_byte_irq) X(fds_write_data) \
    X(fds_read_data) X(fds_crc) X(fds_byte_at) X(fds_crc_bad) X(fds_in_block) X(fds_head) \
    X(fds_wait) X(fds_at_end) X(fds_side) X(fds_next_side) X(fds_swap_wait) X(fds_polls) \
    X(fds_poll_start) X(fds_poll_frame) X(fds_swapped) X(fds_written) \
    X(fds_wave) X(fds_mod_table) X(fds_sound_on) X(fds_div) X(fds_volume_reg) X(fds_bend_reg) \
    X(fds_volume) X(fds_bend) X(fds_volume_wait) X(fds_bend_wait) X(fds_pitch) X(fds_mod_pitch) \
    X(fds_wave_at) X(fds_mod_at) X(fds_mod_count) X(fds_master) X(fds_env_speed) X(fds_loud) \
    X(fds_sample) X(fds_level) \
    /* memory */ \
    X(cpu_ram) X(prg_ram) X(mmc1_banked_ram) X(mmc5_ram) X(chr_ram) X(vram) X(palette_ram) X(oam) \
    /* CPU, DMA and bus */ \
    X(pc) X(a) X(x) X(y) X(sp) X(p) \
    X(nmi_pending) X(irq_pending) X(nmi_sampled) X(nmi_ready) X(nmi_poll_snap) \
    X(irq_sampled) X(irq_ready) X(irq_poll_snap) X(irq_poll_i) \
    X(bus_active) X(bus_opcode) X(bus_slots) X(bus_overruns) X(bus_trace_len) X(bus_trace) \
    X(bus_flat_mode) X(bus_flat_nmi_inject) \
    X(dma_pending) X(dma_page) X(dma_stall_cycles) X(dma_last_cycles) X(cpu_cycles) \
    X(unknown_opcodes) \
    /* PPU */ \
    X(v) X(t) X(scanline_start_v) X(fine_x) X(write_latch) X(ppuctrl) X(ppumask) X(oam_addr) \
    X(ppu_data_buf) X(ppu_data_buf_pending) X(ppu_data_buf_delay) X(ppu_io_latch) \
    X(ppu_total_dots) X(ppu_io_expiry) \
    X(vblank_flag) X(sprite0_hit) X(sprite_overflow) X(suppress_vblank) \
    X(eval_n) X(eval_m) X(eval_count) X(eval_data) X(eval_done) \
    X(bg_pattern_base_hi) X(spr_pattern_base_hi) X(sprite_size_16) X(vram_increment) \
    X(scanline) X(ppu_cycle) X(pal_dots) X(frame_count) X(frame_odd) X(odd_skip_armed) \
    X(ppu_data_writes) X(ppu_addr_writes) X(ppu_ctrl_writes) X(ppu_scroll_writes) \
    X(raster_prefix) X(raster_scratch) X(raster_prefix_len) X(raster_origin_x) \
    /* controllers */ \
    X(controller_state) X(controller_shift) X(controller2_state) X(controller2_shift) \
    X(controller2_connected) X(controller_strobe) X(four_shift) X(paddle_shift) \
    /* APU */ \
    X(pulse1) X(pulse2) X(triangle) X(noise) \
    X(dmc_enable) X(dmc_irq) X(dmc_level) X(dmc_control) X(dmc_addr_reg) X(dmc_len_reg) \
    X(dmc_address) X(dmc_remaining) X(dmc_timer) X(dmc_buffer) X(dmc_buffer_full) X(dmc_shift) \
    X(dmc_bits) X(dmc_silence) X(dmc_request) X(dmc_delay) X(dmc_stage) \
    X(apu_half_cycle) X(apu_irq_inhibit) X(sound_sum) X(sound_in) X(sound_out) X(sound_past) \
    X(sound_phase) X(sound_at) X(sound_primed) \
    X(apu_frame_cycles) X(apu_frame_reset_delay) X(apu_frame_new_mode) X(apu_frame_mode) \
    X(apu_frame_irq) X(apu_sample_acc) X(apu_sample_idx)

/* Not saved, and why (read by tests/nes_state_coverage.py):
 *   rom_input                 the ROM itself; the state records its hash.
 *   prg_rom chr_rom           pointers into the ROM, fixed at load
 *   board_sub prg_ram_mask    what the header says of the board, fixed at load
 *   n163_level                likewise
 *   chr_mem                   saved separately in the CHRM chunk, when it isn't
 *                             chr_ram
 *   vrc7_sound                saved separately in the OPLL chunk
 *   vrc7_tuned                worked out from the VRC7's registers
 *   framebuffer audio_buf
 *                             output, fully rewritten every frame
 *   bus_flat_memory           test-only bus mode, never enabled here
 *   chan_vol                  a host audio setting, not machine state
 *   rom_cheats rom_cheat_count
 *                             the cheats in use, a host setting
 * The adapter's own variables (below):
 *   loaded rom_hash normal_speed save_size chr_mem_size
 *                             the loaded game, fixed at load; the hash is
 *                             saved in the ROMH chunk and checked
 *   pending_input device pointer_x pointer_y pointer_buttons
 *   four_score four_pads gun_on gun_trigger gun_x gun_y paddle_on paddle_turn
 *   paddle_fire
 *                             what the host plugs in, a host setting, and its
 *                             buttons and aim for the next frame
 *   wanted                    what the game's file says it is played with
 *   video_ptr audio_stereo audio_count
 *                             frame output, rewritten every frame
 *   fds_tracks                saved separately in the DISK chunk, the sides a
 *                             game has written to
 *   fds_bios fds_bios_ok fds_hook_ok bios_hash
 *                             the BIOS; its hash is in the DISK chunk
 *   fds_sides fds_file_start  the loaded disk, fixed at load
 *   fds_auto                  a host setting
 *   fds_image_old disk_image disk_lent disk_sum
 *                             the save as the host sees it, made from the
 *                             tracks when it asks
 *   state_buf state_new state_max save_scratch vrc7_new
 *                             working buffers, filled before each use
 *   message                   the last error text for the host
 *   channel_names             read-only table
 *   pal region_choice pre_line info
 *                             the console, chosen at load or power-on from
 *                             the header and the host's setting
 *   late_halt late_len late_was late_halts late_lens len_halts len_counts
 *                             sound writes waiting for the end of their own
 *                             cycle; nothing waits between instructions
 *   oc_extra oc_left
 *                             the overclock setting (a host setting, like
 *                             chan_vol) and its time left, 0 between frames
 *   sound_level sound_changed prg_map prg_map_ok ppu_next eval_dot apu_quiet apu_owed
 *   board_counts left_blank spr_kept
 *                             worked out from the rest, at the latest when a
 *                             frame starts
 * NES_STATE_EXCLUDED: rom_input prg_rom chr_rom board_sub prg_ram_mask n163_level
 *   chr_mem chr_mem_size vrc7_sound vrc7_tuned framebuffer audio_buf bus_flat_memory chan_vol
 *   loaded rom_hash normal_speed save_size pending_input video_ptr audio_stereo
 *   device pointer_x pointer_y pointer_buttons wanted four_score four_pads
 *   gun_on gun_trigger gun_x gun_y paddle_on paddle_turn paddle_fire
 *   audio_count state_buf state_new state_max save_scratch vrc7_new message channel_names
 *   pal region_choice pre_line info
 *   oc_extra oc_left rom_cheats rom_cheat_count
 *   late_halt late_len late_was late_halts late_lens len_halts len_counts
 *   sound_level sound_changed prg_map prg_map_ok ppu_next eval_dot apu_quiet apu_owed
 *   board_counts left_blank spr_kept
 *   fds_tracks fds_bios fds_bios_ok fds_hook_ok bios_hash fds_sides fds_file_start fds_auto
 *   fds_image_old disk_image disk_lent disk_sum
 */

#define NES_SIZE(var) + (u32)sizeof(var)
enum { NES_STATE_BYTES = 0 NES_STATE(NES_SIZE) };
/* The same bytes as a struct, for the state's layout. */
#define NES_FIELD(var) __typeof__(var) var;
struct __attribute__((packed)) NesState { NES_STATE(NES_FIELD) };
_Static_assert(sizeof(struct NesState) == NES_STATE_BYTES, "NesState matches the state");

/* ------------------------------------------------------------ adapter */

static u32 loaded;
static u8 normal_speed;          /* a game that never runs overclocked */
static u32 rom_hash[2];          /* FNV-1a 64-bit of the ROM file, as two halves */
static u32 save_size;            /* battery-backed bytes; 0 if no battery */
static u32 chr_mem_size;         /* CHR RAM too large for chr_ram, or 0 */
static u32 pending_input[NES_PORTS];
static u32 device, wanted;       /* EMU_DEV_ kinds: plugged in; the game's own */
static s32 pointer_x = -1, pointer_y = -1;
static u32 pointer_buttons;
static u8 *video_ptr;
static s16 audio_stereo[AUDIO_SAMPLES * 2];
static u32 audio_count;
static u8 *state_buf;
static u8 *state_new;            /* a state being loaded, until it is checked */
static u32 state_max;
static u8 *disk_image;           /* a disk game's save, and its checksum when last lent */
static u8 disk_lent;
static u64 disk_sum;
static u8 *save_scratch;         /* keeps battery RAM across a power cycle */
static char message[96];

EMU_EXPORT const EmuInfo *emu_info(void) { return &info; }

static u64 fnv1a(const u8 *data, u32 n) {
    u64 h = 1469598103934665603ull;
    for (u32 i = 0; i < n; i++) h = (h ^ data[i]) * 1099511628211ull;
    return h;
}

/* The Famicom Disk System's BIOS. It is read into the ROM's buffer, which is
 * free until a game is loaded. */
static u64 bios_hash;
EMU_EXPORT u8 *emu_bios_buffer(u32 size) {
    if (loaded || size > sizeof fds_bios) {
        emu_fail(EMU_ERR_BIOS, loaded ? "A game is already loaded."
                                      : "The disk system's BIOS is 8,192 bytes.");
        return 0;
    }
    return rom_input;
}
EMU_EXPORT s32 emu_load_bios(u32 size) {
    if (loaded || !fds_take_bios(rom_input, size))
        return emu_fail(EMU_ERR_BIOS, "This isn't the Famicom Disk System's BIOS (8,192 bytes).");
    bios_hash = fnv1a(fds_bios, sizeof fds_bios);
    return EMU_OK;
}

EMU_EXPORT u8 *emu_rom_buffer(u32 size) {
    if (loaded) { emu_fail(EMU_ERR_ROM, "A game is already loaded."); return 0; }
    if (size > ROM_CAPACITY) {
        emu_fail(EMU_ERR_ROM, "The file is too large to be an NES game (about 6 MiB limit).");
        return 0;
    }
    return rom_input;
}

/* Builds the one message that has a number in it. */
static void append(u32 *len, const char *text) {
    while (*text && *len < sizeof message - 1) message[(*len)++] = *text++;
    message[*len] = 0;
}

static void append_number(u32 *len, u32 n) {
    char digits[11];
    u32 i = 0;
    do { digits[i++] = (char)('0' + n % 10); n /= 10; } while (n);
    while (i && *len < sizeof message - 1) message[(*len)++] = digits[--i];
    message[*len] = 0;
}

/* What nes_load_rom's numbers mean, for the player to show. */
static s32 load_error(u32 rc) {
    u32 len = 0;
    switch (rc) {
    case 1: return emu_fail(EMU_ERR_ROM, "The file is too small or too large to be an NES game.");
    case 2: return emu_fail(EMU_ERR_ROM, "This isn't an NES game file (no iNES header).");
    case 3:
        return emu_fail(
            EMU_ERR_ROM, "This game uses an NES 2.0 board variant that isn't supported.");
    case 4: return emu_fail(EMU_ERR_ROM, "Games with a trainer section aren't supported.");
    case 5:
        append(&len, "This game uses mapper ");
        append_number(&len, mapper_id);
        append(&len, ", which isn't supported.");
        return emu_fail(EMU_ERR_ROM, message);
    case 6:
        return emu_fail(
            EMU_ERR_ROM, "The game file is shorter than its header says (damaged or incomplete).");
    case 7:
        return emu_fail(
            EMU_ERR_ROM, "This game's ROM size or board layout isn't supported for its mapper.");
    case 8:
        return emu_fail(EMU_ERR_ROM,
            "This MMC5 save layout isn't recognized; an NES 2.0 header describing it is needed.");
    case 9: return emu_fail(EMU_ERR_ROM, "This MMC1 board's RAM or ROM layout isn't supported.");
    case 10: return emu_fail(EMU_ERR_ROM, "This VRC6 board's RAM layout isn't supported.");
    case 11: return emu_fail(EMU_ERR_ROM, "This MMC6 board's RAM layout isn't supported.");
    case 12: return emu_fail(EMU_ERR_ROM, "This Namco 3446 board declares RAM it doesn't have.");
    case 13:
        return emu_fail(
            EMU_ERR_ROM, "This RAMBO-1 board declares RAM or wiring that isn't supported.");
    case 14:
        return emu_fail(EMU_ERR_ROM,
            "This Namco 163 game needs an NES 2.0 header with its exact battery layout.");
    case 15:
        return emu_fail(
            EMU_ERR_ROM, "This VRC7 game needs an NES 2.0 header with its exact RAM layout.");
    case 16:
        return emu_fail(EMU_ERR_ROM,
            "This game's board comes in several kinds; an NES 2.0 header naming it is needed.");
    case 17:
        return emu_fail(EMU_ERR_ROM,
            "This Bandai board's save memory isn't recognized; an NES 2.0 header giving its EEPROM "
            "size is needed.");
    case 18: return emu_fail(EMU_ERR_ROM, "This disk is incomplete, or has more than 8 sides.");
    case 19:
        return emu_fail(EMU_ERR_BIOS, "Disk games need the Famicom Disk System's BIOS file.");
    case 20: return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    default: return emu_fail(EMU_ERR_ROM, "The game was rejected.");
    }
}

static void set_speed(void) {
    info.fps_num = pal ? PAL_FPS_NUM : NES_FPS_NUM;
    info.fps_den = pal ? PAL_FPS_DEN : NES_FPS_DEN;
}

/* Which console games run on: 0 as the file's header says, 1 American or
 * Japanese (NTSC), 2 European (PAL). From the next load or power cycle, when
 * emu_info's frame rate changes with it. States load on either. */
EMU_EXPORT void emu_set_region(u32 which) { region_choice = which <= 2 ? (u8)which : 0; }

EMU_EXPORT s32 emu_load_rom(u32 size) {
    u32 rc;
    u64 h;
    if (loaded) return emu_fail(EMU_ERR_ROM, "A game is already loaded.");
    if (fds_is_disk(size)) {
        u32 sides = size / FDS_SIDE;
        if (sides <= FDS_SIDES_MAX && !fds_tracks) {
            fds_tracks = (u8 *)emu_alloc(sides * FDS_TRACK);
            disk_image = (u8 *)emu_alloc(sides * FDS_SIDE);
        }
        if (!disk_image) fds_tracks = 0;
    }
    rc = nes_load_rom(size);
    if (rc) return load_error(rc);
    set_speed();
    size = rom_len;                                /* loading may store a small program twice */
    h = fnv1a(rom_input + 16, size - 16);
    normal_speed = h == 0xf2dc7dcd887d38f6ull;     /* Super Cars, whatever its header */
    h = fnv1a(rom_input, size);
    rom_hash[0] = (u32)h;
    rom_hash[1] = (u32)(h >> 32);
    /* Byte 15 of an NES 2.0 header names what the game is played with: 7 to 9
     * a Zapper, 15 Arkanoid's paddle, 42 Super Mario Bros. + Duck Hunt. */
    if (mapper_id != 20 && (rom_input[7] & 0x0C) == 8) {
        u32 with = rom_input[15] & 0x3F;
        if ((with >= 7 && with <= 9) || with == 42) wanted = EMU_DEV_GUN;
        if (with == 15) wanted = EMU_DEV_PADDLE;
    }
    /* Only battery-backed memory is a game save. */
    save_size = (rom_input[6] & 2) ? nes_get_prgram_size() : 0;
    if (mapper_id == 20) {
        save_size = fds_sides * FDS_SIDE;
        memcpy(disk_image, rom_input + fds_file_start, save_size);
    }
    state_max = emu_state_size_for(NES_STATE_BYTES + sizeof rom_hash + sizeof vrc7_sound, 4)
        + emu_layout_room();
    if (chr_ram_1k * 1024 > sizeof chr_ram) {
        u8 *big = (u8 *)emu_alloc(chr_ram_1k * 1024);
        if (!big) return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
        chr_mem = big;
        chr_mem_size = chr_ram_1k * 1024;
        memset(chr_mem, 0, chr_mem_size);
        state_max += 16 + chr_mem_size;
    }
    if (mapper_id == 85) state_max += 48 * 1024;     /* the VRC7 took more room in older states */
    if (mapper_id == 20) state_max += 16 + fds_sides * FDS_TRACK;
    state_buf = (u8 *)emu_alloc(state_max);
    state_new = (u8 *)emu_alloc(NES_STATE_BYTES);
    save_scratch = (u8 *)emu_alloc(save_size > sizeof(mmc5_ram) ? save_size : sizeof(mmc5_ram));
    if (!state_buf || !state_new || !save_scratch)
        return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    video_ptr = (u8 *)(unsigned long)nes_get_framebuffer_ptr();
    loaded = 1;
    return EMU_OK;
}

static u8 *save_ptr(void) { return (u8 *)(unsigned long)nes_get_prgram_ptr(); }

/* ---- A disk game's save is its disks, as in a disk file without its header.
 * The host reads and writes that copy, the machine the tracks. ---- */

/* The copy, made again for the sides written to since. A side being written
 * right now keeps its old copy until the drive is done. */
static u8 *disk_lend(void) {
    for (u32 i = 0; i < fds_sides; i++) {
        if (!(fds_image_old >> i & 1)) continue;
        if (fds_side == i && fds_running()) continue;
        fds_read_track(i, disk_image + i * FDS_SIDE);
        fds_image_old &= ~(1u << i);
    }
    disk_sum = fnv1a(disk_image, save_size);
    disk_lent = 1;
    return disk_image;
}

/* Takes the copy back: if the host put another save there, the tracks are made
 * from it. */
static void disk_return(void) {
    if (!disk_lent) return;
    disk_lent = 0;
    if (fnv1a(disk_image, save_size) == disk_sum) return;
    for (u32 i = 0; i < fds_sides; i++) {
        const u8 *side = disk_image + i * FDS_SIDE;
        u32 same = !memcmp(side, rom_input + fds_file_start + i * FDS_SIDE, FDS_SIDE);
        fds_make_track(i, side);
        fds_written = (u8)((fds_written & ~(1u << i)) | (same ? 0 : 1u << i));
    }
    fds_image_old = 0;
}

/* The disk system's side changes. Sides are numbered from 0, -1 is none. */
EMU_EXPORT u32 emu_disk_sides(void) { return fds_sides; }
EMU_EXPORT s32 emu_disk_side(void) {
    u8 side = fds_swap_wait ? fds_next_side : fds_side;
    return side == FDS_NO_DISK ? -1 : side;
}
/* Takes the disk out and, a moment later, puts that side in. */
EMU_EXPORT void emu_set_disk(s32 side) {
    if (loaded && side < (s32)fds_sides) fds_swap(side < 0 ? FDS_NO_DISK : (u32)side);
}
/* On, the side a game asks for goes in by itself. */
EMU_EXPORT void emu_set_disk_auto(u32 on) { fds_auto = on != 0; }

EMU_EXPORT void emu_reset(u32 hard) {
    if (!loaded) return;
    if (hard && mapper_id == 20) {
        disk_return();
        fds_side = fds_swap_wait = 0;
        nes_init();
    } else if (hard) {
        /* Power cycle: everything but battery-backed memory starts over. */
        if (save_size) memcpy(save_scratch, save_ptr(), save_size);
        nes_apply_region();
        set_speed();
        nes_init();
        if (chr_mem_size) memset(chr_mem, 0, chr_mem_size);
        if (save_size) memcpy(save_ptr(), save_scratch, save_size);
    } else {
        nes_soft_reset();
    }
}

EMU_EXPORT void emu_set_input(u32 port, u32 buttons) {
    if (port < NES_PORTS) pending_input[port] = buttons;
}

/* Virtual pad -> NES controller byte: A, B, Select, Start, Up, Down, Left,
 * Right in bits 0-7. A real D-pad can't press opposite directions at once,
 * and some games misbehave if it happens, so both are dropped. */
static u8 nes_buttons(u32 b) {
    u8 out = 0;
    if ((b & (EMU_BTN_UP | EMU_BTN_DOWN)) == (EMU_BTN_UP | EMU_BTN_DOWN))
        b &= ~(EMU_BTN_UP | EMU_BTN_DOWN);
    if ((b & (EMU_BTN_LEFT | EMU_BTN_RIGHT)) == (EMU_BTN_LEFT | EMU_BTN_RIGHT))
        b &= ~(EMU_BTN_LEFT | EMU_BTN_RIGHT);
    if (b & EMU_BTN_A) out |= 0x01;
    if (b & EMU_BTN_B) out |= 0x02;
    if (b & EMU_BTN_SELECT) out |= 0x04;
    if (b & EMU_BTN_START) out |= 0x08;
    if (b & EMU_BTN_UP) out |= 0x10;
    if (b & EMU_BTN_DOWN) out |= 0x20;
    if (b & EMU_BTN_LEFT) out |= 0x40;
    if (b & EMU_BTN_RIGHT) out |= 0x80;
    return out;
}

/* What is in port 2, a host setting: a pad, the Zapper, Arkanoid's paddle or
 * a Four Score, which takes both ports and four pads (see emu_common.h). */
EMU_EXPORT void emu_set_device(u32 port, u32 kind) {
    if (port == 1) device = kind;
}
EMU_EXPORT u32 emu_wanted_device(void) { return wanted; }
/* Where the Zapper points and its trigger (1); for the paddle, x turns it. */
EMU_EXPORT void emu_set_pointer(s32 x, s32 y, u32 buttons) {
    pointer_x = x;
    pointer_y = y;
    pointer_buttons = buttons;
}

/* What the paddle reports: $62 to $102 over its whole turn, of which the game
 * sees the low byte. One step moves Arkanoid's ship by a dot, and $62 has its
 * middle at dot 33, so it stays under the pointer. */
static u32 paddle_at(s32 x) {
    x -= 33;
    return 0x62 + (u32)(x < 0 ? 0 : x > 0xA0 ? 0xA0 : x);
}

EMU_EXPORT void emu_run_frame(void) {
    u32 i;
    if (!loaded) return;
    nes_set_input(nes_buttons(pending_input[0]));
    nes_set_input2(0x100u | nes_buttons(pending_input[1])); /* a pad is always in port 2 */
    nes_set_four(device == EMU_DEV_MORE_PADS, nes_buttons(pending_input[2]),
                 nes_buttons(pending_input[3]));
    nes_set_gun(device == EMU_DEV_GUN, pointer_x, pointer_y, pointer_buttons & 1);
    nes_set_paddle(device == EMU_DEV_PADDLE, paddle_at(pointer_x), pointer_buttons & 1);
    disk_return();
    nes_run_frame();
    video_ptr = (u8 *)(unsigned long)nes_get_framebuffer_ptr();
    audio_count = apu_sample_idx;
    for (i = 0; i < audio_count; i++) {
        audio_stereo[i * 2] = audio_buf[i];
        audio_stereo[i * 2 + 1] = audio_buf[i];
    }
}

EMU_EXPORT u8  *emu_video_buffer(void) { return video_ptr ? video_ptr : (u8 *)framebuffer; }
EMU_EXPORT u32  emu_video_width(void) { return SCREEN_W; }
EMU_EXPORT u32  emu_video_height(void) { return SCREEN_H; }
EMU_EXPORT u32  emu_video_pitch(void) { return SCREEN_W * 4; }
EMU_EXPORT s16 *emu_audio_buffer(void) { return audio_stereo; }
EMU_EXPORT u32  emu_audio_frames(void) { return audio_count; }

static const char *const channel_names[NES_AUDIO_CHANNELS] = {
    "Pulse 1", "Pulse 2", "Triangle", "Noise", "DMC", "Cartridge",
};
EMU_EXPORT u32 emu_audio_channel_count(void) { return NES_AUDIO_CHANNELS; }
EMU_EXPORT const char *emu_audio_channel_name(u32 index) {
    return index < NES_AUDIO_CHANNELS ? channel_names[index] : "";
}
/* Overclock, a host setting like the channel volumes (not machine state):
 * percent of the console's CPU time each frame, 100 to 400. The extra CPU
 * cycles come just before each V-Blank (nes.c), with the
 * picture, sound and cartridge counters paused, so busy scenes slow down
 * less. Games that time themselves by the CPU can behave differently.
 *
 * It starts 10 seconds after power-on or a reset. Camerica's games measure
 * the console as they start and stop on one they don't know (Bee 52, both
 * Dizzy games, Firehawk and others). Super Cars always runs at normal speed:
 * faster, it can stop on the way into its shop. */
EMU_EXPORT void emu_set_overclock(u32 percent) {
    if (percent < 100) percent = 100;
    if (percent > 400) percent = 400;
    if (normal_speed) percent = 100;
    nes_set_overclock((pal ? 33248u : 29781u) * (percent - 100) / 100);
}

EMU_EXPORT void emu_audio_channel_volume(u32 index, u32 volume) {
    if (index >= NES_AUDIO_CHANNELS) return;
    if (volume > 512) volume = 512;
    chan_vol[index] = (float)volume / 256.0f;  /* 256 -> exactly 1.0 */
}

EMU_EXPORT u8  *emu_save_ram(void) {
    return !save_size ? 0 : mapper_id == 20 ? disk_lend() : save_ptr();
}
EMU_EXPORT u32  emu_save_ram_size(void) { return save_size; }

/* --------------------------------------------------------- save states */

EMU_EXPORT u32 emu_state_max_size(void) { return state_max; }
EMU_EXPORT u8 *emu_state_buffer(void) { return state_buf; }

static Vrc7Sound vrc7_new;

EMU_EXPORT u32 emu_state_save(void) {
    EmuStateWriter w;
    u8 *machine, *dst;
    if (!loaded) { emu_fail(EMU_ERR_NOT_LOADED, "No game loaded."); return 0; }
    disk_return();
    emu_state_begin(&w, state_buf, state_max, info.system_id, NES_STATE_VERSION);
    emu_state_chunk(&w, "ROMH", rom_hash, sizeof rom_hash);
    machine = emu_state_reserve(&w, "NES ", NES_STATE_BYTES);
    if (!machine) { emu_fail(EMU_ERR_MEMORY, "State buffer too small."); return 0; }
    dst = machine;
#define NES_PUT(var) memcpy(dst, &var, sizeof var); dst += sizeof var;
    NES_STATE(NES_PUT)
#undef NES_PUT
    emu_state_layout(&w, "NES ");
    if (mapper_id == 85) {
        emu_state_chunk(&w, "OPLL", &vrc7_sound, sizeof vrc7_sound);
        emu_state_layout(&w, "OPLL");
    }
    if (chr_mem_size) emu_state_chunk(&w, "CHRM", chr_mem, chr_mem_size);
    /* The BIOS's hash and which sides follow, then their tracks. */
    if (mapper_id == 20) {
        u32 head[3] = { (u32)bios_hash, (u32)(bios_hash >> 32), fds_written }, sides = 0;
        for (u32 i = 0; i < fds_sides; i++) sides += fds_written >> i & 1;
        dst = emu_state_reserve(&w, "DISK", sizeof head + sides * FDS_TRACK);
        if (!dst) { emu_fail(EMU_ERR_MEMORY, "State buffer too small."); return 0; }
        memcpy(dst, head, sizeof head);
        dst += sizeof head;
        for (u32 i = 0; i < fds_sides; i++) {
            if (!(fds_written >> i & 1)) continue;
            memcpy(dst, fds_track(i), FDS_TRACK);
            dst += FDS_TRACK;
        }
    }
    return emu_state_end(&w);
}

/* Finds a state's disk and checks it; 0 if it can't be used here. */
static const u8 *state_disk(EmuStateReader *r) {
    u32 len, head[3], sides = 0;
    const u8 *disk = emu_state_find(r, "DISK", &len);
    if (!disk || len < sizeof head) {
        emu_fail(EMU_ERR_STATE, "Save state is missing the disk.");
        return 0;
    }
    memcpy(head, disk, sizeof head);
    if (head[0] != (u32)bios_hash || head[1] != (u32)(bios_hash >> 32)) {
        emu_fail(EMU_ERR_STATE, "Save state was made with a different BIOS file.");
        return 0;
    }
    for (u32 i = 0; i < 32; i++) sides += head[2] >> i & 1;
    if (head[2] >> fds_sides || len != sizeof head + sides * FDS_TRACK) {
        emu_fail(EMU_ERR_STATE, "Save state has a damaged disk.");
        return 0;
    }
    return disk;
}

/* Puts a checked state's disk in: the sides it holds, and the others as they
 * are in the game's file. */
static void state_disk_load(const u8 *disk) {
    u32 in_state = disk[8], was = fds_written;
    disk += 12;
    for (u32 i = 0; i < fds_sides; i++) {
        if (in_state >> i & 1) {
            if (memcmp(fds_track(i), disk, FDS_TRACK) != 0) fds_image_old |= 1u << i;
            memcpy(fds_track(i), disk, FDS_TRACK);
            disk += FDS_TRACK;
        } else if (was >> i & 1) {
            const u8 *file = rom_input + fds_file_start + i * FDS_SIDE;
            fds_make_track(i, file);
            memcpy(disk_image + i * FDS_SIDE, file, FDS_SIDE);
            fds_image_old &= ~(1u << i);
        }
    }
    disk_lent = 0;
}

/* Everything is checked before anything changes. */
EMU_EXPORT s32 emu_state_load(u32 size) {
    EmuStateReader r;
    const u8 *hash, *src, *disk = 0, *pictures = 0;
    s32 rc;
    if (!loaded) return emu_fail(EMU_ERR_NOT_LOADED, "No game loaded.");
    if (size > state_max) return emu_fail(EMU_ERR_STATE, "Save state is too large.");
    rc = emu_state_open(&r, state_buf, size, info.system_id);
    if (rc) return rc;
    rc = emu_state_version(&r, NES_STATE_VERSION_OLDEST, NES_STATE_VERSION);
    if (rc) return rc;
    hash = emu_state_need(&r, "ROMH", sizeof rom_hash);
    if (!hash) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (memcmp(hash, rom_hash, sizeof rom_hash) != 0)
        return emu_fail(EMU_ERR_STATE, "Save state is for a different game.");
    rc = emu_state_values(&r, "NES ", state_new, NES_STATE_BYTES);
    if (rc) return rc;
    if (chr_mem_size) {
        pictures = emu_state_need(&r, "CHRM", chr_mem_size);
        if (!pictures) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    }
    if (mapper_id == 85) {
        rc = emu_state_values(&r, "OPLL", &vrc7_new, sizeof vrc7_new);
        if (rc) return rc;
        for (u32 c = 0; c < 6; c++) {
            const Vrc7Channel *ch = &vrc7_new.channel[c];
            if (ch->mod.stage > FM_DAMP || ch->car.stage > FM_DAMP || ch->mod.level > FM_SILENT
                || ch->car.level > FM_SILENT)
                return emu_fail(EMU_ERR_STATE, "Save state has a damaged VRC7 sound chip.");
        }
        vrc7_sound = vrc7_new;
        vrc7_sound_loaded();
    }
    if (mapper_id == 20) {
        disk = state_disk(&r);
        if (!disk) return EMU_ERR_STATE;
        disk_return();
        state_disk_load(disk);
    }
    src = state_new;
#define NES_GET(var) memcpy(&var, src, sizeof var); src += sizeof var;
    NES_STATE(NES_GET)
#undef NES_GET
    if (pictures) memcpy(chr_mem, pictures, chr_mem_size);
    if (disk) {
        fds_written = disk[8];
        if (fds_side >= fds_sides) fds_side = FDS_NO_DISK;
        if (fds_next_side >= fds_sides) fds_next_side = FDS_NO_DISK;
        if (fds_head >= FDS_TRACK) fds_head = 0;
    }
    return EMU_OK;
}

/* ---- Cheats (see emu_common.h): the console's 2 KiB, then the
 * cartridge's RAM at $6000 in 8 KiB banks. A cartridge with several gives
 * them bank numbers from 1 in bits 16 up; without a number the bank in use
 * is meant. ---- */

/* The cartridge RAM a cheat can reach, or 0. */
static u8 *cart_ram(u32 *size) {
    *size = 0x2000;
    if (mapper_id == 20) { *size = sizeof mmc1_banked_ram; return mmc1_banked_ram; }
    if (fcg_eeprom || mapper_id == 168) { *size = 0; return 0; }
    if (!prg_ram_mask) { *size = 0; return 0; }
    if (mapper_id == 19) return n163_save;
    if (mapper_id == 5) { *size = sizeof mmc5_ram; return mmc5_ram; }
    if (mapper_id == 1 && mmc1_ram_mode) { *size = sizeof mmc1_banked_ram; return mmc1_banked_ram; }
    if (mmc6_mode) *size = 0x400;
    if (prg_ram_mask < 0x1FFF) *size = prg_ram_mask + 1;
    return prg_ram;
}

EMU_EXPORT u32 emu_ram_count(void) {
    u32 size;
    if (!loaded) return 0;
    cart_ram(&size);
    return 1 + (size + 0x1FFF) / 0x2000;
}
EMU_EXPORT u32 emu_ram_address(u32 i) {
    if (!i) return 0;
    if (mapper_id == 20) return 0x4000 + i * 0x2000;
    return (emu_ram_count() > 2 ? i << 16 : 0) | (mmc6_mode ? 0x7000 : 0x6000);
}
EMU_EXPORT u32 emu_ram_size(u32 i) {
    u32 size;
    if (!i) return sizeof cpu_ram;
    cart_ram(&size);
    return size < 0x2000 ? size : 0x2000;
}
EMU_EXPORT u8 *emu_ram_find(u32 address) {
    u32 a = address & 0xFFFF, bank = address >> 16, size, off;
    u8 *ram;
    if (!loaded) return 0;
    if (a < 0x2000) return &cpu_ram[a & 0x7FF];
    if (mapper_id == 20) return a >= 0x6000 && a < 0xE000 ? &mmc1_banked_ram[a - 0x6000] : 0;
    if (a < 0x6000 || a >= 0x8000) return 0;
    ram = cart_ram(&size);
    if (!ram) return 0;
    if (mmc6_mode) return a >= 0x7000 ? &ram[a & 0x3FF] : 0;
    if (bank) off = (bank - 1) * 0x2000 + (a & 0x1FFF);
    else if (mapper_id == 5) off = mmc5_ram_offset((u16)a);
    else if (size > 0x2000) off = mmc1_ram_offset((u16)a);
    else off = a & 0x1FFF;
    return off < size ? &ram[off] : 0;
}

/* Game Genie: cpu_read_value looks the list up, so banks need no care. */
EMU_EXPORT u32 emu_rom_patch(u32 address, u32 value, s32 compare) {
    if (!loaded || address < 0x8000 || address > 0xFFFF || rom_cheat_count == ROM_CHEATS_MAX)
        return 0;
    rom_cheats[rom_cheat_count].addr = (u16)address;
    rom_cheats[rom_cheat_count].value = (u8)value;
    rom_cheats[rom_cheat_count++].compare = (s16)(compare < 0 ? -1 : compare & 0xFF);
    return 1;
}
EMU_EXPORT void emu_rom_unpatch(void) { rom_cheat_count = 0; }
