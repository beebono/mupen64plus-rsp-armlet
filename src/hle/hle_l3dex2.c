/*
 * arMLEt - hle_l3dex2.c: L3DEX 2.x, the line microcode of the F3DEX2 series, as builds of the F3DEX2 front-end (hle_f3dex2.c; docs/ucode-f3dex2-dialects.md section 11)
 *
 * The texts have F3DEX2's command loop, state commands and G_VTX (without the lighting branch) on another DMEM layout, and line code where F3DEX2 has its triangle setup and clipper. The front-end runs
 * the shared part; G_TRI1, G_TRI2 / G_QUAD and G_LINE3D run on the microcode's own handler (f3dex2_build.l3, f3_cmd_interp).
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdint.h>

#include "hle_f3dex2_int.h"

#ifdef ARMLET_NATIVE

/* 32 vertex slots from 0x3e8, the display list buffer behind them, the line clipper's vertices at 0x990, output buffers of 488 bytes at 0xa80 and 0xd20. No clipping or lighting overlay: the two
 * descriptors are those of the overlays 0 and 1, which the front-end never loads. */
static const struct f2_layout l_lay_l3 = {
    .mv = 0x00, .p = 0x40, .mvp = 0x80, .persp_norm = 0xdc, .viewport_scale = 0xe0, .viewport_trans = 0xe8, .clip_ratio = 0x186, .const31 = 0x1b0, .const30 = 0x1c0,
    .fog_mul = 0x1e0, .fog_ofs = 0x1e2, .texture = 0x1e4, .tex_scale_s = 0x1e8, .tex_scale_t = 0x1ea, .geom = 0x1ec, .mvp_valid = 0x1d9, .lights_valid = 0x1dc, .lights_size = 0x1dd,
    .light_raw = 0x1f8, .light_base = 0x200, .tg = 0x1d0, .light_scale = 0x1c6, .light_scale_zex = 0x1ce, .vtab = 0x380, .clipmask = 0x3c4, .culltab = 0x3c2, .in = 0x8e8, .in_end = 0x990,
    .jump_table = 0x36e, .mw_max = 14, .geom_def = F2_GEOM_DEF, .movemem_tab = 0x2f0, .moveword_adj = 10238, .desc_light = 0x2e0, .desc_clip = 0x2e8, .clip_planes = 0x180, .clip_masks = 0x3c8,
    .out_bytes = 488, .out_toggle = 0x360 };

#define L3_FRONT_205 .head = 0x18c, .copy = 0x210, .sync = 0x214, .segcopy = 0x220, .ef = 0x240, .ed = 0x24c, .vtx = 0x308, .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8
static const struct f3dex2_build l_b_l3_204 = { L3_FRONT_205, .tri1 = 0x5a8, .tri2 = 0x594, .line3d = 0x5f8, .modvtx = 0xb48, .culldl = 0xb08, .branchz = 0xb30,
    .gen204 = 1, .reject_mask = 0x7070, .l3 = 1, .lay = &l_lay_l3, .load_key = 0x9804312a6a3af9a5ull };
static const struct f3dex2_build l_b_l3_205 = { L3_FRONT_205, .tri1 = 0x5c0, .tri2 = 0x5ac, .line3d = 0x610, .modvtx = 0xb64, .culldl = 0xb24, .branchz = 0xb4c,
    .reject_mask = 0x7070, .l3 = 1, .lay = &l_lay_l3, .load_key = 0x47cd6567485f69b9ull };
static const struct f3dex2_build l_b_l3_207 = { L3_FRONT_205, .tri1 = 0x5c0, .tri2 = 0x5ac, .line3d = 0x610, .modvtx = 0xb64, .culldl = 0xb24, .branchz = 0xb4c,
    .reject_mask = 0x7070, .l3 = 1, .lay = &l_lay_l3, .load_key = 0x02f2590193df69b9ull };
static const struct f3dex2_build l_b_l3_208 = {
    .head = 0x194, .copy = 0x218, .sync = 0x21c, .segcopy = 0x228, .ef = 0x248, .ed = 0x254, .vtx = 0x310, .mtx = 0x0f0, .geom = 0x1d8, .enddl = 0x1ec, .half2 = 0x200,
    .tri1 = 0x5c8, .tri2 = 0x5b4, .line3d = 0x618, .modvtx = 0xb6c, .culldl = 0xb2c, .branchz = 0xb54, .reject_mask = 0x7070, .l3 = 1, .lay = &l_lay_l3, .load_key = 0xd321d92949f193aeull };

/* dead at the end of a task: the display list buffer, the line clipper's vertices and the output buffers; the word the initialisation stores at 0xfc8 */
static const struct hle_dead_range l_dead_l3[] = { { 0x8e8, 0xfb8 }, { 0xfc8, 0xfcc } };
#define L3_DEAD .ring_off = 0xfe8, .dead = l_dead_l3, .n_dead = sizeof(l_dead_l3) / sizeof(l_dead_l3[0])

/* (the 2.04 and 2.07 texts only come by G_LOAD_UCODE: the id is the load key) */
HLE_UCODE(l_l3_9804) = { .id = 0x9804312a6a3af9a5ull, .name = "L3DEX fifo 2.04 (NASCAR 2000, loaded by G_LOAD_UCODE)", .fam = &f3dex2_fam, .fam_data = &l_b_l3_204, L3_DEAD };
HLE_UCODE(l_l3_b3df) = { .id = 0xb3dfb88d4bd1c481ull, .name = "L3DEX fifo 2.05 (Pikachuu Genki de Chuu)", .fam = &f3dex2_fam, .fam_data = &l_b_l3_205, L3_DEAD };
HLE_UCODE(l_l3_02f2) = { .id = 0x02f2590193df69b9ull, .name = "L3DEX fifo 2.07 (NASCAR 99, Polaris SnoCross, loaded by G_LOAD_UCODE)", .fam = &f3dex2_fam, .fam_data = &l_b_l3_207, L3_DEAD };
HLE_UCODE(l_l3_cd32) = { .id = 0xcd32d8e5555c1bfcull, .name = "L3DEX fifo 2.08 (Hey You, Pikachu!, WinBack; loaded by the F3DEX 2.08 games)", .fam = &f3dex2_fam, .fam_data = &l_b_l3_208, L3_DEAD };

#endif
