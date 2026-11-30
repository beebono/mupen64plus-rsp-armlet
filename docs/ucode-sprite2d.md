# Sprite2D 2.0H microcode semantics (as the native front-end reproduces it)

The sprite microcode of the 2.0H SDK (banner `RSP SW Version: 2.0H, 02-12-97` in the data, like the F3D 2.0H builds). It is the Fast3D 2.0H skeleton without the geometry: the
same loop, class tables, display-list stack, segment table and state commands, with `G_MTX`, `G_MOVEMEM`, `G_VTX`, `G_TRI1`, `G_POPMTX` and `G_CULLDL` leading to the no-op, and two new
class-2 commands, `G_SPRITE2D_SCALEFLIP` (0xbe) and `G_SPRITE2D_DRAW` (0xbd). The derivation's f3d family aligns only ~230 of its 1024 words, which is why the coverage sweep took it for a
custom engine. It runs on the F3D front-end (`f3d.c`) as two builds; addresses are DMEM byte addresses, pcs are IMEM addresses of the XBUS build (the FIFO build's are 0x28 .. 0x48 higher).

| build | transport | texts (ids) | games |
|---|---|---|---|
| `l_spr_x` | XBUS: the RDP reads a ring in DMEM (0x9e0 .. 0xde0), as in Mischief Makers | `9d0d` `956a` `8ad3` `3a51` `9974` `1d0d` `b4da` | Glover, Flying Dragon, Hiryuu no Ken Twin, Midway's Greatest Arcade Hits Vol. 1, Nushi Zuri 64, WCW Nitro |
| `l_spr_f` | FIFO in RDRAM: each block is assembled at 0x9e0 and DMAed to the OSTask output buffer, one DMA and one DPC_END per block | `968d` `b9d4` `4454` `1b42`; Heiwa Pachinko World 64 and Super Robot Spirits by the live signature of `968d` | Wipeout 64, Ide Yosuke no Mahjong Juku, Utchan Nanchan no Hono no Challenger |

Within a build the texts have the same code and data segment. The ids differ in what the games link behind the code (text 0xe98 / 0xec4 on: other ucodes, R4300 code, Heiwa's and Super
Robot Spirits' counters, which change on every task) and, in five texts, in the order of two words at the loop head (the store of s6 = 0x7e0 is the delay slot of the class test, so s6 is set by every
command instead of by the class-0 ones only). The front-end treats both orders alike and declines a sprite command before the task's first class-0 command, which no game sends.

SpaceStation Silicon Valley loads the FIFO build (load key `5c420d8538019b3e`: the text is Wipeout 64's but for the two words at the loop head, the data is Wipeout 64's) with `G_LOAD_UCODE` from its F3DEX 1.23 host, for the 2D
behind its 3D. The F3DEX 1.x front-end hands the task to this one at the load (`f3d_run_loaded`, record `l_spr_ss`; docs/native-f3dex.md, "F3DEX 1.x -> Sprite2D 2.0H").

## 1. Layout and skeleton

The 2.0H layout (`f3d_layout_h`): the RDPHALF word 0x10c, geometry mode 0x114, other modes 0x118 / 0x11c, G_TEXTURE 0x120, the FIFO write pointer 0x128 and bounds 0x150 / 0x154 (FIFO build),
the DL depth byte 0x15a and return stack 0x336, the segment table 0x160, G_MOVEWORD's table 0x30e, class tables 0xbc (by class), 0xc4 (class 0) and 0x74 (class 2), the command buffer 0x6a0
(320 bytes), the operand buffer 0x7e0, the output 0x9e0.

| | XBUS | FIFO |
|---|---|---|
| loop head / no-op return | 0x10c / 0x154 | 0x150 / 0x198 |
| init | DPC_STATUS := XBUS, DPC_START = DPC_END = 0x1000 (the first block wraps to 0x9e0) | leaves XBUS (waits for START_VALID first), DPC_START = DPC_END = the write pointer |
| a block | room check of its length (0x288: wrap at 0xde0 to 0x9e0, the waits of Mischief Makers' ring), the words at s7, DPC_END = s7 | the words at 0x9e0, flush (0x2cc: wrap at the FIFO end, wait while CURRENT is in (W, W + n], DMA, W += n, DPC_END) |
| task end (outermost `G_ENDDL`) | wait for the DMA, SP_STATUS := 0x4000, BREAK at 0x184 (no overlay 3) | the same, BREAK at 0x1c8 |

Every class-0 command (0x00 .. 0x3f) first DMAs `(w0 & 0x1ff) + 1` bytes from the segment address of w1 to 0x7e0, then runs its cell: `G_SPRITE2D_BASE` (0x09) is that DMA and a no-op; `G_DL`
copies 8 bytes of its target there too. The front-end does these DMAs and the command-buffer refills as the microcode does (the uSprite must be in DMEM, and with no overlay load at the end
the SP DMA registers are the last DMA's). In the FIFO build the blocks are collected and written at once (as the F3D front-end does for SM64), but the batch is flushed before every DMA read, and
its last block is DMAed from 0x9e0 so that SP_MEM_ADDR / SP_DRAM_ADDR end as the microcode's last flush leaves them (the length registers read 0xff8 after any DMA).

The other commands are the 2.0H ones: `G_DL` 0x06, `G_ENDDL` 0xb8, `G_SETOTHERMODE_L / _H` 0xb9 / 0xba (merge, then the 8-byte other-mode command), `G_TEXTURE` 0xbb, `G_MOVEWORD` 0xbc,
`G_SETGEOMETRYMODE / CLEAR` 0xb7 / 0xb6, `G_RDPHALF_1 / _2 / _CONT` 0xb4 / 0xb3 / 0xb2, the RDP commands 0xc0 .. 0xff copied (0xfd .. 0xff with the segment address resolved), class 1 and
0xb0, 0xb1, 0xb5, 0xbf no-ops.

## 2. The uSprite and the two commands

The operand of `G_SPRITE2D_BASE` at 0x7e0 (s6): +0 image, +4 TLUT, +8 stride, +10 width, +12 height, +14 format, +15 size (bytes), +16 / +18 the image offsets s / t.
- `G_SPRITE2D_SCALEFLIP` (0x318): `be 00 FS FT`, w1 = `scaleX << 16 | scaleY` (5.10, 0x400 is 1.0): +20 scaleX, +22 scaleY, +24 FS, +25 FT.
- `G_SPRITE2D_DRAW` (0x340): w1 = `x << 16 | y` (10.2) to +26 / +28, then the draw (0x340 .. 0xda8).

## 3. The draw

The closed form is `spr_draw` (`f3d.c`); it follows the code step by step. Products of the vector unit are the `hle_fx.h` chains; "x >> 7" below is `VMUDH VSAR VSAR` and a multiply by
0x200 as a fraction, the low half sign-extended by MFC2 (`spr_mul7`).

1. **TLUT** (format 2): a 48-byte block `SETTIMG` (RGBA16, width 1, the TLUT address), `TILESYNC`, `SETTILE` 7 at TMEM 0x100, `LOADSYNC`, `LOADTLUT` of 16 (size 0) or 256 entries,
   `PIPESYNC`. Then the other-mode word 0x118 gets the TLUT type (bits 14 .. 15: 0x8000 with a TLUT, else 0) and is stored and sent with 0x11c (8 bytes).
2. **Scales:** the reciprocals of scaleY (lane 0) and scaleX (lane 1), each `VRCPH VRCPL VRCPH` of the unsigned 16-bit scale, doubled and one Newton step (`hle_recip_refine`).
   The width on the screen `WX = sclamp(width * (R_x * 0x1000 >> 16))`.
3. **TMEM rows:** the 64-bit words of a row (`width * 4 + 4 (width odd) + 4 ((offS + width) odd)` bits for 4-bit images, `width * 8` / `width * 16` otherwise, + 63 >> 6), its
   reciprocal as in 2, and `t2 = (R * T) >> 32` rows per load, T = 256 words with a TLUT, else 512.
4. **The s start** `S = (FS ? odd + width - 1 : odd) << 5` (odd: offS & 1 for 4-bit images).
5. **Left / right edges:** `x <= 0`: `WX += x`, `S -= (FS ? -x : x) * scaleX >> 7`, and x := 0 is stored to +26 (DMEM). Then `WX = min(WX, 4095 - x)`; nothing more is drawn when
   `x + WX <= 0` (the TLUT and other-mode blocks were sent).
6. **The first row and the t walk:** s1 = offT; with FT a fraction walk starts from y's fraction (`a0`, `a1` from `clamp16(yfrac * scaleY)`) and s1 starts at the last row (`offT + height - 1`,
   adjusted by the fraction and by scaleY != 1.0).
7. **Bands** (0x82c): from the band's top y (s5) the band's bottom is `s5 + clamp16(((t2 - 1) * 32 - frac) * (R_y * 0x80 >> 16) + 4)` with the low two bits cleared; the rows of the band (s1 .. s2)
   and the t start follow from the fraction walk (FT and not FT have their own arithmetic). The last band (the image's last row reached) ends at `y + height * R_y` instead. A band whose bottom is
   negative is skipped, one whose top is negative starts at 0 with t moved on; the draw ends at y >= 4094 (top) or 4095 (bottom). Each band is a 72-byte block: `SETTIMG` (4-bit images as 8-bit ones of
   half the stride), `SETTILE` 7, `LOADSYNC`, `LOADTILE` (rows s1 .. s2, s from offS), `PIPESYNC`, `SETTILE` 0 (clamp s and t), `SETTILESIZE`, `TEXRECT` (x .. x + WX, s5 .. bottom, S, t,
   dsdx = FS ? -scaleX : scaleX, dtdy = FT ? -scaleY : scaleY).

The scratch the code keeps (0xde0 .. 0xdf3: WX, S, the band height, the band rows, a return address) is written before it is read in every draw: dead.

**Declined** (the task goes to the JIT): a 32-bit image (the code has a rule of its own for it, width := 512 when the scale is not 1.0, that no game reaches), a scale of 0 or negative, a row
that does not fit TMEM (t2 <= 0: the band loop would not end), more than 1024 bands, a sprite command before the task's first class-0 command, a pending yield request.
