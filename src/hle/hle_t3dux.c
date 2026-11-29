/*
 * arMLEt - hle_t3dux.c: T3DUX 0.83 / 0.85 (Shin Nihon Pro Wrestling Toukon Road 1 and 2, Last Legion UX; docs/ucode-t3dux.md)
 *
 * An object microcode of the Turbo3D line: no clipping, no lighting, no display list. A task is a list of objects (24 bytes each: global state, state, vertices, triangles and two
 * tables); the microcode copies the states' RDP lists, transforms the object's vertices and sets up its triangles, flushing after every piece. run(): the start-up, a yield and the
 * task's end on the interpreter, the object loop in C here, on the real DMEM (the microcode's buffers are where it keeps them, so nothing is masked in a compare).
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdint.h>
#include <string.h>

#include "hle.h"
#include "hle_fx.h"

#ifdef ARMLET_NATIVE

#ifdef ARMLET_HLE_MUTATE
#define MUT(n, ok, bad) (ARMLET_HLE_MUTATE == (n) ? (bad) : (ok))
#else
#define MUT(n, ok, bad) (ok)
#endif

enum { T3_085, T3_083 };            /* hle_ucode.tri_variant */

enum {
    PC_HEAD = 0x120, PC_TAIL = 0x254,
    PERSP = 0x78,                   /* the global state (100 bytes): perspective scale, other modes at +8, the segment table, the viewport, its RDP list */
    GS_MODE = 0x80, SEG = 0x88, VP = 0xc8, GS_LIST = 0xd8,
    ST = 0xe0,                      /* the state (24 bytes): see docs */
    MTX = 0xf8,
    VTX = 0x140, TRI = 0x740,
    CMD = 0xb40, CMD_BYTES = 360,   /* 15 objects */
    CHUNK = 0xca8, CHUNK_END = 0xd18,
    OUT = 0xd28,
    K_ONES = 0x20, K_TWO = 0x30, K_LIM = 0x40, SEG_MASK = 0x48,
    RING_POS = 0x54, TILE = 0x58, RING_LO = 0x68, RING_HI = 0x6c, RA = 0x70, TILE_MASK = 0x74,
    SIG0 = 0x80, OBJ_LIMIT = 30000
};

struct t3 {
    struct hle_task *t;
    uint32_t s7, t8, t9, s8;
    int v083;
};

static inline int16_t sat16(int32_t v) { return hle_clamp16(v); }
static inline int16_t dms(const struct hle_task *t, unsigned a) { return (int16_t)hle_dm16(t, a); }
/* a halfword at any address (the tables' addresses are the game's) */
static inline int16_t dmb16(const struct hle_task *t, uint32_t a) { return (int16_t)(hle_dm8(t, a) << 8 | hle_dm8(t, a + 1)); }

static inline uint32_t seg(const struct hle_task *t, uint32_t a)
{
    return (a & hle_dm32(t, SEG_MASK)) + hle_dm32(t, SEG + ((a >> 22) & 60));
}

/* a DMA read as the microcode issues it: `mem` and `len` are register values */
static int dma_rd(struct hle_task *t, uint32_t mem, uint32_t dram, uint32_t len)
{
    if ((mem & 0x1000) || len > 0xfff)
        return hle_decline(t, "T3DUX: a DMA read into IMEM or of more than one row");
    hle_dma_read(t, mem & 0xfff, dram, len);
    return HLE_OK;
}

/* ---- flush (0x370): the output buffer into the RDP ring ---------------------------------------------------------------------------------------------------------------------- */
static int flush(struct t3 *z)
{
    struct hle_task *t = z->t;
    uint32_t pos = hle_dm32(t, RING_POS), n = z->s7 - OUT, cur;
    z->s7 = OUT;
    if ((int32_t)n <= 0)
        return HLE_OK;
    if (MUT(720, (int32_t)(hle_dm32(t, RING_HI) - (pos + n)) < 0, (int32_t)(hle_dm32(t, RING_HI) - (pos + n)) <= 0)) {     /* the ring starts again */
        if (*t->cr[11] & 0x400)
            return hle_decline(t, "T3DUX: DPC_STATUS start valid at the ring's wrap");
        pos = hle_dm32(t, RING_LO);
        if (*t->cr[10] == pos)
            return hle_decline(t, "T3DUX: the RDP is at the ring's start");
        if (hle_mtc0(t, 8, pos))
            return hle_decline(t, "T3DUX: an SP register write halted the RSP");
    }
    cur = *t->cr[10];
    if ((int32_t)(pos - cur) < 0 && (int32_t)(pos + n - cur) >= 0)
        return hle_decline(t, "T3DUX: the RDP is inside the stretch to write");
    hle_dma_write(t, OUT, pos, n - 1);
    hle_st32(t, RING_POS, pos + n);
    if (hle_mtc0(t, 9, pos + n))
        return hle_decline(t, "T3DUX: an SP register write halted the RSP");
    return HLE_OK;
}

/* ---- a state's RDP list (0x41c): chunks of 14 commands, each chunk flushed ---------------------------------------------------------------------------------------------------- */
static int sublist(struct t3 *z, uint32_t list)
{
    struct hle_task *t = z->t;
    uint32_t src;
    unsigned chunks = 0;
    if (!list)
        return flush(z);
    src = seg(t, list);
    for (;;) {
        unsigned a;
        if (++chunks > 4096)
            return hle_decline(t, "T3DUX: an RDP list without an end");
        hle_dma_read(t, CHUNK, src, 119);
        for (a = CHUNK; a != CHUNK_END; ) {
            uint32_t w0 = hle_dm32(t, a), w1 = hle_dm32(t, a + 4);
            unsigned op = w0 >> 24;
            if (!w0)
                return flush(z);
            a += 8;
            src += 8;
            if (op >= 0xfd)                                 /* an image address */
                w1 = seg(t, w1);
            if (op == 0xf5) {                               /* G_SETTILE: kept for the triangles that name their own tile */
                hle_st32(t, TILE, w0);
                hle_st32(t, TILE + 4, w1 & MUT(738, hle_dm32(t, TILE_MASK), 0xffffffffu));
            }
            if ((op & 0xfe) == MUT(721, 0xe4, 0xe6)) {      /* a texture rectangle takes the next command with it */
                if (a == CHUNK_END)
                    return hle_decline(t, "T3DUX: a texture rectangle across two chunks");
                hle_st32(t, z->s7, w0);
                hle_st32(t, z->s7 + 4, w1);
                z->s7 += 8;
                w0 = hle_dm32(t, a);
                w1 = hle_dm32(t, a + 4);
                a += 8;
                src += 8;
            }
            hle_st32(t, z->s7, w0);
            hle_st32(t, z->s7 + 4, w1);
            z->s7 += 8;
        }
        if (flush(z) != HLE_OK)
            return HLE_DECLINE;
    }
}

static int mode_and_list(struct t3 *z, unsigned mode, unsigned list)
{
    struct hle_task *t = z->t;
    hle_st32(t, z->s7, hle_dm32(t, mode));
    hle_st32(t, z->s7 + 4, hle_dm32(t, mode + 4));
    z->s7 += 8;
    return sublist(z, hle_dm32(t, list));
}

/* ---- the vertex transform (0x540): 8 bytes (x, y, z, pad) to 8 bytes (screen x, y, z, z fraction), in place ------------------------------------------------------------------- */
struct xf {
    int16_t mi[4][4], sc[4], tr[4], lim[4];
    uint16_t mf[4][4], persp;
};

static void xf_load(const struct hle_task *t, struct xf *c)
{
    int r, k;
    for (r = 0; r < 4; r++)
        for (k = 0; k < 4; k++) {
            c->mi[r][k] = dms(t, MTX + 8 * (unsigned)r + 2 * (unsigned)k);
            c->mf[r][k] = hle_dm16(t, MTX + 32 + 8 * (unsigned)r + 2 * (unsigned)k);
        }
    for (k = 0; k < 4; k++) {
        c->sc[k] = sat16((int32_t)dms(t, VP + 2 * (unsigned)k) * dms(t, K_ONES + 2 * (unsigned)k));
        c->tr[k] = dms(t, VP + 8 + 2 * (unsigned)k);
        c->lim[k] = dms(t, K_LIM + 2 * (unsigned)(k & 2));
    }
    c->persp = hle_dm16(t, PERSP);
}

static inline void xf_vertex(const struct xf *c, const int16_t in[3], uint16_t o[4], int clamp)
{
    int32_t P[4], R;
    struct hle_pair d;
    int k;
    for (k = 0; k < 4; k++) {
        hle_acc a = c->mf[3][k];
        uint16_t f;
        int r;
        for (r = 0; r < 3; r++)
            a += (hle_acc)c->mf[r][k] * in[r] + (((hle_acc)c->mi[r][k] * in[r]) << 16);
        a = hle_wrap48(a);
        f = hle_uclamp(a);
        P[k] = hle_fx(hle_sclamp(hle_wrap48(a + ((hle_acc)c->mi[3][k] << 16))), f);
    }
    d = hle_double32((int32_t)hle_rcp32(hle_pair32(hle_pair_acc(hle_mac_32xu16(P[3], c->persp)))));
    if (clamp && d.i < 0)
        d.i = MUT(722, 0x7fff, 0x7ffe);
    R = hle_pair32(d);
    for (k = 0; k < 3; k++) {
        int32_t S = hle_fx(hle_sclamp(hle_mac_32x32(P[k], R)), hle_uclamp(hle_mac_32x32_before_h(P[k], R)));
        struct hle_pair T = hle_pair_acc(hle_mac_32xu16(S, c->persp));
        hle_acc a = hle_wrap48(((hle_acc)c->tr[k] << 16) + (hle_acc)T.f * c->sc[k] + (((hle_acc)T.i * c->sc[k]) << 16));
        int16_t v = hle_sclamp(a);
        if (v > c->lim[k])
            v = c->lim[k];
        o[k] = (uint16_t)(sat16((int32_t)v + MUT(723, 2, 1)) & 0xfffc);
        if (k == 2)
            o[3] = hle_uclamp(a);
    }
}

static int transform(struct t3 *z)
{
    struct hle_task *t = z->t;
    unsigned n = hle_dm8(t, ST + 6), a = VTX + 8 * (unsigned)hle_dm8(t, ST + 7), i;
    struct xf c;
    hle_st32(t, RA, 0x244);
    if (!n)
        return HLE_OK;
    xf_load(t, &c);
    for (i = 0; i < n; i++, a += 8) {
        int16_t in[3] = { dms(t, a), dms(t, a + 2), dms(t, a + 4) };
        uint16_t o[4];
        xf_vertex(&c, in, o, 1);
        hle_st16(t, a, o[0]);
        hle_st16(t, a + 2, o[1]);
        hle_st16(t, a + 4, o[2]);
        hle_st16(t, a + 6, o[3]);
    }
    if (hle_dm8(t, ST + 9) & 4) {                           /* the transformed vertices go back to the game */
        int32_t cnt = (int8_t)hle_dm8(t, ST + 6), v0 = (int8_t)hle_dm8(t, ST + 7);
        uint32_t mem = (uint32_t)(VTX + v0 * 16), len = (uint32_t)(cnt * 16 - 1);
        if ((mem & 0x1000) || len > 0xfff)
            return hle_decline(t, "T3DUX: a DMA write from IMEM or of more than one row");
        hle_dma_write(t, mem, seg(t, z->s8), len);
    }
    return HLE_OK;
}

/* ---- the triangle setup (0x800) ----------------------------------------------------------------------------------------------------------------------------------------------- */
static inline int16_t vcr(int16_t v, int16_t lim) { return v < 0 ? (v <= ~lim ? (int16_t)~lim : v) : (v >= lim ? lim : v); }

/* the edge coefficients, shade, texture and depth blocks at the output pointer; X, Y and the attributes (r g b a s t w z) of the top, middle and bottom vertex,
 * C the signed area as the sort left it */
static void tri_out(struct t3 *z, const int16_t *X, const int16_t *Y, int16_t A[3][8], int32_t C, unsigned cmd0, unsigned cmd1, unsigned ymask, const uint32_t *xa)
{
    struct hle_task *t = z->t;
    unsigned b = z->s7, j, l;
    int16_t d[6], d4[6], si[6];
    uint16_t sf[6];
    int32_t R1, R2, Rd[6], E;
    uint16_t pf;
    int16_t pi;
    int16_t dei[8], dxi[8], xh = X[0], xm = X[1];
    uint16_t def[8], dxf[8];
    /* 1 / C: the table's value doubled, then one Newton step */
    R1 = hle_pair32(hle_double32((int32_t)hle_rcp32(C)));
    pf = hle_uclamp(hle_mac_32x32_before_h(R1, C));
    pi = hle_sclamp(hle_mac_32x32(R1, C));
    E = hle_fx(sat16((int32_t)dms(t, K_TWO + 6) - pi - (pf != 0)), (uint16_t)(0 - pf));
    R2 = hle_fx(hle_sclamp(hle_mac_32x32(R1, E)), hle_uclamp(hle_mac_32x32_before_h(R1, E)));
    d[0] = sat16((int32_t)X[2] - X[1]); d[1] = sat16((int32_t)Y[2] - Y[1]);
    d[2] = sat16((int32_t)X[1] - X[0]); d[3] = sat16((int32_t)Y[1] - Y[0]);
    d[4] = sat16((int32_t)X[2] - X[0]); d[5] = sat16((int32_t)Y[2] - Y[0]);
    for (j = 1; j < 6; j += 2) {
        hle_acc s;
        Rd[j] = hle_pair32(hle_pair_acc(hle_mac_32xu16((int32_t)hle_rcp32(d[j]), 8)));
        s = hle_mac_32x32(Rd[j], (int32_t)d[j - 1] * MUT(724, 16384, 8192));
        si[j] = vcr(hle_sclamp(s), 0x1cc);
        sf[j] = hle_uclamp(s);
    }
    for (j = 0; j < 6; j++)
        d4[j] = sat16((int32_t)d[j] * 4);
    hle_st8(t, b, (uint8_t)cmd0);
    hle_st8(t, b + 1, (uint8_t)cmd1);
    if (xa) {                                               /* x is read again here: a vertex may lie in the output ring (T3D) */
        xh = dms(t, xa[0]);
        xm = dms(t, xa[1]);
    }
    hle_st16(t, b + 2, (uint16_t)((unsigned)Y[2] & ymask));
    hle_st16(t, b + 4, (uint16_t)((unsigned)Y[1] & ymask));
    hle_st16(t, b + 6, (uint16_t)((unsigned)Y[0] & ymask));
    hle_st32(t, b + 8, (uint32_t)((int32_t)xm * 16384));
    hle_st16(t, b + 12, (uint16_t)si[1]);
    hle_st16(t, b + 14, sf[1]);
    hle_st32(t, b + 16, (uint32_t)((int32_t)xh * 16384));
    hle_st16(t, b + 20, (uint16_t)si[5]);
    hle_st16(t, b + 22, sf[5]);
    hle_st32(t, b + 24, (uint32_t)((int32_t)xh * 16384));
    hle_st16(t, b + 28, (uint16_t)si[3]);
    hle_st16(t, b + 30, sf[3]);
    b += 32;
    for (l = 0; l < 8; l++) {
        int16_t lh = sat16((int32_t)A[2][l] - A[0][l]), hm = sat16((int32_t)A[0][l] - A[1][l]);
        hle_acc e = hle_wrap48((hle_acc)lh * hle_fx_f(Rd[5]) + (((hle_acc)lh * hle_fx_i(Rd[5])) << 16));
        int32_t N = (int32_t)(uint32_t)((int64_t)lh * d4[3] + (int64_t)hm * d4[MUT(725, 5, 3)]);
        dei[l] = hle_sclamp(e);
        def[l] = hle_uclamp(e);
        dxi[l] = hle_sclamp(hle_mac_32x32(N, R2));
        dxf[l] = hle_uclamp(hle_mac_32x32_before_h(N, R2));
    }
    for (j = 0; j < 2; j++) {                               /* shade, then texture: value, d/dx, d/de; no d/dy */
        unsigned o = 4 * j;
        if (j && !(cmd0 & 2))
            break;
        for (l = 0; l < 4; l++) {
            hle_st16(t, b + 2 * l, (uint16_t)A[0][o + l]);
            hle_st16(t, b + 8 + 2 * l, (uint16_t)dxi[o + l]);
            hle_st16(t, b + 24 + 2 * l, dxf[o + l]);
            hle_st16(t, b + 32 + 2 * l, (uint16_t)dei[o + l]);
            hle_st16(t, b + 48 + 2 * l, def[o + l]);
        }
        hle_st32(t, b + 16, 0); hle_st32(t, b + 20, 0);
        hle_st32(t, b + 40, 0); hle_st32(t, b + 44, 0);
        hle_st32(t, b + 56, 0); hle_st32(t, b + 60, 0);
        b += 64;
    }
    if (cmd0 & 1) {
        int16_t mh = sat16((int32_t)A[1][7] - A[0][7]);
        int32_t N = (int32_t)(uint32_t)((int64_t)mh * d4[4] + (int64_t)mh * d4[2]);
        hle_acc zz = hle_wrap48(((hle_acc)A[0][7] * 32) << 16);
        struct hle_pair de = hle_pair_acc(hle_wrap48((hle_acc)hle_fx(dei[7], def[7]) * MUT(726, 32, 16)));
        struct hle_pair dx = hle_pair_acc(hle_wrap48((hle_acc)hle_fx(dxi[7], dxf[7]) * 32));
        hle_st16(t, b, (uint16_t)hle_sclamp(zz));
        hle_st16(t, b + 2, hle_uclamp(zz));
        hle_st16(t, b + 4, (uint16_t)dx.i);
        hle_st16(t, b + 6, dx.f);
        hle_st16(t, b + 8, (uint16_t)de.i);
        hle_st16(t, b + 10, de.f);
        hle_st16(t, b + 12, (uint16_t)hle_sclamp(hle_mac_32x32(N, R2)));
        hle_st16(t, b + 14, hle_uclamp(hle_mac_32x32_before_h(N, R2)));
        b += 16;
    }
    z->s7 = b;
}

/* the triangle list (0x78c): 8 bytes each (three vertices, the colour's index, three texture coordinate indices, the tile byte) */
static int triangles(struct t3 *z)
{
    struct hle_task *t = z->t;
    unsigned at = TRI, end = TRI + 8 * (unsigned)hle_dm8(t, ST + 8);
    hle_st32(t, RA, 0x254);
    if ((hle_dm8(t, ST + 9) & 4) || at == end)
        return HLE_OK;
    while (at != end) {
        unsigned va[3], k, flags = hle_dm16(t, ST + 4), b7 = hle_dm8(t, at + 7), swaps = 0;
        uint32_t tp[3], zw = 0;
        int16_t X[3], Y[3], A[3][8];
        int32_t C, b3 = (int8_t)hle_dm8(t, at + 3);
        hle_acc ca;
        for (k = 0; k < 3; k++) {
            va[k] = VTX + 8 * (unsigned)hle_dm8(t, at + k);
            tp[k] = z->t8 + 4 * (uint32_t)hle_dm8(t, at + 4 + k);
            X[k] = dms(t, va[k]);
            Y[k] = dms(t, va[k] + 2);
            zw |= hle_dm32(t, va[k] + 4);
        }
        at += 8;
        ca = hle_dot16_acc(sat16((int32_t)X[2] - X[0]), sat16((int32_t)Y[1] - Y[0]), sat16((int32_t)X[0] - X[1]), sat16((int32_t)Y[2] - Y[0]));
        C = (int32_t)((uint32_t)hle_acc_hi(ca) << 16 | hle_acc_md(ca));
        if (MUT(734, (int32_t)zw < 0, 0) || ((flags & MUT(727, 0x2000, 0x1000)) && C < 0) || C == 0) {
            /* not drawn: its tile command still goes out */
            if (b7) {
                unsigned o = z->v083 ? 0 : 8;
                hle_st32(t, z->s7 + o, hle_dm32(t, TILE));
                hle_st32(t, z->s7 + o + 4, hle_dm32(t, TILE + 4) | (uint32_t)b7 << 20);
                if (!z->v083)
                    hle_st8(t, z->s7, 0xe7);
                z->s7 += o + 8;
                if (flush(z) != HLE_OK)
                    return HLE_DECLINE;
            }
            continue;
        }
#define SWAP(i, j) do { unsigned u_ = va[i]; uint32_t p_ = tp[i]; int16_t x_ = X[i], y_ = Y[i]; va[i] = va[j]; tp[i] = tp[j]; X[i] = X[j]; Y[i] = Y[j]; \
                        va[j] = u_; tp[j] = p_; X[j] = x_; Y[j] = y_; swaps ^= 1; } while (0)
        for (;;) {
            if (Y[1] < Y[0])
                SWAP(0, 1);
            if (!(Y[2] < Y[1]))
                break;
            SWAP(1, 2);
        }
#undef SWAP
        if (swaps) {
            uint16_t lo = (uint16_t)C;
            C = hle_fx(sat16(0 - (int32_t)hle_fx_i(C) - (lo != 0)), (uint16_t)(0 - lo));
        }
        /* colours: one for the triangle, or (0x200) one a vertex */
        for (k = 0; k < 3; k++) {
            uint32_t a = (flags & 0x200) ? (uint32_t)(b3 * 4) + z->t9 + (va[MUT(733, k, 0)] >> 1) : (((uint32_t)b3 << 2) & 1020) + z->t8;
            unsigned l;
            for (l = 0; l < 4; l++)
                A[k][l] = hle_dm8(t, a + l);
        }
        {
            uint32_t tile = hle_dm32(t, TILE + 4) | (uint32_t)(z->v083 ? (int32_t)b7 : MUT(735, (int32_t)(int8_t)b7, (int32_t)b7)) << 20;
            unsigned o = z->v083 ? 0 : 8;
            hle_st32(t, z->s7 + o, hle_dm32(t, TILE));
            hle_st32(t, z->s7 + o + 4, tile);
        }
        for (k = 0; k < 3; k++) {
            A[k][4] = dmb16(t, tp[k]);
            A[k][5] = dmb16(t, tp[k] + 2);
            A[k][6] = 0x7fff;
        }
        if (z->v083) {
            if ((b7 >> 4) & 7)
                return hle_decline(t, "T3DUX: an output pointer that is not a command's");
            z->s7 += MUT(730, b7 >> 4, 8);
        } else if (b7 & 0x80) {
            hle_st8(t, z->s7, 0xe7);
            z->s7 += 16;
        }
        for (k = 0; k < 3; k++)
            A[k][7] = dms(t, va[k] + 4);
        tri_out(z, X, Y, A, C, hle_dm8(t, ST + 5) | 0xccu, (C < 0 ? 0x80u : 0u) | hle_dm8(t, ST + 3), 0xffff, NULL);
        if (flush(z) != HLE_OK)
            return HLE_DECLINE;
    }
    hle_st32(t, z->s7, 0xe7000000u);
    hle_st32(t, z->s7 + 4, 0);
    z->s7 += 8;
    return flush(z);
}

/* ---- the object loop (0x120) -------------------------------------------------------------------------------------------------------------------------------------------------- */
static int object(struct t3 *z, uint32_t state, uint32_t vtx, uint32_t tris, uint32_t tab, uint32_t tab_src)
{
    struct hle_task *t = z->t;
    int32_t cnt;
    unsigned flag, skip_xf;
    z->t9 = state;
    z->t8 = vtx;
    z->s8 = tris;
    hle_dma_read(t, ST, seg(t, state), 23);
    if (vtx) {
        int32_t n = (int8_t)hle_dm8(t, ST + 6), v0 = (int8_t)hle_dm8(t, ST + 7);
        if (dma_rd(t, (uint32_t)(VTX + v0 * 8), seg(t, vtx), (uint32_t)(n * 8 - 1)) != HLE_OK)
            return HLE_DECLINE;
    }
    if (!(hle_dm8(t, ST + 9) & 1))
        hle_dma_read(t, MTX, seg(t, state + 24), 63);
    if (mode_and_list(z, ST + 16, ST + 12) != HLE_OK)
        return HLE_DECLINE;
    /* the colour and texture coordinate tables, at a DMEM address the object gives */
    z->t8 = tab;
    z->t9 = tab - 160;
    if (tab_src && dma_rd(t, tab + 4 * (uint32_t)hle_dm8(t, ST + 11), seg(t, tab_src), 4 * (uint32_t)hle_dm8(t, ST + 10) - 1) != HLE_OK)
        return HLE_DECLINE;
    flag = hle_dm8(t, ST + 9);
    cnt = (int8_t)hle_dm8(t, ST + 8);
    if (flag & 4)
        skip_xf = (unsigned)cnt & 2;                        /* (the microcode tests the count it has just loaded) */
    else if (!cnt)
        skip_xf = 0;
    else {
        if (dma_rd(t, TRI, seg(t, tris), (uint32_t)(cnt * 8 - 1)) != HLE_OK)
            return HLE_DECLINE;
        skip_xf = flag & 2;
    }
    if (!skip_xf && transform(z) != HLE_OK)
        return HLE_DECLINE;
    return triangles(z);
}

static const uint32_t l_consts[8] = { 0x00000001, 0x0002ffff, 0x40000004, 0xfffc0200, 0x7ffffff8, 0x000800fd, 0x00208000, 0x01cccccc };

static int t3_run(struct hle_task *t, const struct hle_ucode *u)
{
    struct hle_cpu c;
    struct t3 z;
    uint32_t k0, k1, gp;
    unsigned objs = 0, k;
    int rc;
    hle_cpu_init(t, &c, t->start_pc, 1u << 24);
    c.stop_pc = PC_HEAD;
    rc = hle_rsp_run(t, &c);
    if (rc != HLE_STOP)
        return rc;
    c.stop_pc = 0x1000;
    for (k = 0; k < 8; k++)
        if (hle_dm32(t, 4 * k) != l_consts[k])              /* the constants the microcode keeps in v31 and v30 */
            return hle_rsp_run(t, &c);
    memset(&z, 0, sizeof(z));
    z.t = t;
    z.v083 = u->tri_variant == T3_083;
    z.s7 = c.r[HLE_REG_S7];
    k0 = c.r[HLE_REG_K0];
    k1 = c.r[HLE_REG_K1];
    gp = c.r[28];
    for (;;) {
        uint32_t w[6];
        if (++objs > OBJ_LIMIT)
            return hle_decline(t, "T3DUX: more objects than the status polls allow");
        if (*t->cr[5] || *t->cr[6] || k1 < CMD || k1 > CMD + CMD_BYTES - 24 || (k1 & 3))
            return hle_decline(t, "T3DUX: a busy DMA or a command pointer outside the buffer");
        for (k = 0; k < 6; k++)
            w[k] = hle_dm32(t, k1 + 4 * k);
        k0 += 24;
        k1 += 24;
        gp -= 24;
        if (w[0]) {
            hle_dma_read(t, PERSP, seg(t, w[0]), 99);
            if (mode_and_list(&z, GS_MODE, GS_LIST) != HLE_OK)
                return HLE_DECLINE;
        }
        if (!w[1] || object(&z, w[1], w[2], w[3], w[5], w[4]) != HLE_OK) {
            if (w[1])
                return HLE_DECLINE;
            c.pc = 0x274;                                   /* the end of the task */
            return hle_rsp_run(t, &c);
        }
        if (*t->cr[4] & SIG0) {                             /* a yield request: the microcode's own code from the poll on */
            c.r[HLE_REG_S7] = z.s7;
            c.r[HLE_REG_K0] = k0;
            c.r[HLE_REG_K1] = k1;
            c.r[28] = gp;
            c.pc = PC_TAIL;
            return hle_rsp_run(t, &c);
        }
        if ((int32_t)gp <= 0) {
            hle_dma_read(t, CMD, k0, CMD_BYTES - 1);
            gp = CMD_BYTES;
            k1 = CMD;
        }
    }
}

/* ==== Dark Rift's and Space Dynamites' second microcode ======================================================================================================================== */
/* The same line without the UX tables: objects of 16 bytes, vertices of 16 (the colour and the texture coordinates behind the position), triangles of 4, and the RDP reading
 * its commands from DMEM (XBUS): the output ring is DMEM 0x7b0 .. 0xbb0. */
enum {
    DR_HEAD = 0x0cc, DR_TAIL = 0x1d0, DR_END = 0x1f0,
    DR_TRI = 0x540, DR_CMD = 0x640, DR_CMD_BYTES = 240, DR_CHUNK = 0x730, DR_CHUNK_END = 0x7a0, DR_RING = 0x7b0, DR_RING_END = 0xbb0,
    DR_PROVOKE = 0xbb0              /* the three vertex addresses of a flat triangle, behind the ring */
};

/* 0x2ec: room for `need` bytes at the output pointer */
static int dr_reserve(struct t3 *z, uint32_t need)
{
    struct hle_task *t = z->t;
    uint32_t cur;
    if (MUT(728, (int32_t)(DR_RING_END - (z->s7 + need)) < 0, (int32_t)(DR_RING_END - (z->s7 + need)) <= 0)) {
        if (*t->cr[11] & 0x400)
            return hle_decline(t, "T3D: DPC_STATUS start valid at the ring's wrap");
        if (*t->cr[10] == DR_RING)
            return hle_decline(t, "T3D: the RDP is at the ring's start");
        z->s7 = DR_RING;
        if (hle_mtc0(t, 8, DR_RING))
            return hle_decline(t, "T3D: an SP register write halted the RSP");
    }
    cur = *t->cr[10];
    if ((int32_t)(z->s7 - cur) < 0 && (int32_t)(z->s7 + need - cur) >= 0)
        return hle_decline(t, "T3D: the RDP is inside the stretch to write");
    return HLE_OK;
}

static inline int dr_end(struct t3 *z)
{
    return hle_mtc0(z->t, 9, z->s7) ? hle_decline(z->t, "T3D: an SP register write halted the RSP") : HLE_OK;
}

static int dr_mode_and_list(struct t3 *z, unsigned mode, unsigned list_at)
{
    struct hle_task *t = z->t;
    uint32_t list, src;
    unsigned chunks = 0;
    if (dr_reserve(z, 120) != HLE_OK)
        return HLE_DECLINE;
    hle_st32(t, z->s7, hle_dm32(t, mode));
    hle_st32(t, z->s7 + 4, hle_dm32(t, mode + 4));
    z->s7 += 8;
    list = hle_dm32(t, list_at);
    if (!list)
        return dr_end(z);
    src = seg(t, list);
    for (;;) {
        unsigned a;
        if (++chunks > 4096)
            return hle_decline(t, "T3D: an RDP list without an end");
        hle_dma_read(t, DR_CHUNK, src, 119);
        for (a = DR_CHUNK; a != DR_CHUNK_END; ) {
            uint32_t w0 = hle_dm32(t, a), w1 = hle_dm32(t, a + 4);
            if (!w0)
                return dr_end(z);
            a += 8;
            src += 8;
            if (((int32_t)w0 >> 24) + 3 >= MUT(729, 0, 1))  /* an image address (and any command below 0x80) */
                w1 = seg(t, w1);
            if (((w0 >> 24) & 0xfe) == 0xe4) {
                if (a == DR_CHUNK_END)
                    return hle_decline(t, "T3D: a texture rectangle across two chunks");
                hle_st32(t, z->s7, w0);
                hle_st32(t, z->s7 + 4, w1);
                z->s7 += 8;
                w0 = hle_dm32(t, a);
                w1 = hle_dm32(t, a + 4);
                a += 8;
                src += 8;
            }
            hle_st32(t, z->s7, w0);
            hle_st32(t, z->s7 + 4, w1);
            z->s7 += 8;
        }
        if (dr_end(z) != HLE_OK || dr_reserve(z, 112) != HLE_OK)
            return HLE_DECLINE;
    }
}

static int dr_transform(struct t3 *z)
{
    struct hle_task *t = z->t;
    int32_t n = (int8_t)hle_dm8(t, ST + 8), v0 = (int8_t)hle_dm8(t, ST + 9), i;
    uint32_t a = (uint32_t)(VTX + v0 * 16);
    struct xf c;
    hle_st32(t, RA, 0x1c0);
    if (!n)
        return HLE_OK;
    xf_load(t, &c);
    for (i = 0; i < (n < 1 ? 1 : n); i++, a += MUT(737, 16, 8)) {
        int16_t in[3] = { dms(t, a), dms(t, a + 2), dms(t, a + 4) };
        uint16_t o[4];
        xf_vertex(&c, in, o, 0);
        hle_st16(t, a, o[0]);
        hle_st16(t, a + 2, o[1]);
        hle_st16(t, a + 4, o[2]);
        hle_st16(t, a + 6, o[3]);
    }
    if (hle_dm8(t, ST + 11) & 4) {                          /* (the microcode sends from DMEM 22, not from the vertices) */
        uint32_t len = (uint32_t)(n * 16 - 1);
        if (len > 0xfff)
            return hle_decline(t, "T3D: a DMA write of more than one row");
        hle_dma_write(t, 22, seg(t, z->s8), len);
    }
    return HLE_OK;
}

static int dr_triangles(struct t3 *z)
{
    struct hle_task *t = z->t;
    int32_t cnt = (int8_t)hle_dm8(t, ST + 10);
    unsigned at = DR_TRI, end = DR_TRI + 4 * (unsigned)cnt;
    uint32_t flags;
    hle_st32(t, RA, 0x1d0);
    if ((hle_dm8(t, ST + 11) & 4) || !cnt)
        return HLE_OK;
    if (cnt < 0)
        return hle_decline(t, "T3D: a negative triangle count");
    flags = hle_dm32(t, ST);
    while (at != end) {
        uint32_t va[3], flat = 0;
        unsigned k, l, swaps = 0;
        int16_t X[3], Y[3], A[3][8];
        int32_t C, p1, p2;
        for (k = 0; k < 3; k++)
            va[k] = (uint32_t)(VTX + 16 * (int32_t)(int8_t)hle_dm8(t, at + k));
        if (!(flags & 0x200)) {                             /* flat: the colour of the vertex the fourth byte names */
            for (k = 0; k < 3; k++)
                hle_st32(t, DR_PROVOKE + 4 * k, va[k]);
            flat = hle_dm32(t, (uint32_t)(DR_PROVOKE + 4 * (int32_t)(int8_t)hle_dm8(t, at + MUT(732, 3, 2))));
        }
        at += 4;
        for (k = 0; k < 3; k++) {
            X[k] = dms(t, va[k]);
            Y[k] = dms(t, va[k] + 2);
        }
        p1 = (int32_t)sat16((int32_t)X[2] - X[0]) * sat16((int32_t)Y[1] - Y[0]);
        p2 = (int32_t)sat16((int32_t)X[0] - X[1]) * sat16((int32_t)Y[2] - Y[0]);
        {
            uint32_t lo = (uint32_t)(uint16_t)p1 + (uint16_t)p2;
            C = hle_fx(sat16((p1 >> 16) + (p2 >> 16) + MUT(736, (int32_t)(lo >> 16), 0)), (uint16_t)lo);
        }
#define SWAP(i, j) do { uint32_t u_ = va[i]; int16_t x_ = X[i], y_ = Y[i]; va[i] = va[j]; X[i] = X[j]; Y[i] = Y[j]; va[j] = u_; X[j] = x_; Y[j] = y_; swaps ^= 1; } while (0)
        for (;;) {
            if (Y[1] < Y[0])
                SWAP(0, 1);
            if (!(Y[2] < Y[1]))
                break;
            SWAP(1, 2);
        }
#undef SWAP
        if (C == 0 || ((flags & 0x2000) && C < 0))
            continue;
        if (swaps)
            C = MUT(731, hle_pair32(hle_pair_acc(hle_wrap48(-(hle_acc)C))), C);
        for (k = 0; k < 3; k++) {
            uint32_t ca = ((flags & 0x200) ? va[k] : flat) + 12;
            for (l = 0; l < 4; l++)
                A[k][l] = hle_dm8(t, ca + l);
            A[k][4] = dms(t, va[k] + 8);
            A[k][5] = dms(t, va[k] + 10);
            A[k][6] = 0x7fff;
            A[k][7] = dms(t, va[k] + 4);
        }
        if (dr_reserve(z, 176) != HLE_OK)
            return HLE_DECLINE;
        tri_out(z, X, Y, A, C, hle_dm8(t, ST + 3) | 0xccu, (C < 0 ? 0x80u : 0u) | hle_dm8(t, ST + 7), MUT(739, 0xfffc, 0xffff), va);
        if (dr_end(z) != HLE_OK)
            return HLE_DECLINE;
    }
    if (dr_reserve(z, 8) != HLE_OK)
        return HLE_DECLINE;
    hle_st32(t, z->s7, 0xe7000000u);
    hle_st32(t, z->s7 + 4, 0);
    z->s7 += 8;
    return dr_end(z);
}

static int dr_object(struct t3 *z, uint32_t state, uint32_t vtx, uint32_t tris)
{
    struct hle_task *t = z->t;
    int32_t cnt;
    unsigned flag, skip_xf;
    z->s8 = tris;
    hle_dma_read(t, ST, seg(t, state), 23);
    if (vtx) {
        int32_t n = (int8_t)hle_dm8(t, ST + 8), v0 = (int8_t)hle_dm8(t, ST + 9);
        if (dma_rd(t, (uint32_t)(VTX + v0 * 16), seg(t, vtx), (uint32_t)(n * 16 - 1)) != HLE_OK)
            return HLE_DECLINE;
    }
    if (!(hle_dm8(t, ST + 11) & 1))
        hle_dma_read(t, MTX, seg(t, state + 24), 63);
    if (dr_mode_and_list(z, ST + 16, ST + 12) != HLE_OK)
        return HLE_DECLINE;
    flag = hle_dm8(t, ST + 11);
    cnt = (int8_t)hle_dm8(t, ST + 10);
    if (flag & 4)
        skip_xf = (unsigned)cnt & 2;
    else if (!cnt)
        skip_xf = 0;
    else {
        if (dma_rd(t, DR_TRI, seg(t, tris), (uint32_t)(cnt * 4 - 1)) != HLE_OK)
            return HLE_DECLINE;
        skip_xf = flag & 2;
    }
    if (!skip_xf && dr_transform(z) != HLE_OK)
        return HLE_DECLINE;
    return dr_triangles(z);
}

static int dr_run(struct hle_task *t, const struct hle_ucode *u)
{
    struct hle_cpu c;
    struct t3 z;
    uint32_t k0, k1, gp;
    unsigned objs = 0, k;
    int rc;
    (void)u;
    hle_cpu_init(t, &c, t->start_pc, 1u << 24);
    c.stop_pc = DR_HEAD;
    rc = hle_rsp_run(t, &c);
    if (rc != HLE_STOP)
        return rc;
    c.stop_pc = 0x1000;
    for (k = 0; k < 8; k++)
        if (hle_dm32(t, 4 * k) != l_consts[k])
            return hle_rsp_run(t, &c);
    memset(&z, 0, sizeof(z));
    z.t = t;
    z.s7 = c.r[HLE_REG_S7];
    k0 = c.r[HLE_REG_K0];
    k1 = c.r[HLE_REG_K1];
    gp = c.r[28];
    for (;;) {
        uint32_t w[4];
        if (++objs > OBJ_LIMIT)
            return hle_decline(t, "T3D: more objects than the status polls allow");
        if (*t->cr[5] || *t->cr[6] || k1 < DR_CMD || k1 > DR_CMD + DR_CMD_BYTES - 16 || (k1 & 3))
            return hle_decline(t, "T3D: a busy DMA or a command pointer outside the buffer");
        for (k = 0; k < 4; k++)
            w[k] = hle_dm32(t, k1 + 4 * k);
        k0 += 16;
        k1 += 16;
        gp -= 16;
        if (w[0]) {
            hle_dma_read(t, PERSP, seg(t, w[0]), 99);
            if (dr_mode_and_list(&z, GS_MODE, GS_LIST) != HLE_OK)
                return HLE_DECLINE;
        }
        c.r[HLE_REG_S7] = z.s7;
        if (!w[1]) {
            c.pc = DR_END;
            return hle_rsp_run(t, &c);
        }
        if (dr_object(&z, w[1], w[2], w[3]) != HLE_OK)
            return HLE_DECLINE;
        if (*t->cr[4] & SIG0) {
            c.r[HLE_REG_S7] = z.s7;
            c.r[HLE_REG_K0] = k0;
            c.r[HLE_REG_K1] = k1;
            c.r[28] = gp;
            c.pc = DR_TAIL;
            return hle_rsp_run(t, &c);
        }
        if ((int32_t)gp <= 0) {
            hle_dma_read(t, DR_CMD, k0, DR_CMD_BYTES - 1);
            gp = DR_CMD_BYTES;
            k1 = DR_CMD;
        }
    }
}

static const struct hle_family t3dux_fam = { .name = "t3dux", .run = t3_run };
static const struct hle_family t3d_fam = { .name = "t3d", .run = dr_run };

HLE_UCODE(l_t3_085) = { .id = 0xbd62f4898c0cb18aull, .name = "T3DUX 0.85", .fam = &t3dux_fam, .tri_variant = T3_085 };
HLE_UCODE(l_t3_083) = { .id = 0xe7ddbc252cbd665bull, .name = "T3DUX 0.83", .fam = &t3dux_fam, .tri_variant = T3_083 };

HLE_UCODE(l_t3_dr) = { .id = 0x967bd40d505cb9ccull, .name = "T3D (Dark Rift)", .fam = &t3d_fam, .flags = HLE_F_XBUS_OK };

#endif
