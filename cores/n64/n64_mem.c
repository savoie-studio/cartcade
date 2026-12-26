/*
 * n64_mem.c — the memory map outside RDRAM: the registers of the MI, PI,
 * RI, SI, VI and AI, their transfers, and the timed events.
 *
 * Transfers move their data at once and finish (with their interrupt)
 * after the time they would have taken.
 */
#include "n64.h"
#include <wasm_simd128.h>

s16 n64_audio[N64_AUDIO_MAX * 2];
u32 n64_audio_frames;

/* ---- interrupts and events ---- */

/* Tells the CPU whether any interrupt the game allows is waiting. */
static void mi_update(void) {
    if (g.mi_intr & g.mi_mask) g.cp0_cause |= 0x400; else g.cp0_cause &= ~0x400u;
    if (cpu_int_pending()) end_slice();
}
void mi_raise(u32 bits) { g.mi_intr |= bits; mi_update(); }
void mi_clear(u32 bits) { g.mi_intr &= ~bits; mi_update(); }

/* Puts an event at a time. If that is before the running slice's end, the slice
 * ends early. */
void set_event(u32 which, s64 when) {
    g.ev[which] = when;
    if (g.left > 0 && when < g.now) end_slice();
}

/* ---- video timing ---- */

static u32 vi_clock(void) {
    /* The TV type follows from the number of lines the game asks for. */
    return g.vi[6] > 550 ? N64_VI_PAL : N64_VI_NTSC;
}
/* Half lines in a field, and a usual number until the game has set one. */
u32 vi_lines_half(void) {
    u32 n = (g.vi[6] & 0x3FF) + 1;
    return n < 100 ? 525 : n;
}
/* One field, in CPU cycles. */
s64 vi_field_time(void) {
    u32 h = (g.vi[7] & 0xFFF) + 1;
    if (h < 2000) h = 3094;
    return (s64)((u64)h * vi_lines_half() * N64_CLOCK / 2 / vi_clock());
}
/* The half line the picture is at (VI_V_CURRENT). Its lowest bit is the
 * field. */
static u32 vi_current(void) {
    s64 t = time_now() - g.vi_start, f = vi_field_time();
    u32 l;
    if (t < 0 || !g.vi[6]) return 0;                /* not counting yet */
    l = (u32)((u64)t * vi_lines_half() / (u64)f);
    if (l >= vi_lines_half()) l = vi_lines_half() - 1;
    return (l & ~1u) | ((g.vi[0] & 0x40) ? g.vi_field : 0);
}
/* Sets the next video interrupt, at the line the game chose. */
static void vi_schedule(void) {
    u32 line = g.vi[3] & 0x3FF, n = vi_lines_half();
    s64 f = vi_field_time(), when;
    if (line >= n) { set_event(EV_VI, NEVER); return; }
    when = g.vi_start + f * (line & ~1u) / n;
    if (when <= time_now()) when += f;
    set_event(EV_VI, when);
}
/* A video register. Only the bits each really has are kept. */
static void vi_write(u32 n, u32 v) {
    static const u32 mask[14] = {0x1FFFF, 0xFFFFFF, 0xFFF, 0x3FF, 0, 0x3FFFFFFF, 0x3FF, 0x1F0FFF,
        0x0FFF0FFF, 0x03FF03FF, 0x03FF03FF, 0x03FF03FF, 0x0FFF0FFF, 0x0FFF0FFF};
    if (n >= 14) return;
    if (n == 4) { mi_clear(INT_VI); return; }
    if (g.vi[n] == (v & mask[n])) return;
    /* The first picture starts a little later, so the first interrupt (most
     * games ask for line 2) comes after about 7 milliseconds. FIFA Soccer 64
     * needs more than 2, to ask for the controllers first, and Olympic Hockey
     * 98 stops if it comes at 4, before its first picture's commands are
     * ready. Every length tried from 5 to 13 suits both. */
    if (n == 6 && !g.vi[6]) g.vi_start = time_now() + 700000;
    g.vi[n] = v & mask[n];
    if (n == 6 || n == 7) { set_event(EV_FRAME, g.vi_start + vi_field_time()); vi_schedule(); }
    if (n == 3) vi_schedule();
}

/* ---- sound ---- */

/* Samples a second the game asked for. */
static u32 ai_rate(void) {
    u32 r = vi_clock() / (g.ai_dacrate + 1);
    return r < 2000 ? 2000 : r > 96000 ? 96000 : r;
}

/* The AI counts the low 13 bits of its address and carries into the upper
 * ones only as it fetches the next word. So a buffer that ends on an 8 KB
 * boundary moves the next one, whose address was already written, 8 KB on.
 * Nintendo's library makes up for it by passing an address 8 KB too low. */
static u32 ai_moved(u32 a, u32 carry) { return carry ? (a + 0x2000) & (N64_RAM - 1) : a; }
static u32 ai_ends_even(void) { return !((g.ai_addr[0] + g.ai_size[0]) & 0x1FFF); }

/* The game's samples become ours by a filter: a sinc under a Kaiser window
 * over the last 24, in 128 steps between two samples and a line between the
 * steps. Straight lines between the samples themselves would dull high notes
 * and leave false tones. */
#define AI_TAPS 24
#define AI_STEPS 128
static float ai_filter[AI_STEPS + 1][AI_TAPS];

static double bessel(double x) {            /* I0 */
    double t = 1, r = 1;
    u32 i;
    for (i = 1; i < 40; i++) { t *= x / 2 / i * (x / 2 / i); r += t; }
    return r;
}
static double sinc(double x) {              /* sin(pi x) / (pi x), for |x| <= 12 */
    const double pi = 3.14159265358979323846;
    const s32 n = (s32)(x < 0 ? x - 0.5 : x + 0.5);
    const double y = (x - n) * pi;          /* within a quarter turn */
    double t = y, r = y;
    u32 i;
    if (x * x < 1e-12) return 1;
    for (i = 3; i < 24; i += 2) { t *= -y * y / (i * (i - 1)); r += t; }
    return (n & 1 ? -r : r) / (pi * x);
}
/* Fills ai_filter: a set of weights for each step, adding up to 1. */
static void ai_make_filter(void) {
    u32 s, k;
    for (s = 0; s <= AI_STEPS; s++) {
        double w[AI_TAPS], sum = 0;
        for (k = 0; k < AI_TAPS; k++) {
            const double d = (double)k - (AI_TAPS / 2 - 1) - (double)s / AI_STEPS,
                         e = d / (AI_TAPS / 2);
            w[k] = e * e >= 1 ? 0 : sinc(d) * bessel(6.2 * __builtin_sqrt(1 - e * e));
            sum += w[k];
        }
        for (k = 0; k < AI_TAPS; k++) ai_filter[s][k] = (float)(w[k] / sum);
    }
}

/* The next sample enters the filter's window. */
static void ai_hear(s32 l, s32 r) {
    memmove(g.ai_past[0], g.ai_past[1], sizeof g.ai_past - sizeof g.ai_past[0]);
    g.ai_past[AI_TAPS - 1][0] = g.ai_last[0] = (s16)l;
    g.ai_past[AI_TAPS - 1][1] = g.ai_last[1] = (s16)r;
}
/* Takes the buffer's samples up to number n. */
static void ai_feed(u32 n) {
    if (n > g.ai_fed + AI_TAPS) g.ai_fed = n - AI_TAPS;
    for (; g.ai_fed < n; g.ai_fed++) {
        const u32 v = RAM32((g.ai_addr[0] + g.ai_fed * 4) & (N64_RAM - 4));
        ai_hear((s16)(v >> 16), (s16)v);
    }
}
/* One output sample, left and right side by side. */
static void ai_level(s16 *out, float at) {
    const u32 step = at < AI_STEPS ? (u32)at : AI_STEPS - 1;
    const float *a = ai_filter[step], *b = ai_filter[step + 1];
    const v128_t part = wasm_f32x4_splat(at - (float)step);
    v128_t sum = wasm_f32x4_const_splat(0);
    u32 k;
    for (k = 0; k < AI_TAPS; k += 4) {
        const v128_t w0 = wasm_v128_load(a + k),
                     w = wasm_f32x4_add(
                         w0, wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(b + k), w0), part));
        const v128_t v = wasm_v128_load(g.ai_past[k]);
        sum = wasm_f32x4_add(sum,
            wasm_f32x4_mul(wasm_f32x4_convert_i32x4(wasm_i32x4_extend_low_i16x8(v)),
                wasm_i32x4_shuffle(w, w, 0, 0, 1, 1)));
        sum = wasm_f32x4_add(sum,
            wasm_f32x4_mul(wasm_f32x4_convert_i32x4(wasm_i32x4_extend_high_i16x8(v)),
                wasm_i32x4_shuffle(w, w, 2, 2, 3, 3)));
    }
    sum = wasm_f32x4_nearest(wasm_f32x4_add(sum, wasm_i32x4_shuffle(sum, sum, 2, 3, 0, 1)));
    sum = wasm_i32x4_trunc_sat_f32x4(sum);
    wasm_v128_store32_lane(out, wasm_i16x8_narrow_i32x4(sum, sum), 0);
}

/* Makes the output samples due up to `when`. */
void ai_sync(s64 when) {
    s64 due = (s64)((u64)when * (N64_AUDIO_RATE / 250) / (N64_CLOCK / 250));
    u32 rate = ai_rate();
    if (ai_filter[0][AI_TAPS / 2 - 1] == 0) ai_make_filter();
    while (g.ai_done < due) {
        s64 t = (s64)((u64)g.ai_done * (N64_CLOCK / 250) / (N64_AUDIO_RATE / 250));
        float at = 0;                               /* how far past the newest sample, in steps */
        if (g.ai_count && t >= g.ai_began && g.ai_size[0] >= 4) {
            const u64 pos = (u64)(t - g.ai_began) * rate;
            const u32 i = (u32)(pos / N64_CLOCK), n = g.ai_size[0] / 4;
            ai_feed(i < n ? i + 1 : n);
            at = (float)(u32)(pos % N64_CLOCK) * ((float)AI_STEPS / N64_CLOCK);
            /* nothing to play: settle to silence */
        } else ai_hear(g.ai_last[0] * 63 / 64, g.ai_last[1] * 63 / 64);
        if (n64_audio_frames < N64_AUDIO_MAX) {
            ai_level(n64_audio + n64_audio_frames * 2, at);
            n64_audio_frames++;
        }
        g.ai_done++;
    }
}

/* Starts the waiting buffer, and tells the game there is room for another. */
static void ai_begin(s64 when) {
    g.ai_addr[0] = ai_moved(g.ai_addr[0], g.ai_carry);
    g.ai_carry = 0;
    g.ai_fed = 0;
    g.ai_began = when;
    g.ai_took = (s64)((u64)(g.ai_size[0] / 4) * N64_CLOCK / ai_rate());
    set_event(EV_AI, when + g.ai_took);
    mi_raise(INT_AI);
}
/* Bytes still to play (AI_LENGTH). */
static u32 ai_left(void) {
    s64 l;
    if (!g.ai_count) return 0;
    l = g.ai_began + g.ai_took - time_now();
    if (l <= 0) return 0;
    return (u32)((u64)l * g.ai_size[0] / (u64)(g.ai_took ? g.ai_took : 1)) & ~7u;
}
static u32 ai_read(u32 n) {
    if (n == 3)
        return (g.ai_count > 1 ? 0x80000001u : 0) | (g.ai_count ? 0x40000000u : 0) | 0x01100000u
               | (g.ai_control & 1) << 25;
    return ai_left();
}

/* Writing a length queues a buffer of sound to play. */
static void ai_write(u32 n, u32 v) {
    switch (n) {
    case 0: g.ai_dram = v & 0xFFFFF8; break;                /* DRAM_ADDR */
    case 1:                                                 /* LENGTH */
        v &= 0x3FFF8;
        if (g.ai_count < 2) {
            if (!v) break;
            ai_sync(time_now());
            g.ai_addr[g.ai_count] = g.ai_dram;
            g.ai_size[g.ai_count] = v;
            if (!g.ai_count++) ai_begin(time_now());
        }
        break;
    case 2: g.ai_control = v & 1; break;                    /* CONTROL */
    case 3: mi_clear(INT_AI); break;                        /* STATUS */
    case 4: ai_sync(time_now()); g.ai_dacrate = v & 0x3FFF; break; /* DACRATE */
    case 5: g.ai_bitrate = v & 0xF; break;                  /* BITRATE */
    }
}

/* ---- cartridge transfers ---- */

/* The bus settings give the length, plus 60 processor cycles for each further
 * 128 bytes, which go to memory together. Within 2% of the times measured on
 * a console for 1 to 383 bytes (github.com/rasky/n64_pi_dma_test, data/).
 * The overclock shortens it too: Extreme-G XG2 uses pictures before they are
 * there if only the processor is faster. */
static s64 pi_time(u32 cart, u32 len) {
    u32 *d = &g.pi_dom[(cart >= 0x08000000u && cart < 0x10000000u) || cart < 0x06000000u ? 4 : 0];
    u32 pages = len / (4u << (d[2] & 15)) + 1;
    u64 rcp = (u64)(len / 2) * (d[1] + 1 + d[3] + 1) + (u64)pages * (d[0] + 1 + 14);
    return ((s64)(rcp * 3 / 2) + 40 + (len - 1) / 128 * 60) * cpu_cost / 32;
}

/* A byte of the game. Past its end, the bus gives back the address. */
static inline u8 cart_byte(u32 off) {
    return off < rom_size ? rom[off ^ 3] : (u8)((off & ~1u) >> ((off & 1) ? 0 : 8));
}

/* From the cartridge to a memory address that isn't a multiple of eight, or
 * an odd number of bytes. The chip moves blocks of up to 128 bytes, and uses
 * the first to get in step with the memory. It then stops writing too early,
 * by as many bytes as it started late. Returns where it stopped. */
static u32 pi_dma_uneven(u32 off, u32 dram, u32 len) {
    u32 first = 1, limit = 128, i;
    while (len) {
        u32 late = dram & 7, block = limit - late, page = 0x800 - (dram & 0x7FF), n, put;
        if (block > page) block = page;
        n = len < block ? len : block;
        put = (n + 1) & ~1u;
        if (first) {
            if ((n & 1) && late + n != 127) put = n;
            put = put > late ? put - late : 0;
        }
        for (i = 0; i < put; i++) RAM8((dram + i) & (N64_RAM - 1)) = cart_byte(off + i);
        /* Starting in the last eight bytes of a 2 KB row, the next block is
         * short too. */
        limit = first && page <= 8 ? 128 - late : 128;
        off += (n + 1) & ~1u;
        dram = (dram + put + 7) & ~7u;
        len -= n;
        first = 0;
    }
    return dram;
}

/* A transfer between RDRAM and the cartridge or its save memory. to_ram is 1
 * for reads, and becomes 2 for those pi_dma_uneven() has done. */
static void pi_dma(u32 to_ram, u32 len) {
    u32 cart = g.pi_cart & ~1u, dram = g.pi_dram & (N64_RAM - 2), end = 0, i;

    if (to_ram && cart >= 0x10000000u && cart < 0x1FC00000u && ((len & 1) || (dram & 7))) {
        end = pi_dma_uneven(cart - 0x10000000u, dram, len);
        len = (len + 1) & ~1u;
        to_ram = 2;
    }
    if (len & 1) len++;
    if (to_ram == 1) {
        if (cart >= 0x10000000u && cart < 0x1FC00000u) {
            u32 off = cart - 0x10000000u;
            if (!((off | dram | len) & 3) && off + len <= rom_size && dram + len <= N64_RAM)
                memcpy(g.ram + dram, rom + off, len);
            else for (i = 0; i < len; i++) RAM8((dram + i) & (N64_RAM - 1)) = cart_byte(off + i);
        } else if (cart >= 0x08000000u && cart < 0x10000000u) save_dma_read(cart, dram, len);
        else
            for (i = 0; i < len; i++)
                RAM8((dram + i) & (N64_RAM - 1)) = (u8)(((cart + i) & ~1u) >> ((i & 1) ? 0 : 8));
    } else if (!to_ram && cart >= 0x08000000u && cart < 0x10000000u)
        save_dma_write(cart, dram, len);
    g.pi_cart = (cart + len + 1) & ~1u;
    g.pi_dram = (to_ram == 2 ? end : (dram + len + 7) & ~7u) & (N64_RAM - 1);
    g.pi_status |= 1;
    set_event(EV_PI, time_now() + pi_time(cart, len));
}

static u32 pi_read(u32 n) {
    switch (n) {
    case 0: return g.pi_dram;                               /* DRAM_ADDR */
    case 1: return g.pi_cart;                               /* CART_ADDR */
    case 2: case 3: return 0x7F;                            /* RD_LEN, WR_LEN */
    /* STATUS */
    case 4:
        return g.pi_status | (g.pi_latched && time_now() < g.pi_latch_end ? 2 : 0)
            | (g.mi_intr & INT_PI ? 8 : 0);
    default: return n < 13 ? g.pi_dom[n - 5] : 0;
    }
}

/* Writing a length starts a transfer from or to the cartridge. */
static void pi_write(u32 n, u32 v) {
    static const u8 mask[4] = { 0xFF, 0xFF, 0x0F, 0x03 };
    switch (n) {
    case 0: g.pi_dram = v & 0xFFFFFE; break;                /* DRAM_ADDR */
    case 1: g.pi_cart = v & ~1u; break;                     /* CART_ADDR */
    case 2: pi_dma(0, (v & 0xFFFFFF) + 1); break;           /* RD_LEN */
    case 3: pi_dma(1, (v & 0xFFFFFF) + 1); break;           /* WR_LEN */
    case 4:                                                 /* STATUS */
        if (v & 1) { g.pi_status = 0; set_event(EV_PI, NEVER); }
        if (v & 2) mi_clear(INT_PI);
        break;
    default: if (n < 13) g.pi_dom[n - 5] = v & mask[(n - 5) & 3];
    }
}

/* ---- the serial interface ---- */

/* A transfer between RDRAM and the PIF's memory. Reading it runs the commands
 * there first. */
static void si_dma(u32 to_ram) {
    u32 a = g.si_dram & (N64_RAM - 8), i, time = 6100;
    if (to_ram) {
        time = pif_run();
        for (i = 0; i < 64; i++) RAM8((a + i) & (N64_RAM - 1)) = g.pif_ram[i];
    } else for (i = 0; i < 64; i++) g.pif_ram[i] = RAM8((a + i) & (N64_RAM - 1));
    g.si_status |= 1;
    set_event(EV_SI, time_now() + time * (u32)cpu_cost / 32);
}

/* ---- MI ---- */

static u32 mi_read(u32 n) {
    switch (n) {
    case 0: return g.mi_mode;                               /* MODE */
    case 1: return 0x02020102;                              /* VERSION */
    case 2: return g.mi_intr;                               /* INTERRUPT */
    default: return g.mi_mask;
    }
}
/* MODE and MASK take pairs of bits: one clears a setting, the other sets it. */
static void mi_write(u32 n, u32 v) {
    u32 i;
    if (n == 0) {
        g.mi_mode = (g.mi_mode & ~0x7Fu) | (v & 0x7F);
        if (v & 0x80) g.mi_mode &= ~0x80u;
        if (v & 0x100) g.mi_mode |= 0x80;
        if (v & 0x200) g.mi_mode &= ~0x100u;
        if (v & 0x400) g.mi_mode |= 0x100;
        if (v & 0x800) mi_clear(INT_DP);
        if (v & 0x1000) g.mi_mode &= ~0x200u;
        if (v & 0x2000) g.mi_mode |= 0x200;
    } else if (n == 3) {
        for (i = 0; i < 6; i++) {
            if (v & (1u << (i * 2))) g.mi_mask &= ~(1u << i);
            if (v & (2u << (i * 2))) g.mi_mask |= 1u << i;
        }
        mi_update();
    }
}

/* ---- the map ---- */

/* Every address but RDRAM, a word at a time. */
u32 io_read(u32 a) {
    u32 n = (a >> 2) & 15;
    if (a >= 0x10000000u && a < 0x1FC00000u) {
        u32 off = a - 0x10000000u;
        if (g.pi_latched) { g.pi_latched = 0; if (time_now() < g.pi_latch_end) return g.pi_latch; }
        if (off < rom_size) return *(const u32 *)(rom + off);
        return (off & 0xFFFE) << 16 | ((off & 0xFFFE) + 2);
    }
    if (a < 0x03F00000u) return 0;
    switch (a >> 20) {
    case 0x3F:
        /* RDRAM, as a console was seen to answer */
        return n == 0 ? 0xB4190010 : n == 2 ? 0x2B3B1A0B : n == 6 ? 0x101C0A04 : 0;
    case 0x40:                                              /* RSP: memory, PC, registers */
        if (a < 0x04040000u) return BSWAP32(*(u32 *)((a & 0x1000 ? g.imem : g.dmem) + (a & 0xFFC)));
        if (a >= 0x04080000u) return n == 0 ? g.sp_pc : 0;
        return sp_reg_read(n & 7);
    case 0x41: return dp_reg_read(n & 7);                   /* RDP */
    case 0x43: return mi_read(n & 3);                       /* MI */
    case 0x44: return n == 4 ? vi_current() : n < 14 ? g.vi[n] : 0; /* VI */
    case 0x45: return ai_read(n);                           /* AI */
    case 0x46: return pi_read(n);                           /* PI */
    case 0x47: return g.ri[n & 7];                          /* RI */
    case 0x48: /* SI */
        return n == 0 ? g.si_dram : n == 6 ? g.si_status | (g.mi_intr & INT_SI ? 0x1000 : 0) : 0;
    }
    if (a >= 0x1FC007C0u && a < 0x1FC00800u) {
        const u8 *p = g.pif_ram + (a - 0x1FC007C0u);
        return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
    }
    if (a >= 0x05000000u && a < 0x10000000u) return cart_read(a);
    return 0;
}

/* The same for writes. */
void io_write(u32 a, u32 v) {
    u32 n = (a >> 2) & 15;
    if (a >= 0x05000000u && a < 0x1FC00000u) {
        if (a < 0x10000000u) cart_write(a, v);
        else if (!g.pi_latched || time_now() >= g.pi_latch_end) {
            g.pi_latch = v;
            g.pi_latched = 1;
            g.pi_latch_end = time_now() + 400;
        }
        return;
    }
    if (a < 0x03F00000u) return;
    switch (a >> 20) {
    case 0x3F: g.rdram_reg[n] = v; return;                  /* RDRAM */
    case 0x40:                                              /* RSP: memory, PC, registers */
        if (a < 0x04040000u) {
            *(u32 *)((a & 0x1000 ? g.imem : g.dmem) + (a & 0xFFC)) = BSWAP32(v);
            if (a & 0x1000) rsp_imem_changed();
        } else if (a >= 0x04080000u) {
            if (n == 0) {
                g.sp_pc = v & 0xFFC;
                g.sp_npc = (g.sp_pc + 4) & 0xFFC;
            }
        } else sp_reg_write(n & 7, v);
        return;
    case 0x41: dp_reg_write(n & 7, v); return;              /* RDP */
    case 0x43: mi_write(n & 3, v); return;                  /* MI */
    case 0x44: vi_write(n, v); return;                      /* VI */
    case 0x45: ai_write(n, v); return;                      /* AI */
    case 0x46: pi_write(n, v); return;                      /* PI */
    case 0x47: g.ri[n & 7] = v; return;                     /* RI */
    case 0x48:                                              /* SI */
        if (n == 0) g.si_dram = v & 0xFFFFF8;
        else if (n == 1) si_dma(1);
        else if (n == 4) si_dma(0);
        else if (n == 6) mi_clear(INT_SI);
        return;
    }
    if (a >= 0x1FC007C0u && a < 0x1FC00800u) {
        u8 *p = g.pif_ram + (a - 0x1FC007C0u);
        p[0] = (u8)(v >> 24);
        p[1] = (u8)(v >> 16);
        p[2] = (u8)(v >> 8);
        p[3] = (u8)v;
        if (a == 0x1FC007FCu) pif_run();
        g.si_status |= 1;
        set_event(EV_SI, time_now() + 6000);
    }
}

/* Carries out an event that is due. */
void run_event(u32 which) {
    s64 when = g.ev[which];
    g.ev[which] = NEVER;
    switch (which) {
    case EV_VI: g.ev[EV_VI] = when + vi_field_time(); mi_raise(INT_VI); break;
    case EV_FRAME:
        g.vi_start = when;
        g.vi_field ^= 1;
        if (g.dp_open) g.dp_open = 2;
        g.ev[EV_FRAME] = when + vi_field_time();
        break;
    case EV_COMPARE:
        g.cp0_cause |= 0x8000;
        g.ev[EV_COMPARE] = when + 0x200000000ll;
        break;
    case EV_AI:
        ai_sync(when);
        ai_feed(g.ai_size[0] / 4);
        g.ai_carry = ai_ends_even();
        g.ai_addr[0] = g.ai_addr[1];
        g.ai_size[0] = g.ai_size[1];
        if (--g.ai_count) ai_begin(when);
        break;
    case EV_PI: g.pi_status &= ~1u; mi_raise(INT_PI); break;
    case EV_SI: g.si_status &= ~1u; mi_raise(INT_SI); break;
    case EV_DP: mi_raise(INT_DP); break;
    }
}

/* The registers as the console's startup leaves them. */
void mem_reset(void) {
    u32 i;
    for (i = 0; i < EV_COUNT; i++) g.ev[i] = NEVER;
    g.ri[0] = 0xE;
    g.ri[1] = 0x40;
    g.ri[3] = 0x14;
    g.ri[4] = 0x63634;
    g.vi[3] = 0x3FF;
    g.ev[EV_FRAME] = vi_field_time();
}
