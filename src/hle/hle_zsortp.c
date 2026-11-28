/*
 * arMLEt - hle_zsortp.c: ZSortp 0.33 (Mia Hamm Soccer 64, Michael Owen's WLS 2000 and its two regional titles; docs/ucode-zsortp.md)
 *
 * The games transform on the CPU and hand the RSP lists of sorted objects: an object is a null object (up to three RDP sub-lists), a shaded triangle or quad, or a textured one, each
 * linked to the next by its header. run(): the microcode's own code on the interpreter, one command at a time, except the object command (0x80), whose walk, sub-list copies, triangle
 * setups and flushes are C here. What the walk would wait for (the RDP inside the ring, a busy DMA, a yield request) declines the task.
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

enum {
    PC_HEAD = 0x168,                /* `mfc0 t4, SP_STATUS`: the command loop */
    H_OBJ = 0x13f4,                 /* the object command's handler, as the jump table holds it */
    GP_DL = 0x1168,                 /* gp in the display list mode (the loop head) */
    OBJ = 0x2f0,                    /* the object buffer */
    CHUNK = 0xc00,                  /* a sub-list's 16 commands */
    OUT = 0xd20, OUT_FLUSH = 0xe70, /* the RDP output buffer (the command buffer ends where it starts) and the fill it is flushed above */
    SCISSOR = 0xc0, OTHERMODE = 0xc8, RECT = 0xd4, SEG = 0xf8, RING_POS = 0xf4,
    CACHE = 0x1d0,                  /* the last sub-list of each of the three slots */
    DX = 0x210,                     /* scratch: xm - xh, xl - xh */
    LIST2 = 0x220, FLUSH_RA = 0x224, SIZES = 0x22c, HANDLERS = 0x232, MASK = 0x248, RET_MASK = 0x24c, TAB_CMD = 0x2dc, TAB_SUB = 0x2e2,
    RING_LO = 0xfe8, RING_HI = 0xfec,
    SIG0 = 0x80, POLL_LIMIT = 30000
};

struct zs {
    struct hle_task *t;
    uint32_t s7, sp, t8, mask;
    unsigned polls;
};

static inline int16_t sat16(int32_t v) { return hle_clamp16(v); }

/* ---- flush (0xde0; forced: 0xde8) ------------------------------------------------------------------------------------------------------------------------------------------ */
static int flush(struct zs *z, uint32_t ra, int forced)
{
    struct hle_task *t = z->t;
    uint32_t pos, n, end;
    int32_t room, d;
    if (!forced && (int32_t)(z->s7 - OUT_FLUSH) <= MUT(709, 0, 8))
        return HLE_OK;
    n = z->s7 - OUT;
    if ((int32_t)n <= 0)
        return HLE_OK;
    pos = hle_dm32(t, RING_POS);
    room = (int32_t)(hle_dm32(t, RING_HI) - pos - n);
    hle_st32(t, FLUSH_RA, ra);
    if (MUT(700, room < 0, room <= 0)) {            /* the ring starts again */
        if (*t->cr[11] & 0x400)
            return hle_decline(t, "ZSortp: DPC_STATUS start valid at the ring's wrap");
        pos = hle_dm32(t, RING_LO);
        if (*t->cr[10] == pos)
            return hle_decline(t, "ZSortp: the RDP is at the ring's start");
        hle_st32(t, RING_POS, pos);
        if (hle_mtc0(t, 8, pos))
            return hle_decline(t, "ZSortp: an SP register write halted the RSP");
    }
    d = (int32_t)(*t->cr[10] - pos);
    if (d > 0 && d - (int32_t)n <= 0)
        return hle_decline(t, "ZSortp: the RDP is inside the stretch to write");
    end = pos + n;
    hle_st32(t, RING_POS, end);
    hle_dma_write(t, OUT, pos, n - 1);
    z->s7 = OUT;
    if (hle_mtc0(t, 9, end))
        return hle_decline(t, "ZSortp: an SP register write halted the RSP");
    return HLE_OK;
}

/* ---- an RDP sub-list (0x2a4): chunks of 16 commands, copied to the output with the microcode's fix-ups ------------------------------------------------------------------- */
static int sublist(struct zs *z, uint32_t addr, uint32_t ret)
{
    struct hle_task *t = z->t;
    uint32_t t5 = ret & hle_dm32(t, RET_MASK);
    uint32_t src = addr + hle_dm32(t, SEG + ((addr >> 22) & 60));
    unsigned chunks = 0;
    for (;;) {
        unsigned k;
        if (++chunks > 4096)
            return hle_decline(t, "ZSortp: a sub-list without an end");
        hle_dma_read(t, CHUNK, src, 127);
        src += 128;
        for (k = 0; k < 16; k++) {
            uint32_t w0 = hle_dm32(t, CHUNK + 8 * k), w1 = hle_dm32(t, CHUNK + 8 * k + 4);
            unsigned h = hle_dm16(t, (unsigned)(TAB_SUB + 2 * ((int32_t)w0 >> 24)));
            hle_st32(t, z->s7, w0);
            hle_st32(t, z->s7 + 4, w1);
            switch (h) {
            case 0x12dc: z->s7 += 8; break;
            case 0x12e0: break;
            case 0x130c: case 0x1310: {             /* G_SETOTHERMODE_H / _L: the field into the word, the pair as the command */
                unsigned a = (h - 0x1244) & 0xfff;
                uint32_t m = 0xffffffffu << ((w0 >> 8) & 31), m2 = m << ((w0 - 1) & 31);
                hle_st32(t, a, (hle_dm32(t, a) & ~((m2 << MUT(701, 1, 0)) ^ m)) | w1);
                hle_st32(t, z->s7, hle_dm32(t, OTHERMODE));
                hle_st32(t, z->s7 + 4, hle_dm32(t, OTHERMODE + 4));
                z->s7 += 8;
                break;
            }
            case 0x1350:
                hle_st32(t, OTHERMODE, w0);
                hle_st32(t, OTHERMODE + 4, w1);
                z->s7 += 8;
                break;
            case 0x135c:
                hle_st16(t, SCISSOR + 4, (uint16_t)(w0 & 0xfff));
                hle_st16(t, SCISSOR, (uint16_t)((w0 >> 12) & 0xfff));
                hle_st16(t, SCISSOR + 6, (uint16_t)(w1 & 0xfff));
                hle_st16(t, SCISSOR + 2, (uint16_t)((w1 >> 12) & 0xfff));
                z->s7 += 8;
                break;
            case 0x1388:
                hle_st32(t, z->s7 + 4, hle_dm32(t, SEG + ((w1 >> 22) & 60)) + (w1 & MUT(702, 0x00ffffff, 0xffffffff)));
                z->s7 += 8;
                break;
            case 0x13a8:                            /* the end */
                if (t5 != GP_DL)
                    return flush(z, t5, 0);
                hle_st32(t, RECT, w0);
                return flush(z, t5, 1);
            case 0x13b4:
                hle_st32(t, RECT, w0);
                hle_st32(t, RECT + 4, w1);
                break;
            case 0x13b8:
                hle_st32(t, RECT + 8, w1);
                break;
            case 0x13c0:                            /* the rectangle's four words */
                hle_st32(t, z->s7 + 12, w1);
                hle_st32(t, z->s7 + 8, hle_dm32(t, RECT + 8));
                hle_st32(t, z->s7 + 4, hle_dm32(t, RECT + 4));
                hle_st32(t, z->s7, hle_dm32(t, RECT));
                z->s7 += 16;
                break;
            default:
                return hle_decline(t, "ZSortp: a sub-list command without native code");
            }
        }
        if (flush(z, 0x12bc, 0) != HLE_OK)
            return HLE_DECLINE;
    }
}

/* ---- the edges both setups share -------------------------------------------------------------------------------------------------------------------------------------------- */
struct edges {
    int16_t mh[2], lh[2], hl[2], lm[2];     /* x, y of M - H, L - H, H - L, L - M (saturated) */
    int32_t cross, rlh;                     /* the cross product; 1 / (yl - yh) */
};

/* rcp(dy) x 8 as the pair the slopes use */
static inline int32_t rcp8(int16_t dy) { return hle_pair32(hle_pair_acc(hle_mac_32xu16((int32_t)hle_rcp32(dy), 8))); }

static inline void slope(struct hle_task *t, unsigned a, int32_t r, int16_t dx)
{
    int32_t d = (int32_t)dx * 16384;
    hle_st16(t, a, (uint16_t)hle_sclamp(hle_mac_32x32(r, d)));
    hle_st16(t, a + 2, hle_uclamp(hle_mac_32x32_before_h(r, d)));
}

/* the edge half of a command at `b`: cmd is 0x0c00 (shade) or 0x0e00 (shade, texture); x, y of the sorted vertices */
static void edges_out(struct hle_task *t, unsigned b, unsigned cmd, const int16_t *H, const int16_t *M, const int16_t *L, struct edges *e)
{
    hle_acc ca;
    int k;
    for (k = 0; k < 2; k++) {
        e->mh[k] = sat16((int32_t)M[k] - H[k]);
        e->lh[k] = sat16((int32_t)L[k] - H[k]);
        e->hl[k] = sat16((int32_t)H[k] - L[k]);
        e->lm[k] = sat16((int32_t)L[k] - M[k]);
    }
    ca = hle_dot16_acc(e->mh[1], e->lh[0], e->hl[1], e->mh[0]);
    e->cross = (int32_t)((uint32_t)hle_acc_hi(ca) << 16 | hle_acc_md(ca));
    e->rlh = rcp8(e->lh[1]);
    hle_st16(t, DX, (uint16_t)e->mh[0]);
    hle_st16(t, DX + 2, (uint16_t)e->lh[0]);
    hle_st16(t, b, (uint16_t)(cmd | (MUT(703, e->cross < 0, e->cross <= 0) ? 0x80 : 0)));
    hle_st16(t, b + 2, (uint16_t)L[1]);
    hle_st16(t, b + 4, (uint16_t)M[1]);
    hle_st16(t, b + 6, (uint16_t)H[1]);
    hle_st32(t, b + 8, (uint32_t)(int32_t)M[0] << 14);
    hle_st32(t, b + 16, (uint32_t)(int32_t)H[0] << 14);
    hle_st32(t, b + 24, (uint32_t)(int32_t)H[0] << 14);
    slope(t, b + 12, rcp8(e->lm[1]), e->lm[0]);
    slope(t, b + 20, e->rlh, e->lh[0]);
    slope(t, b + 28, rcp8(e->mh[1]), e->mh[0]);
}

/* the microcode's sort by y of (a, b) then c: indices of the top, middle and bottom vertex */
static inline void sort3(int16_t ya, int16_t yb, int16_t yc, int ia, int ib, int ic, int *h, int *m, int *l)
{
    int c1 = ya >= yb, mn = c1 ? ib : ia, mx = c1 ? ia : ib;
    int16_t mny = ya < yb ? ya : yb, mxy = c1 ? ya : yb;
    int c2 = mny >= yc, mid = c2 ? mn : ic;
    int16_t v = c2 ? mny : yc;
    int c3 = MUT(704, mxy >= v, mxy > v);
    *h = c2 ? ic : mn;
    *m = c3 ? mid : mx;
    *l = c3 ? mx : mid;
}

/* ---- the shaded triangle (0x4a0), 96 bytes: vertices of 8 lanes (x, y, two bytes, r g b a) ---------------------------------------------------------------------------------- */
static void shade_vtx(const struct hle_task *t, unsigned a, int16_t *v)
{
    int i;
    v[0] = (int16_t)hle_dm16(t, a);
    v[1] = (int16_t)hle_dm16(t, a + 2);
    for (i = 2; i < 8; i++)
        v[i] = hle_dm8(t, a + (unsigned)i);
}

static void shade_tri(struct zs *z, int16_t v[3][8])     /* v[0], v[1] are the pair compared first */
{
    struct hle_task *t = z->t;
    unsigned b = z->s7;
    struct edges e;
    const int16_t *H, *M, *L;
    int h, m, l, c;
    int16_t m8y;
    int32_t x;
    sort3(v[0][1], v[1][1], v[2][1], 0, 1, 2, &h, &m, &l);
    H = v[h]; M = v[m]; L = v[l];
    edges_out(t, b, 0x0c00, H, M, L, &e);
    x = (int32_t)hle_rcp32(e.cross);
    m8y = sat16((int32_t)e.mh[1] * 8);
    for (c = 4; c < 8; c++) {
        unsigned o = 2 * (unsigned)(c - 4);
        int16_t dlh = sat16((int32_t)L[c] - H[c]), dmh8 = sat16(sat16((int32_t)M[c] - H[c]) * MUT(705, 8, 4));
        hle_acc de = (hle_acc)dlh * hle_fx_f(e.rlh);
        int32_t n = (int32_t)(hle_wrap48(((hle_acc)dlh * m8y + (hle_acc)dmh8 * e.hl[1]) << 16) >> 16);
        hle_st16(t, b + 32 + o, (uint16_t)H[c]);
        hle_st16(t, b + 40 + o, (uint16_t)hle_sclamp(hle_mac_32x32(n, x)));
        hle_st16(t, b + 56 + o, hle_uclamp(hle_mac_32x32_before_h(n, x)));
        hle_st16(t, b + 64 + o, (uint16_t)hle_sclamp(hle_wrap48(de + (((hle_acc)dlh * hle_fx_i(e.rlh)) << 16))));
        hle_st16(t, b + 80 + o, hle_uclamp(de));
    }
    hle_st32(t, b + 48, 0); hle_st32(t, b + 52, 0);
    hle_st32(t, b + 72, 0); hle_st32(t, b + 76, 0);
    hle_st32(t, b + 88, 0); hle_st32(t, b + 92, 0);
    z->s7 = b + 96;
}

/* ---- the textured triangle (0x688), 160 bytes: vertices of 16 bytes (x, y, r g b a, s, t, 1/w as 32 bits) -------------------------------------------------------------------- */
struct tvtx { uint8_t raw[16]; int16_t l[8]; };

static void tex_vtx(const struct hle_task *t, unsigned a, struct tvtx *v)
{
    int i;
    for (i = 0; i < 16; i++)
        v->raw[i] = hle_dm8(t, a + (unsigned)i);
    for (i = 0; i < 8; i++)
        v->l[i] = (int16_t)(v->raw[2 * i] << 8 | v->raw[2 * i + 1]);
}

static inline int32_t tex_w(const struct tvtx *v) { return hle_fx(v->l[6], (uint16_t)v->l[7]); }

/* the vertex's attributes: s, t, 1.0 and the pad lane times its normalised 1/w */
static void tex_attrs(const struct tvtx *v, int32_t rw, int32_t p[8])
{
    int32_t w = tex_w(v);
    uint16_t wf = hle_uclamp(hle_mac_32x32_before_h(w, rw));
    int16_t wi = hle_sclamp(hle_mac_32x32(w, rw)), a[8];
    int i;
    for (i = 0; i < 4; i++)
        a[i] = (int16_t)(v->raw[4 + i] << 7);
    a[4] = v->l[4];
    a[5] = v->l[5];
    a[6] = MUT(706, 0x7fff, 0x7ffe);
    a[7] = (int16_t)(v->raw[11] << 7);
    for (i = 0; i < 4; i++)                                 /* the colours: times 1/128 */
        p[i] = hle_fx((int16_t)v->raw[4 + i], 0);
    for (i = 4; i < 8; i++) {
        hle_acc n = (hle_acc)a[i] * wf;
        p[i] = hle_fx(hle_sclamp(hle_wrap48(n + (((hle_acc)a[i] * wi) << 16))), hle_uclamp(n));
    }
}

static inline void put_pair(struct hle_task *t, unsigned ai, unsigned af, hle_acc full, hle_acc before_h)
{
    hle_st16(t, ai, (uint16_t)hle_sclamp(full));
    hle_st16(t, af, hle_uclamp(before_h));
}

static void tex_tri(struct zs *z, const struct tvtx *va, const struct tvtx *vb, const struct tvtx *vc)
{
    struct hle_task *t = z->t;
    unsigned b = z->s7;
    const struct tvtx *v[3] = { va, vb, vc }, *H, *M, *L;
    struct edges e;
    int32_t wmax, rw, ph[8], pm[8], pl[8], x, x8;
    int16_t hmx;
    int h, m, l, i;
    sort3(va->l[1], vb->l[1], vc->l[1], 0, 1, 2, &h, &m, &l);
    H = v[h]; M = v[m]; L = v[l];
    wmax = hle_max32(hle_max32(tex_w(va), tex_w(vb)), tex_w(vc));
    rw = (int32_t)hle_rcp32(wmax);
    /* the sorted vertices go back to the object buffer, the middle one rotated by four bytes */
    for (i = 0; i < 16; i++) {
        hle_st8(t, OBJ + 16 + (unsigned)i, H->raw[i]);
        hle_st8(t, OBJ + 32 + (unsigned)i, M->raw[(i + MUT(707, 12, 8)) & 15]);
        hle_st8(t, OBJ + 48 + (unsigned)i, L->raw[i]);
    }
    tex_attrs(H, rw, ph);
    tex_attrs(M, rw, pm);
    tex_attrs(L, rw, pl);
    edges_out(t, b, 0x0e00, H->l, M->l, L->l, &e);
    hmx = sat16((int32_t)H->l[0] - M->l[0]);
    x = (int32_t)hle_rcp32(e.cross);
    x8 = hle_fx(hle_sclamp(hle_wrap48((hle_acc)x * 8)), (uint16_t)((uint32_t)(uint16_t)x * 8));
    for (i = 0; i < 8; i++) {
        unsigned o = 2 * (unsigned)(i & 3), blk = i < 4 ? b + 32 : b + 96;
        int32_t dm = hle_pair32(hle_sub32(pm[i], ph[i])), dl = hle_pair32(hle_sub32(pl[i], ph[i]));
        int32_t nx = (int32_t)(hle_wrap48((hle_acc)dl * e.mh[1] + (hle_acc)dm * e.hl[1]) >> 16);
        int32_t ny = (int32_t)(hle_wrap48((hle_acc)dm * e.lh[0] + (hle_acc)dl * hmx) >> 16);
        hle_st16(t, blk + o, (uint16_t)hle_fx_i(ph[i]));
        put_pair(t, blk + 8 + o, blk + 24 + o, hle_mac_32x32(nx, x8), hle_mac_32x32_before_h(nx, x8));
        put_pair(t, blk + 32 + o, blk + 48 + o, hle_mac_32x32(dl, e.rlh), hle_mac_32x32_before_h(dl, e.rlh));
        if (i < 4) {
            hle_st16(t, blk + 16 + o, 0);
            hle_st16(t, blk + 40 + o, 0);
            hle_st16(t, blk + 56 + o, 0);
        } else {
            hle_st16(t, blk + 16 + o, hle_fx_f(ph[i]));
            put_pair(t, blk + 40 + o, blk + 56 + o, hle_mac_32x32(ny, x8), hle_mac_32x32_before_h(ny, x8));
        }
    }
    z->s7 = b + 160;
}

/* ---- the object walk (0x3f4) ------------------------------------------------------------------------------------------------------------------------------------------------ */
/* the DMA of the object at z->sp (the microcode starts it in the middle of the setup of the one before) */
static void next_obj(struct zs *z)
{
    if (z->sp & z->mask)
        hle_dma_read(z->t, OBJ, z->sp & z->mask, hle_dm8(z->t, SIZES + (z->sp & 7)));
}

static int walk(struct zs *z)
{
    struct hle_task *t = z->t;
    next_obj(z);
    while (z->sp & z->mask) {
        unsigned type = z->sp & 7, k;
        uint32_t hdr = hle_dm32(t, OBJ), s[3], ret;
        if (++z->polls > POLL_LIMIT)
            return hle_decline(t, "ZSortp: more objects than the status polls allow");
        for (k = 0; k < 3; k++)
            s[k] = hle_dm32(t, OBJ + 4 + 4 * k);
        switch (type) {
        case 0: {
            if (s[0]) {
                uint32_t old = hle_dm32(t, CACHE);
                hle_st32(t, CACHE, s[0]);
                if (s[0] != old && sublist(z, s[0], 0x145c) != HLE_OK)
                    return HLE_DECLINE;
            }
            z->t8 = s[1];
            if (s[1]) {
                uint32_t old = hle_dm32(t, CACHE + 4);
                hle_st32(t, CACHE + 4, s[1]);
                if (s[1] != old && sublist(z, s[1], 0x147c) != HLE_OK)
                    return HLE_DECLINE;
            }
            z->sp = hdr;
            if (s[2]) {
                z->t8 = s[2];
                if (s[2] != hle_dm32(t, CACHE + 8)) {
                    hle_st32(t, CACHE + 8, s[2]);
                    if (sublist(z, s[2], 0x1404) != HLE_OK)
                        return HLE_DECLINE;
                }
            }
            next_obj(z);
            break;
        }
        case 1: case 3: {
            int16_t v[4][8], tri[3][8];
            uint32_t old = hle_dm32(t, CACHE);
            shade_vtx(t, OBJ + 16, v[0]);
            shade_vtx(t, OBJ + 24, v[1]);
            shade_vtx(t, OBJ + 8, v[2]);
            shade_vtx(t, OBJ + 32, v[3]);
            z->t8 = s[0];
            hle_st32(t, CACHE, s[0]);
            if (s[0] != old && sublist(z, s[0], 0x04fc) != HLE_OK)
                return HLE_DECLINE;
            z->sp = hdr;
            next_obj(z);
            memcpy(tri[0], v[0], sizeof(tri[0]));
            memcpy(tri[1], v[1], sizeof(tri[1]));
            memcpy(tri[2], v[2], sizeof(tri[2]));
            shade_tri(z, tri);
            if (type == 3) {
                memcpy(tri[2], v[3], sizeof(tri[2]));
                shade_tri(z, tri);
            }
            ret = z->sp & z->mask ? 0x1428 : 0x13e4;
            if (flush(z, ret, 0) != HLE_OK)
                return HLE_DECLINE;
            break;
        }
        case 2: case 4: {
            struct tvtx va, vb, vc, vd;
            uint32_t old;
            tex_vtx(t, OBJ + 16, &va);
            tex_vtx(t, OBJ + 32, &vb);
            tex_vtx(t, OBJ + 48, &vc);
            tex_vtx(t, OBJ + 64, &vd);
            old = hle_dm32(t, CACHE);
            hle_st32(t, CACHE, s[0]);
            if (s[0] != old && sublist(z, s[0], 0x06d0) != HLE_OK)
                return HLE_DECLINE;
            old = hle_dm32(t, CACHE + 4);
            hle_st32(t, CACHE + 4, s[1]);
            if (s[1] != old && sublist(z, s[1], 0x06fc) != HLE_OK)
                return HLE_DECLINE;
            old = MUT(708, s[2], 1) ? hle_dm32(t, CACHE + 8) : 0;
            hle_st32(t, CACHE + 8, s[2]);
            if (s[2] != old && sublist(z, s[2], 0x07e0) != HLE_OK)
                return HLE_DECLINE;
            z->t8 = s[2];
            z->sp = hdr;
            tex_tri(z, &va, &vb, &vc);
            if (type == 4)
                tex_tri(z, &vd, &vb, &vc);
            next_obj(z);                            /* (after the sorted vertices went to the buffer) */
            ret = z->sp & z->mask ? 0x1428 : 0x13e4;
            if (flush(z, ret, 0) != HLE_OK)
                return HLE_DECLINE;
            break;
        }
        default:
            return hle_decline(t, "ZSortp: an object type without native code");
        }
    }
    return HLE_OK;
}

static int zs_run(struct hle_task *t, const struct hle_ucode *u)
{
    static const uint16_t handlers[5] = { 0x143c, 0x14a0, 0x1688, 0x9498, 0x9680 };
    struct hle_cpu c;
    struct zs z;
    unsigned k;
    int rc, native;
    (void)u;
    hle_cpu_init(t, &c, t->start_pc, 1u << 24);
    c.stop_pc = PC_HEAD;
    rc = hle_rsp_run(t, &c);
    if (rc != HLE_STOP)
        return rc;
    native = 1;
    for (k = 0; k < 5; k++)
        if (hle_dm16(t, HANDLERS + 2 * k) != handlers[k])
            native = 0;
    memset(&z, 0, sizeof(z));
    z.t = t;
    for (;;) {
        uint32_t k1 = c.r[HLE_REG_K1], w0, w1;
        if (native && k1 && c.r[28] == GP_DL && !(*t->cr[4] & SIG0) && !*t->cr[5] && !*t->cr[6]) {
            w0 = hle_dm32(t, OUT + k1);
            w1 = hle_dm32(t, OUT + 4 + k1);
            if (hle_dm16(t, (unsigned)(TAB_CMD + 2 * ((int32_t)w0 >> 24))) == H_OBJ) {
                z.s7 = c.r[HLE_REG_S7];
                z.mask = hle_dm32(t, MASK);
                z.sp = w0;
                z.t8 = w1;
                hle_st32(t, LIST2, w1);
                for (;;) {
                    if (walk(&z) != HLE_OK)
                        return HLE_DECLINE;
                    z.sp = hle_dm32(t, LIST2);
                    hle_st32(t, LIST2, 0);
                    if (!z.sp)
                        break;
                }
                hle_st32(t, LIST2, z.t8);
                c.r[HLE_REG_K1] = k1 + 8;
                c.r[HLE_REG_S7] = z.s7;
                c.r[HLE_REG_T8] = z.t8;
                c.r[HLE_REG_T9] = w0;
                c.r[29] = 0;
                c.r[15] = z.mask;
                c.r[16] = OBJ;
                continue;
            }
        }
        c.pc = PC_HEAD;
        c.stop_pc = PC_HEAD;
        c.steps = 0;
        rc = hle_rsp_run(t, &c);
        if (rc != HLE_STOP)
            return rc;
    }
}

static const struct hle_family zsortp_fam = { .name = "zsortp", .run = zs_run };

HLE_UCODE(l_zs_033) = { .id = 0x6e2e75ce39e0e1daull, .name = "ZSortp 0.33", .fam = &zsortp_fam };

#endif
