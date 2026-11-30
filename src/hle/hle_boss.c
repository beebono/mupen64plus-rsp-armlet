/*
 * arMLEt - hle_boss.c: Boss Game Studios' microcode (World Driver Championship, Stunt Racer 64; docs/ucode-boss.md)
 *
 * One task carries two lists: the main one (graphics and, behind it, the audio commands; the OSTask data pointer) and the sub one (the yield data pointer), which the CPU starts with
 * SIG0. The command loops, the DMEM moves, the matrix commands, the RDP lists, the object walker, the triangles and the audio commands (ADPCM decode, resample and mix: bit for bit)
 * are C on the real DMEM, with the loops' state kept in the microcode's own registers. The rest (the vertex transform, the lighting, the ends of the lists and the waits for the
 * CPU) is the microcode's own code on the interpreter, which the JIT's idle cut ends as it ends the JIT's; a call that continues the task is taken up at the cut's pc, and one
 * that finds the wait unchanged costs next to nothing (boss_idle). Not the microcode's bits: the triangle setup is this file's own, and the RDP output goes to the FIFO in blocks
 * of up to 4 KiB instead of one per object. HLE_BOSS_JIT=1 leaves every task to the JIT (a comparison aid); HLE_BOSS_NOAUDIO=1 puts the audio commands back on the microcode's
 * code, HLE_BOSS_CHECK=1 runs them both ways and reports a difference, HLE_BOSS_TRACE=1 lists the commands (development).
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hle.h"
#include "hle_fx.h"
#include "prsp_native.h"

#ifdef ARMLET_NATIVE

#ifdef ARMLET_HLE_MUTATE
#define MUT(n, ok, bad) (ARMLET_HLE_MUTATE == (n) ? (bad) : (ok))
#else
#define MUT(n, ok, bad) (ok)
#endif

enum { R_AT = 1, R_V0 = 2, R_S0 = 16, R_S1 = 17, R_S2 = 18, R_S3 = 19, R_S4 = 20, R_S5 = 21, R_S6 = 22, R_K0 = 26, R_K1 = 27, R_GP = 28, R_SP = 29, R_S8 = 30 };
enum { SIG0 = 0x80 };
/* pcs: the two loop heads, where the object walker goes on after the sub list, and the two polls a wait is cut at (the instruction after the main list's, the branch target of the
 * signal wait's), and the instruction after the signal itself (the SP interrupt it raises ends the JIT's call) */
enum { PC_MAIN = 0x0f8, PC_SUB = 0x16c, PC_ZRES = 0x828, PC_CUT0 = 0x13c, PC_CUT3 = 0xfcc, PC_SIGNALLED = 0xfc8 };
/* handlers, as the table at 0xbb0 (by the command byte) and the RDP lists' at 0xa1e (two bytes a command byte) hold them */
enum { H_STATE_OUT = 0xbcc, H_MIX = 0xbf0, H_STATE_IN = 0xcf0, H_ADPCM = 0xd20, H_SIGNAL = 0xfbc, H_NOP = 0x1e8, H_MOVEMEM = 0x1ec, H_MOVEWORD = 0x210, H_TRANSPOSE = 0x218, H_MTXCAT = 0x258, H_RDP = 0x610, H_OBJ = 0x7f4, H_CLEAR = 0xcd4,
       L_MASK = 0x790, L_TRI = 0x7ec, L_END = 0x664, L_PASS = 0x7dc, L_HALF = 0x6f8, L_MODE_L = 0x758, L_MODE_H = 0x720, L_MODE = 0x7a4, L_HALF2 = 0x704,
       O_SKIP = 0x80c, O_NONE = 0x810, O_TRI = 0x8f8, O_QUAD = 0x8e4 };
/* DMEM: the two input buffers (read from their ends with a negative index), the output buffer, the other modes and their mask, the first half of a two-word command, the triangles'
 * command halfword, the SIG0 and end flags, the object table (address mask, handlers by type, the three RDP lists last run, where the main list goes on) */
enum { IN_MAIN = 0x970, IN_SUB = 0xa70, OUT = 0xc20, MODE = 0x8f0, MASK = 0x8f8, HALF = 0x900, TRI_CMD = 0xc1e, F_SIG = 0x940, F_MAIN_END = 0x941,
       TAB = 0xbb0, RTAB = 0xa1e, OBJ_MASK = 0xee0, OBJ_TAB = 0xee4, OBJ_LAST = 0xef4, RESUME = 0xf00 };

enum { ACC_MAX = 4096 };
struct boss {
    struct hle_task *t;
    struct hle_cpu *c;
    uint8_t stops[1024];
    uint32_t acc[ACC_MAX / 4];          /* RDP commands not yet in the FIFO (the words as DMEM holds them), acc_n bytes; pend: bytes the microcode would have in its buffer */
    unsigned acc_n, acc_lim, pend;
    int trace, check, noaudio;
    unsigned check_bad;
};
#define REG(f, n) ((f)->c->r[n])

static inline unsigned b16(const struct hle_task *t, unsigned a) { return (unsigned)hle_dm8(t, a) << 8 | hle_dm8(t, a + 1); }
static inline void s16b(struct hle_task *t, unsigned a, unsigned v) { hle_st8(t, a, (uint8_t)(v >> 8)); hle_st8(t, a + 1, (uint8_t)v); }

/* the microcode's own code from `pc` to a loop head (HLE_STOP, the pc says which), the end of the task or a cut (HLE_OK) */
static int flush(struct boss *f);
static int interp(struct boss *f, unsigned pc)
{
    if (flush(f) != HLE_OK)
        return HLE_DECLINE;
    f->c->pc = pc & 0xffc;
    f->c->steps = 0;
    f->c->stop_pc = 0x1000;
    f->c->stop_set = f->stops;
    f->t->cut_ok = 1;
    return hle_rsp_run(f->t, f->c);
}

/* ---- the RDP output (pc 0x674): the buffer's bytes go to the FIFO at s6; a block that does not fit before the end starts over at the FIFO's start -------------------------------------- */
static int flush(struct boss *f)
{
    struct hle_task *t = f->t;
    uint32_t s6 = REG(f, R_S6), n = f->acc_n, cr;
    f->pend = 0;
    if (!n)
        return HLE_OK;
    if ((int32_t)(hle_dm32(t, 0xfec) - s6 - n) < 0) {
        if (*t->cr[11] & 0x400)
            return hle_decline(t, "FIFO: DPC start valid while wrapping");
        s6 = hle_dm32(t, 0xfe8);
        if (*t->cr[10] == s6)
            return hle_decline(t, "FIFO: the RDP stands at the start while wrapping");
        hle_mtc0(t, 8, s6);
    }
    cr = *t->cr[10];
    if ((int32_t)(s6 - cr) < 0 && (int32_t)(s6 + n - cr) >= 0)
        return hle_decline(t, "FIFO: the RDP is in the way");
    if ((s6 & 7) || (s6 & 0x7fffff) + n > 0x800000)
        return hle_decline(t, "FIFO: the write position is not 8-byte aligned or at the end of RDRAM");
    hle_rdram_write(t, s6, f->acc, n);
    s6 += n;
    REG(f, R_S6) = s6;
    f->acc_n = 0;
    hle_mtc0(t, 9, s6);
    return HLE_OK;
}

/* room for `need` more bytes */
static inline int room(struct boss *f, unsigned need)
{
    return f->acc_n + need > f->acc_lim ? flush(f) : HLE_OK;
}

static inline void emit(struct boss *f, uint32_t a, uint32_t b)
{
    f->acc[f->acc_n >> 2] = a;
    f->acc[(f->acc_n >> 2) + 1] = b;
    f->acc_n += 8;
    f->pend += 8;
}

/* ---- an RDP list (pc 0x610): commands to its 0xdf; `top`: the list command's own (flushed at its end), else an object's ---------------------------------------------------------------- */
static int rdp_list(struct boss *f, uint32_t addr, int top)
{
    struct hle_task *t = f->t;
    unsigned n;
    addr &= 0x7ffff8;
    for (n = 0; n < 0x10000; n++, addr += 8) {
        uint32_t w0 = hle_rd32(t, addr), w1 = hle_rd32(t, addr + 4), hi, lo, m;
        unsigned h;
        if ((addr & 0x7fffff) + 8 > 0x800000)
            return hle_decline(t, "an RDP list at the end of RDRAM");
        if (room(f, 8) != HLE_OK)
            return HLE_DECLINE;
        h = b16(t, RTAB + 2 * (w0 >> 24)) & 0xfff;
        switch (h) {
        case L_MASK:
            hle_st32(t, MASK, w0 | 0xff000000u);
            hle_st32(t, MASK + 4, w1);
            break;
        case L_TRI:
            s16b(t, TRI_CMD, w1 & 0xffff);
            break;
        case L_END:
            if (top)
                f->pend = 0;
            return HLE_OK;
        case L_HALF:
            hle_st32(t, HALF, w1);
            break;
        case L_HALF2:
            emit(f, hle_dm32(t, HALF), w1);
            break;
        case L_MODE_H: case L_MODE_L:
            m = ((uint32_t)((int32_t)0x80000000 >> (w0 & 31))) >> ((w0 >> 8) & 31);
            hi = hle_dm32(t, MODE);
            lo = hle_dm32(t, MODE + 4);
            if (h == L_MODE_H)
                hi = (hi & ~m) | w1;
            else
                lo = (lo & ~m) | w1;
            hle_st32(t, MODE, hi);
            hle_st32(t, MODE + 4, lo);
            emit(f, hi, lo);
            break;
        case L_MODE:
            m = hle_dm32(t, MASK);
            hi = (w0 & m) | (hle_dm32(t, MODE) & ~m);
            m = hle_dm32(t, MASK + 4);
            lo = (w1 & m) | (hle_dm32(t, MODE + 4) & ~m);
            hle_st32(t, MODE, hi);
            hle_st32(t, MODE + 4, lo);
            emit(f, hi, lo);
            break;
        case L_PASS:
            emit(f, w0, w1);
            break;
        default:
            return hle_decline(t, "an RDP list command with no handler");
        }
    }
    return hle_decline(t, "an RDP list without an end");
}

/* ---- a triangle (pc 0x904): three records of 16 bytes (x, y in 10.2 pixels; r g b a; s, t; 1/w), shaded and textured, the command halfword from the list's 0xde ---------------------------
 * The setup is this file's own (the microcode's bits are not reproduced). 1/w is normalised to the largest of the three; s and t are multiplied by it. */
struct bvtx { double x, y, a[7]; };

static inline uint32_t fix32(double v)
{
    int64_t i = (int64_t)floor(v);
    return (uint32_t)(i < INT32_MIN ? INT32_MIN : i > INT32_MAX ? INT32_MAX : i);
}


static void tri(struct boss *f, uint32_t pa, uint32_t pb, uint32_t pc)
{
    struct hle_task *t = f->t;
    const uint32_t p[3] = { pa, pb, pc };
    struct bvtx v[3], *s[3] = { &v[0], &v[1], &v[2] }, *x;
    int32_t iw[3], mw;
    uint32_t *o = &f->acc[f->acc_n >> 2];
    unsigned k, i, yh, ym, yl;
    double hx, hy, mx, my, ish, ism, isl, fy, nz, rnz, xh, xm, xl, cv[4][7];
    f->acc_n += 160;
    f->pend += 160;
    for (k = 0; k < 3; k++) {
        uint32_t w0 = hle_rd32(t, p[k]), w1 = hle_rd32(t, p[k] + 4), w2 = hle_rd32(t, p[k] + 8);
        v[k].x = (int16_t)(w0 >> 16) / 4.0;
        v[k].y = (int16_t)w0 / 4.0;
        for (i = 0; i < 4; i++)
            v[k].a[i] = (double)((w1 >> (24 - 8 * i)) & 0xff);
        v[k].a[4] = (double)(int16_t)(w2 >> 16);
        v[k].a[5] = (double)(int16_t)w2;
        iw[k] = (int32_t)hle_rd32(t, p[k] + 12);
    }
    mw = iw[0] > iw[1] ? iw[0] : iw[1];
    mw = mw > iw[2] ? mw : iw[2];
    for (k = 0; k < 3; k++) {
        double wn = mw > 0 && iw[k] > 0 ? (double)iw[k] / (double)mw : 1.0;
        v[k].a[4] *= wn * 0.5;
        v[k].a[5] *= wn * 0.5;
        v[k].a[6] = wn * 16383.5;
    }
    if (s[1]->y <= s[0]->y) { x = s[0]; s[0] = s[1]; s[1] = x; }
    if (s[2]->y <= s[1]->y) { x = s[1]; s[1] = s[2]; s[2] = x; }
    if (s[1]->y <= s[0]->y) { x = s[0]; s[0] = s[1]; s[1] = x; }
    hx = s[2]->x - s[0]->x; hy = s[2]->y - s[0]->y;
    mx = s[1]->x - s[0]->x; my = s[1]->y - s[0]->y;
    nz = hx * my - hy * mx;
    rnz = nz != 0 ? -1.0 / nz : 0;
    ish = hy != 0 ? hx / hy : 0;
    ism = my != 0 ? mx / my : 0;
    isl = s[2]->y != s[1]->y ? (s[2]->x - s[1]->x) / (s[2]->y - s[1]->y) : 0;
    fy = floor(s[0]->y) - s[0]->y;
    xh = s[0]->x + fy * ish;
    xm = s[0]->x + fy * ism;
    xl = s[1]->x;
    yh = (unsigned)(int)lrint(s[0]->y * 4) & 0xffff;
    ym = (unsigned)(int)lrint(s[1]->y * 4) & 0xffff;
    yl = (unsigned)(int)lrint(s[2]->y * 4) & 0xffff;
    o[0] = ((uint32_t)b16(t, TRI_CMD) | (nz < 0 ? 0x80u : 0u)) << 16 | yl;
    o[1] = ym << 16 | yh;
    o[2] = fix32(xl * 65536.0);
    o[3] = fix32(isl * 65536.0);
    o[4] = fix32(xh * 65536.0);
    o[5] = fix32(ish * 65536.0);
    o[6] = fix32(xm * 65536.0);
    o[7] = fix32(ism * 65536.0);
    for (i = 0; i < 7; i++) {
        double ha = s[2]->a[i] - s[0]->a[i], ma = s[1]->a[i] - s[0]->a[i], dx = (hy * ma - my * ha) * rnz, dy = (mx * ha - hx * ma) * rnz, de = dy + dx * ish;
        cv[0][i] = (s[0]->a[i] + fy * de + (i < 4 ? 0.5 : 0.0)) * 65536.0;
        cv[1][i] = dx * 65536.0;
        cv[2][i] = de * 65536.0;
        cv[3][i] = dy * 65536.0;
    }
    /* two blocks of 64 bytes (colour: 4 lanes; texture: s, t, w and an unused lane): value, d/dx, their fractions, d/de, d/dy, their fractions */
    for (k = 0; k < 2; k++) {
        uint32_t *b = o + 8 + 16 * k;
        unsigned nl = k ? 3 : 4;
        uint32_t wv[4][4];
        memset(wv, 0, sizeof(wv));
        for (i = 0; i < nl; i++) {
            unsigned q;
            for (q = 0; q < 4; q++) {
                double d = floor(cv[q][4 * k + i]);
                wv[q][i] = (uint32_t)(int32_t)(d < -2147483648.0 ? -2147483648.0 : d > 2147483647.0 ? 2147483647.0 : d);
            }
        }
        for (i = 0; i < 4; i += 2) {
            static const uint8_t at[4] = { 0, 8, 32, 40 };  /* the integer halves; the fractions are 16 bytes on */
            unsigned q;
            for (q = 0; q < 4; q++) {
                b[(at[q] + 2 * i) >> 2] = (wv[q][i] & 0xffff0000u) | (wv[q][i + 1] >> 16);
                b[(at[q] + 16 + 2 * i) >> 2] = (wv[q][i] << 16) | (wv[q][i + 1] & 0xffff);
            }
        }
    }
}

/* ---- the object lists (pc 0x7f4): two chains of 80-byte objects (the link, three RDP lists run when they differ from the last ones run, four vertex records); the low bits of a link
 * give the type of the object it points at. After every object the output is flushed and a SIG0 seen meanwhile starts the sub list (the walk goes on after it, from the registers). */
static int objects(struct boss *f, int resume)
{
    struct hle_task *t = f->t;
    unsigned n;
    for (n = 0; n < 0x40000; n++) {
        uint32_t s4, a;
        unsigned type, h, k;
        if (resume)
            goto after;
        s4 = REG(f, R_S4);
        a = hle_dm32(t, OBJ_MASK) & s4;
        if (!a) {
            uint32_t s2 = REG(f, R_S2);
            REG(f, R_S4) = s2;
            REG(f, R_S2) = 0;
            if (s2)
                continue;
            REG(f, R_K0) = REG(f, R_S3);
            f->c->pc = REG(f, R_K0) & 0xffc;
            return HLE_STOP;
        }
        a &= 0x7ffff8;                                  /* (the SP DMA drops the low three bits: a quad's type bit is one of them) */
        if (a + 80 > 0x800000)
            return hle_decline(t, "an object at the end of RDRAM");
        type = (s4 & 7) << 1;
        {
            uint32_t st;
            if (hle_poll_status(t, R_V0, &st))
                return hle_decline(t, "SP_STATUS polled too often in the object walk");
            if (st & SIG0) {
                hle_mtc0(t, 4, 0x200);
                hle_st8(t, F_SIG, 1);
            }
        }
        h = b16(t, OBJ_TAB + type) & 0xfff;
        if (h != O_SKIP)
            for (k = 0; k < 12; k += 4) {
                uint32_t l = hle_rd32(t, a + 4 + k);
                if (l && l != hle_dm32(t, OBJ_LAST + k)) {
                    hle_st32(t, OBJ_LAST + k, l);
                    if (rdp_list(f, l, 0) != HLE_OK)
                        return HLE_DECLINE;
                }
            }
        REG(f, R_S4) = hle_rd32(t, a);
        if (room(f, 320) != HLE_OK)
            return HLE_DECLINE;
        if (h == O_TRI) {
            tri(f, a + 16, a + 32, a + 48);
        } else if (h == O_QUAD) {
            tri(f, a + 32, a + 48, a + 64);
            tri(f, a + 16, a + 32, a + 48);
        } else if (h != O_SKIP && h != O_NONE) {
            return hle_decline(t, "an object type with no handler");
        } else if (!f->pend) {
            continue;
        }
        f->pend = 0;                                    /* (the microcode's flush; here the block goes on) */
after:
        resume = 0;
        if ((int8_t)hle_dm8(t, F_SIG) > 0) {
            s16b(t, RESUME, 0x1000 | PC_ZRES);
            REG(f, R_K0) = 0x1000 | PC_SUB;
            f->c->pc = PC_SUB;
            return HLE_STOP;
        }
    }
    return hle_decline(t, "an object list without an end");
}

/* ---- the matrix commands: 16 integer halfwords, then their 16 fractions -------------------------------------------------------------------------------------------------------------- */
static void transpose(struct hle_task *t, unsigned m)       /* pc 0x218: the 3 x 3 part */
{
    static const uint8_t sw[3][2] = { { 1, 4 }, { 2, 8 }, { 6, 9 } };
    unsigned k, h;
    for (h = 0; h < 64; h += 32)
        for (k = 0; k < 3; k++) {
            unsigned a = m + h + 2 * sw[k][0], b = m + h + 2 * sw[k][1], x = b16(t, a);
            s16b(t, a, b16(t, b));
            s16b(t, b, x);
        }
}

static void mtxcat(struct hle_task *t, unsigned pa, unsigned pb, unsigned pd)      /* pc 0x258: d = b x a, two rows at a time */
{
    unsigned r, c, j, pair;
    for (pair = 0; pair < 2; pair++) {
        int64_t acc[2][4];
        for (r = 0; r < 2; r++)
            for (c = 0; c < 4; c++) {
                int64_t s = 0;
                for (j = 0; j < 4; j++) {
                    int64_t bi = (int16_t)b16(t, pb + 8 * (2 * pair + r) + 2 * j), bf = b16(t, pb + 32 + 8 * (2 * pair + r) + 2 * j);
                    int64_t ai = (int16_t)b16(t, pa + 8 * j + 2 * c), af = b16(t, pa + 32 + 8 * j + 2 * c);
                    s += ((af * bf) >> 16) + ai * bf + af * bi + ((ai * bi) << 16);
                }
                acc[r][c] = s;
            }
        for (r = 0; r < 2; r++)
            for (c = 0; c < 4; c++) {
                int64_t hi = acc[r][c] >> 16;
                unsigned d = pd + 8 * (2 * pair + r) + 2 * c;
                s16b(t, d, (unsigned)(hi < -32768 ? -32768 : hi > 32767 ? 32767 : hi) & 0xffff);
                s16b(t, d + 32, hi < -32768 ? 0 : hi > 32767 ? 0xffff : (unsigned)(acc[r][c] & 0xffff));
            }
    }
}

/* ---- the audio commands, bit for bit (docs/ucode-boss.md section 5) ---------------------------------------------------------------------------------------------------------- */
static inline int16_t sat16(int64_t v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }
static inline int16_t h16(const struct hle_task *t, unsigned a) { return (int16_t)hle_dm16(t, a); }      /* (even addresses) */

/* 0x24 behind its DMA (pc 0xd34): frames of 9 bytes at 0x430 (a header: shift << 4 | predictor; 16 residuals of 4 bits) to 16 samples each from 0x30 on, with the predictor's two rows of
 * 8 coefficients from the table at 0x630 and the last two samples at DMEM 0 and 2, which it leaves there for the next frame */
static void adpcm(struct hle_task *t, uint32_t w0)
{
    unsigned n = w0 & 0xfff, in = 0x430 + ((w0 >> 12) & 0xf), out = 0x30, half, i, k;
    for (; n; n -= 9, in += 9) {
        unsigned hdr = hle_dm8(t, in), tb = 0x630 + ((hdr & 15) << 5);
        int16_t scale = (int16_t)(1u << (hdr >> 4)), b0[8], b1[8], o[8], l1 = h16(t, 0), l2 = h16(t, 2);
        for (i = 0; i < 8; i++) {
            b0[i] = h16(t, tb + 2 * i);
            b1[i] = h16(t, tb + 16 + 2 * i);
        }
        for (half = 0; half < 2; half++, out += 16) {
            int r[8];
            for (k = 0; k < 4; k++) {
                int8_t b = (int8_t)hle_dm8(t, in + 1 + 4 * half + k);
                r[2 * k] = b >> 4;
                r[2 * k + 1] = (int8_t)((uint8_t)b << 4) >> 4;
            }
            for (i = 0; i < 8; i++) {
                uint32_t s = (uint32_t)(r[i] * 0x800), p = (uint32_t)((int32_t)l1 * b0[i]) + (uint32_t)((int32_t)l2 * b1[i]);
                int64_t q, acc;
                for (k = 0; k < i; k++)
                    s += (uint32_t)(r[k] * b1[i - 1 - k]);
                q = (int64_t)(int32_t)s * scale;
                acc = (((int64_t)(int16_t)(p >> 16) * 32) << 16) + (int64_t)(p & 0xffff) * 32 + (int64_t)(q & 0xffff) * MUT(801, 32, 31) + (((int64_t)sat16(q >> 16) * 32) << 16);
                o[i] = sat16((int32_t)(acc >> 16));
            }
            for (i = 0; i < 8; i++)
                hle_st16(t, out + 2 * i, (uint16_t)o[i]);
            l1 = o[6];
            l2 = o[7];
        }
        hle_st16(t, 0, (uint16_t)l1);
        hle_st16(t, 2, (uint16_t)l2);
    }
}

/* 0x1c (pc 0xbf0): `w1 >> 24` stereo frames, four an iteration: the decoded samples at 0x30 resampled by linear interpolation (step and start position as 8.16 in w0 and w1) and added,
 * times the two volumes at 0x904, to the buffer the word at 0x10 points at. The start's fraction does not carry into its integer part (the microcode adds the two with VADDC twice). */
static void mix(struct hle_task *t, uint32_t w0, uint32_t w1)
{
    int n = (int)(w1 >> 24);
    unsigned dst = hle_dm32(t, 0x10) & 0xfff, k;
    uint16_t sf = (uint16_t)w0, pf = (uint16_t)w1, vol[2] = { hle_dm16(t, 0x904), hle_dm16(t, 0x906) }, kf[4], f[4], carry[4];
    int16_t si = (int16_t)((w0 >> 16) & 0xff), pi = (int16_t)((w1 >> 16) & 0xff), ki[4], p[4];
    for (k = 0; k < 4; k++) {                           /* (k + 1) x step, then that less one step plus the start: the positions of the four frames of an iteration */
        int64_t acc = (int64_t)(k + 1) * sf + (((int64_t)(k + 1) * si) << 16);
        unsigned bw;
        ki[k] = sat16((int32_t)(acc >> 16));
        kf[k] = (uint16_t)acc;
        bw = kf[k] < sf;
        f[k] = (uint16_t)(kf[k] - sf + pf);
        p[k] = sat16((int32_t)ki[k] - si - (int32_t)bw);
        carry[k] = (uint16_t)(((uint32_t)(uint16_t)p[k] + (uint16_t)pi) >> 16);
        p[k] = (int16_t)((uint16_t)p[k] + (uint16_t)pi);
    }
    do {
        uint16_t f3 = f[3];
        int16_t p3 = p[3];
        for (k = 0; k < 4; k++) {
            unsigned a = 0x30 + 2 * (unsigned)(int)p[k];
            uint32_t nf = (uint32_t)kf[k] + f3;
            int16_t s0 = sat16((int32_t)h16(t, a) + carry[k]), d = sat16((int32_t)h16(t, a + 2) - s0);
            int16_t v = sat16((int32_t)((((int64_t)d * f[k]) + ((int64_t)s0 << 16)) >> 16));
            hle_st16(t, dst + 4 * k, (uint16_t)sat16((int32_t)((((int64_t)vol[0] * v) + ((int64_t)h16(t, dst + 4 * k) << 16)) >> MUT(802, 16, 15))));
            hle_st16(t, dst + 4 * k + 2, (uint16_t)sat16((int32_t)((((int64_t)vol[1] * v) + ((int64_t)h16(t, dst + 4 * k + 2) << 16)) >> 16)));
            carry[k] = 0;
            f[k] = (uint16_t)nf;
            p[k] = sat16((int32_t)ki[k] + p3 + (int32_t)(nf >> 16));
        }
        dst += 16;
        n -= 4;
    } while (n > 0);
}

/* the vector unit's carry flags are clear (the mix command's first VADD adds them in) */
static int vco_clear(struct hle_task *t)
{
    uint16_t (*vr)[8], (*fl)[16];
    unsigned k;
    if (!hle_vview(t, &vr, &fl))
        return 0;
    for (k = 0; k < 16; k++)
        if (fl[0][k])
            return 0;
    return 1;
}

/* development (HLE_BOSS_CHECK=1): the command on the microcode's own code, then the C code on the DMEM it started from (with the bytes its DMA brought), compared */
static int audio_checked(struct boss *f, unsigned h, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->t;
    static uint32_t pre[1024], ref[1024];
    unsigned k;
    int rc;
    memcpy(pre, t->dmem, sizeof(pre));
    rc = interp(f, h);
    if (rc != HLE_STOP)
        return rc;
    memcpy(ref, t->dmem, sizeof(ref));
    memcpy(t->dmem, pre, sizeof(pre));
    if (h == H_ADPCM) {
        memcpy(&t->dmem[0x430 >> 2], &ref[0x430 >> 2], 0x200);
        adpcm(t, w0);
    } else {
        mix(t, w0, w1);
    }
    for (k = 0; k < 1024; k++)
        if (t->dmem[k] != ref[k]) {
            if (f->check_bad++ < 20)
                fprintf(stderr, "boss check: %s %08x %08x: DMEM %03x is %08x, the microcode's %08x\n", h == H_ADPCM ? "adpcm" : "mix", w0, w1, k * 4, t->dmem[k], ref[k]);
            break;
        }
    memcpy(t->dmem, ref, sizeof(ref));
    return HLE_STOP;
}

/* ---- a command of either list: natively, or the microcode's own handler. HLE_STOP with the pc of the loop to go on with ---------------------------------------------------------------- */
static int command(struct boss *f, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->t;
    unsigned op = w0 >> 24, h = b16(t, TAB + op);
    REG(f, R_AT) = h;
    REG(f, R_GP) = w0;
    REG(f, R_K1) = w1;
    h &= 0xfff;
    switch (h) {
    case H_NOP:
        break;
    case H_MOVEMEM: {
        uint32_t len = (w0 >> 12) & 0x7ff;
        if (len) {
            if (w0 & 0x800000)
                hle_dma_write(t, w0 & 0xfff, w1, len);
            else
                hle_dma_read(t, w0 & 0xfff, w1, len);
        }
        break;
    }
    case H_MOVEWORD:
        if (w0 & 3) {
            s16b(t, w0, w1 >> 16);
            s16b(t, w0 + 2, w1 & 0xffff);
        } else {
            hle_st32(t, w0, w1);
        }
        break;
    case H_TRANSPOSE:
        transpose(t, w1 & 0xfff);
        break;
    case H_MTXCAT:
        mtxcat(t, (w1 >> 16) & 0xfff, w0 & 0xfff, w1 & 0xfff);
        break;
    case H_RDP:
        REG(f, R_S5) = 1;
        if (rdp_list(f, w1, 1) != HLE_OK)
            return HLE_DECLINE;
        break;
    case H_OBJ:
        REG(f, R_S3) = REG(f, R_K0);
        REG(f, R_S4) = w0;
        REG(f, R_S2) = w1;
        REG(f, R_S5) = 0;
        return objects(f, 0);
    case H_CLEAR:
        memset(&t->dmem[OUT >> 2], 0, 512);
        break;
    case H_STATE_OUT:                                   /* 0x26: the word at DMEM `w0` to DMEM 0, and DMEM 0 .. 8 (it and the two last samples' neighbours) to RDRAM */
        if (f->noaudio || (w0 & 3))
            return interp(f, h);
        hle_st32(t, 0, hle_dm32(t, w0));
        hle_dma_write(t, 0, w1, 7);
        break;
    case H_STATE_IN:                                    /* 0x22: the ADPCM table (128 bytes) to 0x630, 8 bytes of state to DMEM 0, their address to DMEM 8 */
        if (f->noaudio)
            return interp(f, h);
        hle_dma_read(t, 0x630, w0, 0x7f);
        hle_dma_read(t, 0, w1, 7);
        hle_st32(t, 8, w1);
        break;
    case H_ADPCM: {
        unsigned n = w0 & 0xfff;
        if (f->noaudio || !n || n % 9 || n > 9 * 32)
            return interp(f, h);
        if (f->check)
            return audio_checked(f, h, w0, w1);
        hle_dma_read(t, 0x430, w1, n + 15);
        adpcm(t, w0);
        break;
    }
    case H_MIX:
        if (f->noaudio || (hle_dm32(t, 0x10) & 15) || !vco_clear(t))
            return interp(f, h);
        if (f->check)
            return audio_checked(f, h, w0, w1);
        mix(t, w0, w1);
        break;
    case H_SIGNAL:                                      /* set SIG3, clear SIG1 and SIG2, raise the SP interrupt: the call ends there, as the JIT's does */
        REG(f, R_AT) = 0x00012810;
        if (flush(f) != HLE_OK)
            return HLE_DECLINE;
        if (hle_mtc0(t, 4, 0x00012810)) {
            hle_cut(t, PC_SIGNALLED);
            return HLE_OK;
        }
        return interp(f, PC_SIGNALLED);
    default:
        return interp(f, h);
    }
    f->c->pc = REG(f, R_K0) & 0xffc;
    return HLE_STOP;
}

static int loops_(struct boss *f);
static int loops(struct boss *f)
{
    int rc = loops_(f);
    return rc == HLE_OK && flush(f) != HLE_OK ? HLE_DECLINE : rc;
}

static int loops_(struct boss *f)
{
    struct hle_task *t = f->t;
    uint32_t *r = f->c->r;
    for (;;) {
        uint32_t w0, w1;
        int rc;
        if (f->c->pc == PC_MAIN) {
            uint32_t st;
            if (hle_poll_status(t, R_V0, &st))
                return hle_decline(t, "SP_STATUS polled too often in the main list");
            if (!r[R_SP]) {
                hle_dma_read(t, IN_MAIN, r[R_S8], 0xff);
                r[R_SP] = (uint32_t)-0x100;
                r[R_S8] += 0x100;
            }
            if (st & SIG0) {
                hle_mtc0(t, 4, 0x200);
                hle_st8(t, F_SIG, 1);
            }
            w0 = hle_dm32(t, IN_MAIN + 0x100 + r[R_SP]);
            w1 = hle_dm32(t, IN_MAIN + 0x104 + r[R_SP]);
            r[R_SP] += 8;
            r[R_V0] = 0;
        } else if (f->c->pc == PC_SUB) {
            if (!r[R_S0]) {
                hle_dma_read(t, IN_SUB, r[R_S1], 0xff);
                r[R_S0] = (uint32_t)-0x100;
                r[R_S1] += 0x100;
            }
            w0 = hle_dm32(t, IN_SUB + 0x100 + r[R_S0]);
            w1 = hle_dm32(t, IN_SUB + 0x104 + r[R_S0]);
            r[R_S0] += 8;
        } else if (f->c->pc == PC_ZRES) {
            rc = objects(f, 1);
            if (rc != HLE_STOP)
                return rc;
            continue;
        } else {
            return hle_decline(t, "the microcode's code stopped outside the loops");
        }
        if (f->trace)
            fprintf(stderr, "boss %s %08x %08x\n", f->c->pc == PC_MAIN ? "main" : "sub ", w0, w1);
        rc = command(f, w0, w1);
        if (rc != HLE_STOP)
            return rc;
    }
}

static int boss_run(struct hle_task *t, const struct hle_ucode *u)
{
    static int jit = -1;
    struct hle_cpu c;
    struct boss f;
    int rc;
    (void)u;
    if (jit < 0)
        jit = getenv("HLE_BOSS_JIT") != NULL;
    if (jit)
        return hle_decline(t, "Boss Game: left to the JIT (HLE_BOSS_JIT)");
    if (hle_exact()) {
        t->cut_ok = 1;
        return hle_interp_task(t);
    }
    memset(&f, 0, sizeof(f));
    f.t = t;
    f.c = &c;
    f.trace = getenv("HLE_BOSS_TRACE") != NULL;
    f.check = getenv("HLE_BOSS_CHECK") != NULL;
    f.noaudio = getenv("HLE_BOSS_NOAUDIO") != NULL;   /* (development: the audio commands on the microcode's own code) */
    {
        uint32_t size = hle_dm32(t, 0xfec) - hle_dm32(t, 0xfe8);
        f.acc_lim = size >= ACC_MAX ? ACC_MAX : size & ~7u;
    }
    f.stops[PC_MAIN >> 2] = f.stops[PC_SUB >> 2] = f.stops[PC_ZRES >> 2] = 1;
    hle_cpu_init(t, &c, t->start_pc, 1u << 24);
    if (!t->start_pc) {
        c.stop_pc = PC_MAIN;
        rc = hle_rsp_run(t, &c);
        while (rc == HLE_STOP && t->imem[PC_MAIN >> 2] != 0x40022000u && c.steps < 4096)       /* (the boot code passes this pc before the text is there) */
            rc = hle_rsp_run(t, &c);
        if (rc != HLE_STOP)
            return rc;
        if (t->imem[PC_MAIN >> 2] != 0x40022000u)
            return hle_decline(t, "the main loop was not reached");
    } else {
        rc = interp(&f, t->start_pc);
        if (rc != HLE_STOP)
            return rc;
    }
    if ((b16(t, TAB + 0x02) & 0xfff) != 0x1ac || (b16(t, TAB + 0x10) & 0xfff) != H_OBJ || (b16(t, RTAB + 2 * 0xdf) & 0xfff) != L_END || (b16(t, OBJ_TAB + 4) & 0xfff) != O_TRI)
        return hle_decline(t, "the handler tables are not what they were");
    if (f.acc_lim < 512)
        return hle_decline(t, "an RDP output buffer of less than 512 bytes");
    rc = loops(&f);
    return rc;
}

static unsigned boss_wait_pc(const struct hle_ucode *u, const uint32_t *imem)
{
    (void)u;
    return imem[PC_MAIN >> 2] == 0x40022000u && imem[(PC_CUT0 - 4) >> 2] == 0x40022000u ? PC_CUT0 : 0;
}

static int boss_is_wait(const struct hle_ucode *u, const uint32_t *imem, unsigned pc)
{
    return boss_wait_pc(u, imem) && (pc == PC_CUT0 || pc == PC_CUT3 || pc == PC_SIGNALLED);
}

/* A call at a wait's pc with the awaited signal as it was: the JIT's idle slice polls its N times and leaves the state it started from, with the status in the register of the poll
 * (v0 at the SIG0 wait, gp at the SIG3 wait) and the fork's tracker at its limit. The handhelds' core makes about 60 such calls a frame. */
static int boss_idle(struct hle_task *t, const struct hle_ucode *u)
{
    struct hle_cpu c;
    uint32_t st = *t->cr[4];
    (void)u;
    if (hle_exact())
        return 0;
    if (t->start_pc == PC_CUT0 ? (st & SIG0) != 0 : t->start_pc == PC_CUT3 ? (st & 0x400) == 0 : 1)
        return 0;
    hle_cpu_init(t, &c, t->start_pc, 0);
    c.r[t->start_pc == PC_CUT0 ? R_V0 : R_GP] = st;
    prsp_poll_idle_mark(c.r);
    return 1;
}

static const struct hle_family l_fam = { .name = "boss", .run = boss_run, .wait_pc = boss_wait_pc, .is_wait = boss_is_wait, .idle = boss_idle };

/* dead at the end of a call: the RDP list buffer (not filled here), the output buffer and the object buffer with the triangle code's scratch behind it */
static const struct hle_dead_range l_dead[] = { { 0xb70, 0xbb0 }, { 0xc20, 0xe20 }, { 0xe30, 0xee0 } };
/* the text is followed by the game's variables inside the 4 KiB the id covers: every other id runs as this build by its live signature (armlet_hle_alias) */
HLE_UCODE(l_boss) = { .id = 0x092a3eea4bd0b783ull, .name = "Boss Game Studios (World Driver Championship, Stunt Racer 64)", .fam = &l_fam, .ring_off = 0xfe8, .dead = l_dead, .n_dead = 3,
                      .live_sig = 0x0301f18f6c9054e2ull, .live_did = 0x9a5420d373c8070aull };

#endif
