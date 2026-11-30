/*
 * arMLEt - f3d.c: the Fast3D family (F3D 2.0D / 2.0H) on the task-level native path: a display-list interpreter in C
 *
 * A whole fresh task is run natively: the boot code and the microcode's initialisation (OS code, no vector unit worth replacing) on the RSP interpreter up to the command loop, then the display
 * list by C code over the struct-level functions of f3d_fx.h, then the end of the task. The microcode's memory layout is kept (DMEM-resident state, docs/ucode-f3d.md 5), so what the
 * CPU and the RDP can observe, and DMEM outside the build's dead ranges, equals what the microcode leaves. Anything the code does not implement declines the task (the JIT runs it).
 *
 * Everything that differs between the builds is the build record (struct f3d_build, f3d_bld.h): the DMEM layout, the handler pcs, the masks and a few attributes; the opcodes reach their command
 * through the build's own handler tables (in DMEM). The registered records are data below; dbuild.c makes the same struct from a derived record (docs/ucode-derive.md).
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hle.h"
#include "hle_internal.h"
#include "f3d_fx.h"
#include "f3d_dmem.h"
#include "f3d_bld.h"
#include "hle_fx.h"

/* test builds only (scripts/build.sh native --tools --hmut=N, tools/hle/mutcheck_fuzz.sh): a deliberate error N, to show that the tests catch it (docs/testing.md) */
#ifdef ARMLET_HLE_MUTATE
#define MUT(n, ok, bad) (ARMLET_HLE_MUTATE == (n) ? (bad) : (ok))
#else
#define MUT(n, ok, bad) (ok)
#endif

#ifdef ARMLET_NATIVE

/* F3D_PROF=1: where the time of a task goes (printed at exit), for development */
#include <time.h>
enum { PR_BOOT, PR_VTX, PR_TRI, PR_FLUSH, PR_MTX, PR_OTHER, PR_N };
static struct { double ns[PR_N]; unsigned long n[PR_N], steps, runs; int on, ops; } g_pr;
static inline double pr_now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e9 + ts.tv_nsec; }
static void pr_dump(void)
{
    static const char *nm[PR_N] = { "boot+init (interpreter)", "G_VTX", "G_TRI1 (setup, clip)", "RDP flush (DMA, DPC)", "G_MTX/POPMTX", "other commands" };
    int i;
    for (i = 0; i < PR_N; i++)
        fprintf(stderr, "F3D_PROF %-26s %10.1f us  (%lu calls)\n", nm[i], g_pr.ns[i] / 1000.0, g_pr.n[i]);
    fprintf(stderr, "F3D_PROF interpreter steps %lu\n", g_pr.steps);
}
#define PR_BEGIN() double pr_t0 = g_pr.on ? pr_now() : 0
#define PR_END(k) do { if (g_pr.on) { g_pr.ns[k] += pr_now() - pr_t0; g_pr.n[k]++; } } while (0)

/* ---- the builds: struct f3d_build (f3d_bld.h) ---------------------------------------------------------------------------------------------------------------------------------- */
enum { OV_TEXT = 0, OV_CLIP = 1, OV_LIGHT = 2 };   /* what is in the overlay window: the text image (stubs that load the others), the clipper, the lighting code */

/* the command kinds: what a handler pc of the build's tables is (classify) */
enum { K3_BAD = 0, K3_NOP0, K3_NOP, K3_MTX, K3_MOVEMEM, K3_VTX, K3_DL, K3_TRI1, K3_QUAD, K3_HALF2, K3_HALF1, K3_PERSP, K3_CLRGEOM, K3_SETGEOM, K3_ENDDL, K3_OML, K3_OMH, K3_TEXTURE,
       K3_MOVEWORD, K3_POPMTX, K3_CULLDL, K3_TRI4, K3_PAL, K3_SDRAW, K3_SFLIP };

/* the per-task state */
struct f3d_task {
    struct hle_task *t;
    const struct f3d_build *b;
    const struct f3d_layout *L;
    uint8_t kind[256];
    unsigned geom_end;                  /* the end of the dead range that starts at the geometry buffer (the operand of a class-0 command may not run past it: the native code does not stage it) */
    uint32_t k0;                        /* RDRAM address of the next command */
    int gp;                             /* bytes left in the command buffer */
    uint32_t W, S, E;                   /* the RDP FIFO: write pointer, start, end */
    uint32_t s7;                        /* xbus: the ring write pointer (the microcode's s7) */
    int ov;
    unsigned ncmds;
    int trace;
    int exact;                          /* issue the DMA reads of the microcode (the SP register writes, DMEM staging) */
    unsigned pend;                      /* bytes of RDP commands collected in the output buffer, not yet written to the FIFO (W is where they go) */
    struct f3d_vctx ctx;                /* the vertex state, valid while ctx_ok (any command that changes it clears the flag) */
    int ctx_ok, ctx_bad;
    struct f3d_vtx vb[32];              /* the vertex records G_VTX made (DMEM has them too), valid per slot in vb_ok */
    const char *bad;                    /* a reason to decline found where the function could not return one (checked at the head of the loop) */
    uint32_t vb_ok;
    unsigned lastblk;                   /* the length of the last command block in the output buffer (Sprite2D: the microcode's last flush DMA) */
    int s6ok;                           /* Sprite2D: a class-0 command has set s6, the uSprite pointer, in this task */
};

static inline uint32_t seg(const struct f3d_task *f, uint32_t x) { return hle_dm32(f->t, f->L->segs + 4 * ((x >> 24) & 0xf)) + (x & 0xffffff); }

static inline uint32_t dm32u(struct hle_task *t, unsigned a)    /* unaligned big-endian word */
{
    return (uint32_t)hle_dm8(t, a) << 24 | (uint32_t)hle_dm8(t, a + 1) << 16 | (uint32_t)hle_dm8(t, a + 2) << 8 | hle_dm8(t, a + 3);
}
static inline void st32u(struct hle_task *t, unsigned a, uint32_t v)
{
    hle_st8(t, a, (uint8_t)(v >> 24)); hle_st8(t, a + 1, (uint8_t)(v >> 16)); hle_st8(t, a + 2, (uint8_t)(v >> 8)); hle_st8(t, a + 3, (uint8_t)v);
}


/* ---- the RDP FIFO ----------------------------------------------------------------------------------------------------------------------------------------------------------------- */
/* The microcode flushes every command on its own (a DMA write and a DPC_END each). What is observable afterwards is the bytes in the FIFO, the pointers and the lists the video plugin takes: the
 * commands are collected in the output buffer and written with one DMA and one DPC_END, with the wrap and wait rules of the microcode applied where a command starts a batch. */
static int flush_pending(struct f3d_task *f)
{
    struct hle_task *t = f->t;
    if (!f->pend)
        return HLE_OK;
    if (f->exact)
        hle_dma_write(t, f->L->outbuf, f->W, f->pend - 1);
    else if (f->b->spr && f->lastblk && f->lastblk <= f->pend) {
        /* no overlay load at the end of a Sprite2D task sets the DMA registers: they are the last per-block flush's (a DMA from the buffer's start), so that block goes last, from there */
        unsigned head = f->pend - f->lastblk, i;
        if (head) {
            hle_rdram_write(t, f->W, t->dmem + (f->L->outbuf >> 2), head);
            for (i = 0; i < f->lastblk; i += 4)
                hle_st32(t, f->L->outbuf + i, hle_dm32(t, f->L->outbuf + head + i));
        }
        hle_dma_write(t, f->L->outbuf, f->W + head, MUT(570, f->lastblk, f->pend) - 1);
    } else
        hle_rdram_write(t, f->W, t->dmem + (f->L->outbuf >> 2), f->pend);
    f->W += f->pend;
    hle_st32(t, f->L->rdp_wp, f->W);
    if (f->b->dram)
        hle_st32(t, f->L->fifo + 4, hle_dm32(t, f->L->fifo + 4) + MUT(757, f->pend, 0));
    else
        hle_mtc0(t, 9, f->W);
    f->pend = 0;
    return HLE_OK;
}

/* room for a command of n bytes: returns its DMEM address in the output buffer, or 0 (the task is declined) */
static unsigned begin_cmd(struct f3d_task *f, unsigned n)
{
    struct hle_task *t = f->t;
    if (f->pend && ((!f->b->dram && f->W + f->pend + n > f->E) || f->pend + n > 0xfc0u - f->L->outbuf)) {
        flush_pending(f);
    }
    if (!f->pend && !f->b->dram) {
        uint32_t c;
        if (f->W + n > f->E) {                              /* does not fit: wrap to the start of the FIFO */
            if (*t->cr[11] & 0x400) { hle_decline(t, "DPC start valid while wrapping the FIFO"); return 0; }
            if (*t->cr[10] == f->S) { hle_decline(t, "RDP at the start of the FIFO while wrapping"); return 0; }
            hle_mtc0(t, 8, f->S);
            f->W = f->S;
        }
        c = *t->cr[10];
        if (!(f->W >= c) && !(f->W + n < c)) { hle_decline(t, "FIFO full (the RDP would have to catch up)"); return 0; }
    }
    return f->L->outbuf + f->pend;
}

/* The XBUS builds: a command is written at the ring pointer s7 in DMEM and DPC_END is set to the new s7 on its own. Before it the room check of the microcode (0x178 with the length of the command: 176 for a
 * triangle, 8 otherwise): when s7 + length passes ring_end (0xde0) the ring wraps to outbuf (0x9e0; DPC_START = outbuf), after waiting for START_VALID to clear and for the RDP not to stand at outbuf. The wait for the RDP to be
 * out of the way of the new bytes cannot trigger while the RDP has taken every list (CURRENT = the last END = s7). */
static int xbus_emit(struct f3d_task *f, const uint8_t *bytes, unsigned n, unsigned room)
{
    struct hle_task *t = f->t;
    unsigned i;
    if (f->s7 + room > f->L->ring_end) {
        if (*t->cr[11] & 0x400) return hle_decline(t, "XBUS ring: start valid while wrapping");
        if (*t->cr[10] == f->L->outbuf) return hle_decline(t, "XBUS ring: RDP at the start while wrapping");
        f->s7 = f->L->outbuf;
        hle_mtc0(t, 8, f->L->outbuf);
    }
    if (*t->cr[10] < f->s7 || *t->cr[10] >= f->s7 + room) { /* the microcode would test CURRENT against s7 .. s7 + length: only CURRENT == s7 (taken everything) is reproduced */
        if (*t->cr[10] != f->s7) return hle_decline(t, "XBUS ring: the RDP is not caught up");
    }
    for (i = 0; i < n; i++)
        hle_st8(t, f->s7 + i, bytes[i]);
    f->s7 += n;
    hle_mtc0(t, 9, f->s7);
    return HLE_OK;
}

static int emit8(struct f3d_task *f, uint32_t w0, uint32_t w1)
{
    unsigned a;
    if (f->b->xbus) {
        uint8_t b[8] = { (uint8_t)(w0 >> 24), (uint8_t)(w0 >> 16), (uint8_t)(w0 >> 8), (uint8_t)w0, (uint8_t)(w1 >> 24), (uint8_t)(w1 >> 16), (uint8_t)(w1 >> 8), (uint8_t)w1 };
        return xbus_emit(f, b, 8, 8);
    }
    a = begin_cmd(f, 8);
    if (!a)
        return HLE_DECLINE;
    hle_st32(f->t, a, w0);
    hle_st32(f->t, a + 4, w1);
    f->pend += 8;
    f->lastblk = 8;
    return f->exact ? flush_pending(f) : HLE_OK;       /* exact events: every command is a list of its own, like the microcode's */
}

/* Sprite2D: a block of commands the microcode writes and hands over as one (room check of its length, one DPC_END or one flush DMA); big-endian bytes */
static int emit_blk(struct f3d_task *f, const uint8_t *cmd, unsigned n)
{
    unsigned a, i;
    if (f->b->xbus)
        return xbus_emit(f, cmd, n, n);
    a = begin_cmd(f, n);
    if (!a)
        return HLE_DECLINE;
    for (i = 0; i < n; i += 4)
        hle_st32(f->t, a + i, (uint32_t)cmd[i] << 24 | (uint32_t)cmd[i + 1] << 16 | (uint32_t)cmd[i + 2] << 8 | cmd[i + 3]);
    f->pend += n;
    f->lastblk = n;
    return f->exact ? flush_pending(f) : HLE_OK;
}

/* the bytes of an RDP triangle (big-endian) into the output buffer */
static int emit_bytes(struct f3d_task *f, const uint8_t *cmd, unsigned len)
{
    if (f->b->xbus)
        return xbus_emit(f, cmd, len, 176);
    unsigned a = begin_cmd(f, len), i;
    if (!a)
        return HLE_DECLINE;
    for (i = 0; i < len; i += 4) {
        uint32_t w;
        memcpy(&w, cmd + i, 4);
        hle_st32(f->t, a + i, __builtin_bswap32(w));
    }
    f->pend += len;
    f->lastblk = len;
    return f->exact ? flush_pending(f) : HLE_OK;
}

/* ---- overlays --------------------------------------------------------------------------------------------------------------------------------------------------------------------- */
static void load_overlay(struct f3d_task *f, int k)             /* the descriptor at DMEM 8 + 8 k: dram, ((len - 1) << 16) | imem */
{
    struct hle_task *t = f->t;
    unsigned d = 8 + 8 * k;
    hle_dma_read(t, hle_dm16(t, d + 6), hle_dm32(t, d), hle_dm16(t, d + 4));
}

/* ---- the commands ------------------------------------------------------------------------------------------------------------------------------------------------------------------ */
static void mtx_recompute(struct hle_task *t, const struct f3d_layout *lay)
{
    struct f3d_mtx mv, pj, mp;
    f3d_load_mtx(&mv, t->dmem, lay->mv, 0);
    f3d_load_mtx(&pj, t->dmem, lay->mv + 0x40, 0);
    f3d_mtx_mul(&mv, &pj, &mp);
    f3d_store_mtx(&mp, t->dmem, lay->mp);
}

/* the source of a DMA read the microcode makes into the geometry buffer: with `exact` the DMA is issued and the data read from DMEM, else from RDRAM */
struct src { const uint32_t *img; unsigned base; int ram; };
/* The RDP output ring is written by the task's own flushes and the compare treats the bytes the RDP ignores as don't care: a display list, vertices, a matrix or a light read from inside it would read those
 * bytes. Not a game's: decline (docs/design.md). */
static inline int ring_hit(const struct f3d_task *f, uint32_t a, uint32_t n)
{
    a &= 0x7ffff8;
    if (f->b->dram)                                         /* what the task has appended so far (S: where it started) */
        return a < ((f->W + f->pend) & 0xffffff) && a + n > (f->S & 0x7fffff);
    return a < (f->E & 0xffffff) && a + n > (f->S & 0x7fffff);
}
static struct src fetch(struct f3d_task *f, uint32_t dram, uint32_t lenreg)
{
    struct src s;
    if (MUT(243, ring_hit(f, dram, ((lenreg & 0x1ff) | 7) + 1), 0))
        f->bad = "a read from inside the RDP output ring";
    if (f->exact) {
        hle_dma_read(f->t, f->L->geombuf, dram, lenreg);
        s.img = f->t->dmem; s.base = f->L->geombuf; s.ram = 0;
    } else {
        s.img = (const uint32_t *)f->t->rdram; s.base = dram & 0x7ffff8; s.ram = 1;
    }
    return s;
}

static int cmd_mtx(struct f3d_task *f, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->t;
    const struct f3d_layout *lay = f->L;
    unsigned pp = (w0 >> 16) & 0xff;
    struct src s;
    struct f3d_mtx N, T, R;
    if (MUT(229, (((w0 & 0x1ff) + 1 + 7) & ~7u) < 64, 0))   /* a short DMA leaves the rest of the matrix as the geometry buffer was (which the front-end does not keep in DMEM) */
        return hle_decline(t, "G_MTX operand shorter than a matrix");
    s = fetch(f, seg(f, w1), w0 & 0x1ff);
    unsigned tbase = (pp & 1) ? lay->mv + 0x40 : lay->mv;
    f3d_load_mtx(&N, s.img, s.base, s.ram);
    hle_st8(t, lay->lights, 0xff);
    if (!(pp & 1) && (pp & 4) && hle_dm32(t, lay->mtx_sp) != hle_dm32(t, lay->mtx_lim)) {
        flush_pending(f);
        if (MUT(244, ring_hit(f, hle_dm32(t, lay->mtx_sp), (((w0 & 0x1ff) | 7) + 1)), 0))       /* (the output is staged and written later: a write into the ring now would be ordered differently from the microcode's) */
            return hle_decline(t, "matrix push into the RDP output ring");
        hle_dma_write(t, lay->mv, hle_dm32(t, lay->mtx_sp), w0 & 0x1ff);
        hle_st32(t, lay->mtx_sp, hle_dm32(t, lay->mtx_sp) + 64);
    }
    if (pp & 2) {
        R = N;
    } else {
        f3d_load_mtx(&T, t->dmem, tbase, 0);
        f3d_mtx_mul(&N, &T, &R);
    }
    f3d_store_mtx(&R, t->dmem, tbase);
    mtx_recompute(t, lay);
    return HLE_OK;
}

static int cmd_popmtx(struct f3d_task *f)
{
    struct hle_task *t = f->t;
    const struct f3d_layout *lay = f->L;
    uint32_t cur = hle_dm32(t, lay->mtx_sp);
    if (f->b->popmtx_stale)
        hle_st8(t, lay->lights, 0xff);
    if (cur > hle_dm32(t, lay->mtx_lim) - 640) {
        unsigned i;
        if (f->exact)
            hle_dma_read(t, lay->mv, cur - 64, 63);
        else
            for (i = 0; i < 64; i += 4)
                hle_st32(t, lay->mv + i, hle_rd32(t, ((cur - 64 + i) & 0x7ffff8) | ((cur - 64 + i) & 7)));
        hle_st32(t, lay->mtx_sp, cur - 64);
        mtx_recompute(t, lay);
    }
    return HLE_OK;
}

static int cmd_movemem(struct f3d_task *f, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->t;
    unsigned ii = (w0 >> 16) & 0xff, dest, n, i;
    struct src s = fetch(f, seg(f, w1), w0 & 0x1ff);
    if (ii < 0x80 || ii > 0xa0 || (ii & 1))
        return hle_decline(t, "G_MOVEMEM index outside the table");
    dest = hle_dm16(t, f->L->mm_tab + (ii - 0x80));
    n = 16 - (dest & 15);                               /* LQV + SQV: only up to the next 16-byte boundary */
    if (n > (((w0 & 0x1ff) + 1 + 7) & ~7u))
        return hle_decline(t, "G_MOVEMEM length shorter than the bytes stored");
    for (i = 0; i < n; i++) {
        unsigned a = s.base + i;
        hle_st8(t, dest + i, s.ram ? ((const uint8_t *)s.img)[(a & 0x7fffff) ^ 3] : hle_dm8(t, a));
    }
    return HLE_OK;
}

/* the vertex slots: up to the command buffer, or up to the palette of a build that has one in between (Perfect Dark: 16; a slot behind it would overwrite the palette) */
static inline unsigned nslots_of(const struct f3d_task *f)
{
    unsigned n = f3d_nslots(f->L);
    if (f->b->pal > f->L->vtx_base && MUT(499, (unsigned)(f->b->pal - f->L->vtx_base) / F3D_VSTRIDE < n, 0))
        n = (unsigned)(f->b->pal - f->L->vtx_base) / F3D_VSTRIDE;
    return n;
}

static int cmd_vtx(struct f3d_task *f, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->t;
    const struct f3d_layout *lay = f->L;
    const unsigned nslots = nslots_of(f);
    unsigned at = (w0 >> 16) & 0xff, a2 = at & 15, n = (at >> 4) + 1, i;
    if (f->b->vtx_wr) {
        n = (w0 >> 9) & 0x7f;
        a2 = at / 5;
        if (at % 5 || n < 1 || n > 32)
        return hle_decline(t, "G_VTX: encoding unusual");
    }
    const struct f3d_vctx *ctxp;
    struct f3d_vin in[32];
    struct f3d_vtx out[32];
    struct src s;
    uint32_t geom = hle_dm32(t, lay->geom);
    unsigned rsz = f->b->vtx12 ? 12 : 16, off = f->b->vtx12 ? (w1 & 4) : 0;   /* (Perfect Dark's records start 4 bytes into the 8-aligned operand when w1 says so) */
    if ((((w0 & 0x1ff) + 1 + 7) & ~7u) < rsz * n + off || a2 + n > nslots)
    {
        return hle_decline(t, "G_VTX length or slot range unusual");
    }
    s = fetch(f, seg(f, w1), w0 & 0x1ff);               /* the class-0 DMA comes first */
    if ((geom & F3D_G_LIGHTING) && hle_cmd(t, LATCH_K_LIT))
        return HLE_DECLINE;
    if (geom & F3D_G_LIGHTING) {
        uint32_t l = hle_dm32(t, lay->lights);
        if (f->ov == OV_TEXT || f->ov == OV_CLIP) {
            load_overlay(f, 2);
            f->ov = OV_LIGHT;
        }
        if ((int32_t)l < 0) {                           /* the lights are stale: transform the directions */
            unsigned W = l & 0xfff, ns = W >> 5, k;
            int8_t raw[F3D_MAX_SLOTS + 1][3], res[F3D_MAX_SLOTS + 1][4];
            int16_t cl[3];
            struct f3d_mtx mv;
            if ((W & 31) || ns < 1 || ns > F3D_MAX_SLOTS)
                return hle_decline(t, "G_VTX: light count unusual");
            if (lay->tri4_tab > lay->light && lay->light + 0x28 + 32 * ns > lay->tri4_tab)   /* (the transformed slots would overwrite G_TRI4's table: Perfect Dark has two light slots there) */
                return hle_decline(t, "G_VTX: more lights than slots");
            for (k = 0; k <= ns; k++)
                for (i = 0; i < 3; i++)
                    raw[k][i] = (int8_t)hle_dm8(t, lay->light + 0x18 + 32 * k + i);
            for (i = 0; i < 3; i++)
                cl[i] = (int16_t)hle_dm16(t, lay->light + 0x68 + 2 * i);
            f3d_load_mtx(&mv, t->dmem, lay->mv, 0);
            f3d_relight(&mv, raw, ns, cl, res);
            for (k = 0; k <= ns; k++)
                for (i = 0; i < 8; i++)
                    hle_st8(t, lay->light + 0x20 + 32 * k + i, (uint8_t)res[k][i & 3]);
            hle_st32(t, lay->lights, W);
            f->ctx_ok = 0;
        }
    }
    if (!f->ctx_ok) {
        f->ctx_bad = f3d_load_vctx(&f->ctx, t->dmem, lay);
        f->ctx_ok = 1;
    }
    if (f->ctx_bad)
        return hle_decline(t, "G_VTX: light state unusual");
    ctxp = &f->ctx;
    if (f->b->vtx12)
        for (i = 0; i < n; i++) {
            unsigned a = s.base + off + 12 * i + 7;
            if (f->b->pal + (s.ram ? fr8(s.img, a) : fd8(s.img, a)) + 4 > lay->cmdbuf)    /* (a word that reaches into the command buffer, which the default mode does not keep) */
                return hle_decline(t, "G_VTX: palette offset past the palette");
        }
    for (i = 0; i < n; i++)
        if (f->b->vtx12)
            f3d_load_vin12(&in[i], s.img, s.base + MUT(497, off, 0) + 12 * i, s.ram, t->dmem, f->b->pal);
        else
            f3d_load_vin(&in[i], s.img, s.base + 16 * i, s.ram);
    if (f3d_vtx_xform(ctxp, in, n, out))
        return hle_decline(t, "G_VTX: state outside what the native code supports");
    if (t->gate || t->cmds) {                           /* (the latch policy's data situations) */
        uint32_t fo = 0;
        int wn = 0;
        for (i = 0; i < n; i++) {
            fo |= out[i].flags;
            wn |= hle_wneg(out[i].cx[3], out[i].cf[3]);
        }
        if (hle_vtx_kinds(t, fo, wn))
            return HLE_DECLINE;
    }
    /* (an odd count: the pair's second vertex is computed and nothing of it is stored; the slot behind the loaded ones keeps its record) */
    for (i = 0; i < n; i++) {
        unsigned a = lay->vtx_base + F3D_VSTRIDE * (a2 + i);
        f3d_store_vtx(&out[i], t->dmem, a);
        f->vb[a2 + i] = out[i];
        f->vb_ok |= 1u << (a2 + i);   /* nslots <= 32 (f3d_run) */
        if (i & 1)
            hle_st16(t, a + 38, out[i - 1].flags);           /* the pair's word store: the first vertex's flags land in the second one's padding */
    }
    return HLE_OK;
}

static int cmd_tri3(struct f3d_task *f, const unsigned idx[3], unsigned flag)
{
    struct hle_task *t = f->t;
    const struct f3d_layout *lay = f->L;
    const unsigned vend = lay->vtx_base + nslots_of(f) * F3D_VSTRIDE;
    struct f3d_vtx v[3];
    struct f3d_tri_in ti;
    unsigned k;
    uint8_t cmd[0xc0];
    unsigned len = 0;
    int rc;
    for (k = 0; k < 3; k++) {
        unsigned a = lay->vtx_base + f->b->vptr_mul * idx[k];
        if (a < (unsigned)lay->vtx_base || a + 40 > vend || (a - lay->vtx_base) % F3D_VSTRIDE)
            return hle_decline(t, "G_TRI1: vertex pointer outside the buffer");
        {
            unsigned slot = (a - lay->vtx_base) / F3D_VSTRIDE;
            if (!(f->vb_ok >> slot & 1)) {
                f3d_load_vtx(&f->vb[slot], t->dmem, a);
                f->vb_ok |= 1u << slot;
            }
            v[k] = f->vb[slot];
        }
        ti.v[k] = &v[k];
    }
    ti.geom = hle_dm32(t, lay->geom) | (f->b->no_flat ? MUT(496, F3D_G_SMOOTH, 0) : 0);   /* (no flat shading: the smooth rule, and no selector) */
    ti.variant = f->b->tri_wr ? F3D_TRIV_WR : F3D_TRIV_SM64;
    if (flag > 2 && !(ti.geom & 0x200) && !f->b->tri_wr)
        return hle_decline(t, "G_TRI1: flat-shading selector outside 0..2");   /* the microcode reads a leftover word at 0xde0 + 4 flag; with smooth shading the selector is not used */
    ti.flat = &v[flag > 2 ? 0 : flag];
    ti.persp = hle_dm16(t, lay->persp);
    ti.tile_byte = hle_dm8(t, lay->texture + 2);
    ti.zclamp = hle_dm8(t, lay->texture + 1);
    ti.reject_mask = f->b->reject_mask;
    ti.clip_mask = f->b->clip_mask;
    ti.vco_carry = 0;
    ti.tex_raw = NULL;
    ti.sort_given = MUT(228, 0, 1);                     /* (Indiana Jones' sort by a table: the other fields of the struct are only read with it) */
    rc = f3d_tri_setup(&ti, cmd, &len);
    if (f->trace) {
        fprintf(stderr, "TRI3 rc=%d len=%u g=%08x idx %u %u %u flag %u:", rc, len, ti.geom, idx[0], idx[1], idx[2], flag);
        for (k = 0; k < 3; k++)
            fprintf(stderr, " [sx=%04x sy=%04x sz=%04x.%04x w=%04x.%04x fl=%04x s=%04x t=%04x col=%02x%02x%02x%02x]", (uint16_t)v[k].sx, (uint16_t)v[k].sy, (uint16_t)v[k].sz, v[k].szf, (uint16_t)v[k].rwi, v[k].rwf, v[k].flags, (uint16_t)v[k].s, (uint16_t)v[k].t, v[k].col[0], v[k].col[1], v[k].col[2], v[k].col[3]);
        fprintf(stderr, "\n");
    }
    if (rc == F3D_TRI_REJECT || rc == F3D_TRI_CULL)
        return hle_cmd(t, rc == F3D_TRI_REJECT ? LATCH_K_TRI_REJECT : LATCH_K_TRI_CULL) ? HLE_DECLINE : HLE_OK;
    if (rc == F3D_TRI_OK) {
        int r_ = emit_bytes(f, cmd, len);
        return r_;
    }
    {   /* clipping */
        struct f3d_clip_out co;
        if (hle_cmd(t, LATCH_K_CLIP))
            return HLE_DECLINE;
        if ((hle_wneg(v[0].cx[3], v[0].cf[3]) || hle_wneg(v[1].cx[3], v[1].cf[3]) || hle_wneg(v[2].cx[3], v[2].cf[3])) && hle_cmd(t, LATCH_K_NEARCLIP))
            return HLE_DECLINE;
        const struct f3d_vtx *vp[3] = { &v[0], &v[1], &v[2] };
        unsigned i;
        if (f->ov == OV_LIGHT || f->ov == OV_TEXT) {
            load_overlay(f, 1);
            f->ov = OV_CLIP;
        }
        if (!f->ctx_ok) {
            f->ctx_bad = f3d_load_vctx(&f->ctx, t->dmem, lay);
            f->ctx_ok = 1;
        }
        if (f->ctx_bad)
            return hle_decline(t, "G_TRI1: clipper with lights in an unusual state");
        f3d_clip_tri(&f->ctx, vp, &co);
        for (i = 0; i < co.ntri; i++) {
            struct f3d_tri_in tj = ti;
            unsigned l2 = 0;
            int r2;
            for (k = 0; k < 3; k++) tj.v[k] = co.tri[i][k];
            r2 = f3d_tri_setup_noclip(&tj, cmd, &l2);
            if (r2 == F3D_TRI_OK && emit_bytes(f, cmd, l2) != HLE_OK)
                return HLE_DECLINE;
        }
    }
    return HLE_OK;
}

static int cmd_tri(struct f3d_task *f, uint32_t w1)
{
    unsigned idx[3] = { (w1 >> 16) & 0xff, (w1 >> 8) & 0xff, w1 & 0xff };
    return cmd_tri3(f, idx, w1 >> 24);
}

/* GoldenEye's op 0xb1 (2.0G): up to four triangles, triangle k of vertex nibbles (w1 >> 8k) & 0xf, (w1 >> 8k + 4) & 0xf and (w0 >> 4k) & 0xf, each nibble through the byte table at lay.tri4_tab to
 * G_TRI1's vertex byte, flat-shading vertex 0. The microcode draws one through G_TRI1's code, writes the command back into its buffer with w1 >> 8 and the low half of w0 >> 4 and runs it again,
 * until w1 is 0 */
static int cmd_tri4(struct f3d_task *f, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->t;
    const struct f3d_layout *lay = f->L;
    if (!lay->tri4_tab || f->b->gp_end)
        return hle_decline(t, "G_TRI4 without its table");
    while (w1) {
        unsigned idx[3] = { hle_dm8(t, lay->tri4_tab + (w1 & 0xf)), hle_dm8(t, lay->tri4_tab + ((w1 >> 4) & 0xf)), hle_dm8(t, lay->tri4_tab + (w0 & 0xf)) };
        PR_BEGIN();
        int r = cmd_tri3(f, idx, 0);
        PR_END(PR_TRI);
        if (r != HLE_OK)
            return HLE_DECLINE;
        w1 >>= 8;
        w0 = (w0 & 0xffff0000u) | ((w0 >> 4) & 0xffff);
        if (f->exact) {                                 /* (the command written back into the buffer, as the microcode leaves it) */
            unsigned a = f->L->cmdbuf + 320 - (unsigned)f->gp - 8;
            hle_st16(t, a + 2, (uint16_t)w0);
            hle_st32(t, a + 4, w1);
        }
    }
    return HLE_OK;
}

/* Wave Race's op 0xb5: the quad (D = w1 byte 3, then A, B, C in w1 bytes 2 .. 0 of the microcode's reading order): the diagonal is chosen by the screen y of the corners, then two triangles */
static int cmd_quad(struct f3d_task *f, uint32_t w1)
{
    struct hle_task *t = f->t;
    const struct f3d_layout *lay = f->L;
    const unsigned vend = lay->vtx_base + nslots_of(f) * F3D_VSTRIDE;
    unsigned q[4] = { (w1 >> 16) & 0xff, (w1 >> 8) & 0xff, w1 & 0xff, (w1 >> 24) & 0xff };   /* at, v0, v1, a0 */
    int y[4], k;
    for (k = 0; k < 4; k++) {
        unsigned a = lay->vtx_base + f->b->vptr_mul * q[k];
        if (a < (unsigned)lay->vtx_base || a + 40 > vend || (a - lay->vtx_base) % F3D_VSTRIDE)
            return hle_decline(t, "quad: vertex pointer outside the buffer");
        y[k] = (int16_t)hle_dm16(t, a + 26);
    }
    {
        int a1 = y[0] - y[2], a2 = y[1] - y[3];
        if (a1 <= 0) a1 = -a1;
        if (a2 <= 0) a2 = -a2;
        if (a2 - a1 <= 0) {                             /* the diagonal the other way round: (at, v0, v1, a0) = (v0, v1, a0, at) */
            unsigned at = q[0];
            q[0] = q[1]; q[1] = q[2]; q[2] = q[3]; q[3] = at;
        }
    }
    {
        unsigned t1[3] = { q[0], q[1], q[2] }, t2[3] = { q[2], q[3], q[0] };
        if (cmd_tri3(f, t1, 0) != HLE_OK)
            return HLE_DECLINE;
        return cmd_tri3(f, t2, 0);
    }
}

/* ---- Sprite2D (docs/ucode-sprite2d.md) -------------------------------------------------------------------------------------------------------------------------------------------
 * The uSprite is the operand of the last class-0 command, in the geometry buffer (s6): +0 image, +4 TLUT, +8 stride, +10 width, +12 height, +14 format, +15 size, +16 / +18 the image offsets s / t;
 * G_SPRITE2D_SCALEFLIP writes +20 / +22 the scales (5.10), +24 / +25 the flips; G_SPRITE2D_DRAW +26 / +28 the position (10.2). The closed form follows the code of the draw (0x340 .. 0xda8 of the
 * XBUS build) step by step; the variables are named after the registers that hold them, the 16-bit ones are those the code keeps in DMEM scratch (0xde0 ..) or loads with LH / LB. */
#define U32(x) ((uint32_t)(int32_t)(x))
static inline int16_t spr_lh(const struct f3d_task *f, unsigned o) { return (int16_t)hle_dm16(f->t, f->L->geombuf + o); }
static inline int8_t spr_lb(const struct f3d_task *f, unsigned o) { return (int8_t)hle_dm8(f->t, f->L->geombuf + o); }
static inline void be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static inline void be16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
/* VMUDH VSAR VSAR, then x 0x200 as a fraction (VMUDL VMADM VMADN): the low half of a * b >> 7, as MFC2 gives it */
static inline int32_t spr_mul7(int32_t a, int32_t b)
{
    return (int16_t)hle_uclamp(hle_mac_32xu16((int32_t)(int16_t)a * (int16_t)b, 0x200));
}

static int spr_flip(struct f3d_task *f, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->t;
    const unsigned B = f->L->geombuf;
    if (!f->s6ok)
        return hle_decline(t, "Sprite2D command before any class-0 command (s6 not set)");
    hle_st8(t, B + 24, (uint8_t)(w0 >> 8));
    hle_st8(t, B + 25, (uint8_t)w0);
    hle_st16(t, B + 20, (uint16_t)(w1 >> 16));
    hle_st16(t, B + 22, (uint16_t)w1);
    return HLE_OK;
}

static int spr_draw(struct f3d_task *f, uint32_t w1)
{
    struct hle_task *t = f->t;
    const unsigned B = f->L->geombuf;
    uint8_t c[72];
    int32_t fmt, siz, at, sx, a2, t1, s0, width, stride, offs, t2, t3, t6, t7, odd, x, a0, a1 = 0, a3, s1, s2, s4, s5, v1, v0, ft, fs;
    int16_t wx, ss, s1m;
    struct hle_pair ry, rx, p;
    unsigned guard = 0;
    if (!f->s6ok)
        return hle_decline(t, "Sprite2D command before any class-0 command (s6 not set)");
    hle_st16(t, B + 26, (uint16_t)(w1 >> 16));
    hle_st16(t, B + 28, (uint16_t)w1);
    fmt = spr_lb(f, 14);
    siz = spr_lb(f, 15);
    at = spr_lh(f, 22);
    sx = spr_lh(f, 20);
    if (MUT(571, siz == 3, 0))                          /* (the 32-bit image: its own width rule, no game draws one) */
        return hle_decline(t, "Sprite2D: 32-bit image");
    if (at <= 0 || sx <= 0)
        return hle_decline(t, "Sprite2D: scale 0 or negative");
    /* the TLUT of a colour-indexed image: SETTIMG, TILESYNC, SETTILE 7 at TMEM 0x100, LOADSYNC, LOADTLUT of 16 / 256 entries, PIPESYNC; then the other modes with the TLUT type */
    {
        uint32_t ttype = 0, omh;
        if (fmt == 2) {
            uint32_t n = siz == 1 ? 255 : 15;
            memset(c, 0, 48);
            be32(c + 0, 0xfd100000u);
            be32(c + 4, seg(f, hle_dm32(t, B + 4)));
            be32(c + 8, 0xe8000000u);
            be32(c + 16, 0xf5000100u);
            be32(c + 20, 0x07000000u);
            be32(c + 24, 0xe6000000u);
            be32(c + 32, 0xf0000000u);
            be32(c + 36, 7u << 24 | MUT(572, n, 255u) << 14);
            be32(c + 40, 0xe7000000u);
            if (emit_blk(f, c, 48) != HLE_OK)
                return HLE_DECLINE;
            ttype = 0x8000;
        }
        omh = (hle_dm32(t, f->L->omh) & MUT(573, 0xffff3fffu, 0xffffffffu)) | ttype;
        hle_st32(t, f->L->omh, omh);
        be32(c, omh);
        be32(c + 4, hle_dm32(t, f->L->oml));
        if (emit_blk(f, c, 8) != HLE_OK)
            return HLE_DECLINE;
    }
    /* the scales' reciprocals (VRCPH VRCPL VRCPH, doubled, a Newton step; lane 0 y, lane 1 x) and the width on the screen: x 1/16 x the width */
    a2 = spr_lh(f, 28);
    t1 = a2 & 3;
    width = spr_lh(f, 10);
    ry = hle_recip_refine((int32_t)(uint16_t)at);
    rx = hle_recip_refine((int32_t)(uint16_t)sx);
    p = hle_pair_acc(hle_mac_32xu16(hle_pair32(rx), 0x1000));
    wx = hle_sclamp(hle_dot32x16(hle_pair32(p), (int16_t)width, 0, 0));
    /* the rows one load fits: TMEM (256 words with a TLUT, else 512) over the 64-bit words of a row */
    t3 = fmt == 2 ? 256 : 512;
    offs = spr_lh(f, 16);
    if (siz == 0)
        s0 = (int32_t)(U32(width) << 2) + ((width & 1) << 2) + (((offs + width) & 1) << 2);
    else if (siz == 1)
        s0 = (int32_t)(U32(width) << 3);
    else
        s0 = (int32_t)(U32(width) << 4);
    s0 = (int32_t)((U32(s0) + 63) >> 6);
    {
        struct hle_pair r2 = hle_recip_refine((int32_t)(uint16_t)s0);
        t2 = hle_sclamp(hle_mac_32xu16(hle_pair32(r2), (uint16_t)t3));
    }
    if (t2 <= 0)
        return hle_decline(t, "Sprite2D: a row does not fit TMEM");
    t6 = spr_lh(f, 12);
    odd = siz == 0 ? (offs & 1) : 0;
    fs = spr_lb(f, 24);
    ft = spr_lb(f, 25);
    ss = (int16_t)(U32(fs ? odd + width - 1 : odd) << 5);
    /* the left edge at 0, the right one at 4095 */
    x = spr_lh(f, 26);
    if (x <= 0) {
        wx = (int16_t)(wx + x);
        ss = (int16_t)(ss - spr_mul7(fs ? -x : x, sx));
        hle_st16(t, B + 26, MUT(574, 0, (uint16_t)x));
        x = spr_lh(f, 26);
    }
    if (wx - (4095 - x) > 0)
        wx = (int16_t)(4095 - x);
    if (x + wx <= 0)
        return HLE_OK;
    /* the first row and, with the t flip, the start of the fraction walk */
    t7 = spr_lh(f, 18);
    s1 = t7;
    a0 = 0;
    if (ft) {
        int32_t m = hle_clamp16(t1 * at), z;
        a1 = m;
        a0 = -(m >> 6);
        if (t1)
            a0 += (int32_t)(U32(t1 - 2) << 4);
        z = a0;
        if (a0 == 0)
            a0 -= 32;
        a1 = (-a1) >> 7;
        s1 += t6 - 1 + (z == 0) + (t1 != 0) + (z == 0 && at != 1024);
    }
    s1m = (int16_t)s1;
    /* the bands: one load of t2 rows and a texture rectangle each */
    v1 = a2;
    for (;;) {
        int32_t t4, last = 0;
        int16_t d4, v7;
        s1 = s1m;                                       /* (the row is kept in DMEM scratch between the bands: LH) */
        if (++guard > 1024)
            return hle_decline(t, "Sprite2D: more than 1024 bands");
        s5 = v1;
        if (s5 - 4094 >= 0)
            return HLE_OK;
        t1 = s5 & 3;
        v0 = s5 - t1;
        if (!ft)
            s4 = a0 & 0x1f;
        else {
            s4 = (a1 & 0x1f) ? -1 : 0;
            s4 = (int32_t)(U32(s4 + t2) << 5) + a0;
            if ((int32_t)(U32(t2 - 1) << 5) - s4 < 0)
                s4 -= 32;
        }
        t4 = hle_sclamp((hle_acc)hle_clamp16(t1 * at) * 0x200);
        if (ft) {
            a3 = s4 + t4;
            d4 = (int16_t)(a3 + 1);
        } else {
            a3 = s4 - t4;
            d4 = (int16_t)((int32_t)(U32(t2 - 1) << 5) - s4);
        }
        {
            struct hle_pair q = hle_pair_acc(hle_mac_32xu16(hle_pair32(ry), 0x80));
            v7 = hle_clamp16(hle_sclamp(hle_dot32x16(hle_pair32(q), d4, 0, 0)) + MUT(575, 4, 3));
        }
        v1 = (int32_t)(U32(s5 + v7) & ~3u);
        if (v1 - 4095 >= 0)
            return HLE_OK;
        v7 = (int16_t)(v1 - s5);
        if (ft) {
            a1 = spr_mul7(at, v0 - v1) + a3;
            s2 = s1;
            if (((a0 | t1) & 0x1f) == 0 || ((a0 & 0x1f) == 0 && at != MUT(576, 1024, 1023)))
                s2 -= 1;
            s1 = s2 + 1 - t2;
            a0 = a1;
            if (s1 - t7 <= 0) {
                a3 -= (int32_t)(U32(t7 - s1) << 5);
                v1 = hle_sclamp(hle_mac_32x32((int32_t)0x80 * (int16_t)a3, hle_pair32(ry))) + s5;
                if (at == 1024)
                    v1 += 4;
                last = 1;
                s1 = t7;
            }
        } else {
            s1 += (int32_t)(U32(a0) >> 5);
            s2 = t2 - 1 + s1;
            a0 = spr_mul7(at, v7) + s4;
            if ((int32_t)((U32(a0) >> 5) + U32(s1) - U32(t7) - U32(t6)) >= 0) {
                s2 = t6 + t7;
                if (t1 == 0 && at - MUT(577, 1024, 1025) >= 0)
                    s2 -= 1;
                v1 = hle_sclamp(hle_mac_32x32((int32_t)0x1000 * (int16_t)t6, hle_pair32(ry))) + a2;
                last = 1;
            }
        }
        s1m = (int16_t)s1;
        if (v1 >= 0) {
            int32_t line, s3, t5, sh;
            if (s5 < 0) {                               /* the top edge at 0 */
                int32_t d = spr_mul7(-s5, at);
                a3 += ft ? -d : d;
                s5 = 0;
            }
            width = spr_lh(f, 10);
            stride = spr_lh(f, 8);
            if (siz == 0) {                             /* 4-bit images are loaded as 8-bit ones of half the width */
                line = (int32_t)(((U32(width) << 2) + 63) >> 6);
                s3 = 1;
                sh = 1;
                t5 = (int32_t)((U32(stride) + 1) >> 1);
            } else {
                line = (int32_t)(((siz == 1 ? U32(width) : U32(width) << 1) + 7) >> 3);
                s3 = siz;
                sh = 2;
                t5 = stride;
            }
            offs = spr_lh(f, 16);
            x = spr_lh(f, 26);
            be32(c + 0, 0xfd000000u | (uint32_t)(uint8_t)((U32(fmt) << 2 | U32(s3)) << 3) << 16 | (uint16_t)(t5 - 1));
            be32(c + 4, seg(f, hle_dm32(t, B + 0)));
            be32(c + 8, 0xf5000000u | ((U32(fmt) << 29 | U32(s3) << 27 | U32(line) << 17) >> 8));
            be32(c + 12, 0x07080200u);
            be32(c + 16, 0xe6000000u);
            be32(c + 20, 0);
            be32(c + 24, 0xf4000000u | ((U32(offs) << sh << 20 | U32(s1) << 10) >> 8));
            be32(c + 28, 7u << 24 | U32(width + offs - 1) << MUT(578, sh, 2) << 12 | U32(s2) << 2);
            be32(c + 32, 0xe7000000u);
            be32(c + 36, 0);
            be32(c + 40, 0xf5000000u | ((U32(fmt) << 29 | U32(siz) << 27 | U32(line) << 17) >> 8));
            be32(c + 44, 0x00080200u);
            be32(c + 48, 0xf2000000u);
            be32(c + 52, U32(width - 1) << 14 | U32(s2 - s1) << 2);
            be32(c + 56, 0xe4000000u | ((U32(wx + x) << 20 | U32(v1) << 8) >> 8));
            be32(c + 60, U32(x) << 12 | U32(s5));
            be16(c + 64, (uint16_t)ss);
            be16(c + 66, (uint16_t)a3);
            be16(c + 68, (uint16_t)(fs ? -sx : sx));
            be16(c + 70, (uint16_t)(ft ? -at : MUT(579, at, at + 1)));
            if (emit_blk(f, c, 72) != HLE_OK)
                return HLE_DECLINE;
        }
        if (last)
            return HLE_OK;
    }
}

/* the end of the display list: pops a call, or ends the task. Returns 1 when the task ended. */
static int enddl(struct f3d_task *f)
{
    struct hle_task *t = f->t;
    int d = (int8_t)hle_dm8(t, f->L->depth) - 4;
    if (d < 0)
        return 1;
    f->k0 = dm32u(t, f->L->retstack + d);
    hle_st8(t, f->L->depth, (uint8_t)d);
    f->gp = 0;
    return 0;
}

/* The kind of a handler pc of the build's tables. Class 0 (0x00 .. 0x3f) DMAs the operand first, class 2 (0x80 .. 0xbf) does not: a kind that belongs to the other class is not a command (BAD). */
static unsigned classify(const struct f3d_build *b, int cls0, unsigned h)
{
    static const uint8_t kind_of_pc[F3_NPC] = { K3_BAD, K3_NOP, K3_BAD, K3_MTX, K3_MOVEMEM, K3_VTX, K3_DL, K3_TRI1, K3_QUAD, K3_HALF2, K3_HALF2, K3_HALF1, K3_PERSP, K3_CLRGEOM, K3_SETGEOM,
                                                 K3_ENDDL, K3_OML, K3_OMH, K3_TEXTURE, K3_MOVEWORD, K3_POPMTX, K3_CULLDL, K3_TRI4 };
    unsigned k;
    if (h == b->pc[F3PC_nop])
        return cls0 ? K3_NOP0 : K3_NOP;
    if (cls0 && b->pal_pc && h == b->pal_pc)
        return K3_PAL;
    if (!cls0 && b->spr && h == b->spr_draw)
        return K3_SDRAW;
    if (!cls0 && b->spr && h == b->spr_flip)
        return K3_SFLIP;
    for (k = F3PC_mtx; k < F3_NPC; k++)
        if (b->pc[k] && h == b->pc[k]) {
            unsigned kd = kind_of_pc[k];
            int c0 = kd == K3_MTX || kd == K3_MOVEMEM || kd == K3_VTX || kd == K3_DL;
            return c0 == cls0 ? kd : K3_BAD;
        }
    return K3_BAD;
}

/* the opcodes of the GBI (class 0: 0x00 .. 0x09 at jt0 + 2 op, class 2: 0xb0 .. 0xbf at jt2 + 2 (op - 0x80): docs/ucode-f3d.md 2.3) through the build's handler tables in DMEM; the other cells of the
 * overlapping tables are not handler pointers (0x0a .. 0x18 run into the class-2 table, the rest are data), and the other opcodes no game issues: BAD */
static void make_kinds(struct f3d_task *f)
{
    unsigned op;
    memset(f->kind, K3_BAD, sizeof(f->kind));
    for (op = 0x00; op <= 0x09; op++)
        f->kind[op] = (uint8_t)classify(f->b, 1, hle_dm16(f->t, f->L->jt0 + 2 * op) & 0xfff);
    for (op = 0xb0; op <= 0xbf; op++)
        f->kind[op] = (uint8_t)classify(f->b, 0, hle_dm16(f->t, f->L->jt2 + 2 * (op - 0x80)) & 0xfff);
    /* Sprite2D loaded by a G_LOAD_UCODE: the host's command for it may come again in the 2D list (SpaceStation Silicon Valley EU). The class-2 dispatch of 0xaf reads the cell before the table,
     * a cell of the class-0 table that holds the no-op */
    if (f->b->spr && f->b->load_key && (hle_dm16(f->t, f->L->jt2 + 2 * (0xaf - 0x80)) & 0xfff) == f->b->pc[F3PC_nop])
        f->kind[0xaf] = MUT(780, K3_NOP, K3_SETGEOM);
}

/* the end of the dead range of the build's table that starts at (or covers) the geometry buffer: the operand DMA may run up to there (0: none, every class-0 command with an operand declines) */
static unsigned geom_dead_end(const struct hle_ucode *u, unsigned a)
{
    unsigned i, grew = 1;
    if (!u->dead)
        return 0;
    while (grew) {
        grew = 0;
        for (i = 0; i < u->n_dead; i++)
            if (u->dead[i].lo <= a && u->dead[i].hi > a) {
                a = u->dead[i].hi;
                grew = 1;
            }
    }
    return a;
}

/* lc: a host front-end's interpreter at the handler of its G_LOAD_UCODE (f3d_run_loaded), which loads this build's text and data and starts it; NULL at the start of a task */
static int f3d_go(struct hle_task *t, const struct hle_ucode *u, const struct hle_cpu *lc)
{
    const struct f3d_build *b = (const struct f3d_build *)u->fam_data;
    const struct f3d_layout *L = b->lay;
    struct f3d_task f;
    struct hle_cpu c;
    int rc;
    unsigned opn[256] = { 0 };

    memset(&f, 0, sizeof(f));
    f.t = t;
    f.b = b;
    f.L = L;
    { static int tr = -1; if (tr < 0) tr = getenv("F3D_TRACE") != NULL; f.trace = tr; }
    f.exact = hle_exact();                              /* the exact-events mode: every DMA and every DPC write the microcode makes, in its order */
    t->fam = &f;
    if (hle_dm32(t, 0xfc4) & 1)
        return hle_decline(t, "yielded task");
    if (b->spr && (*t->cr[4] & 0x80))
        return hle_decline(t, "yield request pending");
    if (L->cmdbuf <= L->vtx_base || f3d_nslots(L) > 32)
        return hle_decline(t, "the build's vertex buffer is not 1 .. 32 slots");
    f.geom_end = geom_dead_end(u, L->geombuf);

    /* the boot code and the microcode's initialisation, on the interpreter, up to the command loop */
    if (!g_pr.on && getenv("F3D_PROF")) g_pr.on = 1;
    if (!g_pr.ops && getenv("F3D_OPS")) g_pr.ops = 1;
    if (lc) {
        c = *lc;
        c.stop_pc = b->pc[F3PC_head];
        c.steps = 0;
        rc = hle_rsp_run(t, &c);
        if (rc == HLE_STOP && (*t->cr[4] & 0x80))
            return hle_decline(t, "yield request pending");
    } else {
        uint32_t boot_w;
        PR_BEGIN();
        hle_cpu_init(t, &c, t->start_pc, 1u << 16);
        c.stop_pc = b->pc[F3PC_head];
        boot_w = t->imem[c.stop_pc >> 2];
        rc = hle_rsp_run(t, &c);
        /* a boot code that passes the head's address itself (Wave Race 64 EU's starts with j 0x064, Wave Race's head): go on until the microcode has loaded its own code there.
         * Only a stop on the boot code's jump is that: IMEM still holds the text when the task before ran the same microcode (Flying Dragon EU's runs of Sprite2D tasks), and the
         * word at the head is then the same after the load as before it */
        while (MUT(583, rc == HLE_STOP && t->imem[c.stop_pc >> 2] == boot_w && c.steps <= MUT(746, 2u, 0xffffffffu), 0))
            rc = hle_rsp_run(t, &c);
        PR_END(PR_BOOT);
        g_pr.steps += c.steps;
    }
    if (rc == HLE_OK)
        return HLE_OK;                                  /* the boot code ended the task (a pending signal): exactly as the microcode */
    if (rc != HLE_STOP)
        return HLE_DECLINE;
    f.k0 = c.r[HLE_REG_K0];
    if (b->gp_end)
        f.k0 -= c.r[28] - c.r[27];                        /* the next block has been counted already: k0 is the address after the commands in the buffer */
    f.gp = b->gp_end ? (int)(c.r[28] - c.r[27]) : (int)c.r[28];
    f.W = hle_dm32(t, L->rdp_wp);
    f.S = hle_dm32(t, L->fifo);
    f.E = hle_dm32(t, L->fifo + 4);
    if (b->dram)
        f.S = f.W;
    f.ov = OV_TEXT;
    f.s7 = c.r[23];
    if ((f.k0 & 7) || f.gp != 320)
        return hle_decline(t, "unusual state at the command loop");
    make_kinds(&f);

    for (;;) {
        uint32_t w0, w1;
        unsigned op, kd;
        if (f.bad)
            return hle_decline(t, f.bad);
        if (++f.ncmds > 30000)
            return hle_decline(t, "more commands than the status polls allow");
        w0 = hle_rd32(t, f.k0);
        w1 = hle_rd32(t, f.k0 + 4);
        f.k0 += 8;
        f.gp -= 8;
        op = w0 >> 24;
        if (hle_cmd(t, op))                             /* (the latch policy's command-kind gate; the count of a replay under validation) */
            return HLE_DECLINE;
        if (f.trace) fprintf(stderr, "F3D cmd %u @%06x: %08x %08x\n", f.ncmds, f.k0 - 8, w0, w1);
        if (g_pr.ops) opn[op]++;
        if (op >= 0xc0) {                               /* the RDP commands: copied, the segment address of the image commands resolved */
            if (op >= 0xfd)
                w1 = seg(&f, w1);
            if (emit8(&f, w0, w1) != HLE_OK)
                return HLE_DECLINE;
            goto next;
        }
        if (op >= 0x40 && op < 0x80)                    /* class 1: a no-op without a DMA */
            goto next;
        kd = f.kind[op];
        if (op < 0x40) {                                /* class 0: a geometry DMA is started for every one of them; then the handler */
            /* (not issued in the lean mode; the operand of a game is a matrix or at most 16 vertices (length field 0x100, 264 bytes), and the buffer's dead range reaches past that: a longer one leaves live DMEM different) */
            if (!b->spr && MUT(236, (((w0 & 0x1ff) | 7) + 1) > (unsigned)(f.geom_end - L->geombuf) || f.geom_end <= L->geombuf, 0))
                return hle_decline(t, "class-0 operand longer than the geometry buffer's dead range");
            if (kd == K3_BAD)
                return hle_decline(t, "unsupported class-0 opcode");
            f.s6ok = 1;
            if (b->spr)
                flush_pending(&f);                      /* (Sprite2D: the DMA registers end as the microcode's last DMA leaves them, so the reads stay in order with the flushes) */
        } else if (kd == K3_BAD)
            return hle_decline(t, "unsupported class-2 opcode");
        switch (kd) {
        case K3_NOP0:
            if (f.exact || MUT(580, b->spr, 0))         /* (Sprite2D: the uSprite is the operand of G_SPRITE2D_BASE, a class-0 no-op) */
                hle_dma_read(t, L->geombuf, seg(&f, w1), w0 & 0x1ff);
            break;
        case K3_NOP:
            break;
        case K3_MTX: { PR_BEGIN(); int r = cmd_mtx(&f, w0, w1); PR_END(PR_MTX); f.ctx_ok = 0; if (r != HLE_OK) return HLE_DECLINE; break; }
        case K3_MOVEMEM: if (cmd_movemem(&f, w0, w1) != HLE_OK) return HLE_DECLINE; f.ctx_ok = 0; f.vb_ok = 0; break;
        case K3_VTX: { PR_BEGIN(); int r = cmd_vtx(&f, w0, w1); PR_END(PR_VTX); if (r != HLE_OK) return HLE_DECLINE; break; }
        case K3_DL: {
            int d = (int8_t)hle_dm8(t, L->depth);
            if (f.exact || MUT(581, b->spr, 0))
                hle_dma_read(t, L->geombuf, seg(&f, w1), w0 & 0x1ff);
            if (((w0 >> 16) & 0xff) == 0) {                  /* a call */
                if (d > 36)
                    break;                                  /* the stack is full: ignored */
                st32u(t, L->retstack + d, f.k0);
                hle_st8(t, L->depth, (uint8_t)(d + 4));
            }
            f.k0 = seg(&f, w1);
            f.gp = 0;
            break;
        }
        case K3_PAL: {                                  /* Perfect Dark's op 7: the operand's words b1, b1 - 4, ..., 0 to the palette (a b1 that is not a multiple of 4 ends at offset -2) */
            unsigned b1 = (w0 >> 16) & 0xff, a;
            struct src s;
            if (b1 & 3)
                return hle_decline(t, "palette copy of an unaligned length");
            if ((((w0 & 0x1ff) | 7) + 1) < b1 + 4)      /* (the rest would be the geometry buffer's stale bytes) */
                return hle_decline(t, "palette copy longer than its operand");
            s = fetch(&f, seg(&f, w1), w0 & 0x1ff);
            for (a = 0; a < MUT(498, b1 + 4, b1); a++)
                hle_st8(t, f.b->pal + a, s.ram ? fr8(s.img, s.base + a) : fd8(s.img, s.base + a));
            break;
        }
        case K3_QUAD:
            if (cmd_quad(&f, w1) != HLE_OK)
                return HLE_DECLINE;
            break;
        case K3_TRI4:
            if (cmd_tri4(&f, w0, w1) != HLE_OK)
                return HLE_DECLINE;
            break;
        case K3_SDRAW:
            if (spr_draw(&f, w1) != HLE_OK)
                return HLE_DECLINE;
            break;
        case K3_SFLIP:
            if (spr_flip(&f, w0, w1) != HLE_OK)
                return HLE_DECLINE;
            break;
        case K3_HALF2:
            if (emit8(&f, hle_dm32(t, L->half1), w1) != HLE_OK)
                return HLE_DECLINE;
            break;
        case K3_HALF1: hle_st32(t, L->half1, w1); break;
        case K3_PERSP: hle_st16(t, L->persp, (uint16_t)w1); f.ctx_ok = 0; break;
        case K3_CLRGEOM: hle_st32(t, L->geom, hle_dm32(t, L->geom) & ~w1); f.ctx_ok = 0; break;
        case K3_SETGEOM: hle_st32(t, L->geom, hle_dm32(t, L->geom) | w1); f.ctx_ok = 0; break;
        case K3_ENDDL:
            if (enddl(&f))
                goto end;
            break;
        case K3_OML: case K3_OMH: {
            unsigned a = kd == K3_OML ? L->oml : L->omh;
            uint32_t m = (uint32_t)(((1u << (w0 & 31)) - 1) << ((w0 >> 8) & 31));
            hle_st32(t, a, (hle_dm32(t, a) & ~m) | w1);
            if (emit8(&f, hle_dm32(t, L->omh), hle_dm32(t, L->oml)) != HLE_OK)
                return HLE_DECLINE;
            break;
        }
        case K3_TEXTURE:
            hle_st32(t, L->texture, w0);
            hle_st32(t, L->texture + 4, w1);
            hle_st32(t, L->geom, (hle_dm32(t, L->geom) & ~2u) | ((w0 & 1) << 1));
            f.ctx_ok = 0;
            break;
        case K3_MOVEWORD: {
            unsigned ii = b->mw_old ? ((w0 >> 8) & 0xff) + MUT(745, 2u, 0u) : w0 & 0xff;       /* (the table's entries are the later table's, one index on) */
            unsigned off = b->mw_old ? w0 & 0xff : (w0 >> 8) & 0xffff;
            if (ii > (b->mw_old ? 0x0au : 0x10u) || (ii & 1))
                return hle_decline(t, "G_MOVEWORD index outside the table");
            {
                /* a game's offsets are words within the group: segments 0 .. 0x3c, the light colours up to the last light, G_MW_POINTS
                 * (gSPModifyVertex: Cruis'n USA) any word of the vertex buffer */
                unsigned lim = ii == 0x0a ? 0x1fc : ii == 0x0c ? nslots_of(&f) * F3D_VSTRIDE - 4 : 0x3c;
                if (MUT(238, (off & 3) || off > lim, 0)) {
                    static char why[96];
                    snprintf(why, sizeof why, "G_MOVEWORD offset outside what a game writes (index %02x offset %04x)", ii, off);
                    return hle_decline(t, why);
                }
                if (ii == 0x0c && !b->mw_old && hle_dm16(t, L->mw_tab + ii) != (unsigned)L->vtx_base)
                    return hle_decline(t, "G_MW_POINTS table entry is not the vertex buffer");
            }
            {
                unsigned a = hle_dm16(t, L->mw_tab + ii - (b->mw_old ? 8u : 0u)) + off;
                st32u(t, a, w1);
                f.ctx_ok = 0;
                if ((a & 0xfff) + 4 > (unsigned)L->vtx_base && (a & 0xfff) < (unsigned)(L->vtx_base + f3d_nslots(L) * F3D_VSTRIDE))
                    f.vb_ok = 0;
            }
            break;
        }
        case K3_POPMTX: cmd_popmtx(&f); f.ctx_ok = 0; break;
        case K3_CULLDL: {
            unsigned a = w0 & 0x3ff, guard = 0;
            uint32_t v = b->culldl_mask;
            if (w1 <= a || (w1 - a) % 40)
                return hle_decline(t, "G_CULLDL range unusual");
            do {
                v &= hle_dm16(t, L->vtx_base + 36 + a);
                a += 40;
            } while (a != w1 && ++guard < 64);
            if (v != 0 && hle_cmd(t, LATCH_K_CULLDL))
                return HLE_DECLINE;
            if (v != 0 && enddl(&f))
                goto end;
            break;
        }
        case K3_TRI1: {
            PR_BEGIN();
            int r = cmd_tri(&f, w1);
            PR_END(PR_TRI);
            if (r != HLE_OK)
                return HLE_DECLINE;
            break;
        }
        default:
            return hle_decline(t, "unsupported opcode");
        }
    next:
        if (f.gp <= 0) {                                /* the buffer is used up (or a list change): the next 40 commands */
            if (f.k0 & 7)
                return hle_decline(t, "display list address not 8-byte aligned");
            if (b->spr)
                flush_pending(&f);
            if (f.exact || MUT(582, b->spr, 0))
                hle_dma_read(t, L->cmdbuf, f.k0, 319);
            f.gp = 320;
            if (MUT(243, ring_hit(&f, f.k0, 320), 0))
                f.bad = "the display list is inside the RDP output ring";
        }
    }

end:
    if (g_pr.ops) {
        unsigned i;
        fprintf(stderr, "F3D_OPS");
        for (i = 0; i < 256; i++) if (opn[i]) fprintf(stderr, " %02x:%u", i, opn[i]);
        fprintf(stderr, "\n");
    }
    if (g_pr.on && ++g_pr.runs % 500 == 0)
        pr_dump();
    flush_pending(&f);
    /* the end of the task: the overlay 3 code is loaded and runs (Sprite2D: the code is in the text): SP_STATUS gets SIG2, BREAK */
    if (!b->spr)
        load_overlay(&f, 3);
    if (b->dram)                                        /* its exit code writes the two words at lay.fifo (the second is the byte count) to the address the OSTask gave for the size */
        hle_dma_write(t, L->fifo, hle_dm32(t, MUT(758, L->fifo - 0x10, L->fifo - 0x0c)), 7);
    hle_mtc0(t, 4, 0x4000);
    hle_break(t, b->pc[F3PC_brk] + 4);
    return HLE_OK;
}

static int f3d_run(struct hle_task *t, const struct hle_ucode *u)
{
    return f3d_go(t, u, NULL);
}

int f3d_run_loaded(struct hle_task *t, const struct hle_ucode *u, const struct hle_cpu *c)
{
    return f3d_go(t, u, c);
}

const struct hle_family f3d_fam = { .name = "f3d", .run = f3d_run };

/* Wave Race's triangles carry a shade block that the command byte does not announce when the shade bit is clear (10.5.2): the stream parser sizes the commands from their first byte */
unsigned f3d_wr_cmd_size(unsigned first_byte)
{
    unsigned op = first_byte & 0x3f, s = op & 7;
    if (op >= 0x08 && op <= 0x0f)
        return 32 + (s ? 64 : 0) + ((s & 2) ? 64 : 0) + ((s & 1) ? 16 : 0);
    return hle_rdp_cmd_size(op);
}

/* ---- the registered builds ---------------------------------------------------------------------------------------------------------------------------------------------------- */
/* .pc in the order of F3D_PC_FIELDS, read from each text's handler tables (docs/ucode-f3d.md 10.3.1; brk: the BREAK of overlay 3; load_key: the FNV-1a-64 of the text's first 0xf48 bytes):
 *          head   nop    brk    mtx    movemem vtx   dl     tri1   quad   halfc  half2  half1  persp  clrgeom setgeom enddl oml    omh    texture moveword popmtx culldl tri4 */
/* SM64 */
static const struct f3d_build l_sm64 = { .lay = &f3d_layout_a,
    .pc = { 0x060, 0x0a8, 0x780, 0x3dc, 0x558, 0x568, 0x734, 0x20c, 0, 0x380, 0x384, 0x378, 0x370, 0x358, 0x348, 0x328, 0x2cc, 0x2c4, 0x2a0, 0x288, 0x250, 0x30c, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7070, .culldl_mask = 0xffff, .vptr_mul = 4, .load_key = 0x021a806f5839b9ddull };
/* Wayne Gretzky's 3D Hockey (USA, Rev 1; 2.0D): the derivation's record (EXACT against SM64's): G_CULLDL with 0x7070, G_POPMTX sets the lights-stale flag */
static const struct f3d_build l_wg = { .lay = &f3d_layout_a,
    .pc = { 0x060, 0x0a8, 0x788, 0x3e0, 0x55c, 0x56c, 0x738, 0x20c, 0, 0x384, 0x388, 0x37c, 0x374, 0x35c, 0x34c, 0x32c, 0x2d0, 0x2c8, 0x2a4, 0x28c, 0x250, 0x310, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7070, .culldl_mask = 0x7070, .vptr_mul = 4, .popmtx_stale = 1, .load_key = 0x5060c5de4d4f5dd1ull };
/* Saikyou Habu Shougi: SM64's text with the first G_MOVEWORD */
static const struct f3d_build l_habu = { .lay = &f3d_layout_a,
    .pc = { 0x060, 0x0a8, 0x780, 0x3dc, 0x558, 0x568, 0x734, 0x20c, 0, 0x380, 0x384, 0x378, 0x370, 0x358, 0x348, 0x328, 0x2cc, 0x2c4, 0x2a0, 0x288, 0x250, 0x30c, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7070, .culldl_mask = 0xffff, .vptr_mul = 4, .mw_old = 1, .load_key = 0x29c08694512834e3ull };
/* Pilotwings 64 (and Blast Corps' main text): the overlays at 0x788, G_TRI1 rejects with 0x7030 and G_CULLDL uses it too, its own clip flag word (10.5.1); the near-plane vector is DMEM data */
static const struct f3d_build l_pw = { .lay = &f3d_layout_pw,
    .pc = { 0x060, 0x0a8, 0x7a0, 0x3dc, 0x558, 0x568, 0x754, 0x20c, 0, 0x380, 0x384, 0x378, 0x370, 0x358, 0x348, 0x328, 0x2cc, 0x2c4, 0x2a0, 0x288, 0x250, 0x30c, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7030, .culldl_mask = 0x7030, .vptr_mul = 4, .load_key = 0x092eac93aa4c29c8ull };
/* Blast Corps' level select (2.0D): SM64's code and clip flag word with G_CULLDL mask 0x7070, the overlays at 0x778, and the lists collected in RDRAM (dram) */
static const struct f3d_build l_bc = { .lay = &f3d_layout_a,
    .pc = { 0x060, 0x0a8, 0x7a0, 0x3e8, 0x564, 0x574, 0x740, 0x218, 0, 0x38c, 0x390, 0x384, 0x37c, 0x364, 0x354, 0x334, 0x2d8, 0x2d0, 0x2ac, 0x294, 0x25c, 0x318, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7070, .culldl_mask = 0x7070, .vptr_mul = 4, .dram = 1, .load_key = 0xc55f47174882d21aull };
/* Wave Race 64: the buffers 0x280 further up, the loop's gp the end address of the buffer, its own vertex and triangle encodings (the index scaled by 5), no front-face culling and no flat
 * shading, the shade block when any of the three low geometry bits is set (10.5.2), G_POPMTX sets the stale flag, op 0xb5 the quad; the overlays at 0x7c8 */
static const struct f3d_build l_wr = { .lay = &f3d_layout_wr,
    .pc = { 0x064, 0x09c, 0x7e0, 0x43c, 0x5b8, 0x5c8, 0x788, 0x278, 0x1fc, 0x3e0, 0x3e4, 0x3d8, 0x3d0, 0x3b8, 0x3a8, 0x388, 0x32c, 0x324, 0x300, 0x2e8, 0x2b0, 0x36c, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7070, .culldl_mask = 0x7070, .vptr_mul = 8, .vtx_wr = 1, .gp_end = 1, .tri_wr = 1, .popmtx_stale = 1, .load_key = 0x923f0d2666ac9355ull };
/* Shadows of the Empire (Europe, Japan; 2.0D): Wave Race's text with the reject and G_CULLDL masks 0x7030 (the derivation's record, EXACT) */
static const struct f3d_build l_soe = { .lay = &f3d_layout_wr,
    .pc = { 0x064, 0x09c, 0x7e0, 0x43c, 0x5b8, 0x5c8, 0x788, 0x278, 0x1fc, 0x3e0, 0x3e4, 0x3d8, 0x3d0, 0x3b8, 0x3a8, 0x388, 0x32c, 0x324, 0x300, 0x2e8, 0x2b0, 0x36c, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7030, .culldl_mask = 0x7030, .vptr_mul = 8, .vtx_wr = 1, .gp_end = 1, .tri_wr = 1, .popmtx_stale = 1, .load_key = 0x3c09e51ffc4d3ad5ull };
/* Cruis'n USA (Europe; 2.0D): SM64's text with G_CULLDL mask 0x7070 (the derivation's record, EXACT) */
static const struct f3d_build l_cu = { .lay = &f3d_layout_a,
    .pc = { 0x060, 0x0a8, 0x780, 0x3dc, 0x558, 0x568, 0x734, 0x20c, 0, 0x380, 0x384, 0x378, 0x370, 0x358, 0x348, 0x328, 0x2cc, 0x2c4, 0x2a0, 0x288, 0x250, 0x30c, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7070, .culldl_mask = 0x7070, .vptr_mul = 4, .load_key = 0x86e341bb1c10638aull };
/* Mischief Makers (2.0H): Tetrisphere's code with the XBUS transport (the RDP reads the ring in DMEM; docs/ucode-f3d.md 10.6 4.4); the RDPHALF ops are one opcode higher (0xb2 .. 0xb4, 0xb1 is a no-op)
 * and there is no G_PERSPNORMALIZE (the perspective norm is G_MOVEWORD index 0x0e) */
static const struct f3d_build l_mm = { .lay = &f3d_layout_h,
    .pc = { 0x060, 0x0a8, 0x780, 0x3dc, 0x558, 0x568, 0x734, 0x208, 0, 0x378, 0x37c, 0x370, 0, 0x358, 0x348, 0x328, 0x2cc, 0x2c4, 0x2a0, 0x288, 0x24c, 0x30c, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7070, .culldl_mask = 0x7070, .vptr_mul = 4, .popmtx_stale = 1, .xbus = 1, .load_key = 0x5740f13da0cf9c89ull };
/* Killer Instinct Gold (2.0D; Mortal Kombat Trilogy, J.League Live 64, Yuke Yuke!! Trouble Makers): SM64's layout and commands with the XBUS transport of Mischief Makers, G_CULLDL mask
 * 0x7070, the overlays at 0x770 */
static const struct f3d_build l_ki = { .lay = &f3d_layout_a,
    .pc = { 0x060, 0x0a8, 0x788, 0x3e0, 0x55c, 0x56c, 0x738, 0x208, 0, 0x37c, 0x380, 0x374, 0x36c, 0x354, 0x344, 0x324, 0x2c8, 0x2c0, 0x29c, 0x284, 0x24c, 0x308, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7070, .culldl_mask = 0x7070, .vptr_mul = 4, .xbus = 1, .load_key = 0x0d67ff3816d590a8ull };
/* Dark Rift (2.0D; Space Dynamites): Pilotwings' clip flag word and masks with the XBUS transport, the overlays at 0x790 */
static const struct f3d_build l_dr = { .lay = &f3d_layout_pw,
    .pc = { 0x060, 0x0a8, 0x7a8, 0x3e0, 0x55c, 0x56c, 0x758, 0x208, 0, 0x37c, 0x380, 0x374, 0x36c, 0x354, 0x344, 0x324, 0x2c8, 0x2c0, 0x29c, 0x284, 0x24c, 0x308, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7030, .culldl_mask = 0x7030, .vptr_mul = 4, .xbus = 1, .load_key = 0x750208e5f67d6f32ull };
/* Tetrisphere (2.0H 02-12-97): the SM64 code with the G_DL depth at 0x15a, G_POPMTX setting the stale flag, the 2.0H RDPHALF ops, G_CULLDL mask 0x7070 (10.1, 10.3) */
static const struct f3d_build l_tt = { .lay = &f3d_layout_h,
    .pc = { 0x060, 0x0a8, 0x780, 0x3d8, 0x554, 0x564, 0x730, 0x20c, 0, 0x37c, 0x380, 0x374, 0, 0x35c, 0x34c, 0x32c, 0x2d0, 0x2c8, 0x2a4, 0x28c, 0x250, 0x310, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7070, .culldl_mask = 0x7070, .vptr_mul = 4, .popmtx_stale = 1, .load_key = 0x0edc2cbf3ad81e8bull };

/* GoldenEye 007 (2.0G 09-30-96): Pilotwings' clip flag word and masks, the overlays at 0x790, the 2.0H RDPHALF numbering and G_DL depth byte, no G_PERSPNORMALIZE (G_MOVEWORD 0x0e) and no G_POPMTX
 * (its cell leads to G_MOVEWORD's handler), G_TRI4 at 0xb1 (docs/ucode-f3d.md 15) */
static const struct f3d_build l_ge = { .lay = &f3d_layout_ge,
    .pc = { 0x060, 0x0a8, 0x7a8, 0x3e0, 0x55c, 0x56c, 0x758, 0x250, 0, 0x384, 0x388, 0x37c, 0, 0x364, 0x354, 0x334, 0x2d8, 0x2d0, 0x2ac, 0x294, 0, 0x318, 0x20c },
    .clip_mask = 0x4343, .reject_mask = 0x7030, .culldl_mask = 0x7030, .vptr_mul = 4, .load_key = 0x1e3311bf53a4ae12ull };

/* AeroFighters Assault (2.0G 09-30-96; Sonic Wings Assault): Tetrisphere's commands (no G_PERSPNORMALIZE, the 2.0H RDPHALF ops and G_DL depth byte, G_POPMTX sets the stale flag) with
 * Pilotwings' clip flag word and masks; no G_TRI4 */
static const struct f3d_build l_af = { .lay = &f3d_layout_hpw,
    .pc = { 0x060, 0x0a8, 0x7a0, 0x3d8, 0x554, 0x564, 0x750, 0x20c, 0, 0x37c, 0x380, 0x374, 0, 0x35c, 0x34c, 0x32c, 0x2d0, 0x2c8, 0x2a4, 0x28c, 0x250, 0x310, 0 },
    .clip_mask = 0x4343, .reject_mask = 0x7030, .culldl_mask = 0x7030, .vptr_mul = 4, .popmtx_stale = 1, .load_key = 0x2c267526269b8e62ull };

/* Perfect Dark: GoldenEye's text with 12-byte vertices whose colour is a word of a palette at 0x5e0 (op 7 loads it), no flat shading, no G_CULLDL (its cell leads to the no-op), and the layout
 * packed (f3d_layout_pd; docs/ucode-f3d.md 16) */
static const struct f3d_build l_pd = { .lay = &f3d_layout_pd,
    .pc = { 0x060, 0x0a8, 0x7b8, 0x3b4, 0x530, 0x540, 0x750, 0x24c, 0, 0x358, 0x35c, 0x350, 0, 0x338, 0x328, 0x308, 0x2c8, 0x2c0, 0x29c, 0x284, 0, 0, 0x20c },
    .clip_mask = 0x4343, .reject_mask = 0x7030, .culldl_mask = 0x7030, .vptr_mul = 4, .vtx12 = 1, .no_flat = 1, .pal = 0x5e0, .pal_pc = 0x784, .load_key = 0xdfe1a189dd6954e5ull };

/* Sprite2D (2.0H 02-12-97; docs/ucode-sprite2d.md): the 2.0H layout, the F3D loop without the geometry (MTX, MOVEMEM, VTX, TRI1, POPMTX, CULLDL lead to the no-op), G_SPRITE2D_DRAW 0xbd and
 * _SCALEFLIP 0xbe, the task's end in the text. Two transports of the same code: XBUS (the RDP reads a ring in DMEM; Glover, Flying Dragon, Hiryuu no Ken Twin, Midway's Greatest Arcade Hits,
 * Nushi Zuri 64, WCW Nitro) and the FIFO in RDRAM (one DMA per block; Wipeout 64, Ide Yosuke no Mahjong Juku, Utchan Nanchan, Heiwa Pachinko World 64, Super Robot Spirits), 0x28 .. 0x48 further on */
static const struct f3d_build l_spr_x = { .lay = &f3d_layout_h,
    .pc = { 0x10c, 0x154, 0x184, 0, 0, 0, 0xee8, 0, 0, 0xe84, 0xe88, 0xe7c, 0, 0xe64, 0xe54, 0xe34, 0xdf4, 0xdec, 0xdc8, 0xdb0, 0, 0, 0 },
    .vptr_mul = 4, .xbus = 1, .spr = 1, .spr_draw = 0x340, .spr_flip = 0x318 };
static const struct f3d_build l_spr_f = { .lay = &f3d_layout_h,
    .pc = { 0x150, 0x198, 0x1c8, 0, 0, 0, 0xf10, 0, 0, 0xeb4, 0xeb8, 0xeac, 0, 0xe94, 0xe84, 0xe64, 0xe24, 0xe1c, 0xdf8, 0xde0, 0, 0, 0 },
    .vptr_mul = 4, .spr = 1, .spr_draw = 0x388, .spr_flip = 0x360 };

/* DMEM dead at the end of a task: scratch and leftovers (docs/ucode-f3d.md 11); the justification of each range is the poison proof (ARMLET_DMEM_POISON, docs/testing.md), the
 * references are to docs/ucode-f3d.md. The fourth byte of each transformed light direction (and of its copy) is a leftover of the vector registers the relight reads (7.2), never read:
 * slot k of the lookat and light vectors at 0x1b0 + 0x20 k, k = 0 .. 9 */
#define F3D_DEAD_LIGHT(k) { 0x1c3 + 0x20 * (k), 0x1c4 + 0x20 * (k) }, { 0x1c7 + 0x20 * (k), 0x1c8 + 0x20 * (k) }
#define F3D_DEAD_LIGHTS F3D_DEAD_LIGHT(0), F3D_DEAD_LIGHT(1), F3D_DEAD_LIGHT(2), F3D_DEAD_LIGHT(3), F3D_DEAD_LIGHT(4), F3D_DEAD_LIGHT(5), F3D_DEAD_LIGHT(6), F3D_DEAD_LIGHT(7), F3D_DEAD_LIGHT(8), F3D_DEAD_LIGHT(9)

#define F3D_DEAD_A \
    { 0x0b4, 0x0b6 },       /* the clipper's fan pivot (9) */ \
    { 0x6a0, 0x8e0 },       /* the command buffer and the geometry DMA buffer: dead in the default mode only (the native code reads RDRAM directly and does not stage them; ARMLET_HLE_EXACT=1 fills them like the microcode) */ \
    { 0x158, 0x15a },       /* the clipper's stale return address */ \
    { 0x8e0, 0x930 },       /* the triangle scratch */ \
    { 0x940, 0x968 },       /* the clipper's polygon buffers */ \
    { 0x9e0, 0xfc0 },       /* the RDP output buffer beyond the last command, the clipper's vertex slots, the matrix product scratch */ \
    F3D_DEAD_LIGHTS

static const struct hle_dead_range l_dead_sm64[] = {
    { 0x106, 0x108 },       /* the return address G_VTX and the clipper keep */
    F3D_DEAD_A
};
static const struct hle_dead_range l_dead_pd[] = {      /* F3D_DEAD_A 0x40 higher, the light slots that exist */
    { 0x106, 0x108 },
    { 0x0b4, 0x0b6 },
    { 0x6e0, 0x920 },       /* the command buffer and the geometry DMA buffer (default mode) */
    { 0x158, 0x15a },       /* (the class-0 dispatcher also stores its return address here) */
    { 0x920, 0x970 },
    { 0x980, 0x9a8 },
    { 0xa20, 0xfc0 },
    F3D_DEAD_LIGHT(0), F3D_DEAD_LIGHT(1), F3D_DEAD_LIGHT(2)
};
static const struct hle_dead_range l_dead_wr[] = {      /* the layout of Wave Race: everything from its command buffer up is scratch or the RDP output buffer (10.3.2) */
    { 0x106, 0x108 },
    { 0x0b4, 0x0b6 },
    { 0x158, 0x15a },
    { 0x920, 0xfc0 },       /* the command and geometry buffers, the triangle scratch, the clipper's polygon buffers and vertex area, the RDP output buffer */
    F3D_DEAD_LIGHTS
};
static const struct hle_dead_range l_dead_tt[] = {
    { 0x104, 0x106 },       /* the same slot, 2 bytes lower in the 2.0H builds of family A */
    F3D_DEAD_A
};

/* The OSTask output buffer bounds the RDP ring in RDRAM (the video plugin takes the lists; nothing reads the ring afterwards): a mask of the compare and the target of ARMLET_DMEM_POISON=ring */
#define F3D_UCODE_R(var, ident, nm, bld, dr, ring, ...) \
    HLE_UCODE(var) = { .id = ident, .name = nm, .fam = &f3d_fam, .fam_data = &bld, .ring_off = ring, .dead = dr, .n_dead = sizeof(dr) / sizeof(dr[0]), __VA_ARGS__ }
#define F3D_UCODE(var, ident, nm, bld, dr) F3D_UCODE_R(var, ident, nm, bld, dr, 0xfe8)

F3D_UCODE(l_f3d_sm64, 0x94c7cfdd2c872523ull, "Fast3D 2.0D (Super Mario 64)", l_sm64, l_dead_sm64);
F3D_UCODE(l_f3d_wg, 0x122f152de0e67156ull, "Fast3D 2.0D (Wayne Gretzky's 3D Hockey, USA Rev 1)", l_wg, l_dead_sm64);
F3D_UCODE(l_f3d_habu, 0xd3e0267a057e3db0ull, "Fast3D (Saikyou Habu Shougi)", l_habu, l_dead_sm64);
F3D_UCODE(l_f3d_pw, 0x3e9b9c3a6ebde1e0ull, "Fast3D 2.0D (Pilotwings 64)", l_pw, l_dead_sm64);
/* the lists stay in RDRAM for the CPU to hand over: compared as RDRAM the task wrote, no ring */
F3D_UCODE_R(l_f3d_bc, 0x2f411927a2df64a8ull, "Fast3D 2.0D (Blast Corps' level select; lists kept in RDRAM)", l_bc, l_dead_sm64, 0);
F3D_UCODE_R(l_f3d_wr, 0xfb483893c5b0ad3dull, "Fast3D 2.0D (Wave Race 64)", l_wr, l_dead_wr, 0xfe8, .rdp_cmd_size = f3d_wr_cmd_size);
F3D_UCODE_R(l_f3d_soe, 0xd25fb2fcc0f08fbdull, "Fast3D 2.0D (Shadows of the Empire, Europe / Japan)", l_soe, l_dead_wr, 0xfe8, .rdp_cmd_size = f3d_wr_cmd_size);
F3D_UCODE(l_f3d_cu, 0x4ac10a4f7dcc7144ull, "Fast3D 2.0D (Cruis'n USA, Europe)", l_cu, l_dead_sm64);
/* the lists go through a ring in DMEM (no ring in RDRAM) */
F3D_UCODE_R(l_f3d_mm, 0x4212d63f6e483348ull, "Fast3D 2.0H (Mischief Makers, War Gods; XBUS)", l_mm, l_dead_tt, 0, .flags = HLE_F_XBUS_OK);
F3D_UCODE_R(l_f3d_ki, 0xbf9b120728efbf0aull, "Fast3D 2.0D (Killer Instinct Gold, Mortal Kombat Trilogy; XBUS)", l_ki, l_dead_sm64, 0, .flags = HLE_F_XBUS_OK);
F3D_UCODE_R(l_f3d_dr, 0x143b023a1d1ac0c0ull, "Fast3D 2.0D (Dark Rift, Space Dynamites; XBUS)", l_dr, l_dead_sm64, 0, .flags = HLE_F_XBUS_OK);
F3D_UCODE(l_f3d_tt, 0x0b574ecb06d75978ull, "Fast3D 2.0H (Tetrisphere)", l_tt, l_dead_tt);
F3D_UCODE(l_f3d_af, 0x3fdfc55db23defcfull, "Fast3D 2.0G (AeroFighters Assault)", l_af, l_dead_tt);
F3D_UCODE(l_f3d_pd, 0xeb2cc8ed91b299e1ull, "Fast3D 2.0G-based (Perfect Dark)", l_pd, l_dead_pd);

/* Sprite2D: the class-0 operands, the command buffer and the uSprite are DMAed as the microcode does; dead are the output buffer / ring behind the last command and the draw's scratch (0xde0 ..).
 * One build per transport; the ids differ in what the games link behind the code (text 0xe98 / 0xec4 on) and, in five of them, in the order of two words of the loop head (s6 is set for every command) */
static const struct hle_dead_range l_dead_spr[] = {
    { 0x9e0, 0xfc0 },
};
/* SpaceStation Silicon Valley: its F3DEX 1.23 loads the FIFO build in the middle of a task (G_LOAD_UCODE, f3dex.c) and the task ends in it. The id is the load key, which no task text has.
 * Dead besides the Sprite2D range: what the lean F3DEX 1.x path does not keep above the data image (its window, operand and output buffers and scratch, 0x9a0 ..) */
static const struct f3d_build l_spr_fl = { .lay = &f3d_layout_h,
    .pc = { 0x150, 0x198, 0x1c8, 0, 0, 0, 0xf10, 0, 0, 0xeb4, 0xeb8, 0xeac, 0, 0xe94, 0xe84, 0xe64, 0xe24, 0xe1c, 0xdf8, 0xde0, 0, 0, 0 },
    .vptr_mul = 4, .spr = 1, .spr_draw = 0x388, .spr_flip = 0x360, .load_key = 0x5c420d8538019b3eull };
static const struct hle_dead_range l_dead_spr_l[] = {
    { 0x9a0, 0xfc0 },
};
F3D_UCODE(l_spr_ss, 0x5c420d8538019b3eull, "Sprite2D 2.0H (loaded by SpaceStation Silicon Valley's F3DEX 1.23)", l_spr_fl, l_dead_spr_l);
#define SPR_X(var, ident, nm) F3D_UCODE_R(var, ident, "Sprite2D 2.0H XBUS (" nm ")", l_spr_x, l_dead_spr, 0, .flags = HLE_F_XBUS_OK)
#define SPR_F(var, ident, nm) F3D_UCODE(var, ident, "Sprite2D 2.0H (" nm ")", l_spr_f, l_dead_spr)
SPR_X(l_spr_gl, 0x9d0d289ffc583535ull, "Glover");
SPR_X(l_spr_fd, 0x956a4baed781f67dull, "Flying Dragon");
SPR_X(l_spr_hk, 0x8ad3e0e14660edabull, "Hiryuu no Ken Twin");
SPR_X(l_spr_mg, 0x3a51cfe97cf42447ull, "Midway's Greatest Arcade Hits");
SPR_X(l_spr_nz, 0x9974d2a80e6c6caaull, "Nushi Zuri 64");
SPR_X(l_spr_wn, 0x1d0dcce55a3b8813ull, "WCW Nitro");
SPR_X(l_spr_wn2, 0xb4da110fcc48b964ull, "WCW Nitro");
/* (Heiwa Pachinko World 64 and Super Robot Spirits: a new id per task, the live text and data image of Wipeout 64 USA's: docs/design.md "Texts alike") */
F3D_UCODE_R(l_spr_wo, 0x968dec0ebeb0d8c7ull, "Sprite2D 2.0H (Wipeout 64 USA)", l_spr_f, l_dead_spr, 0xfe8, .live_sig = 0x70bb76f1ee8cd63bull, .live_did = 0x31edf703a315edeaull);
SPR_F(l_spr_woe, 0xb9d4574b504183f1ull, "Wipeout 64 EU");
SPR_F(l_spr_iy, 0x44543debdf028127ull, "Ide Yosuke no Mahjong Juku");
SPR_F(l_spr_un, 0x1b4218b6bac6c9b8ull, "Utchan Nanchan");
F3D_UCODE(l_f3d_ge, 0x538f79d8ff151c3eull, "Fast3D 2.0G (GoldenEye 007)", l_ge, l_dead_sm64);

#endif
