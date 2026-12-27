/*
 * gb.h — Game Boy and Game Boy Color core: shared state and internal API.
 *
 * All machine state lives in one struct, GB, with no pointers in it, so a
 * save state is a straight copy of it. The ROM is kept outside it.
 */
#ifndef GB_CORE_H
#define GB_CORE_H

#include "../common/emu_common.h"
#include "../common/emu_sound.h"

#define GB_W 160
#define GB_H 144
#define GB_DOTS_PER_FRAME 70224u        /* 154 lines x 456 dots */
#define GB_CLOCK 4194304u               /* dots per second */
#define GB_AUDIO_RATE 48000u
#define GB_AUDIO_MAX 1700               /* stereo frames per video frame, with margin */
#define GB_CART_RAM_MAX 0x20000u
#define GB_RTC_BYTES 48

/* Interrupt bits in IF and IE. */
#define INT_VBLANK 0x01
#define INT_STAT   0x02
#define INT_TIMER  0x04
#define INT_SERIAL 0x08
#define INT_JOYPAD 0x10

/* MBC_HUC1: Hudson's HuC1. Its infrared mode (reads at $A000 show the
 * light sensor) is kept in mbc1_mode, which the HuC1 doesn't otherwise use. */
enum { MBC_NONE, MBC_1, MBC_2, MBC_3, MBC_5, MBC_HUC1,
       /* from MBC_7 on: gb_chips.c */
       MBC_7, MBC_HUC3, MBC_TAMA5, MBC_CAMERA, MBC_MMM01, MBC_6 };

/* An MBC6's memory, which is also its game save: 32 KiB of RAM, the 1 MiB
 * flash chip, the flash's hidden 256 bytes, and whether its first sector is
 * protected. */
#define MBC6_RAM 0x8000u
#define MBC6_FLASH 0x100000u
#define MBC6_BYTES (MBC6_RAM + MBC6_FLASH + 256 + 16)

#define GB_CAM_W 128
#define GB_CAM_H 112

typedef struct GBApu {
    /* Pulse 1 (with sweep) and pulse 2 */
    struct {
        u8 enabled, dac, duty, duty_pos, length_enable;
        u16 length, freq;
        s32 timer;
        u8 vol, env_init, env_up, env_period, env_timer;
    } sq[2];
    u8 sweep_period, sweep_negate, sweep_shift, sweep_timer, sweep_enabled, sweep_negated;
    u16 sweep_shadow;
    /* Wave */
    u8 w_enabled, w_dac, w_vol_code, w_pos, w_sample, w_length_enable;
    u16 w_length, w_freq;
    s32 w_timer;
    u8 wave_ram[16];
    /* Noise */
    u8 n_enabled, n_dac, n_length_enable, n_vol, n_env_init, n_env_up, n_env_period, n_env_timer;
    u8 n_shift, n_width7, n_divisor;
    u16 n_length, n_lfsr;
    s32 n_timer;
    /* Control */
    u8 power, nr50, nr51, fs_step;
    u8 regs[0x30];                 /* raw register bytes $FF10-$FF3F, for reads */
    /* Output */
    EmuSound out;
} GBApu;

/* Which console this is, kept apart from GB so that states from before
 * there was a choice still load (they have no MODL chunk). A monochrome
 * game on Color hardware runs in its compatibility mode: hw set, g.cgb 0. */
enum { HW_DMG, HW_CGB, HW_AGB };
typedef struct GBModel {
    u8 hw;                         /* HW_* */
    u8 boot;                       /* the boot ROM is mapped over the cartridge */
    u8 boot_add_b;                 /* a Color boot ROM standing in for the Advance's */
    u8 sgb;                        /* in a Super Game Boy (hw is HW_DMG) */
    u32 boot_crc;                  /* of the boot ROM while it is mapped, else 0 */
} GBModel;

/* The Super Game Boy (gb_sgb.c), saved only when it is the console. */
#define SGB_W 256
#define SGB_H 224
typedef struct Sgb {
    u8 packet[7 * 16];             /* the command coming in */
    u8 bits, packets, receiving, ready;
    u8 players, player;            /* controllers asked for; the one being read */
    u8 mask;                       /* 0 shown, 1 held, 2 black, 3 color 0 */
    u8 transfer, transfer_arg, transfer_wait;
    u8 plain;                               /* frames still to run without the overclock */
    u8 border, pad;                /* a border is shown */
    u8 split;                      /* 0 in states from before new_tiles and the rest */
    u8 fresh;                      /* tiles have come since the border was last changed */
    u8 border_wait;                /* frames until a border whose map came first is shown */
    u16 pal[4][4];
    u8 attr[360];                  /* the palette of each 8 x 8 cell */
    u8 screen[GB_W * GB_H / 4];    /* the picture's shades, 2 bits each */
    u8 stored_pal[4096], attr_files[45 * 90 + 46];
    u8 tiles[8192], map[0x700 + 0x100], border_pal[128];            /* the border shown */
    u8 new_tiles[8192], new_map[0x700 + 0x100], new_border_pal[128];     /* the one coming in */
} Sgb;

typedef struct GB {
    /* CPU */
    u8 a, f, b, c, d, e, h, l;
    u16 sp, pc;
    u8 ime, ime_pending, halted, halt_bug, stopped;
    /* System */
    u8 cgb;                        /* running in Color mode (all Color features on) */
    u8 double_speed, key1;
    u16 div;                       /* internal 16-bit divider; DIV is its high byte */
    /* tima_state: 1 = overflowed, reload next cycle; 2 = reloading */
    u8 tima, tma, tac, tima_state;
    u8 ie, iflag;
    u8 joyp, buttons;              /* buttons: 1 = pressed; A B Select Start Right Left Up Down */
    u8 sb, sc, serial_bits;
    u8 undoc[4];                   /* $FF72-$FF75 */
    /* Memory */
    u8 wram[0x8000];
    u8 vram[0x4000];
    u8 oam[0xA0];
    u8 hram[0x7F];
    u8 wram_bank, vram_bank;
    /* OAM DMA */
    u8 dma_reg, dma_active, dma_delay, dma_index, dma_byte;
    u16 dma_src;
    /* CGB HDMA */
    u16 hdma_src, hdma_dst;
    u8 hdma_len, hdma_hblank, hdma_request;
    /* CGB palettes */
    u8 bg_pal[64], obj_pal[64], bcps, ocps, opri;
    /* PPU */
    u8 lcdc, stat, scy, scx, ly, lyc, bgp, obp0, obp1, wy, wx;
    u8 mode, stat_line, lyc_flag, window_line, wy_hit, lcd_on_line, first_frame;
    u8 oam_lock, vram_lock;        /* OAM / VRAM locked just before mode 2 / mode 3 */
    u8 line_sprites[50], line_sprite_count;   /* this line's OAM scan: Y X tile attr index */
    u16 dot, mode3_end;           /* ly is the internal line, 0-153 */
    /* Cartridge */
    u8 mbc, ram_enable, ram_bank, mbc1_mode, bank_hi, mbc1_multicart;
    u16 rom_bank, rom0_bank;       /* rom0_bank: what $0000 shows (MMM01; 0 for others) */
    u8 has_battery, has_rtc;
    u32 cart_ram_size;             /* RAM only; the clock's 48 bytes follow it */
    u8 cart_ram[GB_CART_RAM_MAX + GB_RTC_BYTES];
    u8 rtc_latch_prev;
    u32 rtc_dots;                  /* dots toward the clock's next second */
    /* The rarer cartridge chips (gb_chips.c) */
    /* second enable, mode or chosen register; MMM01: a game is mapped */
    u8 chip_on;
    u8 chip_reg[16];               /* HuC3: command, answer, address; TAMA5, MMM01: its registers */
    u8 clock_seconds;              /* HuC3: seconds in the current minute */
    u8 tilt_ready;
    u16 tilt_x, tilt_y;            /* MBC7: the latched reading */
    u8 ee_pins, ee_out, ee_step, ee_op, ee_bits, ee_unlocked;   /* MBC7: its EEPROM */
    u16 ee_shift, ee_addr;
    u8 cam_reg[0x36];              /* Game Boy Camera: the sensor's registers */
    u32 cam_left;                  /* dots until the capture is done */
    struct {                       /* MBC6 */
        /* for each window: ROM or flash bank, which, RAM bank */
        u8 rom[2], from_flash[2], ram[2];
        u8 flash_on, unlocked;     /* flash enable; sector 0 and the hidden bytes can be written */
        u8 step, command, mode;    /* how far a command has come, and what the flash shows */
        u8 count, page[128];       /* bytes to program */
        u32 last;                  /* where the last of them goes */
    } mbc6;
    u8 has_rumble, rumble_on;      /* MBC5 with a motor */
    u32 rumble_dots;               /* dots the motor ran this frame */
    /* Sound */
    GBApu apu;
    /* Frame */
    u32 frame_dots;
    u8 frame_done;
} GB;

extern GB g;
extern GBModel gm;
extern const u8 *gb_boot;              /* the boot ROM in use, and its size */
extern u32 gb_boot_size;
/* The picture: output, not machine state, so save states don't carry it.
 * Fully redrawn each frame while the screen is on, and blanked when it is
 * switched off or a state is loaded. */
extern u8 gb_framebuffer[GB_W * GB_H * 4];
extern const u8 *gb_rom;
/* the 32 KiB that hold the header: the start, or an MMM01's menu */
extern const u8 *gb_header;
extern u32 gb_rom_size, gb_rom_banks;
extern u16 gb_channel_volume[4];       /* 0-512, 256 = normal */
extern s16 gb_audio[GB_AUDIO_MAX * 2];
extern u32 gb_audio_frames;
extern u8 gb_serial_log[4096];
extern u32 gb_serial_len;
extern u32 gb_debug_ld_b_b;             /* times LD B,B ran (test tools only) */
extern u8 gb_debug_snapshot[6];          /* B C D E H L when it first ran */

/* gb_bus.c */
u8   bus_read(u16 addr);               /* no timing: raw view (used by DMA) */
void bus_write(u16 addr, u8 val);
u8   cpu_read(u16 addr);               /* one M-cycle, then the read */
void cpu_write(u16 addr, u8 val);
void cpu_idle(void);                   /* one internal M-cycle */
void cpu_sleep(void);                  /* one, or as many as nothing happens in */
void time_settle(void);                /* brings the divider, picture and clocks up to the CPU */
u32  time_owed(void);                  /* dots it hasn't counted yet */
void rom_map_clear(void);              /* the ROM banks may have changed */
void gb_reset_io(void);
void gb_boot_done(void);              /* the boot ROM switched itself off */
void gb_set_buttons(u8 pressed);
extern u32 gb_clock_held;               /* the host keeps the clock (fast forward) */
u32  gb_advance_clock(u32 seconds);     /* 0 if the cartridge has no clock */
/* gb_sgb.c */
extern Sgb sgb;
extern u8 sgb_framebuffer[SGB_W * SGB_H * 4];
extern u32 sgb_players_buttons[4];
void sgb_reset(void);
void sgb_joypad_write(u8 before, u8 lines);
void sgb_frame_end(void);
void sgb_draw(void);
void sgb_state_loaded(void);
u32  sgb_state_ok(const Sgb *s);
/* gb_chips.c */
extern s32 gb_tilt_x, gb_tilt_y;
extern u8 gb_camera_image[GB_CAM_W * GB_CAM_H];
extern u8 *gb_mbc6_mem;               /* MBC6_BYTES */
u8   chip_read(u16 addr);               /* $A000-$BFFF; $4000-$7FFF of an MBC6 */
void chip_write(u16 addr, u8 v);        /* $0000-$7FFF and $A000-$BFFF */
void chip_tick(u32 dots);
void chip_reset(void);
void chip_advance_clock(u32 seconds);
void cart_reset(void);
void hdma_service(void);              /* H-Blank DMA block, when one is due */

/* gb_link.c */
extern u32 link_on;
u32  link_dots_left(void);
void link_begin(void);
u32  link_wait(void);
u32  link_waiting(void);
void link_reset(void);

/* gb_core.c: the parts of a frame, for emu_run_frame and emu_link_run */
void gb_frame_begin(void);
u32  gb_frame_over(void);
void gb_frame_end(void);

/* gb_cpu.c */
void cpu_reset(void);
void cpu_step(void);

/* gb_ppu.c */
void ppu_reset(void);
void ppu_tick(u32 dots);
u32  ppu_quiet_dots(void);
u8   ppu_read(u16 addr);
void ppu_write(u16 addr, u8 val);
int  ppu_vram_blocked(void);
int  ppu_oam_blocked(void);
int  ppu_vram_write_blocked(void);
int  ppu_oam_write_blocked(void);
void ppu_blank_frame(void);
void ppu_frame_begin(void);

/* gb_apu.c */
void apu_reset(int power_on);
void apu_sync(void);                   /* brings the sound up to date */
extern u32 apu_owed;                   /* dots it hasn't run yet */
void apu_div_event(void);              /* DIV-APU falling edge: frame sequencer */
u8   apu_read(u16 addr);
void apu_write(u16 addr, u8 val);

extern u32 oc_left, oc_percent;     /* overclock (gb_bus.c) */

#endif
