# 4× UI upscale — static analysis of a universal size fix

Status: **analysis only**. No game executable or texture was modified.
All addresses are VAs (`ImageBase = 0x400000`); file offset = `VA − 0x400000`.

## 1. Core finding

`0x407540(texture, &out_w_h)` is the *only* source of texture width/height for
2D UI quads. It calls `IDirect3DTexture8::GetLevelDesc(0, &desc)` through
`[texture+0x220] -> vtable+0x38` and returns the **padded** D3D dimensions
(640→1024, 1792→2048, …).

For a 4× honestly-upscaled texture the engine therefore reports 4× the stock
padded size. Both symptoms follow from that single value:

* quad size = `size` (positions are built from it: `shl 4` / `fild`);
* UV = `(coord / 16) / size` in the `0x411A90` COCK/INTER path, and
  `UV = padded_w/h` written directly by the TITLE loader `0x42D5B0`.

So **one universal change is possible**: make `0x407540` return `size / 4`.
That restores stock padded dimensions for every 4× UI texture and fixes quad
size and UV at the same time.

All 9 direct callers of `0x407540` are in the early UI/screen code region; no
3D-model path calls it (verified: no indirect references, only these calls):

| Caller | Likely role | Uses getsize for |
|---|---|---|
| `0x404783` | CAPTION list hit-test/scroll (`0x5A6174` = `.\TIM\CAPTION\%s\%s_%02d.tga`) | texture transform / UV scale |
| `0x40E65E` | INTER/IBG-related sprite draw (`0x673308` array) | vertex positions (`shl 4`) |
| `0x411C9B` | COCK/INTER sprite group (`0x403380(key)`) | UV divisor (`fidiv`) |
| `0x414AEE` | menu/ending background (`0x673ab0`, `0x3c80`) | size (`sar 4`) |
| `0x418CE6` | generic background (`0x630f00` runtime path) | size words (`shl 16`) |
| `0x41D5F6` | `0x6754bc` texture (menu/pause) | size |
| `0x4224BB` | `0x675568` texture (menu/pause) | vertex positions (`shl 4`) |
| `0x42D5CC` | TITLE/GAMEOVER loader | quad size **and** UV |
| `0x42DA79` | TITLE size query wrapper | width return |

## 2. Universal patch candidate (exact bytes)

### 2.1 Divide `0x407540` outputs by 4 — HIGH confidence mechanically

Patch at `VA 0x40758D`, file offset `0x758D`, replacing 26 bytes:

```
old (stock):
8b 44 24 1c   mov eax, [esp+0x1c]
8b 4c 24 20   mov ecx, [esp+0x20]
85 c0         test eax, eax
89 06         mov [esi], eax
89 4e 04      mov [esi+4], ecx
7d 06         jge ...
c7 06 01 00 00 00 ...
85 c9         test ecx, ecx
7d 07         jge ...
c7 46 04 01 00 00 00 ...

new:
8b 44 24 1c   mov eax, [esp+0x1c]
8b 4c 24 20   mov ecx, [esp+0x20]
c1 e8 02      shr eax, 2
c1 e9 02      shr ecx, 2
89 06         mov [esi], eax
89 4e 04      mov [esi+4], ecx
b0 01         mov al, 1
5e            pop esi
83 c4 20      add esp, 0x20
c3            ret
```
Hex string: `8B44241C8B4C2420C1E802C1E9028906894E04B0015E83C420C3`

The `test esi,esi / je 0x4075AF` at `0x407589` is left intact, so the
null-output case still jumps to the original epilogue at `0x4075AF`.
Bytes after `0x4075A6` remain untouched and are unreachable in the normal path.

### 2.2 Revert the TITLE quad-size hook — REQUIRED with 2.1

With `0x407540` already returning stock dimensions, the existing epilogue hook
would divide the TITLE quad size a second time. Restore stock bytes at
`VA 0x42D642`, file offset `0x2D642`:

```
current: e9 5d 2f 16 00   jmp 0x5905A4
stock:   5e 83 c4 08 c3   pop esi; add esp,8; ret
```

TITLE UVs (`obj+0x44/+0x48`) will then be stock 1× as well, so the full image is
shown without any extra UV patch.

### 2.3 Keep / drop other existing patches

* Keep IBG patch at `0x40E210` (`e9 bb 53 12 00` → cave `0x5335D0`). It divides
  **table positions**, a different site from `0x407540`.
* Keep EXP fix at file offset `0x1BBF24`.
* **Do not** apply the COCK multiplier patch `0x411D62/0x411D7F` together with
  2.1 — the divisor becomes 1×, so the stock `1/16` multiplier is correct again.

### 2.4 Important limitation

Patch 2.1 changes dimensions for **every** caller, including UI textures that
are still 1× (CAPTION, EXTRA, MC, SPECIAL, STAGE, …). Those would render at
1/4 size. Therefore 2.1 is only safe once *all* UI folders reaching `0x407540`
are upscaled 4×. During incremental rollout use the per-site patches below.

Confidence: high that 2.1 restores stock dimensions for 4× textures; medium
that no 1× UI texture is visually important (needs user A/B check).

## 3. Minimal enumerated set for incremental rollout

| Goal | VA / file offset | Old bytes | New bytes | Confidence |
|---|---|---|---|---|
| COCK/INTER atlas UV (`0x411A90`) | `0x411D62` / `0x11D62` | `d8 0d 28 14 59 00` | `d8 0d 64 14 59 00` | High for COCK gauges (user-confirmed), unverified for INTER |
| same, second axis | `0x411D7F` / `0x11D7F` | `d8 0d 28 14 59 00` | `d8 0d 64 14 59 00` | same |
| TITLE/GAMEOVER size | `0x42D642` / `0x2D642` | `5e 83 c4 08 c3` | `e9 ?? ?? ?? ??` → dynamic cave | High (already working) |
| IBG positions | `0x40E210` / `0xE210` | original `db 44 24 48` | `e9 bb 53 12 00` | High (already working) |

Effect of the COCK bytes: `fmul [0x591428]` (1/16) → `fmul [0x591464]` (1/4),
so `UV = (coord/4) / size_4x = coord/16 / size_1x`.

## 4. UV divisions vs position divisions

* **UV divisions** (`fidiv` by texture size): only `0x411D74` and `0x411D85`
  (operands `[esp+0x28]`, `[esp+0x2C]` from `0x407540` at `0x411C9B`).
  Changing the multiplier here affects UV only, not quad positions.
  The other user-listed `fidiv` sites (`0x4AF933`, `0x4B9319`, `0x4C38BA`,
  `0x4C651E`, `0x4C820B`, `0x4C85ED`, `0x47436B`, `0x4C5E82`, `0x4C5EBA`,
  `0x4D1AF4`, `0x4D1B62`, `0x4D1BD9`, `0x4F26A0`) are 3D/gauge math with no
  `0x407540` or `0x403380` in their preceding 0x400 bytes — not texture-size
  UV normalization.
* **Position divisions**: IBG `0x40E210` cave divides table coordinates by 4;
  TITLE `0x42D642` cave multiplies quad width/height by 0.25 while preserving
  the top-left position. Neither touches UVs.
* **Direct UV writes**: TITLE loader `0x42D5B0` stores `padded_w/h` into
  `obj+0x44/+0x48`; `0x42D650` does the same for a second TITLE object shape.
  These are already correct with the current TITLE hook (UV must stay 4× while
  quad is shrunk).

## 5. Why INTER still cropped with the COCK-only patch

`0x403380(key)` is called for drawing only at `0x411C90`; keys 8/9/10 map to
INTER globals `0x67322C/0x673230/0x673234` (loaded by `0x40DCA0/0x40DCD0/
0x40DD0C` from `TIM\INTER\ICM_04/ICM_08/IMAP_08.TM2`). So INTER non-IBG
sprites *do* use the `0x411A90` UV path. If cropping persisted, the likely
cause is that some INTER elements use coordinates in different units (1/4 px
rather than 1/16 px), requiring a different multiplier, or that IBG textures
(already 4×) were drawn through the same path and over-corrected. This needs
runtime A/B verification; static analysis cannot resolve the coordinate units
of the INTER tables.

## 6. Recommended next verification (static/read-only)

1. Apply 2.1+2.2 in a **copy** of the exe, with all UI folders 4×, and compare
   TITLE/COCK/INTER/IBG/OPT on screen.
2. If any 1× UI folder must remain, revert 2.1 and use per-caller hooks instead:
   wrap each of the 9 `call 0x407540` sites with a shr-of-4 on the two stack
   output dwords, enabled only for the upscaled folders.
3. Re-check widescreen cave conflicts before installing any new fixed cave;
   use dynamically allocated space in `0x59055D..0x591000` as in the existing
   TITLE patcher.

Analysis scripts: `work/an_28_interglobals.py`, `work/an_29_callers.py`,
`work/an_31_xrefs.py`, `work/an_32_fidiv.py`, `work/an_33_verify_patch.py`.
