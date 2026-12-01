/*
 * arMLEt - rdp_defer.h: exact coalescing of the ProcessRdpList calls of a graphics ucode (docs/design.md)
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef ARMLET_RDP_DEFER_H
#define ARMLET_RDP_DEFER_H

#include "armlet.h"

/* Installs the deferring callback in ctx->prsp (the RSP_INFO copy parallel-rsp gets); call after the profiler's wrapping, before
 * parallelRSPInitiateRSP. Does nothing when the option resolved to off. */
void armlet_rdp_defer_init(struct armlet_ctx *c);
/* Before a task is forwarded to parallel-rsp: lists are deferred only in the tasks of a known graphics ucode family. */
void armlet_rdp_defer_task_begin(const struct armlet_ctx *c);
/* After it: nothing may be pending (the fork's hook ran the rest before the interrupts were checked); runs it if something is. */
void armlet_rdp_defer_task_end(void);
void armlet_rdp_defer_reset(void);
/* The video plugin already has the first `bytes` of the RDP lists of the task that starts next (a native run handed them over and then declined, hle_core.c): the JIT's
 * run of that task leaves them out, in whole commands. */
void armlet_rdp_defer_skip(const struct armlet_ctx *c, uint32_t bytes);
/* the length of an RDP command in bytes, from its first word */
static inline unsigned armlet_rdp_cmd_bytes(uint32_t w0)
{
    unsigned op = (w0 >> 24) & 0x3f;
    if (op >= 0x08 && op <= 0x0f)
        return 32 + (op & 4 ? 64 : 0) + (op & 2 ? 64 : 0) + (op & 1 ? 16 : 0);
    return op == 0x24 || op == 0x25 ? 16 : 8;
}

#endif
