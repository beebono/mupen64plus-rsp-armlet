/*
 * arMLEt - hle_fac5.h: what Factor 5's two microcodes have in common (Rogue Squadron's: hle_rogue.c; Indiana Jones' and Battle for Naboo's: hle_indy.c; docs/ucode-indy.md)
 *
 * Both run the same command loop: the display list is a chain of chunks (a link word, a second word, 32 commands) read into a buffer in DMEM, s1 the next command; the RDP
 * commands are collected in an output buffer (s0) and flushed to the FIFO in RDRAM, whose bounds and write pointer are three words of a pointer block (s2); a list call pushes
 * the chunk and the command pointer on a stack in DMEM. The addresses differ and are a layout record here. The lean mode reads the list from RDRAM and does not keep the buffer.
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef ARMLET_HLE_FAC5_H
#define ARMLET_HLE_FAC5_H

#include <stdint.h>

#include "hle.h"

struct fac5_layout {
    uint16_t head;                      /* the command loop's first instruction (the status poll) */
    uint16_t cmd_lo, cmd_hi;            /* the command buffer: the chunk's first word, and where s1 stands when the chunk is used up */
    uint16_t chunk_len;                 /* the DMA length register of a chunk load */
    uint16_t out_lo;                    /* the output buffer */
    uint16_t next_chunk, this_chunk;    /* DMEM: the link of the chunk after the buffer's, the address of the buffer's */
    uint16_t stack, depth;              /* the list stack (8 bytes a level: chunk, command pointer) and its depth byte */
};

struct fac5 {
    struct hle_task *t;
    struct hle_cpu *c;
    const struct fac5_layout *L;
    uint32_t pb;                        /* the pointer block (register s2): FIFO start, end, write pointer */
    int lean;
    int flush_dma;                      /* the flush is the microcode's DMA in the lean mode too (the DMA registers end as its last one leaves them) */
    uint32_t last_list;                 /* lean: the chunk whose load was the microcode's last DMA (no flush since), or 1: fac5_settle makes that DMA at the end of the task */
    uint32_t buf_chunk;                 /* the chunk the DMEM buffer was last filled with for the interpreter (fac5_stage; 1: none) */
};

enum { FAC5_S0 = 16, FAC5_S1 = 17, FAC5_S2 = 18, FAC5_ENDED = 1000, FAC5_EXIT = 1001 };

/* the word at byte `off` of the command buffer */
static inline uint32_t fac5_chunk_word(const struct fac5 *g, unsigned off)
{
    if (!g->lean)
        return hle_dm32(g->t, g->L->cmd_lo + off);
    return hle_rd32(g->t, hle_dm32(g->t, g->L->this_chunk) + off);
}

/* The flush: the bytes between the buffer's start and s0 go to the FIFO at the write pointer; a block that does not fit before the end starts over at the FIFO's start, for which the
 * microcode waits for the RDP (nothing waits with the video plugin synchronous: a state in which it would wait for ever declines). */
static inline int fac5_flush(struct fac5 *g)
{
    struct hle_task *t = g->t;
    uint32_t s0 = g->c->r[FAC5_S0], cur = hle_dm32(t, g->pb + 8), n = s0 - g->L->out_lo, end = hle_dm32(t, g->pb + 4), cr;
    if (!n)
        return HLE_OK;
    if ((int32_t)(end - (cur + n)) < 0) {
        if (*t->cr[11] & 0x400)
            return hle_decline(t, "FIFO: DPC start valid while wrapping");
        cur = hle_dm32(t, g->pb);
        if (*t->cr[10] == cur)
            return hle_decline(t, "FIFO: the RDP stands at the start while wrapping");
        hle_mtc0(t, 8, cur);
    }
    cr = *t->cr[10];
    if ((int32_t)(cur - cr) < 0 && (int32_t)(cur + n - cr) >= 0)
        return hle_decline(t, "FIFO: the RDP is in the way");
    if (g->lean && !g->flush_dma && !(cur & 7) && !(n & 7))
        hle_rdram_write(t, cur, &t->dmem[g->L->out_lo >> 2], n);
    else
        hle_dma_write(t, g->L->out_lo, cur, n - 1);
    g->last_list = 1;
    hle_st32(t, g->pb + 8, cur + n);
    hle_mtc0(t, 9, cur + n);
    g->c->r[FAC5_S0] = g->L->out_lo;
    return HLE_OK;
}

/* the chunk at RDRAM address `addr` becomes the buffer's: s1 at its first command, the link of the chunk after it kept */
static inline int fac5_set_list(struct fac5 *g, uint32_t addr)
{
    struct hle_task *t = g->t;
    if (g->lean && (addr & 7))
        return hle_decline(t, "a display list chunk that is not 8-byte aligned");
    hle_st32(t, g->L->this_chunk, addr);
    g->c->r[FAC5_S1] = g->L->cmd_lo + 8u;
    if (!g->lean)
        hle_dma_read(t, g->L->cmd_lo, addr, g->L->chunk_len);
    else
        g->last_list = addr;
    hle_st32(t, g->L->next_chunk, fac5_chunk_word(g, 0));
    return HLE_OK;
}

/* a list call: the chunk and the command pointer (past the command) are pushed, the list goes on at `target` */
static inline int fac5_call(struct fac5 *g, uint32_t target, unsigned max_depth)
{
    struct hle_task *t = g->t;
    unsigned depth = hle_dm8(t, g->L->depth);
    if (depth > max_depth)
        return hle_decline(t, "the display list stack is deeper than DMEM allows");
    hle_st32(t, g->L->stack + depth, hle_dm32(t, g->L->this_chunk));
    hle_st32(t, g->L->stack + depth + 4, g->c->r[FAC5_S1]);
    hle_st8(t, g->L->depth, (uint8_t)(depth + 8));
    return fac5_set_list(g, target);
}

/* The end of a lean task: when the microcode's last DMA was a chunk load, it is made now, so that the DMA registers end as its own run leaves them */
static inline void fac5_settle(struct fac5 *g)
{
    if (g->lean && g->last_list != 1) {
        hle_dma_read(g->t, g->L->cmd_lo, g->last_list, g->L->chunk_len);
        g->buf_chunk = g->last_list;
        g->last_list = 1;
    }
}

/* The command at s1 on the microcode's own code, to the next command fetch (`skip`: the bytes of the loop head the caller has done itself: the status poll). The lean mode does not keep the command buffer in DMEM: the chunk is copied in first (once per chunk).
 * Returns HLE_OK at the next fetch, FAC5_ENDED when the task ended there (the code's break), or a decline. */
static inline int fac5_interp(struct fac5 *g, unsigned skip)
{
    struct hle_task *t = g->t;
    struct hle_cpu *c = g->c;
    int rc;
    if (g->lean) {
        uint32_t a = hle_dm32(t, g->L->this_chunk);
        if (a != g->buf_chunk) {
            unsigned i, n = (g->L->chunk_len | 7u) + 1;
            for (i = 0; i < n; i += 4)
                hle_st32(t, g->L->cmd_lo + i, hle_rd32(t, a + i));
            g->buf_chunk = a;
        }
    }
    c->pc = g->L->head + skip;
    c->stop_pc = g->L->head;
    c->steps = 0;
    g->last_list = 1;                                   /* (whatever DMA the code makes is the last one; a chunk load before it no longer is) */
    rc = hle_rsp_run(t, c);
    if (g->lean && hle_dm32(t, g->L->this_chunk) != g->buf_chunk)
        g->buf_chunk = hle_dm32(t, g->L->this_chunk);       /* (the code loaded another chunk itself: the buffer is that one's) */
    return rc == HLE_STOP ? HLE_OK : rc == HLE_OK ? FAC5_ENDED : rc;
}

#endif
