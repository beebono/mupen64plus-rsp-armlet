# T3DUX 0.83 / 0.85 and Dark Rift's T3D: microcode semantics (as the native front-end reproduces them)

Three texts of one line (Turbo3D's: objects instead of a display list, no clipping, no lighting, one fast triangle setup):

| text | banner | games |
|---|---|---|
| `e7ddbc252cbd665b` | T3DUX 0.83 | Shin Nihon Pro Wrestling Toukon Road: Brave Spirits |
| `bd62f4898c0cb18a` | T3DUX 0.85 | Toukon Road 2: The Next Generation, Last Legion UX |
| `967bd40d505cb9cc` | none ("T3D" here) | Dark Rift, Space Dynamites (their second ucode; the first is a Fast3D) |

0.83 and 0.85 differ in one place (section 5). T3D shares the transform and the triangle arithmetic with them (755 of 960 words align) and differs in the layout of everything
around it (section 6). Written from the texts (`tools/native/disasm.py` on the IMEM of a captured task); the implementation is `src/hle/hle_t3dux.c`. Addresses are DMEM byte
addresses, pcs are IMEM addresses of 0.85 unless T3D is named.

## 1. A task

The OSTask data pointer is a list of objects, 24 bytes each, read 15 at a time into 0xb40:

| word | |
|---|---|
| 0 | global state (0: keep the last) |
| 1 | state; **0 ends the task** |
| 2 | vertices (0: none to load) |
| 3 | triangles |
| 4 | the UX table's source (0: none to load) |
| 5 | the UX table's DMEM address: colours and texture coordinates, four bytes an entry |

Every address but word 5 goes through the segment table: `(a & [0x48]) + [0x88 + ((a >> 22) & 60)]`, with `[0x48]` = 0x00ffffff.

Per object (0x120): the global state (100 bytes to 0x78) and its RDP list; the state (24 bytes to 0xe0); the vertices (count x 8 bytes to 0x140 + 8 x first); the matrix (64 bytes from
state + 24 to 0xf8, unless mode bit 0); the state's other modes and RDP list; the table (4 x `ST[10]` bytes to word 5 + 4 x `ST[11]`); the triangles (count x 8 bytes to 0x740);
the transform (section 3); the triangles (section 4). Then `SP_STATUS` is polled for a yield request (SIG0: 0x324).

| DMEM | |
|---|---|
| 0x00, 0x10 | the constants of `v31` (0, 1, 2, -1, 0x4000, 4, 0xfffc, 0x200) and `v30` (0x7fff, 0xfff8, 8, 0xfd, 0x20, 0x8000, 0x1cc, 0xcccc), loaded once |
| 0x20, 0x30, 0x40 | (1, -1, 1, 1) x 2; 2 x 8; the screen limits (0x0ffa, 0xf006, 0x7fff, 0): read at every use |
| 0x54 | the write position in the RDP ring; 0x68 / 0x6c: the ring's bounds |
| 0x58, 0x5c | the last `G_SETTILE` of a list, its second word masked with `[0x74]` (0xff0fffff) |
| 0x70 | the return address the transform and the triangle loop save (0x244, 0x254) |
| 0x78 .. 0xdc | global state: perspective scale (u16), other modes at 0x80, the segment table at 0x88, viewport scale and translation at 0xc8 / 0xd0, its RDP list at 0xd8 |
| 0xe0 .. 0xf8 | state (`ST`): bytes 4-5 flags (0x2000 cull, 0x0200 a colour per vertex), 5 command bits (1 depth, 2 texture), 3 the command's second byte, 6 / 7 vertex count / first, 8 triangle count, 9 mode (1 keep the matrix, 2 vertices are transformed already, 4 transform only and write back), 10 / 11 table count / first, 12 its RDP list, 16 other modes |
| 0xf8 | the matrix: 16 integer halves, 16 fractions |
| 0x140 | vertices, 8 bytes; 0x740: triangles, 8 bytes |
| 0xb40 | the object buffer; 0xca8 .. 0xd18: an RDP list's chunk; 0xd28: the RDP output buffer |

Two quirks of the object head the front-end keeps: the counts of the two vertex / triangle loads are read as signed bytes (128 and more would ask for a multi-row DMA: declined), and
"vertices are transformed already" is tested on the wrong register when mode bit 2 is set (bit 1 of the triangle count then decides) and when the triangle count is 0 (the transform always runs).

## 2. RDP lists and the flush

A list is copied in chunks of 14 commands (120 bytes to 0xca8), each chunk flushed. Before a list its state's other-mode pair goes out (the pair of the global state at 0x80, of the
state at `ST + 16`). Per command: a zero first word ends the list; opcodes 0xfd .. 0xff have their second word segment-resolved; 0xf5 is also kept at 0x58 (masked); 0xe4 / 0xe5 take the
next command with them unread. A texture rectangle in a chunk's last slot makes the microcode read on past the chunk for ever: declined.

Flush (0x370): `n` bytes from 0xd28 to the ring position `W` = [0x54]. If `W + n` passes the ring's end: wait while `DPC_STATUS` has START_VALID and while `DPC_CURRENT` is the
ring's start, then `DPC_START = W =` the start. While `DPC_CURRENT` is in `(W, W + n]`: wait. DMA, `[0x54] = W + n`, `DPC_END = W + n`. The front-end declines where the microcode waits.
A task's first flush always wraps: the start-up leaves `W` at the ring's end.

## 3. The transform (0x540)

In place, 8 bytes (x, y, z, pad) to 8 bytes (screen x, y, z, the fraction of z). Per vertex, with `M` the matrix and `p` the perspective scale:

1. `P = x M0 + y M1 + z M2 + M3`, four lanes of 32 bits; the fraction is read before the last integer term (`hle_uclamp` of the accumulator then, `hle_sclamp` after)
2. `R = 2 rcp32(P.w x p)`; an integer half below 0 becomes 0x7fff
3. `T = (P x R) x p` per lane (32 x 32, the fraction read before the high term; then x u16)
4. screen = translation + `T` x scale (the scale's y negated through the vector at 0x20); the integer is limited from above (0x0ffa for x and y, 0x7fff for z), 2 is added with saturation, the low two bits are cleared
5. stored: x, y, z and the fraction of z's accumulator

With mode bit 2 the vertices are then written back to the triangle address (count x 16 bytes from 0x140 + 16 x first: the microcode's own lengths) and the triangle loop does nothing.

## 4. Triangles (0x78c)

A triangle is 8 bytes: three vertex indices, a colour index, three texture coordinate indices, a tile byte. Skipped (before any output): a vertex with a negative z word; the cull
flag with a negative area; a zero area (the 16-bit saturation of `(x2 - x0)(y1 - y0) + (x0 - x1)(y2 - y0)`). A skipped triangle with a nonzero tile byte still emits its tile
command (below) and flushes. After the last one a `G_RDPPIPESYNC` goes out; each drawn triangle is flushed by itself.

The vertices are bubble-sorted by y (ties keep the order); an odd number of swaps negates the area (32 bits, the high half saturating). The colour is `table[colour & 0xff]` for the three
vertices, or with flag 0x0200 `table[colour + vertex index]` (the colour byte signed, through word 5 - 160 + half the vertex's address). Attributes per vertex, 8 lanes: r, g, b, a
(0 .. 255), s, t from `table[index]`, 0x7fff, the integer z.

The tile command: the saved `G_SETTILE` with the tile byte shifted into bit 20 of its second word. 0.85 writes it at the output pointer + 8 before the triangle and keeps it, behind a
one-byte 0xe7 (the other seven bytes are what the buffer held), only when the tile byte's bit 7 is set (the byte is sign-extended into the word).

The command: byte 0 = 0xcc | `ST[5]`, byte 1 = `ST[3]` | 0x80 for a negative area; YL, YM, YH as stored. With `d` the six saturated differences (L - M, M - H, L - H; x and y):

- XL = x of M, XH = XM = x of H, as `x << 14`
- an edge's slope = `(rcp(dy) x 8 >> 16) x (dx << 14)`, 32 x 32, its integer half limited to [-0x1cd, 0x1cc] (`VCR`)
- `1 / area`: `rcp32` doubled, one Newton step (`2.0` from 0x36)
- per attribute: d/de = `(L - H) x (rcp(yL - yH) x 8 >> 16)`; d/dx = `((L - H) x 4(yM - yH) + (H - M) x 4(yL - yH)) / area`; no d/dy (zeros)
- depth block: z x 32, d/dx and d/de x 32, and a d/dy of `(M - H) x (4(xL - xH) + 4(xM - xH)) / area`, not multiplied

## 5. 0.83

The tile byte is unsigned; the tile command is written at the output pointer itself and kept by advancing the pointer by `tile byte >> 4` (8 for 0x80; values that leave the pointer
off a command boundary are declined). A skipped triangle's tile command has no 0xe7 before it. Everything else is 0.85 two instructions later.

## 6. T3D (Dark Rift, Space Dynamites)

- **XBUS**: the RDP reads DMEM. The output ring is 0x7b0 .. 0xbb0; before writing `n` bytes the microcode makes room (0x2ec: back to 0x7b0 when `n` does not fit, with the waits of the flush) and afterwards sets `DPC_END` (0x344). A list reserves 120 bytes, then 112 a chunk; a triangle 176; the final sync 8.
- objects of 16 bytes (no UX words), read 15 at a time into 0x640; chunk 0x730 .. 0x7a0; triangles of 4 bytes at 0x540; vertices of 16 bytes at 0x140: position, then s, t at +8 and r, g, b, a at +12
- state: flags are the word at `ST` (same bits), command bits `ST[3]`, second byte `ST[7]`, vertex count / first `ST[8]` / `ST[9]` (signed; a negative count transforms one vertex), triangle count `ST[10]`, mode `ST[11]`
- a list's second word is segment-resolved for 0xfd .. 0xff and for every opcode below 0x80; no `G_SETTILE` is kept
- transform: the reciprocal's integer half is not replaced when negative; the write-back sends from DMEM 22 (the microcode's own address)
- triangles: no z test; the area is the sum of the two 32-bit products (the high half saturating) and is zero only when all 32 bits are; the negation is a multiply by -1 (saturating as a pair). The flat colour is the colour of the vertex the fourth byte names: the three vertex addresses are stored at 0xbb0 and the word at 0xbb0 + 4 x byte is read back. YL, YM, YH go out with their low two bits cleared.

## 7. What the front-end declines or leaves to the interpreter

- interpreter: the start-up up to the first object, a yield (SIG0 after an object: from the poll on), the task's end (state 0); the whole task when DMEM 0x00 .. 0x20 are not the constants
- declined (the JIT runs the task): the waits of the flush, a DMA into IMEM or of more than one row (the signed counts), a busy DMA at an object's head, a texture rectangle in a chunk's last slot, a list of more than 4096 chunks, more than 30000 objects, 0.83's odd pointer advance, a negative triangle count (T3D)
