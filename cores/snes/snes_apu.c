/*
 * snes_apu.c — the sound unit: the SPC700 CPU, its timers and ports, and
 * the S-DSP that makes the sound.
 *
 * Original code, from public documentation (fullsnes, Anomie's DSP notes).
 * The sound CPU runs behind the main CPU and is caught up before the main
 * CPU touches a port (and at the end of each frame), so each sees the
 * other's writes in the right order. The boot program at $FFC0 is our own,
 * written for the same upload protocol as the console's.
 */
#include "snes.h"

#define A g.apu

s16 snes_audio[SNES_AUDIO_MAX * 2];
u32 snes_audio_frames;
u16 snes_channel_volume[8] = { 256, 256, 256, 256, 256, 256, 256, 256 };

/* Our boot program. Clears the direct page, signals $AA $BB on ports 0
 * and 1, then takes blocks: an address in ports 2-3, a mode in port 1
 * (0 = run from that address), and bytes counted 0, 1, 2... in port 0 with
 * the data in port 1. A count that jumps ahead starts the next block. */
static const u8 ipl[64] = {
    0xCD, 0xEF, 0xBD, 0xE8, 0x00, 0xC6, 0x1D, 0xD0,   /* FFC0 clear $01-$EF, SP = $EF */
    0xFC, 0x8F, 0xAA, 0xF4, 0x8F, 0xBB, 0xF5, 0x78,   /* FFC9 ready: $AA $BB */
    0xCC, 0xF4, 0xD0, 0xFB, 0xBA, 0xF6, 0xDA, 0x00,   /* FFCF wait for $CC; FFD4 next block */
    0xBA, 0xF4, 0xC4, 0xF4, 0xDD, 0x5D, 0xF0, 0x19,   /* echo, mode 0: run */
    0x8D, 0x00, 0x7E, 0xF4, 0xD0, 0xFC, 0xE4, 0xF5,   /* FFE0 wait for byte 0; FFE6 store */
    0xCB, 0xF4, 0xD7, 0x00, 0xFC, 0xD0, 0x02, 0xAB,
    0x01, 0x7E, 0xF4, 0xF0, 0xF1, 0x10, 0xFA, 0x2F,   /* FFF1 next byte, or a new block */
    0xDB, 0x1F, 0x00, 0x00, 0x00, 0x00, 0xC0, 0xFF,   /* FFF9 run; reset vector FFC0 */
};

/* ---------------------------------------------------------------- DSP */

/* Envelope and noise speeds: samples between two steps, for each 5-bit rate. */
static const u16 rate_period[32] = {
    0, 2048, 1536, 1280, 1024, 768, 640, 512, 384, 320, 256, 192, 160, 128, 96, 80,
    64, 48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1,
};

/* The interpolation weights: the chip's 512-entry table, computed. It is a
 * sinc under a Blackman window, with each four weights used together scaled
 * to add up to 2048. This formula is the one in ares; the measured table it is
 * checked against, value for value, is from fullsnes (tests/snes_gauss.py). */
static s16 gauss[512];
static u32 gauss_ready;

/* Sine, or cosine from `even` 1, by its series: for 0 <= x <= 2 pi, no libm. */
static double wave(double x, u32 even) {
    double t = even ? 1 : x, r = t;
    u32 i;
    for (i = even ? 2 : 3; i < 48; i += 2) { t *= -x * x / (i * (i - 1)); r += t; }
    return r;
}

static void gauss_init(void) {
    const double pi = 3.14159265358979323846;
    double w[512];
    u32 i, k;
    for (i = 0; i < 512; i++) {
        const double d = i + 0.5, turn = 2 * pi * d / 1023, c = wave(turn, 1);
        /* .42 + .5 cos t + .08 cos 2t */
        w[511 - i] = wave(pi * d * 1.28 / 1024, 0) / d * (0.34 + 0.5 * c + 0.16 * c * c);
    }
    for (i = 0; i < 128; i++) {
        const u32 at[4] = { i, 255 - i, 256 + i, 511 - i };
        const double sum = w[at[0]] + w[at[1]] + w[at[2]] + w[at[3]];
        for (k = 0; k < 4; k++) gauss[at[k]] = (s16)(w[at[k]] * 2048 / sum + 0.5);
    }
    gauss_ready = 1;
}

static s32 clamp16(s32 v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }

/* Whether something with this rate takes a step in this sample. */
static int rate_fires(u32 rate) {
    return rate && (A.env_counter % rate_period[rate]) == 0;
}

static u16 aram16(u32 a) { return (u16)(A.aram[a & 0xFFFF] | A.aram[(a + 1) & 0xFFFF] << 8); }

enum { ENV_RELEASE, ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN };

/* Decodes the next four samples of a voice's BRR data: 4 bits each, scaled by
 * the block's shift and added to a prediction from the last two samples (four
 * filters). After nine bytes comes the next block, or the loop point if this
 * was the last. */
static void decode_group(Voice *vc, u32 v) {
    u8 header = A.aram[vc->brr_addr];
    u32 shift = header >> 4, filter = (header >> 2) & 3, i;
    for (i = 0; i < 4; i++) {
        u8 byte = A.aram[(vc->brr_addr + vc->brr_offset + (i >> 1)) & 0xFFFF];
        s32 s = (i & 1) ? (s8)(byte << 4) >> 4 : (s8)byte >> 4;
        s32 p1 = vc->buf[(vc->buf_pos + 11) % 12] >> 1;
        s32 p2 = vc->buf[(vc->buf_pos + 10) % 12] >> 1;
        s = shift <= 12 ? (s << shift) >> 1 : (s < 0 ? -2048 : 0);
        switch (filter) {
        case 1: s += p1 + ((-p1) >> 4); break;
        case 2: s += (p1 << 1) + ((-(p1 * 3)) >> 5) - p2 + (p2 >> 4); break;
        case 3: s += (p1 << 1) + ((-(p1 * 13)) >> 6) - p2 + ((p2 * 3) >> 4); break;
        default: break;
        }
        vc->buf[vc->buf_pos] = (s16)(clamp16(s) * 2);
        vc->buf_pos = (u8)((vc->buf_pos + 1) % 12);
    }
    vc->brr_offset += 2;
    if (vc->brr_offset > 8) {
        u32 entry = ((u32)A.dsp[0x5D] << 8) + A.dsp[v * 16 + 4] * 4u;
        if (header & 1) {
            A.dsp[0x7C] |= (u8)(1u << v);
            vc->brr_addr = aram16(entry + 2);
            if (!(header & 2)) { vc->env_mode = ENV_RELEASE; vc->vol_env = 0; }
        } else {
            vc->brr_addr = (u16)(vc->brr_addr + 9);
        }
        vc->brr_offset = 1;
    }
}

/* Starts a voice at its sample's beginning, after a pause of 5 samples. */
static void key_on(Voice *vc, u32 v) {
    u32 entry = ((u32)A.dsp[0x5D] << 8) + A.dsp[v * 16 + 4] * 4u;
    vc->brr_addr = aram16(entry);
    vc->brr_offset = 1;
    vc->buf_pos = 0;
    memset(vc->buf, 0, sizeof vc->buf);
    vc->interp = 0;
    vc->vol_env = 0;
    vc->env_mode = ENV_ATTACK;
    vc->kon_delay = 5;
    A.dsp[0x7C] &= (u8)~(1u << v);
}

/* Moves a voice's volume one sample on: by ADSR, or by GAIN (a fixed level, or
 * a line or curve up or down). A released voice always fades by 8. */
static void envelope(Voice *vc, const u8 *r) {
    s32 env = vc->vol_env;
    u32 adsr1 = r[5], adsr2 = r[6], gain = r[7];
    if (vc->env_mode == ENV_RELEASE) {
        env -= 8;
    } else if (adsr1 & 0x80) {
        if (vc->env_mode == ENV_ATTACK) {
            u32 rate = (adsr1 & 15) * 2 + 1;
            if (rate_fires(rate)) env += rate == 31 ? 1024 : 32;
            if (env > 0x7FF) { env = 0x7FF; vc->env_mode = ENV_DECAY; }
        } else if (vc->env_mode == ENV_DECAY) {
            if (rate_fires(((adsr1 >> 4) & 7) * 2 + 16)) env -= ((env - 1) >> 8) + 1;
            if ((u32)(env >> 8) == (adsr2 >> 5)) vc->env_mode = ENV_SUSTAIN;
        } else {
            if (rate_fires(adsr2 & 31)) env -= ((env - 1) >> 8) + 1;
        }
    } else if (!(gain & 0x80)) {
        env = (s32)(gain & 0x7F) << 4;
    } else if (rate_fires(gain & 31)) {
        switch ((gain >> 5) & 3) {
        case 0: env -= 32; break;
        case 1: env -= ((env - 1) >> 8) + 1; break;
        case 2: env += 32; break;
        default: env += env < 0x600 ? 32 : 8; break;
        }
    }
    if (env < 0) env = 0;
    if (env > 0x7FF) env = 0x7FF;
    vc->vol_env = (u16)env;
}

/* Makes one stereo sample: key on and off, noise, the eight voices, and
 * echo. */
static void dsp_sample(void) {
    s32 sum_l = 0, sum_r = 0, echo_l = 0, echo_r = 0, prev_out = 0, out_l, out_r;
    u32 v, flg = A.dsp[0x6C];
    if (!gauss_ready) gauss_init();

    A.every_other ^= 1;
    if (A.every_other) {
        u8 kon = A.kon_latch;
        A.kon_latch = 0;
        for (v = 0; v < 8; v++) {
            if (kon & (1u << v)) key_on(&A.v[v], v);
            if (A.dsp[0x5C] & (1u << v)) A.v[v].env_mode = ENV_RELEASE;
        }
    }
    if (flg & 0x80) {
        for (v = 0; v < 8; v++) { A.v[v].env_mode = ENV_RELEASE; A.v[v].vol_env = 0; }
    }
    if (rate_fires(flg & 31)) {
        u32 n = A.noise;
        A.noise = (u16)((n >> 1) | (((n << 14) ^ (n << 13)) & 0x4000));
    }

    for (v = 0; v < 8; v++) {
        Voice *vc = &A.v[v];
        u8 *r = &A.dsp[v * 16];
        s32 out = 0;
        s32 pitch = (r[2] | r[3] << 8) & 0x3FFF;
        if (vc->kon_delay) {
            if (--vc->kon_delay == 0) {
                decode_group(vc, v);
                decode_group(vc, v);
                decode_group(vc, v);
            }
            r[8] = 0; r[9] = 0;
            vc->out = 0;
            prev_out = 0;
            continue;
        }
        if (v && (A.dsp[0x2D] & (1u << v))) pitch += ((prev_out >> 5) * pitch) >> 10;
        if (A.dsp[0x3D] & (1u << v)) {
            out = (s16)(A.noise << 1);
        } else {
            u32 frac = (vc->interp >> 4) & 0xFF, i = vc->buf_pos + (vc->interp >> 12);
            out = (gauss[255 - frac] * vc->buf[i % 12]) >> 11;
            out += (gauss[511 - frac] * vc->buf[(i + 1) % 12]) >> 11;
            out += (gauss[256 + frac] * vc->buf[(i + 2) % 12]) >> 11;
            out = (s16)out;
            out += (gauss[frac] * vc->buf[(i + 3) % 12]) >> 11;
            out = clamp16(out) & ~1;
        }
        envelope(vc, r);
        out = (out * vc->vol_env) >> 11;
        r[8] = (u8)(vc->vol_env >> 4);
        r[9] = (u8)(out >> 8);
        vc->out = out;
        prev_out = out;
        {
            s32 l = (out * (s8)r[0]) >> 7, rr = (out * (s8)r[1]) >> 7;
            l = (l * snes_channel_volume[v]) >> 8;
            rr = (rr * snes_channel_volume[v]) >> 8;
            sum_l = clamp16(sum_l + l);
            sum_r = clamp16(sum_r + rr);
            if (A.dsp[0x4D] & (1u << v)) {
                echo_l = clamp16(echo_l + l);
                echo_r = clamp16(echo_r + rr);
            }
        }
        if (pitch > 0x3FFF) pitch = 0x3FFF;
        if (pitch < 0) pitch = 0;
        {
            u32 pos = vc->interp + (u32)pitch;
            while (pos >= 0x4000) { pos -= 0x4000; decode_group(vc, v); }
            vc->interp = (u16)pos;
        }
    }
    A.env_counter = (A.env_counter + 1) % 30720;

    /* echo */
    {
        u32 base = ((u32)A.dsp[0x6D] << 8) + A.echo_pos, i;
        s32 fl = 0, fr = 0, wl, wr;
        A.fir_pos = (A.fir_pos + 1) & 7;
        A.fir_l[A.fir_pos] = (s16)((s16)aram16(base) >> 1);
        A.fir_r[A.fir_pos] = (s16)((s16)aram16(base + 2) >> 1);
        for (i = 0; i < 8; i++) {
            s32 c = (s8)A.dsp[i * 16 + 0x0F];
            fl += (A.fir_l[(A.fir_pos + 1 + i) & 7] * c) >> 6;
            fr += (A.fir_r[(A.fir_pos + 1 + i) & 7] * c) >> 6;
        }
        fl = clamp16(fl);
        fr = clamp16(fr);
        out_l = clamp16(((sum_l * (s8)A.dsp[0x0C]) >> 7) + ((fl * (s8)A.dsp[0x2C]) >> 7));
        out_r = clamp16(((sum_r * (s8)A.dsp[0x1C]) >> 7) + ((fr * (s8)A.dsp[0x3C]) >> 7));
        wl = clamp16(echo_l + ((fl * (s8)A.dsp[0x0D]) >> 7)) & ~1;
        wr = clamp16(echo_r + ((fr * (s8)A.dsp[0x0D]) >> 7)) & ~1;
        if (!(flg & 0x20)) {
            A.aram[base & 0xFFFF] = (u8)wl; A.aram[(base + 1) & 0xFFFF] = (u8)(wl >> 8);
            A.aram[(base + 2) & 0xFFFF] = (u8)wr; A.aram[(base + 3) & 0xFFFF] = (u8)(wr >> 8);
        }
        if (!A.echo_pos) A.echo_len = (A.dsp[0x7D] & 15) ? (u16)((A.dsp[0x7D] & 15) * 2048) : 4;
        A.echo_pos = (u16)(A.echo_pos + 4);
        if (A.echo_pos >= A.echo_len) A.echo_pos = 0;
    }
    if (flg & 0x40) out_l = out_r = 0;
    if (snes_audio_frames < SNES_AUDIO_MAX) {
        snes_audio[snes_audio_frames * 2] = (s16)out_l;
        snes_audio[snes_audio_frames * 2 + 1] = (s16)out_r;
        snes_audio_frames++;
    }
}

static u8 dsp_read(u32 addr) { return A.dsp[addr & 0x7F]; }

/* Any write to ENDX ($7C) clears it. KON ($4C) is remembered until the DSP
 * looks at it, every other sample. */
static void dsp_write(u32 addr, u8 v) {
    if (addr & 0x80) return;
    if (addr == 0x7C) { A.dsp[0x7C] = 0; return; }
    A.dsp[addr] = v;
    if (addr == 0x4C) A.kon_latch |= v;
}

/* ---------------------------------------------------------------- SPC700 */

/* The sound CPU's flags: negative, overflow, direct page 1, break, half carry,
 * interrupts, zero, carry. */
#define S_N 0x80
#define S_V 0x40
#define S_P 0x20
#define S_B 0x10
#define S_H 0x08
#define S_I 0x04
#define S_Z 0x02
#define S_C 0x01

/* The sound CPU's bus: RAM, but for the registers at $F0-$FF and, while
 * switched on, the boot program at $FFC0. */
static u8 rd(u16 a) {
    if ((a & 0xFFF0) == 0x00F0) {
        switch (a & 0xF) {
        case 2: return A.dsp_addr;
        case 3: return dsp_read(A.dsp_addr);
        case 4: case 5: case 6: case 7: return A.port_in[a & 3];
        case 8: case 9: return A.aram[a];
        case 0xD: case 0xE: case 0xF: {
            u8 v = A.timer_out[a - 0xFD];
            A.timer_out[a - 0xFD] = 0;
            return v;
        }
        default: return 0;
        }
    }
    if (a >= 0xFFC0 && (A.control & 0x80)) return ipl[a - 0xFFC0];
    return A.aram[a];
}

/* A write by the sound CPU. $F0-$FF are the ports to the main CPU, the
 * timers and the sound chip; the RAM below gets it too. */
static void wr(u16 a, u8 v) {
    if ((a & 0xFFF0) == 0x00F0) {
        switch (a & 0xF) {
        case 1: {
            u32 i;
            for (i = 0; i < 3; i++)
                if (!(A.control & (1u << i)) && (v & (1u << i))) {
                    A.timer_stage[i] = 0;
                    A.timer_out[i] = 0;
                }
            if (v & 0x10) A.port_in[0] = A.port_in[1] = 0;
            if (v & 0x20) A.port_in[2] = A.port_in[3] = 0;
            A.control = v;
            break;
        }
        case 2: A.dsp_addr = v; break;
        case 3: dsp_write(A.dsp_addr, v); break;
        case 4: case 5: case 6: case 7: A.port_out[a & 3] = v; break;
        case 0xA: case 0xB: case 0xC: A.timer_target[a - 0xFA] = v; break;
        default: break;
        }
    }
    A.aram[a] = v;
}

/* Program bytes, the direct page, the stack and the flags. */
static u8 fetch(void) { return rd(A.pc++); }
static u16 fetch16(void) { u8 lo = fetch(); return (u16)(lo | fetch() << 8); }
static u16 dp(u8 a) { return (u16)(((A.psw & S_P) ? 0x100 : 0) | a); }
static u16 rd_dp16(u8 a) { u8 lo = rd(dp(a)); return (u16)(lo | rd(dp((u8)(a + 1))) << 8); }
static void wr_dp16(u8 a, u16 v) { wr(dp(a), (u8)v); wr(dp((u8)(a + 1)), (u8)(v >> 8)); }
static void push(u8 v) { wr((u16)(0x100 | A.sp), v); A.sp--; }
static u8 pop(void) { A.sp++; return rd((u16)(0x100 | A.sp)); }
static void setf(u8 f, u32 on) { A.psw = on ? (u8)(A.psw | f) : (u8)(A.psw & ~f); }
static void nz(u32 v) { setf(S_N, v & 0x80); setf(S_Z, !(v & 0xFF)); }

/* The eight operations by number: OR, AND, EOR, CMP, ADC, SBC. */
static u8 alu(u32 op, u8 a, u8 b) {
    u32 r;
    switch (op) {
    case 0: r = a | b; nz(r); return (u8)r;
    case 1: r = a & b; nz(r); return (u8)r;
    case 2: r = a ^ b; nz(r); return (u8)r;
    case 3: /* CMP */
        r = (u32)a - b;
        setf(S_C, a >= b);
        nz(r);
        return a;
    case 5: b = (u8)~b; /* fall through: SBC is ADC of the complement */
    default:
        r = (u32)a + b + (A.psw & S_C);
        setf(S_V, ~(a ^ b) & (a ^ r) & 0x80);
        setf(S_H, (a ^ b ^ r) & 0x10);
        setf(S_C, r > 0xFF);
        nz(r);
        return (u8)r;
    }
}

/* Address for the ALU and MOV columns 4-7. */
static u16 ea47(u32 op) {
    u32 odd = op & 0x10;
    switch (op & 0xF) {
    case 4: return odd ? dp((u8)(fetch() + A.x)) : dp(fetch());
    case 5: { u16 a = fetch16(); return odd ? (u16)(a + A.x) : a; }
    case 6: return odd ? (u16)(fetch16() + A.y) : dp(A.x);
    default:
        if (!odd) return rd_dp16((u8)(fetch() + A.x));
        return (u16)(rd_dp16(fetch()) + A.y);
    }
}

/* Shifts and steps by number, on a byte. */
static u8 shift_op(u32 kind, u8 v) {
    u32 c = A.psw & S_C;
    switch (kind) {
    case 0: setf(S_C, v & 0x80); v = (u8)(v << 1); break;              /* ASL */
    case 1: setf(S_C, v & 0x80); v = (u8)((v << 1) | c); break;        /* ROL */
    case 2: setf(S_C, v & 1); v = (u8)(v >> 1); break;                 /* LSR */
    case 3: setf(S_C, v & 1); v = (u8)((v >> 1) | (c << 7)); break;    /* ROR */
    case 4: v = (u8)(v - 1); break;                                     /* DEC */
    default: v = (u8)(v + 1); break;                                    /* INC */
    }
    nz(v);
    return v;
}

/* Each instruction's length in cycles, without a taken branch's 2. */
static const u8 cycles[256] = {
    2,8,4,5,3,4,3,6,2,6,5,4,5,4,6,8,  2,8,4,5,4,5,5,6,5,5,6,5,2,2,4,6,
    2,8,4,5,3,4,3,6,2,6,5,4,5,4,5,4,  2,8,4,5,4,5,5,6,5,5,6,5,2,2,3,8,
    2,8,4,5,3,4,3,6,2,6,4,4,5,4,6,6,  2,8,4,5,4,5,5,6,5,5,4,5,2,2,4,3,
    2,8,4,5,3,4,3,6,2,6,4,4,5,4,5,5,  2,8,4,5,4,5,5,6,5,5,5,5,2,2,3,6,
    2,8,4,5,3,4,3,6,2,6,5,4,5,2,4,5,  2,8,4,5,4,5,5,6,5,5,5,5,2,2,12,5,
    3,8,4,5,3,4,3,6,2,6,4,4,5,2,4,4,  2,8,4,5,4,5,5,6,5,5,5,5,2,2,3,4,
    3,8,4,5,4,5,4,7,2,5,6,4,5,2,4,9,  2,8,4,5,5,6,6,7,4,5,5,5,2,2,6,3,
    2,8,4,5,3,4,3,6,2,4,5,3,4,3,4,3,  2,8,4,5,4,5,5,6,3,4,5,4,2,2,4,3,
};

/* Branches if cond, and returns the cycles that adds. */
static u32 rel_branch(u32 cond) {
    s8 o = (s8)fetch();
    if (cond) { A.pc = (u16)(A.pc + o); return 2; }
    return 0;
}

/* The address and bit of a "mem.bit" operand. */
static u16 bit_operand(u32 *bit) {
    u16 w = fetch16();
    *bit = w >> 13;
    return w & 0x1FFF;
}

/* The last 256 sound CPU instruction addresses (low 16 bits) with PSW, and
 * sound RAM, for test tools. */
static u32 debug_smp_trace[257];
EMU_EXPORT u32 *snes_debug_smp_trace(void) { return debug_smp_trace; }
EMU_EXPORT u8 *snes_debug_aram(void) { return A.aram; }

/* Runs one instruction and returns its cycles. Most opcodes follow a pattern,
 * handled by column first; the rest are one by one. */
static u32 smp_step(void) {
    u32 op, extra = 0;
    if (A.sleeping) return 2;
    debug_smp_trace[debug_smp_trace[256]++ & 255] = (u32)A.psw << 16 | A.pc;
    op = fetch();
    switch (op & 0xF) {
    case 0x1: {                                           /* TCALL */
        u16 v = (u16)(0xFFDE - (op >> 4) * 2);
        push((u8)(A.pc >> 8)); push((u8)A.pc);
        A.pc = (u16)(rd(v) | rd((u16)(v + 1)) << 8);
        return cycles[op];
    }
    case 0x2: {                                           /* SET1 / CLR1 */
        u16 a = dp(fetch());
        u8 m = (u8)(1u << (op >> 5));
        wr(a, (op & 0x10) ? (u8)(rd(a) & ~m) : (u8)(rd(a) | m));
        return cycles[op];
    }
    case 0x3: {                                           /* BBS / BBC */
        u8 v = rd(dp(fetch()));
        u32 set = (v >> (op >> 5)) & 1;
        return cycles[op] + rel_branch((op & 0x10) ? !set : set);
    }
    default: break;
    }
    if (op < 0xC0) {
        u32 col = op & 0xF, kind = op >> 5;
        if (col >= 4 && col <= 7) { A.a = alu(kind, A.a, rd(ea47(op))); return cycles[op]; }
        if (col == 8) {
            if (!(op & 0x10)) { A.a = alu(kind, A.a, fetch()); return cycles[op]; }
            {
                u8 imm = fetch();
                u16 a = dp(fetch());
                u8 r = alu(kind, rd(a), imm);
                if (kind != 3) wr(a, r);
                return cycles[op];
            }
        }
        if (col == 9) {
            u16 src, dst; u8 r;
            if (!(op & 0x10)) { src = dp(fetch()); dst = dp(fetch()); }
            else { src = dp(A.y); dst = dp(A.x); }
            { u8 s = rd(src); r = alu(kind, rd(dst), s); }
            if (kind != 3) wr(dst, r);
            return cycles[op];
        }
    } else if ((op & 0xF) >= 4 && (op & 0xF) <= 7) {
        u16 a = ea47(op);
        if (op < 0xE0) wr(a, A.a);
        else { A.a = rd(a); nz(A.a); }
        return cycles[op];
    }

    switch (op) {
    /* column 0 */
    case 0x00: break;                                                /* NOP */
    case 0x10: extra = rel_branch(!(A.psw & S_N)); break;            /* BPL */
    case 0x20: A.psw &= (u8)~S_P; break;                             /* CLRP */
    case 0x30: extra = rel_branch(A.psw & S_N); break;               /* BMI */
    case 0x40: A.psw |= S_P; break;                                  /* SETP */
    case 0x50: extra = rel_branch(!(A.psw & S_V)); break;            /* BVC */
    case 0x60: A.psw &= (u8)~S_C; break;                             /* CLRC */
    case 0x70: extra = rel_branch(A.psw & S_V); break;               /* BVS */
    case 0x80: A.psw |= S_C; break;                                  /* SETC */
    case 0x90: extra = rel_branch(!(A.psw & S_C)); break;            /* BCC */
    case 0xA0: A.psw |= S_I; break;                                  /* EI */
    case 0xB0: extra = rel_branch(A.psw & S_C); break;               /* BCS */
    case 0xC0: A.psw &= (u8)~S_I; break;                             /* DI */
    case 0xD0: extra = rel_branch(!(A.psw & S_Z)); break;            /* BNE */
    case 0xE0: A.psw &= (u8)~(S_V | S_H); break;                     /* CLRV */
    case 0xF0: extra = rel_branch(A.psw & S_Z); break;               /* BEQ */

    /* column 8 and 9, rows C-F */
    case 0xC8: alu(3, A.x, fetch()); break;                          /* CMP X,#i */
    case 0xD8: wr(dp(fetch()), A.x); break;                          /* MOV d,X */
    case 0xE8: A.a = fetch(); nz(A.a); break;                        /* MOV A,#i */
    case 0xF8: A.x = rd(dp(fetch())); nz(A.x); break;                /* MOV X,d */
    case 0xC9: wr(fetch16(), A.x); break;                            /* MOV a,X */
    case 0xD9: wr(dp((u8)(fetch() + A.y)), A.x); break;              /* MOV d+Y,X */
    case 0xE9: A.x = rd(fetch16()); nz(A.x); break;                  /* MOV X,a */
    case 0xF9: A.x = rd(dp((u8)(fetch() + A.y))); nz(A.x); break;    /* MOV X,d+Y */

    /* column A */
    /* OR1, AND1, EOR1, MOV1 C */
    case 0x0A: case 0x2A: case 0x4A: case 0x6A: case 0x8A: case 0xAA: {

        u32 bit; u16 a = bit_operand(&bit);
        u32 m = (rd(a) >> bit) & 1, c = A.psw & S_C;
        switch (op) {
        case 0x0A: c |= m; break;
        case 0x2A: c |= !m; break;
        case 0x4A: c &= m; break;
        case 0x6A: c &= !m; break;
        case 0x8A: c ^= m; break;
        default: c = m; break;
        }
        setf(S_C, c);
        break;
    }
    case 0xCA: {                                                     /* MOV1 m.b,C */
        u32 bit;
        u16 a = bit_operand(&bit);
        u8 v = rd(a);
        wr(a, (A.psw & S_C) ? (u8)(v | (1u << bit)) : (u8)(v & ~(1u << bit)));
        break;
    }
    case 0xEA: { /* NOT1 */
        u32 bit;
        u16 a = bit_operand(&bit);
        wr(a, (u8)(rd(a) ^ (1u << bit)));
        break;
    }
    case 0x1A: case 0x3A: {                                          /* DECW, INCW */
        u8 d = fetch(); u16 v = (u16)(rd_dp16(d) + (op == 0x3A ? 1 : -1));
        wr_dp16(d, v);
        setf(S_N, v & 0x8000);
        setf(S_Z, !v);
        break;
    }
    case 0x5A: {                                                     /* CMPW */
        u16 m = rd_dp16(fetch()), ya = (u16)(A.y << 8 | A.a);
        u32 r = (u32)ya - m;
        setf(S_C, ya >= m);
        setf(S_N, r & 0x8000);
        setf(S_Z, !(r & 0xFFFF));
        break;
    }
    case 0x7A: case 0x9A: {                                          /* ADDW, SUBW */
        u16 m = rd_dp16(fetch()), ya = (u16)(A.y << 8 | A.a);
        u32 r, sub = op == 0x9A;
        if (sub) m = (u16)~m;
        r = (u32)ya + m + sub;
        setf(S_V, ~(ya ^ m) & (ya ^ r) & 0x8000);
        setf(S_H, (ya ^ m ^ r) & 0x1000);
        setf(S_C, r > 0xFFFF);
        setf(S_N, r & 0x8000); setf(S_Z, !(r & 0xFFFF));
        A.a = (u8)r; A.y = (u8)(r >> 8);
        break;
    }
    case 0xBA: {                                                     /* MOVW YA,d */
        u16 v = rd_dp16(fetch());
        A.a = (u8)v; A.y = (u8)(v >> 8);
        setf(S_N, v & 0x8000); setf(S_Z, !v);
        break;
    }
    case 0xDA: { /* MOVW d,YA */
        u8 d = fetch();
        wr_dp16(d, (u16)(A.y << 8 | A.a));
        break;
    }
    case 0xFA: { /* MOV d,d */
        u8 s = rd(dp(fetch()));
        wr(dp(fetch()), s);
        break;
    }

    /* column B */
    case 0x0B: case 0x2B: case 0x4B: case 0x6B: case 0x8B: case 0xAB: { /* shifts and steps, d */
        u16 a = dp(fetch()); wr(a, shift_op(op >> 5, rd(a))); break;
    }
    case 0x1B: case 0x3B: case 0x5B: case 0x7B: case 0x9B: case 0xBB: { /* the same, d+X */
        u16 a = dp((u8)(fetch() + A.x)); wr(a, shift_op(op >> 5, rd(a))); break;
    }
    case 0xCB: wr(dp(fetch()), A.y); break;                          /* MOV d,Y */
    case 0xDB: wr(dp((u8)(fetch() + A.x)), A.y); break;              /* MOV d+X,Y */
    case 0xEB: A.y = rd(dp(fetch())); nz(A.y); break;                /* MOV Y,d */
    case 0xFB: A.y = rd(dp((u8)(fetch() + A.x))); nz(A.y); break;    /* MOV Y,d+X */

    /* column C */
    case 0x0C: case 0x2C: case 0x4C: case 0x6C: case 0x8C: case 0xAC: { /* the same, a */
        u16 a = fetch16(); wr(a, shift_op(op >> 5, rd(a))); break;
    }
    case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0x9C: case 0xBC:
        A.a = shift_op(op >> 5, A.a);
        break;
    case 0xCC: wr(fetch16(), A.y); break;                            /* MOV a,Y */
    case 0xDC: A.y--; nz(A.y); break;                                /* DEC Y */
    case 0xEC: A.y = rd(fetch16()); nz(A.y); break;                  /* MOV Y,a */
    case 0xFC: A.y++; nz(A.y); break;                                /* INC Y */

    /* column D */
    case 0x0D: push(A.psw); break;                                   /* PUSH PSW */
    case 0x1D: A.x--; nz(A.x); break;                                /* DEC X */
    case 0x2D: push(A.a); break;                                     /* PUSH A */
    case 0x3D: A.x++; nz(A.x); break;                                /* INC X */
    case 0x4D: push(A.x); break;                                     /* PUSH X */
    case 0x5D: A.x = A.a; nz(A.x); break;                            /* MOV X,A */
    case 0x6D: push(A.y); break;                                     /* PUSH Y */
    case 0x7D: A.a = A.x; nz(A.a); break;                            /* MOV A,X */
    case 0x8D: A.y = fetch(); nz(A.y); break;                        /* MOV Y,#i */
    case 0x9D: A.x = A.sp; nz(A.x); break;                           /* MOV X,SP */
    case 0xAD: alu(3, A.y, fetch()); break;                          /* CMP Y,#i */
    case 0xBD: A.sp = A.x; break;                                    /* MOV SP,X */
    case 0xCD: A.x = fetch(); nz(A.x); break;                        /* MOV X,#i */
    case 0xDD: A.a = A.y; nz(A.a); break;                            /* MOV A,Y */
    case 0xED: A.psw ^= S_C; break;                                  /* NOTC */
    case 0xFD: A.y = A.a; nz(A.y); break;                            /* MOV Y,A */

    /* column E */
    case 0x0E: case 0x4E: {                                          /* TSET1, TCLR1 */
        u16 a = fetch16(); u8 v = rd(a);
        nz((u8)(A.a - v));
        wr(a, op == 0x0E ? (u8)(v | A.a) : (u8)(v & ~A.a));
        break;
    }
    case 0x1E: alu(3, A.x, rd(fetch16())); break;                    /* CMP X,a */
    case 0x3E: alu(3, A.x, rd(dp(fetch()))); break;                  /* CMP X,d */
    case 0x5E: alu(3, A.y, rd(fetch16())); break;                    /* CMP Y,a */
    case 0x7E: alu(3, A.y, rd(dp(fetch()))); break;                  /* CMP Y,d */
    case 0x2E: { /* CBNE d */
        u8 v = rd(dp(fetch()));
        extra = rel_branch(A.a != v);
        break;
    }
    case 0xDE: { /* CBNE d+X */
        u8 v = rd(dp((u8)(fetch() + A.x)));
        extra = rel_branch(A.a != v);
        break;
    }
    /* DBNZ d */
    case 0x6E: {
        u16 a = dp(fetch());
        u8 v = (u8)(rd(a) - 1);
        wr(a, v);
        extra = rel_branch(v != 0);
        break;
    }
    case 0xFE: A.y--; extra = rel_branch(A.y != 0); break;           /* DBNZ Y */
    case 0x8E: A.psw = pop(); break;                                 /* POP PSW */
    case 0xAE: A.a = pop(); break;                                   /* POP A */
    case 0xCE: A.x = pop(); break;                                   /* POP X */
    case 0xEE: A.y = pop(); break;                                   /* POP Y */
    case 0x9E: {                                                     /* DIV YA,X */
        u32 ya = (u32)A.y << 8 | A.a, x = A.x;
        setf(S_H, (A.x & 15) <= (A.y & 15));
        setf(S_V, A.y >= A.x);
        /* A quotient over 511 comes out of the chip's divider like this. */
        if (A.y < (x << 1)) {
            A.a = (u8)(ya / (x ? x : 1));
            A.y = (u8)(x ? ya % x : ya);
            if (!x) A.a = 0xFF;
        } else {
            A.a = (u8)(255 - (ya - (x << 9)) / (256 - x));
            A.y = (u8)(x + (ya - (x << 9)) % (256 - x));
        }
        nz(A.a);
        break;
    }
    case 0xBE: {                                                     /* DAS */
        if (!(A.psw & S_C) || A.a > 0x99) { A.a -= 0x60; A.psw &= (u8)~S_C; }
        if (!(A.psw & S_H) || (A.a & 15) > 9) A.a -= 6;
        nz(A.a);
        break;
    }

    /* column F */
    case 0x0F:                                                       /* BRK */
        push((u8)(A.pc >> 8)); push((u8)A.pc); push(A.psw);
        A.psw = (u8)((A.psw | S_B) & ~S_I);
        A.pc = (u16)(rd(0xFFDE) | rd(0xFFDF) << 8);
        break;
    case 0x1F: { /* JMP (a+X) */
        u16 a = (u16)(fetch16() + A.x);
        A.pc = (u16)(rd(a) | rd((u16)(a + 1)) << 8);
        break;
    }
    case 0x2F: extra = rel_branch(1) - 2; break;                     /* BRA */
    case 0x3F: { /* CALL */
        u16 t = fetch16();
        push((u8)(A.pc >> 8));
        push((u8)A.pc);
        A.pc = t;
        break;
    }
    case 0x4F: { /* PCALL */
        u8 t = fetch();
        push((u8)(A.pc >> 8));
        push((u8)A.pc);
        A.pc = (u16)(0xFF00 | t);
        break;
    }
    case 0x5F: A.pc = fetch16(); break;                              /* JMP */
    case 0x6F: { /* RET */
        u8 lo = pop();
        A.pc = (u16)(lo | pop() << 8);
        break;
    }
    case 0x7F: { /* RETI */
        u8 lo;
        A.psw = pop();
        lo = pop();
        A.pc = (u16)(lo | pop() << 8);
        break;
    }
    case 0x8F: { /* MOV d,#i */
        u8 imm = fetch();
        wr(dp(fetch()), imm);
        break;
    }
    case 0x9F: A.a = (u8)(A.a >> 4 | A.a << 4); nz(A.a); break;      /* XCN */
    case 0xAF: wr(dp(A.x), A.a); A.x++; break;                       /* MOV (X)+,A */
    case 0xBF: /* MOV A,(X)+ */
        A.a = rd(dp(A.x));
        A.x++;
        nz(A.a);
        break;
    case 0xCF: { /* MUL */
        u16 r = (u16)(A.y * A.a);
        A.a = (u8)r;
        A.y = (u8)(r >> 8);
        nz(A.y);
        break;
    }
    case 0xDF: {                                                     /* DAA */
        if ((A.psw & S_C) || A.a > 0x99) { A.a += 0x60; A.psw |= S_C; }
        if ((A.psw & S_H) || (A.a & 15) > 9) A.a += 6;
        nz(A.a);
        break;
    }
    case 0xEF: case 0xFF: A.sleeping = 1; emu_note("spc700-halted", op); break; /* SLEEP, STOP */
    default: break;
    }
    return cycles[op] + extra;
}

/* One tick of a timer. At its target the 4-bit count that programs read goes
 * up. */
static void timer_step(u32 i) {
    if (!(A.control & (1u << i))) return;
    A.timer_stage[i]++;
    if (A.timer_stage[i] == A.timer_target[i]) {
        A.timer_stage[i] = 0;
        A.timer_out[i] = (A.timer_out[i] + 1) & 15;
    }
}

/* The cycles the next instruction takes, before any taken branch. */
static u32 next_cost(void) {
    u16 pc = A.pc;
    if (A.sleeping) return 2;
    return cycles[pc >= 0xFFC0 && (A.control & 0x80) ? ipl[pc - 0xFFC0] : A.aram[pc]];
}

/* Runs the sound CPU for n more cycles of its clock. An instruction runs
 * only once the clock has reached its end: its reads and writes of the
 * ports are in its last cycles, so the main CPU's accesses before then come
 * first, as on the console. cycles_ready keeps what is left over. */
void apu_run(u32 n) {
    s32 ready = A.cycles_ready + (s32)n;
    while (ready > 0 && (u32)ready >= next_cost()) {
        u32 c = smp_step(), before = A.timer_tick, t;
        ready -= (s32)c;
        A.timer_tick += c;
        /* Timer 2 ticks every 16 cycles, the others every 128. */
        if ((before ^ A.timer_tick) >> 4)
            for (t = (before / 16 + 1) * 16; t <= A.timer_tick; t += 16) {
                timer_step(2);
                if (!(t & 127)) {
                    timer_step(0);
                    timer_step(1);
                }
            }
        A.timer_tick &= 127;
        A.sample_tick += c;
        while (A.sample_tick >= 32) { A.sample_tick -= 32; dsp_sample(); }
    }
    A.cycles_ready = ready;
}

/* Runs the sound unit up to the main CPU's time. */
void apu_catch_up(void) {
    u64 n = g.apu_frac / g.master;
    if (!n) return;
    g.apu_frac -= n * g.master;
    apu_run((u32)n);
}

/* The four ports, from the main CPU's side. A write brings the sound unit up
 * to its time and half a cycle more: the sound CPU reads a port halfway
 * through the last cycle of the instruction, so one that far along still
 * sees the old byte. Rendering Ranger R2 counts on it: the two CPUs echo four
 * bytes to each other, and the main CPU can put out the next one a moment
 * before the sound CPU's cycle ends; missed, both wait for ever. (What such
 * an instruction does besides, nobody can see before the cycle is over.) */
u8 apu_port_read(u32 i) { apu_catch_up(); return A.port_out[i & 3]; }
void apu_port_write(u32 i, u8 v) {
    apu_catch_up();
    if (g.apu_frac >= g.master / 2) {
        apu_run(1);
        A.cycles_ready--;               /* taken back: the clock isn't there yet */
    }
    A.port_in[i & 3] = v;
}

/* Power-on: the timers stopped, the ports clear, the chip silent. */
void apu_reset(void) {
    memset(&A, 0, sizeof A);
    A.control = 0x80;
    A.timer_target[0] = A.timer_target[1] = A.timer_target[2] = 0;
    A.noise = 0x4000;
    A.dsp[0x6C] = 0xE0;
    A.echo_len = 4;
    A.pc = 0xFFC0;
    A.sp = 0xEF;
    A.psw = 0x02;
}
