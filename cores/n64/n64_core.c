/*
 * n64_core.c — the Nintendo 64 core for MULTI_EMU: the adapter between the
 * machine and the player's interface, and the main loop.
 */
#include "n64.h"

#define N64_STATE_VERSION 1
#define N64_STATE_VERSION_OLDEST 1

N64 g __attribute__((aligned(16)));
u8 *rom;
u32 rom_size;
u32 cart_eeprom, cart_sram, cart_flash;

static EmuInfo info = {
    EMU_API_VERSION, sizeof(EmuInfo),
    "n64", "Nintendo 64", "0.1.0", "z64,n64,v64",
    N64_W, N64_H_MAX,
    60000, 1003,                                        /* 59.83 frames a second */
    1, 2,                                               /* 640 dots by 240 lines */
    N64_AUDIO_RATE,
    0xFF77F, 4, EMU_BIOS_NONE,                          /* no Y or Select; C buttons and a stick */
};

/* All machine state is in `g` and n64_ninth, and a save state holds both.
 * Every other changeable variable in cores/n64 is listed here with the
 * reason it isn't machine state (read by tests/n64_state_coverage.py):
 *   rom rom_size rom_hash cic tv_pal cart_eeprom cart_sram cart_flash info
 *                          the game file and facts derived from it at load
 *   overclock_waits overclock_cost n64_whole_fields
 *                          what the game needs (emu_set_overclock, n64_rdp.c)
 *   loaded state_buf state_new state_max pending_input pending_stick
 *                          adapter bookkeeping, buffers, and input the host
 *                          sets before every frame
 *   n64_accessory cost_wanted sound_volume
 *                          host settings
 *   cpu_cost               the speed in use, set before the CPU runs
 *   gb_cart                the Game Boy cartridges in the Transfer Paks, with
 *                          their saves and clocks: the host's, like the paks
 *   frame_time             the last frame's length, for emu_port_rumble
 *   n64_audio n64_audio_frames n64_picture n64_height n64_interlaced
 *                          output, rewritten every frame
 *   map_r map_w fetch_page fetch_line fetch_phys fetch_cached fetch_ptr op_of
 *   word_of stale samp samp_ready m
 *                          made again from the state after a load
 *   rcp_table rsq_table swiz tables_ready level ai_filter
 *                          fixed tables
 *   trapped trap_time fetch_word rsp_left cur_pc took pr at at_x cover_room
 *   center_room dz_pix dz_log
 *                          scratch within one instruction or one primitive
 *   rdp_one_by_one rdp_fours
 *                          a switch and a counter for tests
 *   raw done work line src_type src_width src_step src_origin smooth dedither
 *   divot
 *                          scratch within one picture
 * N64_STATE_EXCLUDED:
 *   rom rom_size rom_hash cic tv_pal cart_eeprom cart_sram cart_flash info
 *   overclock_waits overclock_cost n64_whole_fields loaded state_buf
 *   state_new state_max pending_input pending_stick n64_accessory gb_cart
 *   cost_wanted cpu_cost
 *   sound_volume frame_time n64_audio n64_audio_frames n64_picture n64_height
 *   n64_interlaced map_r map_w fetch_page fetch_line fetch_phys fetch_cached
 *   fetch_ptr op_of word_of stale samp samp_ready m rcp_table rsq_table swiz
 *   tables_ready level ai_filter trapped trap_time fetch_word rsp_left cur_pc
 *   took pr at at_x cover_room center_room dz_pix dz_log rdp_one_by_one
 *   rdp_fours raw done work line src_type src_width src_step src_origin smooth
 *   dedither divot
 */

/* Input waiting for the next frame, the game's hash, and the save state
 * buffers. */
static u32 loaded, pending_input[4];
static u32 rom_hash[2], state_max;
static u8 *state_buf;
static N64 *state_new;          /* a state being loaded, until it is checked */
#define NINTH_BYTES (N64_RAM / 8)
u8 n64_ninth[N64_RAM / 2];
u8 n64_accessory[4] = { PORT_PAK };
static s32 pending_stick[4][2];
s32 cpu_cost = 32;
static s32 cost_wanted = 32;
static u32 overclock_waits;
u32 n64_whole_fields;
static s32 overclock_cost;      /* the least an instruction may cost */
/* The overclock starts this long after power-on, and one game's stops this long
 * before a timer goes off (emu_set_overclock). */
#define OVERCLOCK_FROM (3ll * N64_CLOCK)
#define TIMER_NEAR 600000       /* 6.4 ms */
static u32 sound_volume = 256;
static u32 cic;                 /* the lock-out chip: 6101, 6102, 6103, 6105, 6106 */
static u32 tv_pal;

void cpu_interrupt(void);

/* ---- What the player calls (see emu_core.h) ---- */
EMU_EXPORT const EmuInfo *emu_info(void) { return &info; }
EMU_EXPORT u8 *emu_bios_buffer(u32 size) {
    (void)size;
    emu_fail(EMU_ERR_BIOS, "This system does not take a BIOS.");
    return 0;
}
EMU_EXPORT s32 emu_load_bios(u32 size) {
    (void)size;
    return emu_fail(EMU_ERR_BIOS, "This system does not take a BIOS.");
}

/* Room for the game file, which the player fills before emu_load_rom. */
EMU_EXPORT u8 *emu_rom_buffer(u32 size) {
    if (loaded) { emu_fail(EMU_ERR_ROM, "A game is already loaded."); return 0; }
    if (size < 0x1000 || size > N64_ROM_MAX) {
        emu_fail(EMU_ERR_ROM, "The file is too small or too large to be a Nintendo 64 game.");
        return 0;
    }
    rom = (u8 *)emu_alloc((size + 7) & ~7u);
    if (!rom) emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    return rom;
}

/* What the console's own startup leaves behind; then the game's boot code
 * (the first 4 KiB of the cartridge) runs from the RSP's memory. */
static void boot(void) {
    u32 i, seed = cic == 6103 ? 0x78 : cic == 6105 ? 0x91 : cic == 6106 ? 0x85 : 0x3F;
    for (i = 0; i < 0x1000; i += 4) *(u32 *)(g.dmem + i) = BSWAP32(*(u32 *)(rom + i));
    if (cic == 6105) {
        /* This chip's boot code reads back part of the console's startup
         * program, still in the RSP's other memory: a wait for the RSP. */
        static const u32 left[8] = { 0x3C0DBFC0, 0x8DA807FC, 0x25AD07C0, 0x31080080,
                                     0x5500FFFC, 0x3C0DBFC0, 0x8DA80024, 0x3C0BB000 };
        for (i = 0; i < 8; i++) *(u32 *)(g.imem + i * 4) = BSWAP32(left[i]);
        rsp_imem_changed();
    }
    g.r[11] = (s32)0xA4000040;
    g.r[20] = !tv_pal;
    g.r[22] = seed;
    g.r[29] = (s32)0xA4001FF0;
    g.r[31] = (s32)(tv_pal ? 0xA4001554 : 0xA4001550);
    g.pc = 0xA4000040u;
    g.npc = g.pc + 4;
    /* The startup sets the cartridge's speed as the game's first word asks
     * (rom[0] is that word's last byte). */
    g.pi_dom[0] = rom[0];
    g.pi_dom[1] = rom[1];
    g.pi_dom[2] = rom[2] & 15;
    g.pi_dom[3] = rom[2] >> 4 & 3;
    /* RDRAM counts as set up already, so its size must be left for the
     * game where the boot code would have put it. */
    RAM32(cic == 6105 ? 0x3F0 : 0x318) = N64_RAM;
    RAM32(0x300) = !tv_pal;
}

/* Power on, or the reset button (hard 0), which keeps what is in RDRAM. */
static void power_on(u32 hard) {
    memset(&g, 0, sizeof g);
    if (hard) memset(n64_ninth, 0, sizeof n64_ninth);
    else memcpy(g.ram, state_new->ram, sizeof g.ram);
    cpu_reset();
    mem_reset();
    rsp_reset();
    rdp_reset();
    boot();
    RAM32(0x30C) = !hard;                               /* cold or warm start */
}

/* Of the boot code, to tell which lock-out chip the cartridge has. */
static u32 crc32(const u8 *p, u32 n) {
    u32 c = 0xFFFFFFFFu, i, k;
    for (i = 0; i < n; i++) {
        c ^= p[i ^ 3];
        for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

/* Takes the game file: puts it in one byte order, works out the lock-out chip,
 * the TV type and the kind of save, and turns the console on. */
EMU_EXPORT s32 emu_load_rom(u32 size) {
    u32 i, *w = (u32 *)rom;
    u64 h = 1469598103934665603ull;
    if (loaded) return emu_fail(EMU_ERR_ROM, "A game is already loaded.");
    if (!rom) return emu_fail(EMU_ERR_ROM, "The file is too small to be a Nintendo 64 game.");
    /* The three orders dumps come in, told by the first byte. */
    if (rom[0] == 0x80) for (i = 0; i < size / 4; i++) w[i] = BSWAP32(w[i]);
    else if (rom[0] == 0x37) for (i = 0; i < size / 4; i++) w[i] = w[i] << 16 | w[i] >> 16;
    else if (rom[0] != 0x40)
        return emu_fail(EMU_ERR_ROM, "This doesn't look like a Nintendo 64 game.");
    rom_size = size & ~3u;
    switch (crc32(rom + 0x40, 0xFC0)) {
    case 0x6170A4A1: cic = 6101; break;
    case 0x0B050EE0: cic = 6103; break;
    case 0x98BC2C86: cic = 6105; break;
    case 0xACC8580A: cic = 6106; break;
    default: cic = 6102; break;
    }
    switch (rom[0x3E ^ 3]) {                            /* the country, in the header */
    case 'D': case 'F': case 'I': case 'P': case 'S': case 'U': case 'X': case 'Y':
        tv_pal = 1;
        break;
    default: tv_pal = 0;
    }
    if (tv_pal) { info.fps_num = 1248; info.fps_den = 25; }
    for (i = 0; i < size; i++) h = (h ^ rom[i]) * 1099511628211ull;
    rom_hash[0] = (u32)h;
    rom_hash[1] = (u32)(h >> 32);
    state_max = emu_state_size_for((u32)sizeof(N64) + (u32)sizeof rom_hash + NINTH_BYTES, 3)
        + emu_layout_room();
    state_buf = (u8 *)emu_alloc(state_max);
    state_new = (N64 *)emu_alloc(sizeof(N64));
    if (!state_buf || !state_new) return emu_fail(EMU_ERR_MEMORY, "Out of memory.");
    cart_find_save();
    /* Donkey Kong 64, Off Road Challenge, Goin' Quackers, Starshot,
     * Nagano Winter Olympics '98 and Milo's Astro Lanes: see emu_set_overclock. */
    n64_whole_fields = overclock_waits = rom[0x3C ^ 3] == 'D' && rom[0x3D ^ 3] == 'O';
    overclock_cost = (rom[0x3C ^ 3] == 'O' && rom[0x3D ^ 3] == 'F')
            || (rom[0x3C ^ 3] == 'D' && rom[0x3D ^ 3] == 'Q')
            || (rom[0x3C ^ 3] == 'S' && rom[0x3D ^ 3] == 'C') ? 32
        : (rom[0x3C ^ 3] == 'H' && rom[0x3D ^ 3] == '5')
            || (rom[0x3C ^ 3] == 'B' && rom[0x3D ^ 3] == 'R') ? 21 : 8;
    power_on(1);
    pak_format();
    if (cart_flash) memset(g.save, 0xFF, cart_flash);
    loaded = 1;
    return EMU_OK;
}

/* The reset button leaves RDRAM as it was (games tell by a word there that
 * they were restarted); a power cycle clears it. The cartridge's save and
 * the Controller Pak survive both. */
EMU_EXPORT void emu_reset(u32 hard) {
    if (!loaded) return;
    memcpy(state_new->save, g.save, sizeof g.save);
    if (!hard) memcpy(state_new->ram, g.ram, sizeof g.ram);
    power_on(hard);
    memcpy(g.save, state_new->save, sizeof g.save);
}

/* What the host reads from the controllers. It counts from the next frame. */
EMU_EXPORT void emu_set_input(u32 port, u32 buttons) {
    if (port < 4) pending_input[port] = buttons;
}
EMU_EXPORT void emu_set_stick(u32 port, s32 x, s32 y) {
    if (port < 4) {
        pending_stick[port][0] = x;
        pending_stick[port][1] = y;
    }
}

/* From the player's button order to the controller's. X is the Z trigger. */
static u32 pad_bits(u32 b) {
    static const u16 map[16] = { 0x0800, 0x0400, 0x0200, 0x0100, 0x8000, 0x4000, 0x2000, 0,
                                 0x0020, 0x0010, 0x1000, 0,      0x0008, 0x0004, 0x0002, 0x0001 };
    u32 i, out = 0;
    for (i = 0; i < 16; i++) if (b & (1u << i)) out |= map[i];
    return out;
}

/* Overclock, a host setting like the channel volumes (not machine state):
 * the CPU's speed in percent, 100 to 400. Its instructions take that much
 * less time. The RSP is sped up as much: some games write over a picture list
 * once it should have been read, and S.C.A.R.S. stops if the CPU gets there
 * first. So are the controllers: Daikatana loads its next screen over code that
 * is still waiting for them. Drawing, the cartridge and emptying the data cache
 * keep their speed.
 *
 * Donkey Kong 64 gets the extra speed only while no timer is about to go off.
 * It runs its sound 6 ms after a picture, by a timer, and starts a song from
 * its main program, which on the console gets there after that. Faster, it
 * gets there first, and the sound program running halfway through leaves the
 * song stopped: the game starts it over and over (the DK Rap's music came 10
 * seconds after its words at 200%). At normal speed until the timer, things
 * keep their order.
 *
 * It starts 3 seconds after power-on, as some games start only when things
 * happen in the usual order. BattleTanx and Xena stop when faster, and NHL
 * Breakaway 98 and 99 time one step in whole microseconds and divide by that:
 * faster than 125% it takes none.
 *
 * Off Road Challenge always runs at normal speed. It draws no more pictures
 * when faster, but from 115% it starts sounds quicker than it ends them, until
 * a race is all noise. Donald Duck: Goin' Quackers always runs at normal speed
 * too. It marks an animation when it draws the same step of it twice, which
 * happens from about 30 pictures a second, and a marked animation doesn't tell
 * Donald's script that it has ended. After the talk with Gyro at the start,
 * where the console draws 20, he then stood still for good, from 125% on.
 * Starshot does too: two of its threads change its count of unfinished
 * pictures with nothing to keep them apart, and in 3 of 20 runs at 150% a
 * step was lost and it waited for ever, with the screen black.
 * Nagano Winter Olympics '98 goes up to 150%: past that its sound program can
 * lose its place and stop. So does Milo's Astro Lanes: it adds sparks with
 * every step it draws and stops with "MINI OUT" when it has 299 of them. The
 * most seen is 86 at normal speed, 132 at 150% and 299 at 200%. */
EMU_EXPORT void emu_set_overclock(u32 percent) {
    percent = percent < 100 ? 100 : percent > 400 ? 400 : percent;
    cost_wanted = (s32)((3200 + percent / 2) / percent);
}

/* What each port holds: 0 no controller, 1 a controller, 2 with a Controller
 * Pak (port 1 only: there is one), 3 with a Rumble Pak, 4 with a Transfer
 * Pak (n64_gbpak.c). */
EMU_EXPORT void emu_set_accessory(u32 port, u32 kind) {
    if (port < 4 && kind <= PORT_GAME_BOY)
        n64_accessory[port] = (u8)(port && kind == PORT_PAK ? PORT_BARE : kind);
}
/* 4 if any port has a motor to run. */
EMU_EXPORT u32 emu_cart_extras(void) {
    u32 i;
    for (i = 0; loaded && i < 4; i++) if (n64_accessory[i] == PORT_RUMBLE) return 4;
    return 0;
}
static s64 frame_time;
/* How much a port's motor ran in the last frame, 0 to 255. */
EMU_EXPORT u32 emu_port_rumble(u32 port) {
    const s64 ran = g.rumble_ran[port & 3];
    return frame_time <= 0 ? 0 : ran >= frame_time ? 255 : (u32)(ran * 255 / frame_time);
}

/* One frame is one field: until the video chip starts the next. */
EMU_EXPORT void emu_run_frame(void) {
    u32 i, field;
    if (!loaded) return;
    for (i = 0; i < 4; i++) {
        g.input[i] = pad_bits(pending_input[i]);
        g.stick[i][0] = (s8)pending_stick[i][0];
        g.stick[i][1] = (s8)pending_stick[i][1];
        g.rumble_since[i] = g.now;
        g.rumble_ran[i] = 0;
    }
    n64_audio_frames = 0;
    frame_time = g.now;
    field = g.vi_field;
    while (g.vi_field == field) {
        /* The CPU runs up to the next event, but not for long at a time while
         * the RSP is running, and then the RSP catches up. */
        s64 start = g.now, next = NEVER, slice;
        for (i = 0; i < EV_COUNT; i++) if (g.ev[i] < next) next = g.ev[i];
        if (next <= start) {
            for (i = 0; i < EV_COUNT; i++) if (g.ev[i] <= start) run_event(i);
            continue;
        }
        slice = next - start;
        if (slice > ((g.sp_status & 1) ? 50000 : 768)) slice = (g.sp_status & 1) ? 50000 : 768;
        g.now = start + slice;
        g.left = (s32)slice * 32;
        cpu_cost = (overclock_waits && g.ev[EV_COMPARE] - start < TIMER_NEAR)
                || start < OVERCLOCK_FROM
            ? 32
            : cost_wanted;
        if (cpu_cost < overclock_cost) cpu_cost = overclock_cost;
        cpu_interrupt();
        cpu_run(cpu_cost);
        g.now -= g.left >> 5;
        g.left = 0;
        if (!(g.sp_status & 1)) {
            g.sp_credit += (s32)(g.now - start) * 64 / cpu_cost;
            g.sp_credit = rsp_run(g.sp_credit / 3) * 3 + g.sp_credit % 3;
        }
    }
    for (i = 0; i < 4; i++) {
        if (g.rumble_on[i]) g.rumble_ran[i] += g.now - g.rumble_since[i];
        if (n64_accessory[i] != PORT_RUMBLE) g.rumble_on[i] = 0;
    }
    frame_time = g.now - frame_time;
    ai_sync(g.now);
    if (sound_volume != 256) for (i = 0; i < n64_audio_frames * 2; i++) {
        s32 v = n64_audio[i] * (s32)sound_volume >> 8;
        n64_audio[i] = (s16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    vi_draw();
}

/* The picture, the sound and the save memory, for the player. */
EMU_EXPORT u8 *emu_video_buffer(void) { return (u8 *)n64_picture; }
EMU_EXPORT u32 emu_video_width(void) { return N64_W; }
EMU_EXPORT u32 emu_video_height(void) { return n64_height; }
EMU_EXPORT u32 emu_video_interlaced(void) { return n64_interlaced; }
EMU_EXPORT u32 emu_video_pitch(void) { return N64_W * 4; }
EMU_EXPORT s16 *emu_audio_buffer(void) { return n64_audio; }
EMU_EXPORT u32 emu_audio_frames(void) { return n64_audio_frames; }
/* The games mix their own sound, so there is one channel. */
EMU_EXPORT u32 emu_audio_channel_count(void) { return 1; }
EMU_EXPORT const char *emu_audio_channel_name(u32 i) { return i ? "" : "Sound"; }
EMU_EXPORT void emu_audio_channel_volume(u32 i, u32 v) { if (!i) sound_volume = v > 512 ? 512 : v; }
EMU_EXPORT u8 *emu_save_ram(void) { return g.save; }
EMU_EXPORT u32 emu_save_ram_size(void) { return loaded ? cart_save_size() + 0x8000 : 0; }
/* ---- Save states: the N64 struct, and RDRAM's ninth bits packed ---- */

EMU_EXPORT u32 emu_state_max_size(void) { return state_max; }
EMU_EXPORT u8 *emu_state_buffer(void) { return state_buf; }

EMU_EXPORT u32 emu_state_save(void) {
    EmuStateWriter w;
    u8 *p;
    u32 i;
    if (!loaded) { emu_fail(EMU_ERR_NOT_LOADED, "No game loaded."); return 0; }
    emu_state_begin(&w, state_buf, state_max, info.system_id, N64_STATE_VERSION);
    emu_state_chunk(&w, "ROMH", rom_hash, sizeof rom_hash);
    emu_state_chunk(&w, "N64 ", &g, sizeof g);
    emu_state_layout(&w, "N64 ");
    p = emu_state_reserve(&w, "NINT", NINTH_BYTES);
    /* Four pairs of bits to a byte. */
    if (p) for (i = 0; i < NINTH_BYTES; i++) {
        u32 v = *(const u32 *)(n64_ninth + i * 4);
        p[i] = (u8)((v & 3) | (v >> 6 & 12) | (v >> 12 & 48) | (v >> 18 & 192));
    }
    return emu_state_end(&w);
}

/* Values used as array indexes, sizes or loop ends must be in range. */
static u32 state_ok(const N64 *s) {
    u32 i;
    if (s->now < 0 || s->left || s->pc & 3 || s->npc & 3 || s->sp_pc > 0xFFC || s->sp_npc > 0xFFC
        || (s->sp_pc | s->sp_npc) & 3)
        return 0;
    if (s->dp_cmd_len > 44 || s->ai_count > 2 || s->ai_carry > 1 || s->ai_dram >= N64_RAM
        || s->ai_addr[0] >= N64_RAM || s->ai_addr[1] >= N64_RAM || s->ai_size[0] > 0x40000
        || s->ai_size[1] > 0x40000)
        return 0;
    if (s->vi[2] > 0xFFF || s->vi[6] > 0x3FF || s->vi[7] > 0x1FFFFF || s->vi_field > 1
        || s->flash_off > 0xFFFF * 128 || s->flash_mode > 3)
        return 0;
    if (s->sp_credit < -4000000 || s->sp_dma_end > s->now + N64_CLOCK
        || s->sp_dma_next > s->sp_dma_end || s->sp_credit > 4 || s->vi_start > s->now + N64_CLOCK
        || s->vi_start < s->now - (s64)N64_CLOCK)
        return 0;
    if (s->pi_latch_end > s->now + N64_CLOCK || s->writes_end > (s->now + N64_CLOCK) * 32
        || s->ai_done < 0)
        return 0;
    for (i = 0; i < 4; i++) if (s->rumble_since[i] > s->now) return 0;
    for (i = 0; i < EV_COUNT; i++)
        if (s->ev[i] != NEVER
            && (s->ev[i] < s->now - (s64)N64_CLOCK || s->ev[i] > s->now + 0x400000000ll))
            return 0;
    for (i = 0; i < 8; i++) {
        const Tile *t = &s->tile[i];
        if (t->fmt > 7 || t->size > 3 || t->line > 0x1FF || t->tmem > 0x1FF || t->pal > 15
            || (t->cs | t->ms | t->ct | t->mt) > 1
            || (t->mask_s | t->shift_s | t->mask_t | t->shift_t) > 15
            || (t->sl | t->tl | t->sh | t->th) > 0xFFF)
            return 0;
    }
    return s->ci_size <= 3 && s->ci_width <= 1024 && s->count_half <= 1
        && s->wired_at <= s->now + N64_CLOCK && s->ti_width <= 1024 && s->ti_size <= 3
        && (s->ci_addr | s->zi_addr | s->ti_addr) <= 0xFFFFFF && s->sc_xh <= 0xFFF
        && s->sc_yh <= 0xFFF && s->sc_xl <= 0xFFF && s->sc_yl <= 0xFFF;
}

/* Loads the state in the buffer. Nothing changes unless all of it is good. */
EMU_EXPORT s32 emu_state_load(u32 size) {
    EmuStateReader r;
    const u8 *hash, *ninth;
    u32 i;
    s32 rc;
    if (!loaded) return emu_fail(EMU_ERR_NOT_LOADED, "No game loaded.");
    if (size > state_max) return emu_fail(EMU_ERR_STATE, "Save state is too large.");
    rc = emu_state_open(&r, state_buf, size, info.system_id);
    if (rc) return rc;
    rc = emu_state_version(&r, N64_STATE_VERSION_OLDEST, N64_STATE_VERSION);
    if (rc) return rc;
    hash = emu_state_need(&r, "ROMH", sizeof rom_hash);
    ninth = emu_state_need(&r, "NINT", NINTH_BYTES);
    if (!hash || !ninth) return emu_fail(EMU_ERR_STATE, "Save state is missing data.");
    if (memcmp(hash, rom_hash, sizeof rom_hash) != 0)
        return emu_fail(EMU_ERR_STATE, "Save state is for a different game.");
    rc = emu_state_values(&r, "N64 ", state_new, sizeof g);
    if (rc) return rc;
    if (!state_ok(state_new)) return emu_fail(EMU_ERR_STATE, "Save state is damaged.");
    memcpy(&g, state_new, sizeof g);
    for (i = 0; i < NINTH_BYTES; i++) {
        u32 v = ninth[i];
        *(u32 *)(n64_ninth + i * 4) = (v & 3) | (v & 12) << 6 | (v & 48) << 12 | (v & 192) << 18;
    }
    cpu_state_loaded();
    rsp_imem_changed();
    rdp_state_loaded();
    return EMU_OK;
}

/* ---- Cheats (see emu_common.h) ----
 * Memory is kept in swapped words here: the byte at an address is found at
 * address ^ 3 (emu_ram_swapped tells the host). */
EMU_EXPORT u32 emu_ram_swapped(void) { return 3; }
EMU_EXPORT u32 emu_ram_count(void) { return loaded ? 1 : 0; }
EMU_EXPORT u32 emu_ram_address(u32 i) { (void)i; return 0x80000000u; }
EMU_EXPORT u32 emu_ram_size(u32 i) { (void)i; return N64_RAM; }
EMU_EXPORT u8 *emu_ram_find(u32 address) {
    u32 p = address & 0x1FFFFFFFu;
    if (!loaded || p >= N64_RAM || (address >= 0x20000000u && address >> 30 != 2)) return 0;
    return &g.ram[p ^ 3];
}
EMU_EXPORT u32 emu_rom_patch(u32 address, u32 value, s32 compare) {
    u32 off = (address & 0x1FFFFFFFu) - 0x10000000u;
    if (!loaded || off >= rom_size) return 0;
    if (compare >= 0 && rom[off ^ 3] != (u32)compare) return 0;
    return emu_patch_byte(rom + (off ^ 3), value);
}

/* ---- Test tools only ---- */
/* Registers and memory addresses by number. */
EMU_EXPORT u32 n64_debug(u32 what) {
    switch (what) {
    case 0: return g.pc;
    case 1: return g.sp_status;
    case 2: return g.vi[1];
    case 3: return g.vi[0];
    case 4: return g.cp0_status;
    case 5: return g.cp0_cause;
    case 6: return g.mi_intr;
    case 7: return g.mi_mask;
    case 8: return g.sp_pc;
    case 9: return (u32)g.cp0_epc;
    case 10: return cic;
    case 20: return (u32)g.imem;
    case 21: return (u32)g.dmem;
    case 22: return (u32)g.ram;
    case 23: return (u32)g.sr;
    case 29: return (u32)g.vi;
    case 30: return g.vi_field;
    case 28: return (u32)g.r;
    case 24: return g.cp0_compare;
    case 25: return g.count_base + (u32)((g.now + g.count_half) >> 1);
    case 26: return (u32)(g.ev[EV_COMPARE] >> 1);
    case 27: return (u32)(g.now >> 1);
    /* For tests/n64_draw.mjs: the drawing with and without n64_rdp_four.h. */
    case 31: return (u32)n64_ninth;
    case 32: rdp_one_by_one = 1; return 0;
    case 33: return rdp_fours;
    }
    /* carry out the drawing commands from 600000 to here */
    if (what >= 0x1000 && what < N64_RAM) {
        g.dp_status &= ~1u; g.dp_cur = 0x600000; g.dp_end = what & ~7u;
        rdp_run();
    }
    return 0;
}
