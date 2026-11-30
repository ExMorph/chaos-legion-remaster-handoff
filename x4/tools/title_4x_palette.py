"""TITLE 4x: AI upscale while preserving the original TGA palette/alpha/origin.

The generic folder_4x pipeline rebuilds palettized TGA by converting the upscaled
PNG to an adaptive 256-colour palette and sets desc=0x20 (top-left).  The original
TITLE textures are bottom-left (desc=0x00) and two of them have 16-colour
palettes with non-opaque entries, so that conversion broke transparency and
orientation.

Here every upscaled pixel is mapped to the *original* palette (alpha weighted),
and the header/palette/origin are copied from the original file verbatim.
"""
from __future__ import annotations

import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from cltools.textures import decode_tga, _indices_to_rgba

SRC = Path(os.environ.get("X4_SRC_DIR", ROOT / "work" / "title_backup"))
OUT = Path(os.environ.get("X4_OUT_DIR", ROOT / "out" / "title_4x"))
BIN = Path(os.environ.get("UPSCAYL_BIN", "upscayl-bin.exe"))
MODELS = Path(os.environ.get("UPSCAYL_MODELS", "models"))
S = 4
ALPHA_WEIGHT_SQ = 16          # penalise wrong alpha 4x harder than one RGB channel
CHUNK = 8192                  # pixels per palette-distance chunk


def write_pal_tga(path: Path, *, src_header: bytes, w: int, h: int,
                  palette: list[tuple[int, int, int, int]], indices: np.ndarray,
                  top_left: bool) -> None:
    idlen, cmap, itype = src_header[0], src_header[1], src_header[2]
    cfirst, clen, cbpp = struct.unpack_from("<HHB", src_header, 3)
    desc = src_header[17]
    assert idlen == 0 and cmap == 1 and itype == 1 and cbpp == 32
    assert len(palette) == clen
    header = struct.pack("<BBBHHBHHHHBB", idlen, cmap, itype,
                         cfirst, clen, cbpp, 0, 0, w, h, 8, desc)
    pal = bytearray()
    for r, g, b, a in palette:
        pal += bytes((b, g, r, a))
    idx = indices.reshape(h, w)
    if not top_left:
        idx = idx[::-1]
    path.write_bytes(header + bytes(pal) + idx.astype(np.uint8).tobytes())


def map_to_palette(rgba: np.ndarray, palette: list[tuple[int, int, int, int]]) -> np.ndarray:
    pal = np.asarray(palette, dtype=np.int32)
    n = rgba.shape[0]
    out = np.empty(n, dtype=np.uint8)
    for start in range(0, n, CHUNK):
        px = rgba[start:start + CHUNK].astype(np.int32)
        d = px[:, None, :3] - pal[None, :, :3]
        cost = np.einsum("ijk,ijk->ij", d, d)
        da = px[:, None, 3] - pal[None, :, 3]
        cost += ALPHA_WEIGHT_SQ * da * da
        out[start:start + CHUNK] = np.argmin(cost, axis=1).astype(np.uint8)
    return out


def one(name: str) -> None:
    raw = (SRC / name).read_bytes()
    d = decode_tga(raw)
    assert d["palette"] is not None, name
    w, h = d["w"], d["h"]
    rgba = d["rgba"] if d["rgba"] is not None else _indices_to_rgba(d["indices"], d["palette"])
    top_left = bool(raw[17] & 0x20)

    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
        pin, pout = Path(td) / "in.png", Path(td) / "out.png"
        Image.frombytes("RGBA", (w, h), bytes(rgba)).save(pin)
        r = subprocess.run([str(BIN), "-i", str(pin), "-o", str(pout),
                            "-m", str(MODELS), "-n", "ultrasharp-4x",
                            "-f", "png", "-c", "0"],
                           capture_output=True, text=True, timeout=900)
        if r.returncode != 0 or not pout.exists():
            raise RuntimeError(f"Upscayl failed {name}: {r.stdout[-500:]}\n{r.stderr[-500:]}")
        with Image.open(pout) as im:
            big = np.asarray(im.convert("RGBA"), dtype=np.uint8).reshape(-1, 4)

    indices = map_to_palette(big, d["palette"])
    write_pal_tga(OUT / name, src_header=raw[:18], w=w * S, h=h * S,
                  palette=d["palette"], indices=indices, top_left=top_left)
    print(f"{name}: {w}x{h} -> {w*S}x{h*S}, clen={len(d['palette'])}, "
          f"desc={raw[17]:#04x}", flush=True)


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    names = sys.argv[1:] or [p.name for p in sorted(SRC.glob("*.tga"))]
    for n in names:
        one(n)


if __name__ == "__main__":
    main()
