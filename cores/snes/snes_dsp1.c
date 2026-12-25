/*
 * snes_dsp1.c — the DSP-1, a math chip in some cartridges (Super Mario
 * Kart, Pilotwings, ...).
 *
 * Original code. The chip is a NEC uPD77C25 running a fixed Nintendo
 * program; this file doesn't run that program. It does what each of the
 * program's commands is documented to compute, from the mathematics:
 * fixed-point products, inverses, rotations, attitude matrices, and a
 * perspective view of a ground plane (the projection set by command 02h,
 * the Mode 7 matrix for each screen line, a point's place on screen and a
 * screen point's place on the ground). So no firmware file is needed.
 * Results can differ from the chip's in the last bit or so, where it uses
 * its own tables and approximations; the geometry is the same.
 *
 * The port: the game writes a command byte to the data register, then the
 * command's input words (low byte first), then reads its output words.
 * Command 0Ah gives another line's matrix each time its four words are
 * read. Writes then count as reads, and a line's words used up that way end
 * the stream, after which the next byte is a command. A byte of 80h or more
 * where a command is due starts none; games write 80h to reset the port. The
 * status register always reads "ready", as the results are there at once.
 */
#include "snes.h"

#define D g.dsp

static u32 dsp_select;          /* the address bit that picks the status register */

/* Set by the board (see cart_map_dsp). */
void dsp1_setup(u32 select) { dsp_select = select; }

/* ---- arithmetic ---- */

/* Rounds to the nearest 16-bit number, held within range as the chip does. */
static double floor_(double x) { return __builtin_floor(x); }

static s16 sat(double x) {
    x = floor_(x + 0.5);
    if (x > 32767) return 32767;
    if (x < -32768) return -32768;
    return (s16)x;
}

static s16 sat_i(s64 x) { return x > 32767 ? 32767 : x < -32768 ? -32768 : (s16)x; }

/* Sine and cosine of an angle in 65536ths of a turn, in doubles. */
static void sincos_(s32 angle, double *s, double *c) {
    double t = (double)(s16)angle / 65536.0;           /* turns, -0.5 to 0.5 */
    double k = floor_(t * 4 + 0.5), r = (t - k / 4) * 6.283185307179586;
    double r2 = r * r, sn, cs;
    sn = r
        * (1
            - r2 / 6
                * (1 - r2 / 20 * (1 - r2 / 42 * (1 - r2 / 72 * (1 - r2 / 110 * (1 - r2 / 156))))));
    cs = 1
        - r2 / 2 * (1 - r2 / 12 * (1 - r2 / 30 * (1 - r2 / 56 * (1 - r2 / 90 * (1 - r2 / 132)))));
    switch ((s32)k & 3) {
    case 0: *s = sn; *c = cs; break;
    case 1: *s = cs; *c = -sn; break;
    case 2: *s = -sn; *c = -cs; break;
    default: *s = -cs; *c = sn; break;
    }
}

/* The same as 1.15 fixed point. */
static s16 sin16(s32 a) {
    double s, c;
    sincos_(a, &s, &c);
    return sat(s * 32768);
}
static s16 cos16(s32 a) {
    double s, c;
    sincos_(a, &s, &c);
    return sat(c * 32768);
}

/* A product of two 1.15 fixed point numbers. */
static s16 mul15(s32 a, s32 b) { return (s16)((a * b) >> 15); }

/* 1 / (c * 2^e), with c in 1.15: a coefficient of magnitude 0.5 to 1 and
 * an exponent. Division by zero gives the largest number. */
static void inverse(s16 c, s16 e, s16 *oc, s16 *oe) {
    s32 m = c, sign = 1, n = e;
    if (!m) {
        *oc = 0x7FFF;
        *oe = 0x2F;
        return;
    }
    if (m < 0) {
        if (m < -32767) m = -32767;
        m = -m;
        sign = -1;
    }
    while (m < 0x4000) { m <<= 1; n--; }
    if (m == 0x4000) {
        if (sign > 0) *oc = 0x7FFF;
        else { *oc = -0x4000; n--; }
    } else {
        *oc = (s16)(sign * ((1 << 29) / m));
    }
    *oe = (s16)(1 - n);
}

/* ---- the projection (02h, 0Ah, 06h, 0Eh) ---- */

/* The highest zenith angle (from straight down) the view may have, for
 * each power of two of the eye's height. */
static const s16 max_zenith[16] = {
    0x38B4, 0x38B7, 0x38BA, 0x38BE, 0x38C0, 0x38C4, 0x38C7, 0x38CA,
    0x38CE, 0x38D0, 0x38D4, 0x38D7, 0x38DA, 0x38DD, 0x38E0, 0x38E4,
};

/* 02h: Fx Fy Fz (the point looked at), Lfe (its distance to the eye), Les
 * (the eye's distance to the screen), Aas (azimuth), Azs (zenith) -> Vof
 * (raster offset), Vva (the horizon's raster line), Cx Cy (the ground point
 * at the screen's centre). */
static void parameter(void) {
    s16 fx = D.in[0], fy = D.in[1], fz = D.in[2], lfe = D.in[3], les = D.in[4], aas = D.in[5],
        azs = D.in[6];
    double sa, ca, sz, cz, ex, ey, maxz, s, c, vof = 0;
    s32 az = azs, e = 0, h;
    sincos_(aas, &sa, &ca);
    sincos_(azs, &sz, &cz);
    D.sin_aas = sa; D.cos_aas = ca; D.sin_azs = sz;
    /* The normal of the screen, pointing back to the eye. */
    D.nx = -sz * sa; D.ny = sz * ca; D.nz = cz;
    ex = fx + lfe * D.nx; ey = fy + lfe * D.ny; D.ez = fz + lfe * D.nz;
    D.les = (u16)les;
    D.gx = ex - les * D.nx; D.gy = ey - les * D.ny; D.gz = D.ez - les * D.nz;
    /* Too flat a view is clipped, by the eye's height. */
    h = sat(D.ez);
    if (h < 0) h = ~h;
    while (e < 15 && !(h & (0x4000 >> e))) e++;        /* leading zero bits of the height */
    maxz = max_zenith[e];
    if (az < 0) { if (az < -maxz + 1) az = (s32)(-maxz + 1); }
    else if (az > maxz) az = (s32)maxz;
    sincos_(az, &s, &c);
    D.sin_azc = s; D.cos_azc = c;
    D.sec1 = c ? 1 / c : 32767;
    /* The ground point under the screen's centre. */
    D.cx = ex + D.ez * (c ? s / c : 0) * sa;
    D.cy = ey - D.ez * (c ? s / c : 0) * ca;
    if (az != azs) {
        /* Past the clip the picture moves down instead of tilting. */
        double d = (azs - az) * 6.283185307179586 / 65536, dd = d * d;
        vof = -les * d * (1 + dd / 3);
        D.cos_azc = c * (1 - dd / 2);
    }
    D.voffset = les * D.cos_azc;
    D.sec2 = D.cos_azc ? 1 / D.cos_azc : 32767;
    D.out[0] = sat(vof);
    D.out[1] = sat(s ? -D.voffset / s : -32768);
    D.out[2] = sat(D.cx);
    D.out[3] = sat(D.cy);
}

/* 0Ah: the Mode 7 matrix for screen line Vs (from the centre). */
static void raster(void) {
    double den = D.vs * D.sin_azs + D.voffset, t = den ? 256 * D.ez / den : 32767;
    D.out[0] = sat(t * D.cos_aas);
    D.out[1] = sat(t * D.sec2 * -D.sin_aas);
    D.out[2] = sat(t * D.sin_aas);
    D.out[3] = sat(t * D.sec2 * D.cos_aas);
}

/* 06h: X Y Z -> H V (the point's place on screen) and M (its scale, 0100h
 * at the screen's distance). */
static void project(void) {
    double px = D.in[0] - D.gx, py = D.in[1] - D.gy, pz = D.in[2] - D.gz;
    double dist = D.les - (px * D.nx + py * D.ny + pz * D.nz);
    double k = dist > 0 ? D.les / dist : dist < 0 ? -32768.0 : 32767.0;
    double hx = px * D.cos_aas + py * D.sin_aas;
    double vy = px * -D.cos_azc * D.sin_aas + py * D.cos_azc * D.cos_aas - pz * D.sin_azc;
    D.out[0] = sat(hx * k);
    D.out[1] = sat(vy * k);
    D.out[2] = sat(k * 256);
}

/* 0Eh: H V (a screen point) -> X Y (its place on the ground). */
static void target(void) {
    double h = D.in[0], v = D.in[1], den = v * D.sin_azs + D.voffset;
    double t = den ? D.ez / den : 0;
    D.out[0] = sat(D.cx + t * h * D.cos_aas - t * D.sec1 * v * D.sin_aas);
    D.out[1] = sat(D.cy + t * h * D.sin_aas + t * D.sec1 * v * D.cos_aas);
}

/* ---- attitudes: rotation matrices scaled by M / 2 ---- */

/* 01h, 11h, 21h: M and turns about three axes -> matrix A, B or C. */
static void attitude(u32 n) {
    s32 m = D.in[0] >> 1;
    s32 sz = sin16(D.in[1]), cz = cos16(D.in[1]);
    s32 sy = sin16(D.in[2]), cy = cos16(D.in[2]);
    s32 sx = sin16(D.in[3]), cx = cos16(D.in[3]);
    s16 (*a)[3] = D.mat[n];
    a[0][0] = mul15(mul15(m, cz), cy);
    a[0][1] = (s16)-mul15(mul15(m, sz), cy);
    a[0][2] = mul15(m, sy);
    a[1][0] = (s16)(mul15(mul15(m, sz), cx) + mul15(mul15(mul15(m, cz), sx), sy));
    a[1][1] = (s16)(mul15(mul15(m, cz), cx) - mul15(mul15(mul15(m, sz), sx), sy));
    a[1][2] = (s16)-mul15(mul15(m, sx), cy);
    a[2][0] = (s16)(mul15(mul15(m, sz), sx) - mul15(mul15(mul15(m, cz), cx), sy));
    a[2][1] = (s16)(mul15(mul15(m, cz), sx) + mul15(mul15(mul15(m, sz), cx), sy));
    a[2][2] = mul15(mul15(m, cx), cy);
}

/* Objective: the matrix times (F, L, U); subjective: its transpose times
 * (X, Y, Z); scalar: the first row times (X, Y, Z). */
static void objective(u32 n) {
    s16 (*a)[3] = D.mat[n];
    u32 i;
    for (i = 0; i < 3; i++)
        D.out[i] = (s16)(mul15(D.in[0], a[i][0]) + mul15(D.in[1], a[i][1])
            + mul15(D.in[2], a[i][2]));
}

/* A vector through matrix n turned back, and one product of it alone. */
static void subjective(u32 n) {
    s16 (*a)[3] = D.mat[n];
    u32 i;
    for (i = 0; i < 3; i++)
        D.out[i] = (s16)(mul15(D.in[0], a[0][i]) + mul15(D.in[1], a[1][i])
            + mul15(D.in[2], a[2][i]));
}

static void scalar(u32 n) {
    s16 (*a)[3] = D.mat[n];
    D.out[0] = sat_i(
        ((s32)D.in[0] * a[0][0] + (s32)D.in[1] * a[0][1] + (s32)D.in[2] * a[0][2]) >> 15);
}

/* 14h: Az Ax Ay (an attitude) and U F L (small turns about the up, forward
 * and lateral axes) -> the new attitude Rz Rx Ry. */
static void gyrate(void) {
    s16 az = D.in[0], ax = D.in[1], ay = D.in[2], u = D.in[3], f = D.in[4], l = D.in[5];
    double sx, cx, sy, cy, dz;
    sincos_(ax, &sx, &cx);
    sincos_(ay, &sy, &cy);
    dz = cx ? (u * cy - f * sy) / cx : 0;
    D.out[0] = (s16)(az + sat(dz));
    D.out[1] = (s16)(ax + sat(u * sy + f * cy));
    D.out[2] = (s16)(ay + l - sat(dz * sx));
}

/* ---- the commands ---- */

/* Input and output words for each command (0-63). */
static void command_size(u32 c, u8 *in, u8 *out) {
    static const u8 tab[64][2] = {
        {2, 1},
        {4, 0},
        {7, 4},
        {3, 3},
        {2, 2},
        {4, 0},
        {3, 3},
        {1, 1},
        {3, 2},
        {3, 3},
        {1, 4},
        {3, 1},
        {3, 2},
        {3, 3},
        {2, 2},
        {1, 1},
        {2, 2},
        {4, 0},
        {7, 4},
        {3, 3},
        {6, 3},
        {4, 0},
        {3, 3},
        {1, 1},
        {4, 1},
        {3, 3},
        {1, 4},
        {3, 1},
        {6, 3},
        {3, 3},
        {2, 2},
        {1, 1},
        {2, 1},
        {4, 0},
        {7, 4},
        {3, 3},
        {2, 2},
        {4, 0},
        {3, 3},
        {1, 1},
        {3, 1},
        {3, 3},
        {1, 4},
        {3, 1},
        {3, 2},
        {3, 3},
        {2, 2},
        {1, 1},
        {2, 2},
        {4, 0},
        {7, 4},
        {3, 3},
        {6, 3},
        {4, 0},
        {3, 3},
        {1, 1},
        {4, 1},
        {3, 3},
        {1, 4},
        {3, 1},
        {6, 3},
        {3, 3},
        {2, 2},
        {1, 1},
    };
    *in = tab[c][0];
    *out = tab[c][1];
}

/* The matrix a command uses: bits 4-5 give A, B or C, except for the
 * commands that read A with bit 5 or 4 set as well. */
static u32 which(u32 c) {
    u32 n = (c >> 4) & 3;
    return n == 3 ? 0 : n;
}

/* Computes the command's results once its inputs are there. */
static void execute(void) {
    u32 c = D.cmd, low = c & 0x0F;
    s32 x = D.in[0], y = D.in[1], z = D.in[2];
    switch (low) {
    case 0x0:
        if (c & 0x10) { inverse(D.in[0], D.in[1], &D.out[0], &D.out[1]); break; }  /* 10h 30h */
        D.out[0] = (s16)(mul15(x, y) + (c == 0x20));                                 /* 00h 20h */
        break;
    case 0x1: case 0x5: attitude(which(c)); break;
    case 0x2: parameter(); break;
    case 0x3: subjective(which(c)); break;
    case 0x4:
        if (c & 0x10) { gyrate(); break; }                                          /* 14h 34h */
        D.out[0] = mul15(y, sin16(x));                                              /* 04h 24h */
        D.out[1] = mul15(y, cos16(x));
        break;
    case 0x6: project(); break;
    case 0x8:
        if (c == 0x08) {
            u32 r = (u32)((x * x + y * y + z * z) << 1);
            D.out[0] = (s16)r;
            D.out[1] = (s16)(r >> 16);
        } else if (c == 0x28) {
            s64 r2 = (s64)x * x + (s64)y * y + (s64)z * z;
            D.out[0] = sat(__builtin_sqrt((double)r2));
        } else {                                                                    /* 18h 38h */
            s64 r = ((s64)x * x + (s64)y * y + (s64)z * z - (s64)D.in[3] * D.in[3]) >> 15;
            D.out[0] = (s16)(r + (c == 0x38));
        }
        break;
    case 0x9: case 0xD: objective(which(c)); break;
    case 0xA: D.vs = D.in[0]; raster(); break;
    case 0xB: scalar(which(c)); break;
    case 0xC:
        /* 1Ch 3Ch: polar */
        if (c & 0x10) {
            s32 sz_ = sin16(D.in[0]), cz_ = cos16(D.in[0]), sy_ = sin16(D.in[1]),
                cy_ = cos16(D.in[1]);
            s32 sx_ = sin16(D.in[2]), cx_ = cos16(D.in[2]);
            s32 px = D.in[3], py = D.in[4], pz = D.in[5], t;
            t = mul15(py, sz_) + mul15(px, cz_); py = mul15(py, cz_) - mul15(px, sz_); px = t;
            t = mul15(px, sy_) + mul15(pz, cy_); px = mul15(px, cy_) - mul15(pz, sy_); pz = t;
            t = mul15(pz, sx_) + mul15(py, cx_); pz = mul15(pz, cx_) - mul15(py, sx_); py = t;
            D.out[0] = (s16)px; D.out[1] = (s16)py; D.out[2] = (s16)pz;
            /* 0Ch 2Ch: rotate */
        } else {
            s32 s = sin16(x), co = cos16(x);
            D.out[0] = (s16)(mul15(z, s) + mul15(y, co));
            D.out[1] = (s16)(mul15(z, co) - mul15(y, s));
        }
        break;
    case 0xE: target(); break;
    case 0xF:
        /* memory dump */
        if (c == 0x1F) {
            D.dump_left = 1024;
            D.out_n = 1;
            D.out[0] = 0;
            break;
        }
        D.out[0] = c == 0x2F ? 0x0100 : 0;                                         /* size, test */
        break;
    default: D.out[0] = 0; break; /* 07h 17h 27h 37h */
    }
}

/* A command byte: from here its input words are awaited. */
static void start(u8 c) {
    D.cmd = c & 0x3F;
    command_size(D.cmd, &D.in_n, &D.out_n);
    D.in_i = D.out_i = 0;
    D.hi = 0;
    D.dump_left = 0;
    D.state = 1;
}

/* ---- the port ---- */

/* Reads the status, or the next byte of the results. */
u8 dsp1_read(u32 addr) {
    u8 v;
    if (addr & dsp_select) return 0x80;                /* status: ready */
    if (D.state != 2) return 0x80;
    v = D.hi ? (u8)((u16)D.out[D.out_i] >> 8) : (u8)D.out[D.out_i];
    D.hi ^= 1;
    if (D.hi) return v;
    /* 1Fh: words of the chip's data ROM, not kept */
    if (D.dump_left) {
        if (--D.dump_left == 0) D.state = 0;
        return v;
    }
    if (++D.out_i < D.out_n) return v;
    D.out_i = 0;
    if ((D.cmd & 0x0F) == 0x0A) { D.vs++; raster(); }  /* the next line */
    else D.state = 0;
    return v;
}

/* A command byte, then its parameters low byte first. The last one makes the
 * chip work the answer out. */
void dsp1_write(u32 addr, u8 v) {
    if (addr & dsp_select) return;
    if (D.state == 2 && (D.cmd & 0x0F) == 0x0A) {
        /* During 0Ah a write takes the place of a read; once a line's
         * words are gone this way the stream ends. */
        D.hi ^= 1;
        if (!D.hi && ++D.out_i >= D.out_n) D.state = 0;
        return;
    }
    if (D.state != 1) {
        if (v & 0x80) { D.state = 0; return; }        /* 80h-FFh: no command; resets the port */
        start(v);
        return;
    }
    if (!D.hi) {
        D.latch = v;
        D.hi = 1;
        return;
    }
    D.hi = 0;
    D.in[D.in_i++] = (s16)(D.latch | v << 8);
    if (D.in_i < D.in_n) return;
    execute();
    D.state = D.out_n ? 2 : 0;
    D.out_i = 0;
}
