# Boss Game Studios' microcode (as the native front-end handles it)

No banner. World Driver Championship and Stunt Racer 64 run one text; the 4 KiB the id covers end in the game's own variables (text 0xf60 on), so the id changes from task to task and
from game to game (134 ids in one World Driver run). The table has one of them (`092a3eea4bd0b783`) and the live signature `0301f18f6c9054e2` with the data image `9a5420d373c8070a`, by
which every other one runs as that build (`armlet_hle_alias`, docs/design.md "Texts alike"). Written from the text (`tools/native/disasm.py` on a dump); the implementation is
`src/hle/hle_boss.c`. Addresses are DMEM byte addresses, pcs are IMEM addresses (the text is at IMEM 0x80; a jump table entry is the pc + 0x1000).

It is a relative of ZSort: the CPU sorts and links objects that are already on the screen, and the microcode turns them into RDP triangles; its transform, lighting and matrix commands
fill DMEM buffers that the CPU reads back. What is its own: the task has **two lists**, and the audio commands (ADPCM decode, resample and mix) are in the same text. In both games the
main list carries the graphics and, behind them, the audio commands of the frame; the sub list is short. Neither game sent the transform or lighting commands in the scenes captured
(menus with 3D models, a World Driver Championship race): they transform on the CPU.

## 1. The two lists and the signals

| | |
|---|---|
| main list | the OSTask data pointer (0xff0): `s8` the next chunk, `sp` the negative index into the 256-byte buffer 0x970 .. 0xa70; loop head 0x0f8, which polls `SP_STATUS` per command |
| sub list | the OSTask yield data pointer (0xff8): `s1`, `s0`, buffer 0xa70 .. 0xb70; loop head 0x16c, no poll |
| `k0` | the loop a handler returns to: 0x10f8 or 0x116c |
| 0x940 | 1: the CPU's SIG0 was seen (and cleared); -1: the sub list has ended |
| 0x941 | -1: the main list has ended |
| 0xf00 | where the main list goes on after the sub list: 0x10f8, or 0x1828 inside the object walk |

Start (0x080): `SP_STATUS` := clear SIG1, clear SIG2, set SIG4; unless the task flags have bit 3, `DPC_STATUS` := clear XBUS and `DPC_START = DPC_END =` the output buffer (0xfe8), `s6` the
write position, `s7` the fill of the output buffer 0xc20. Then the main loop.

- **SIG0** (the CPU: "run the sub list") is latched into 0x940 wherever it is polled: at every main command and at every object. The object walk switches to the sub list at the
  next object (it stores 0x1828 at 0xf00), anything else at the end of the main list.
- **0x02**, the end of the main list (0x1ac): 0x941 := -1; with the sub list ended, `SP_STATUS` := set SIG2 and BREAK; with SIG0 latched, the sub list; else the loop at 0x138 polls
  until SIG0 comes. This is where a task waits for the CPU: in every captured task the first call ends here, and a second call runs the audio.
- **0x1a**, the end of the sub list (0x188): with the main list ended, SIG2 and BREAK; else 0x940 := -1 and the main list goes on at the pc in 0xf00.
- **0x12** (0xfbc): `SP_STATUS` := set SIG3, clear SIG1, clear SIG2, raise the SP interrupt; the loop at 0xfcc polls until the CPU clears SIG3.

## 2. Commands

The handler is the halfword at 0xbb0 + the command byte (`w0 >> 24`); `gp` = w0, `k1` = w1.

| op | pc | | |
|---|---|---|---|
| 0x00 | 0x1e8 | nothing | native |
| 0x02 | 0x1ac | end of the main list (section 1) | the microcode's code |
| 0x04 | 0x1ec | an SP DMA: DMEM `w0 & 0xfff`, RDRAM `w1`, length register `(w0 >> 12) & 0x7ff` (0: none), to RDRAM with bit 23. Matrices, the viewport, the fog table and the buffers the CPU reads back all move with it | native |
| 0x06 | 0x210 | the word w1 to DMEM `w0 & 0xfff` | native |
| 0x08 | 0x218 | the 3 x 3 part of the matrix at `w1` transposed (16 integer halfwords, then 16 fractions) | native |
| 0x0a | 0x258 | matrix at `w1 & 0xfff` := matrix at `w0 & 0xfff` x matrix at `w1 >> 16`, two rows at a time | native |
| 0x0c | 0x2fc | `(w1 >> 24) + 1` vertices of three halfwords at `(w1 >> 12) & 0xfff` through the matrix at `w0 & 0xfff` into 16-byte records at `w1 & 0xfff` (screen x, y, 1/w, clip codes, fog) | the microcode's code |
| 0x0e | 0x610 | an RDP list at w1 (section 3), flushed at its end | native |
| 0x10 | 0x7f4 | the object lists at w0 and w1 (section 4) | native |
| 0x12 | 0xfbc | signal and wait (section 1) | the microcode's code |
| 0x14, 0x16 | 0x444 | texture coordinates from normals and the two look-at directions | the microcode's code |
| 0x18 | 0x570 | the directions through the matrix | the microcode's code |
| 0x1a | 0x188 | end of the sub list (section 1) | the microcode's code |
| 0x1c, 0x22, 0x24, 0x26 | 0xbf0, 0xcf0, 0xd20, 0xbcc | audio: resample and mix, ADPCM table and state, ADPCM decode, state out (section 5) | native, bit for bit |
| 0x1e | 0xcd4 | 512 bytes at 0xc20 cleared (the mix buffer shares the RDP output buffer) | native |

## 3. RDP lists

Chunks of 64 bytes (0xb70; the native path reads RDRAM), a handler per command byte from the halfwords at 0xa1e + 2 x the byte; the output buffer is flushed before a command when it
holds 344 bytes or more.

| byte | pc | |
|---|---|---|
| 0xdd | 0x790 | the other-mode mask: 0x8f8 := w0 with the top byte set, 0x8fc := w1 |
| 0xde | 0x7ec | the triangles' command halfword (0xc1e) := the low half of w1 |
| 0xdf | 0x664 | the end |
| 0xe1, 0xf1 | 0x6f8, 0x704 | 0x900 := w1; the pair (0x900, w1) goes out (the second word pair of a texture rectangle) |
| 0xe2, 0xe3 | 0x758, 0x720 | bits of the low / high other-mode word (0x8f4 / 0x8f0) replaced by w1 under the mask of w0's shift and length; the pair goes out |
| 0xef | 0x7a4 | both other-mode words replaced under the mask of 0xdd; the pair goes out |
| others | 0x7dc | the command as it is |

The flush (0x674) is the usual FIFO: the block goes to the output buffer in RDRAM (0xfe8 .. 0xfec) at `s6` by an SP DMA and `DPC_END` follows; a block that does not fit starts over at
the buffer's start with `DPC_START`.

## 4. Objects

A link is an address under the mask at 0xee0 (0x00fffffc) with the object's type in its low three bits; an object is 80 bytes: the next link, three RDP list addresses, four vertex
records. For every object the microcode polls SIG0, runs each of the three lists that is not zero and differs from the one last run in its slot (0xef4, 0xef8, 0xefc), and draws by the
type's handler (0xee4): none (0, and the odd types, which skip the lists too), a triangle (2: records 0, 1, 2) or a quad (4: records 1, 2, 3, then 0, 1, 2). The output is flushed
after every object, and a latched SIG0 starts the sub list there. The second list of the command follows the first.

A vertex record is 16 bytes: x and y in 10.2 pixels, r g b a, s and t, and a 32-bit 1/w. The triangle (0x904) is shaded and textured, without a z-buffer: 160 bytes of RDP command
whose first halfword is the one at 0xc1e with the direction bit. 1/w is normalised to the largest of the three vertices and multiplies s and t.

## 5. Audio

Per voice the main list has 0x22, 0x06, 0x24, 0x26, 0x1c, after one 0x1e for the frame.

- **0x22**: SP DMAs of 128 bytes at w0 to 0x630 (the ADPCM table: per predictor two rows of 8 coefficients) and of 8 bytes at w1 to DMEM 0 (the last two samples of the voice); w1 to DMEM 8.
- **0x24**: a DMA of `(w0 & 0xfff) + 16` bytes at w1 to 0x430, then frames of 9 bytes from 0x430 + `(w0 >> 12) & 15` until `w0 & 0xfff` bytes are used (it must be a multiple of 9): a header
  (shift << 4 | predictor) and 16 residuals of 4 bits, decoded to 16 samples from 0x30 on. For sample i of a half frame, with the residuals r, the predictor's rows b0 and b1 and the two
  samples before the half l1, l2: `S = r[i] * 0x800 + sum(k < i) r[k] * b1[i - 1 - k]`, `Q = S << shift`, `P = l1 * b0[i] + l2 * b1[i]`, and the sample is
  `sat16((P * 32 + (Q & 0xffff) * 32 + (sat16(Q >> 16) * 32 << 16)) >> 16)`: the high half of the scaled residual sum saturates before it is added. The last two samples go to DMEM 0 and 2.
- **0x26**: the word at DMEM `w0` to DMEM 0, then DMEM 0 .. 8 to RDRAM at w1 (the voice's state).
- **0x1c**: `w1 >> 24` stereo frames, four an iteration, into the buffer the word at DMEM 0x10 points at: the samples at 0x30 are read at a position that starts at `w1 & 0xffffff` (8.16)
  and advances by `w0 & 0xffffff`, interpolated linearly (`sat16(s0 + ((s1 - s0) * fraction >> 16))`) and added times the two volumes at 0x904 and 0x906 (`sat16(dest + (volume * sample >> 16))`).
  Two things are the microcode's own: the start's fraction does not carry into its integer part (the two halves are added with VADDC, which takes no carry in), and the first VADD of
  the command adds whatever carry flags the vector unit holds, so the native code runs it only with those clear (they are after 0x24, which precedes it; else the microcode's code runs).
- **0x1e** clears the 512 bytes at 0xc20 that the mix adds into: the buffer is the RDP output buffer of the graphics commands.

`HLE_BOSS_CHECK=1` runs every 0x24 and 0x1c on the microcode's code and then in C from the same DMEM and reports a difference (docs/testing.md).

## 6. Waits, and what the native path is not

A task stops for the CPU in three places, and each call of the RSP after that continues it (docs/design.md, "Waits for the CPU"): the SIG0 wait at the end of the main list (the JIT's
idle cut leaves pc 0x13c, the status in `v0`), the SIG3 wait of 0x12 (pc 0xfcc, the status in `gp`), and 0x12's own SP interrupt, which ends the JIT's call at the instruction behind
the status write (pc 0xfc8). The front-end ends its calls at the same pcs with the loops' state in the microcode's registers (`sp`, `s8`, `s0`, `s1`, `s6`, `k0`; `s2`, `s3`, `s4` inside the
object walk), so the JIT can go on from a call of the front-end and the reverse. The core of the handhelds calls the RSP about 60 times a frame while the task waits for SIG0: a call
that finds the awaited signal unchanged sets the poll's register and returns (`boss_idle`), without the framework's snapshot and commit.

Not the microcode's:

- the triangle setup is `hle_boss.c`'s own arithmetic (double precision; the microcode's 1 / max(1/w) has the RSP's reciprocal table error, about 0.07 %, in s, t and w alike). Vertices with
  equal y sort differently in a few triangles, which changes the edges' roles and not the pixels;
- the RDP output is collected in blocks of up to 4 KiB (not the microcode's 512-byte buffer, flushed after every object) and written to the FIFO by the framework's RDRAM write, so the
  FIFO's wrap points and the SP's DMA registers differ from the JIT's; the command stream is the same.

Everything else that runs natively moves the same bytes as the microcode; the commands on the interpreter are the microcode's by construction. The pictures are judged against the
reference, not the RDP bits (docs/testing.md).
