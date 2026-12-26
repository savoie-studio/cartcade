/* famicom_disk.h: the Famicom Disk System's drive and RAM adapter.
 *
 * The adapter holds 32 KiB of RAM at $6000, 8 KiB for patterns, the console
 * maker's BIOS at $E000, a timer, the drive's registers and a sound channel
 * (famicom_disk_sound.h). Written from the NESdev wiki's pages on the disk
 * system, and from what the BIOS itself waits for.
 *
 * A side of a disk is one long track, read from its start each time. It is
 * kept here as the bytes that pass the head: a gap of zeros, a mark ($80), a
 * block and its checksum, then the next gap. Disk files leave out the gaps,
 * marks and checksums, so the tracks are made from the file at load, and the
 * file's form of a side is made again from its track after a game writes. */

#define FDS_SIDE 65500        /* a side in a disk file */
#define FDS_TRACK 0x14000     /* a side as it passes the head: about 7 seconds */
#define FDS_SIDES_MAX 8
#define FDS_FIRST_GAP 3537    /* 28,300 bits before the first block */
#define FDS_GAP 122           /* 976 bits between blocks */
#define FDS_SETTLE 335        /* bytes that pass before a started drive is ready: 28 ms */
#define FDS_NO_DISK 0xFF
#define FDS_HOOK 0xE445       /* where the BIOS starts to check which side is in */

/* Set by the adapter before a disk is loaded: its sides as tracks, one after
 * the other. */
static u8 *fds_tracks;
static u8 fds_bios[0x2000], fds_bios_ok, fds_hook_ok;
static u32 fds_sides, fds_file_start;
static u8 fds_written;        /* sides that differ from the file, a bit each */
static u8 fds_image_old;      /* sides whose track is newer than the saved image */
static u8 fds_auto = 1;       /* sides change by themselves, a host setting */

static u8 fds_enable, fds_control, fds_ext;   /* $4023, $4025 and $4026 */
static u16 fds_timer_reload, fds_timer;
static u8 fds_timer_control, fds_timer_irq;
static u8 fds_byte_flag, fds_byte_irq, fds_write_data, fds_read_data;
static u16 fds_crc, fds_byte_at;              /* checksum; time to the next byte */
static u8 fds_crc_bad, fds_in_block;
static u32 fds_head, fds_wait;                /* place on the track; bytes until ready */
static u8 fds_at_end;
/* The side in the drive, the one on its way in, and the frames until then. */
static u8 fds_side, fds_next_side, fds_swap_wait;
/* Frames in which the game looked whether a disk is in, with the drive off:
 * how many in a row, the first and the last. */
static u8 fds_polls;
static u32 fds_poll_start, fds_poll_frame;
static u8 fds_swapped;                        /* a side was tried since the last load */

/* The checksum with one more byte: CRC-16, lowest bit first. */
static u16 fds_crc_add(u16 crc, u8 byte) {
    crc ^= byte;
    for (u32 i = 0; i < 8; i++) crc = (u16)(crc & 1 ? crc >> 1 ^ 0x8408 : crc >> 1);
    return crc;
}

/* The length of the block at `at`, 0 if none starts there. `size` is the file
 * size of the last header, kept from block to block. */
static u32 fds_block_length(const u8 *at, u32 left, u32 *size) {
    u32 n = at[0] == 1 ? 56 : at[0] == 2 ? 2 : at[0] == 3 ? 16 : at[0] == 4 ? 1 + *size : 0;
    if (n > left) return 0;
    if (at[0] == 3) *size = at[13] | (u32)at[14] << 8;
    return n;
}

static u8 *fds_track(u32 side) { return fds_tracks + side * FDS_TRACK; }

/* Makes a side's track from its form in a disk file. Anything after the last
 * block goes in as one more, or a copy check that looks there would fail. */
static void fds_make_track(u32 side, const u8 *image) {
    u8 *track = fds_track(side);
    u32 blocks = 0, used = 0, size = 0, n, end = FDS_SIDE, at = FDS_FIRST_GAP;
    while (used < FDS_SIDE && (n = fds_block_length(image + used, FDS_SIDE - used, &size))) {
        used += n;
        blocks++;
    }
    while (end > used && !image[end - 1]) end--;
    /* A side with very many files gets shorter gaps. */
    u32 gap = (FDS_TRACK - FDS_FIRST_GAP - end) / (blocks + 1) - 3;
    if (gap > FDS_GAP) gap = FDS_GAP;
    mem_zero(track, FDS_TRACK);
    size = 0;
    for (u32 from = 0; from < end; from += n) {
        u16 crc = fds_crc_add(0, 0x80);
        n = from < used ? fds_block_length(image + from, FDS_SIDE - from, &size) : end - from;
        track[at++] = 0x80;
        for (u32 i = 0; i < n; i++) crc = fds_crc_add(crc, track[at++] = image[from + i]);
        track[at++] = (u8)crc;
        track[at++] = (u8)(crc >> 8);
        at += gap;
    }
}

/* Makes a disk file's form of a side from its track: every block up to the
 * first that isn't whole. Returns 0, with nothing changed, if the first isn't. */
static u32 fds_read_track(u32 side, u8 *image) {
    const u8 *track = fds_track(side);
    u32 at = 0, used = 0, size = 0, n;
    for (;;) {
        while (at < FDS_TRACK && !track[at]) at++;
        if (at + 3 >= FDS_TRACK || track[at++] != 0x80) break;
        n = fds_block_length(track + at, FDS_TRACK - at - 2, &size);
        if (!n || n > FDS_SIDE - used) break;
        u16 crc = fds_crc_add(0, 0x80);
        for (u32 i = 0; i < n + 2; i++) crc = fds_crc_add(crc, track[at + i]);
        if (crc) break;
        if (!used) mem_zero(image, FDS_SIDE);
        mem_copy(image + used, track + at, n);
        used += n;
        at += n + 2;
    }
    return used;
}

/* Whether a file is a disk: with the usual 16-byte header, or without. */
static u8 fds_is_disk(u32 len) {
    static const char name[16] = "\x01*NINTENDO-HVC*";
    fds_file_start = rom_input[0] == 'F' && rom_input[1] == 'D' && rom_input[2] == 'S'
                             && rom_input[3] == 0x1A
                         ? 16
                         : 0;
    if (fds_file_start) return 1;
    if (len < 15) return 0;
    for (u32 i = 0; i < 15; i++)
        if (rom_input[i] != (u8)name[i]) return 0;
    return 1;
}

static void fds_irq(void) { mapper_irq = fds_timer_irq | fds_byte_irq; }

/* The motor turns and the head isn't held at the start. */
static u8 fds_running(void) { return (fds_control & 3) == 1; }
static u8 fds_ready(void) {
    return fds_running() && fds_side != FDS_NO_DISK && !fds_wait && !fds_at_end;
}

/* $4025. A stopped drive lets the head go back to the start. */
static void fds_set_control(u8 val) {
    u8 ran = fds_running();
    fds_control = val;
    if (!fds_running()) {
        fds_head = 0;
        fds_at_end = 0;
    } else if (!ran)
        fds_wait = FDS_SETTLE;
    if (!(val & 0x40)) {
        fds_byte_flag = fds_crc_bad = fds_in_block = 0;
        fds_crc = 0;
    }
    if ((val & 0xC0) != 0xC0) fds_byte_irq = 0;
    set_mirror(val & 8 ? 0 : 1);
}

/* Power on or reset: the registers, not the disk. */
static void fds_reset(void) {
    fds_enable = fds_ext = 0;
    fds_timer_reload = fds_timer = 0;
    fds_timer_control = fds_timer_irq = 0;
    fds_byte_irq = fds_write_data = fds_read_data = 0;
    fds_byte_at = 0;
    fds_wait = 0;
    fds_polls = 0;
    fds_poll_start = fds_poll_frame = 0;
    fds_swapped = 0;
    fds_set_control(0x06);
    fds_sound_reset();
}

/* A byte passes the head. */
static void fds_byte(void) {
    u8 moving = fds_running() && fds_side != FDS_NO_DISK, live = fds_ready(), byte = 0;
    u8 *at = live ? fds_track(fds_side) + fds_head : 0;
    if (fds_control & 4) {
        byte = live ? *at : 0;
    } else if (fds_control & 0x40) {
        /* Writing: the byte the game left here, or the checksum. */
        byte = fds_control & 0x10 ? (u8)fds_crc : fds_write_data;
        fds_crc = fds_control & 0x10 ? fds_crc >> 8 : fds_crc_add(fds_crc, byte);
    }
    if (live && !(fds_control & 4) && *at != byte) {
        *at = byte;
        fds_written |= 1 << fds_side;
        fds_image_old |= 1 << fds_side;
    }
    if (live && ++fds_head == FDS_TRACK) {
        fds_at_end = 1;
        fds_wait = FDS_SETTLE;
    } else if (moving && fds_wait && !--fds_wait && fds_at_end) {
        fds_at_end = 0; /* back at the start */
        fds_head = 0;
    }
    if (!(fds_control & 0x40) || (!fds_running() && (fds_control & 4))) return;
    if (fds_control & 4) {
        fds_crc = fds_crc_add(fds_crc, byte);
        if (!fds_in_block && live) { /* zeros until the mark */
            fds_in_block = byte != 0;
            return;
        }
        if (fds_control & 0x10) fds_crc_bad = fds_crc != 0;
        fds_read_data = byte;
    }
    fds_byte_flag = 1;
    if (fds_control & 0x80) fds_byte_irq = 1;
    fds_irq();
}

/* The timer and the drive, once a CPU cycle. */
static void fds_tick(void) {
    if (fds_timer_control & 2) {
        if (!fds_timer) {
            fds_timer_irq = 1;
            fds_timer = fds_timer_reload;
            if (!(fds_timer_control & 1)) fds_timer_control = 0;
            fds_irq();
        } else
            fds_timer--;
    }
    /* A byte every 149 and a third cycles. */
    fds_byte_at += 3;
    if (fds_byte_at >= 448) {
        fds_byte_at -= 448;
        fds_byte();
    }
}

/* $4020 to $4026. */
static void fds_write(u16 addr, u8 val) {
    if (addr == 0x4020)
        fds_timer_reload = (u16)((fds_timer_reload & 0xFF00) | val);
    else if (addr == 0x4021)
        fds_timer_reload = (u16)((fds_timer_reload & 0xFF) | val << 8);
    else if (addr == 0x4023) {
        fds_enable = val;
        if (!(val & 1)) {
            fds_timer_control = fds_timer_irq = 0;
            fds_ext = 0x7F;
            fds_set_control(0x06);
        }
        fds_sound_on = val >> 1 & 1;
        if (!fds_sound_on) fds_sound_off();
    } else if (!(fds_enable & 1))
        return;
    else if (addr == 0x4022) {
        fds_timer_control = val & 3;
        if (val & 2)
            fds_timer = fds_timer_reload;
        else
            fds_timer_irq = 0;
    } else if (addr == 0x4024) {
        fds_write_data = val;
        fds_byte_flag = fds_byte_irq = 0;
    } else if (addr == 0x4025)
        fds_set_control(val);
    else if (addr == 0x4026)
        fds_ext = val;
    fds_irq();
}

/* The game itself looks whether a disk is in. Looks at most 45 frames apart
 * are one wait. */
static void fds_count_poll(void) {
    if (frame_count == fds_poll_frame) return;
    if (!fds_polls || frame_count - fds_poll_frame > 45) {
        fds_polls = 0;
        fds_poll_start = frame_count;
    }
    if (fds_polls < 255) fds_polls++;
    fds_poll_frame = frame_count;
}

/* The BIOS looks when it is about to load: a side on its way in goes in now. */
static void fds_bios_looks(void) {
    if (!fds_auto || !fds_swap_wait) return;
    fds_side = fds_next_side;
    fds_swap_wait = 0;
}

/* $4030 to $4033. */
static u8 fds_read(u16 addr) {
    u8 value;
    if (addr == 0x4030) {
        value = (u8)(fds_byte_flag << 7 | fds_at_end << 6 | fds_crc_bad << 4 | (fds_control & 8)
                     | fds_timer_irq);
        fds_timer_irq = 0;
        fds_irq();
        return value;
    }
    if (addr == 0x4031) {
        fds_byte_flag = fds_byte_irq = 0;
        fds_irq();
        return fds_read_data;
    }
    if (addr == 0x4032) {
        if (pc >= 0xE000)
            fds_bios_looks();
        else if (!fds_running())
            fds_count_poll();
        value = fds_side == FDS_NO_DISK ? 7 : fds_ready() ? 0 : 2;
        return (u8)((cpu_data_bus & 0xF8) | value);
    }
    return 0x80 | (fds_ext & 0x7F); /* the drive's battery is good */
}

/* Takes the disk out and puts a side in some time later: games wait to see
 * both. One that looks only now and then needs the disk out for longer. */
static void fds_swap(u32 side) {
    u32 slow = fds_polls && fds_poll_frame - fds_poll_start > fds_polls * 4u;
    fds_head = 0;
    fds_at_end = 0;
    fds_side = FDS_NO_DISK;
    fds_next_side = (u8)side;
    fds_swap_wait = slow ? 240 : 40;
    fds_polls = 0;
}

/* Before each frame. A game that keeps looking at the drive while it is off
 * waits for the disk to be turned over: out it comes, and the next side goes
 * in. If the game wanted another, fds_choose_side finds that one. Some games
 * look all the time without wanting anything, so a second try takes longer. */
static void fds_frame(void) {
    if (fds_swap_wait) {
        if (!--fds_swap_wait) {
            fds_side = fds_next_side;
            fds_polls = 0;
        }
        return;
    }
    if (!fds_auto || fds_sides < 2 || fds_side == FDS_NO_DISK) return;
    if (fds_polls < 3 || fds_poll_frame - fds_poll_start < (fds_swapped ? 600u : 40u)) return;
    fds_swap((fds_side + 1u) % fds_sides);
    fds_swapped = 1;
}

/* The BIOS is about to compare the disk's label with the ten bytes the game
 * gave it, $FF for any: puts the side with that label in. */
static void fds_choose_side(void) {
    u16 want = (u16)(cpu_ram[0] | cpu_ram[1] << 8);
    u32 start = fds_side == FDS_NO_DISK ? fds_next_side : fds_side;
    fds_polls = fds_swapped = 0;
    if (!fds_auto || start >= fds_sides) return;
    for (u32 k = 0; k < fds_sides; k++) {
        u32 side = (start + k) % fds_sides, i;
        const u8 *label = fds_track(side) + FDS_FIRST_GAP + 1 + 0x0F;
        for (i = 0; i < 10; i++) {
            u16 addr = (u16)(want + i);
            u8 byte = addr < 0x2000 ? cpu_ram[addr & 0x7FF]
                : addr >= 0xE000 ? fds_bios[addr & 0x1FFF]
                : addr >= 0x6000 ? mmc1_banked_ram[addr - 0x6000] : 0xFF;
            if (byte != 0xFF && byte != label[i]) break;
        }
        if (i < 10) continue;
        fds_side = (u8)side;
        fds_swap_wait = 0;
        return;
    }
}

/* Takes the BIOS from rom-sized memory; 0 if it isn't one. Every version has
 * the disk label's text in it, backwards. */
static u8 fds_take_bios(const u8 *data, u32 len) {
    static const char label[15] = "*CVH-ODNETNIN*";
    static const u8 hook[7] = { 0x20, 0xE3, 0xE6, 0xA2, 0x04, 0x86, 0x08 };
    u32 at, i;
    if (len != sizeof(fds_bios)) return 0;
    for (at = 0; at + 14 <= len; at++) {
        for (i = 0; i < 14 && data[at + i] == (u8)label[i]; i++);
        if (i == 14) break;
    }
    if (at + 14 > len || data[0x1FFD] < 0xE0) return 0;
    mem_copy(fds_bios, data, len);
    fds_hook_ok = 1;
    for (i = 0; i < sizeof(hook); i++)
        if (data[(FDS_HOOK & 0x1FFF) + i] != hook[i]) fds_hook_ok = 0;
    return fds_bios_ok = 1;
}
