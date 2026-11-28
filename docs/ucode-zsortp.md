# ZSortp 0.33 microcode semantics (as the native front-end reproduces it)

`RSP Gfx ucode ZSortp 0.33 Yoshitaka Yasumoto Nintendo.`, text `6e2e75ce39e0e1da`: Mia Hamm Soccer 64, Michael Owen's WLS 2000, RTL World League Soccer 2000, Telefoot Soccer 2000 (one text
for the four). A family of its own: no vertex buffer, no clipping, no z-buffer. The CPU sorts and links objects; the microcode walks the links and turns each object into RDP commands.
The text also has matrix, lighting and vertex transform commands that fill buffers for the CPU; Mia Hamm's attract-mode match never sends them (it transforms on the CPU), and they stay
on the interpreter. Written from the text (`tools/native/disasm.py` on a dump and on the instructions a captured task runs, `HLE_RSP_DEBUG`); the implementation is `src/hle/hle_zsortp.c`.
Addresses are DMEM byte addresses, pcs are IMEM addresses (the text is at IMEM 0x80; a jump table entry is the pc + 0x1000, a quad's handler has bit 15 set).

## 1. Layout and skeleton

| DMEM | |
|---|---|
| 0x0c0 .. 0x0c8 | scissor as four halfwords (xh, xl, yh, yl), decoded from `G_SETSCISSOR` |
| 0x0c8, 0x0cc | other modes (the `G_RDPSETOTHERMODE` pair) |
| 0x0d4, 0x0d8, 0x0dc | a texture rectangle's first, second and third word, until `G_RDPHALF_2` emits it |
| 0x0f0, 0x0f1 | display list depth of the two modes; 0x138: the return stack |
| 0x0f4 | the write position in the RDP ring; 0xfe8 / 0xfec: the ring's bounds (the OSTask output buffer) |
| 0x0f8 | segment table, 16 words |
| 0x1d0, 0x1d4, 0x1d8 | the sub-list cache: the address each of the three slots loaded last |
| 0x1e0, 0x1f0 | the vector constants v30 (4, 0, 8, 0, 0x4000, 0x200, 0, 1) and v29 |
| 0x210, 0x212 | scratch of the triangle setup: xm - xh, xl - xh |
| 0x220 | the second list of the object command (the junk of `t8` afterwards); 0x224: the return address of the last flush |
| 0x22c | object sizes - 1 by type (0x0f, 0x1f, 0x3f, 0x27, 0x4f); 0x232: object handlers by type |
| 0x248 | 0x00fffff8, the address mask of an object link; 0x24c: 0x0004fffc, the mask of a sub-list's return address |
| 0x250, 0x252 | the command buffers of the two modes (0x340 and 0xc80, 160 bytes each) |
| 0x2dc | the command jump table, indexed by the signed opcode; 0x2e2: the sub-list's (the same words, three entries on) |
| 0x2f0 .. 0x340 | the object buffer |
| 0xc00 .. 0xc80 | a sub-list's chunk of 16 commands |
| 0xd20 .. | the RDP output buffer, flushed when it holds more than 0x150 bytes (0xe70) |

Start-up (0x080): `DPC_STATUS` := clear XBUS, `DPC_START = DPC_END =` the ring's end word (0xfec) unless the RDP is inside the ring, the write position (0xf4) likewise; 312 bytes of text
+ 0xf80 go to IMEM 0 (over the boot code), then the first 160 bytes of the display list are fetched. The loop (0x168) polls `SP_STATUS` into `t4` (SIG0: yield, 0xedc), takes the handler from 0x2dc and
jumps; handlers return through `gp`, which also says the mode: 0x1168 (the loop head) in the display list mode, negative while the flush waits for the RDP and runs commands of the second
buffer instead (section 4).

| op | handler | |
|---|---|---|
| 0x80 | 0x3f4 | the object command: w0 the first list's head, w1 the second's (section 2); **native** |
| 0x81 | 0x2a0 | an RDP sub-list at w1 (section 3), then a flush whatever the fill |
| 0xd0 .. 0xd8 | 0xd98, 0x020, 0xa1c, 0xa1c, 0x9d8, 0x0b4, 0xb6c, 0x990, 0x980 | interpolation, lighting, matrix and vertex transform commands and the two that start and wait for the second stream; not read in detail |
| 0xd9, 0xda | 0x250, 0x238 | wait for an `SP_STATUS` signal / set status bits |
| 0xdb, 0xdc | 0x1f0, 0x208 | move word (`w1` to the address 0x260[b3] + (w0 >> 8)), move memory |
| 0xdd | 0xf74 | load another microcode |
| 0xde, 0xdf | 0x194, 0x1c0 | display list, end of list; the outermost end flushes, sets `SP_STATUS` 0x4000 and breaks (0xf0c) |
| 0xe0, 0xe1 | 0x248 | store w1 at 0xdc |

The front-end runs every command but 0x80 on the interpreter, from the loop head to the loop head.

## 2. The object command

```
[0x220] = w1; t8 = w1; link = w0
repeat:
    while (link & [0x248]):
        DMA the object at link & [0x248] to 0x2f0, [0x22c + (link & 7)] + 1 bytes; poll SP_STATUS (SIG0: yield)
        handle it by its type (link & 7): link = its word 0, t8 = its last sub-list word
    link = [0x220]; [0x220] = 0
until link == 0
[0x220] = t8
```

The type is in the link that leads to an object, not in the object. The DMA of the next object is started in the middle of the setup of the one before, after its vertices are in registers;
with a DMA that is done at once (the emulators' and the JIT's) that is the same as doing it afterwards.

| type | bytes | object |
|---|---|---|
| 0 | 16 | link, three sub-list addresses |
| 1 / 3 | 32 / 40 | link, one sub-list address, three / four vertices of 8 bytes: x, y (s16, 10.2), r, g, b, a |
| 2 / 4 | 64 / 80 | link, three sub-list addresses, three / four vertices of 16 bytes: x, y, r g b a, s, t (s16), 1/w (32 bits) |

Sub-lists: slot k of an object is loaded when its address differs from the cache word of the slot, which then takes it. A zero address of a null object's slot is skipped (cache unchanged; its third slot
only stores the cache when it loads); a shaded object's single slot and a textured object's first two are compared as they are; a textured object's zero third slot clears the cache without loading.

A quad is two triangles: (v0, v1, v2) and (v3, v1, v2); the header is zeroed during the first so that the next object's DMA waits, and put back. After a triangle (a quad: after both) the output is
flushed if it is above its mark (section 4), with the return address 0x1428 when a further object follows and 0x13e4 at the end of the list.

### 2.1 Sort and edges (both kinds)

With A, B the first two vertices and C the third (shaded: A = the vertex at +16, B at +24, C at +8; the quad's second triangle has C = the vertex at +32. Textured: +16, +32, +48; second triangle A = +64):

```
c1 = A.y >= B.y;  mn, mx = c1 ? (B, A) : (A, B)
c2 = min(A.y, B.y) >= C.y;  H = c2 ? C : mn;  mid = c2 ? mn : C
c3 = max(A.y, B.y) >= max(min(A.y, B.y), C.y);  M = c3 ? mid : mx;  L = c3 ? mx : mid
```

Differences are saturated to s16. `cross = (M.y - H.y)(L.x - H.x) + (H.y - L.y)(M.x - H.x)` as the 32 bits `VSAR` reads; a negative one sets the command's flag 0x80.
`R(dy)` = the single-precision reciprocal of dy times 8 over 65536 (`VMUDL VMADM VMADN` with the constant 8: integer half saturated). A slope is `R(dy) x (dx << 14)` as the 32 x 32 chain, the
fraction read before the high product.

| command bytes | |
|---|---|
| 0 | 0x0c (shaded) or 0x0e (textured), then the flag |
| 2, 4, 6 | L.y, M.y, H.y |
| 8, 12 | M.x << 14; slope of L - M |
| 16, 20 | H.x << 14; slope of L - H |
| 24, 28 | H.x << 14; slope of M - H |

### 2.2 The shaded triangle (0x4a0; quad 0x498), 96 bytes

Colours are the bytes as integers. Per channel, with `d` = the saturated differences:

- start (+32): H's colour, fraction (+48) 0
- `DcDe` (+64 / +80) = `d(L - H) x R(L.y - H.y)`: s16 times 32 bits; the fraction is the low product alone
- `DcDx` (+40 / +56) = `N x rcp32(cross)` (32 x 32 chain, the reciprocal double precision), `N = (d(L - H) x sat(8 (M.y - H.y)) + sat(8 d(M - H)) x (H.y - L.y))` as the accumulator's bits 47 .. 16
- `DcDy` (+72 / +88) = 0

### 2.3 The textured triangle (0x688; quad 0x680), 160 bytes

`wmax` = the largest of the three 1/w (32-bit compare), `Wn(v) = v.w x rcp32(wmax)` (32 x 32 chain). The vertex's lanes are r, g, b, a as integers (fraction 0) and
`(s, t, 0x7fff, byte 11 << 7) x Wn(v)` (s16 times the pair; the fourth lane lands in the command's pad word). With `dM = P(M) - P(H)` and `dL = P(L) - P(H)` (32-bit, integer half saturated):

- start: H's lanes (colours +32, fraction +48 = 0; texture +96 / +112)
- `De` = `dL x R(L.y - H.y)` (+64 / +80 and +128 / +144)
- `Dx` = `Nx x X8`, `Nx = (dL x (M.y - H.y) + dM x (H.y - L.y)) >> 16`, `X8` = `rcp32(cross) x 8` with the integer half saturated (+40 / +56 and +104 / +120)
- `Dy` = `Ny x X8`, `Ny = (dM x (L.x - H.x) + dL x (H.x - M.x)) >> 16`: stored for the texture lanes (+136 / +152), zero for the colours (+72 / +88)

Before the arithmetic the sorted vertices are written back to the object buffer: H at 0x300, M at 0x310 rotated by four bytes (its 1/w first), L at 0x320. They stay there where the next object is shorter.

## 3. RDP sub-lists (0x2a4)

The address is segmented (`[0xf8 + ((a >> 22) & 60)] + a`, not masked). Chunks of 128 bytes are fetched to 0xc00; every command is first stored at the output pointer, then its handler from
0x2e2 decides. After a chunk the output is flushed if above its mark (return address 0x12bc) and the next chunk fetched; a list without an end command never ends (the front-end declines after 4096 chunks).

| op | handler | |
|---|---|---|
| 0xdf | 0x3a8 | the end: flush if above the mark, return (return address = the caller's, masked with [0x24c]); from command 0x81: w0 to 0xd4, flush whatever the fill |
| 0xe0 | 0x2e0 | not emitted |
| 0xe1 | 0x3b8 | w1 to 0xdc, not emitted |
| 0xe2 / 0xe3 | 0x310 / 0x30c | `G_SETOTHERMODE_L / _H`: the field (shift w0 >> 8, length w0, both mod 32) of the word at 0xcc / 0xc8, then the pair as the command |
| 0xe4, 0xe5 | 0x3b4 | texture rectangle: w0 to 0xd4, w1 to 0xd8, not emitted yet |
| 0xed | 0x35c | emitted; the scissor's four fields to 0xc0 |
| 0xef | 0x350 | emitted; the pair to 0xc8 |
| 0xf1 | 0x3c0 | emits the rectangle: [0xd4], [0xd8], [0xdc], w1 (16 bytes) |
| 0xfd, 0xfe, 0xff | 0x388 | emitted with w1 = segment base + (w1 & 0x00ffffff) |
| others | 0x2dc | emitted as they are |

## 4. Flush (0xde0)

Nothing below the mark (output pointer <= 0xe70) unless forced. With `n` = the bytes in the buffer and `W` = [0xf4]: if `W + n` passes the ring's end, wait while `DPC_STATUS` has START_VALID and while
`DPC_CURRENT` is the ring's start, then `DPC_START = W =` the start. While `DPC_CURRENT` is in `(W, W + n]` the RDP has not read what would be overwritten: the microcode switches to the second
command buffer (0x340, `gp` negative) and runs commands from it between polls. Then: `[0xf4] = W + n`, DMA of the buffer to `W`, `DPC_END = W + n`, output pointer = 0xd20. The return address is stored at 0x224 once the flush is past its two checks.

The front-end declines where the microcode would wait (START_VALID set, `DPC_CURRENT` at the ring's start at a wrap, `DPC_CURRENT` inside the stretch): with an RDP that takes a list at once none of
them happens.

## 5. What the front-end declines or leaves to the interpreter

- interpreter: the start-up, every command but 0x80, a yield (SIG0 at the loop head), the task's end
- declined (the JIT runs the task): an object type above 4 or other handlers at 0x232, a sub-list command with a handler not in section 3, the waits of section 4, more than 30000 objects (the JIT halts a task at
  32767 status polls), a sub-list of more than 4096 chunks
- not native while `gp` is not the loop head, SIG0 is set or a DMA is pending: the command runs on the interpreter
