"""Generic 4x upscale that preserves the original palette / alpha / origin bit.

Unlike folder_4x.py (which rebuilds an adaptive palette and forces top-left
origin), this maps every upscaled pixel back to the *original* palette (alpha
weighted) and copies the header/palette/desc verbatim.  For 32-bit sources it
just re-encodes RGBA with the original desc.

Usage:
  python tools/upscale4x_palette.py <src_dir> <out_dir> [NAME ...]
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

BIN = Path(os.environ.get("UPSCAYL_BIN", "upscayl-bin.exe"))
MODELS = Path(os.environ.get("UPSCAYL_MODELS", "models"))
S = 4
ALPHA_WEIGHT_SQ = 16
CHUNK = 8192


def write_pal_tga(path, *, desc, w, h, palette, indices, top_left):
    cfirst, clen = 0, len(palette)
    header = struct.pack("<BBBHHBHHHHBB", 0, 1, 1, cfirst, clen, 32,
                         0, 0, w, h, 8, desc)
    pal = bytearray()
    for r, g, b, a in palette:
        pal += bytes((b, g, r, a))
    idx = indices.reshape(h, w)
    if not top_left:
        idx = idx[::-1]
    path.write_bytes(header + bytes(pal) + idx.astype(np.uint8).tobytes())


def write_rgba_tga(path, *, desc, w, h, rgba, top_left):
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, w, h, 32, desc)
    body = rgba.reshape(h, w, 4)
    if not top_left:
        body = body[::-1]
    path.write_bytes(header + body.astype(np.uint8).tobytes())


def map_to_palette(rgba, palette):
    pal = np.asarray(palette, dtype=np.int32)
    out = np.empty(rgba.shape[0], dtype=np.uint8)
    for s in range(0, rgba.shape[0], CHUNK):
        px = rgba[s:s + CHUNK].astype(np.int32)
        d = px[:, None, :3] - pal[None, :, :3]
        cost = np.einsum("ijk,ijk->ij", d, d)
        da = px[:, None, 3] - pal[None, :, 3]
        cost += ALPHA_WEIGHT_SQ * da * da
        out[s:s + CHUNK] = np.argmin(cost, axis=1).astype(np.uint8)
    return out


def upscale_one(src: Path, out: Path):
    raw = src.read_bytes()
    d = decode_tga(raw)
    w, h = d["w"], d["h"]
    top_left = bool(raw[17] & 0x20)
    rgba = (d["rgba"] if d["rgba"] is not None
            else _indices_to_rgba(d["indices"], d["palette"]))
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
        pin, pout = Path(td) / "in.png", Path(td) / "out.png"
        Image.frombytes("RGBA", (w, h), bytes(rgba)).save(pin)
        r = subprocess.run([str(BIN), "-i", str(pin), "-o", str(pout),
                            "-m", str(MODELS), "-n", "ultrasharp-4x",
                            "-f", "png", "-c", "0"],
                           capture_output=True, text=True, timeout=900)
        if r.returncode != 0 or not pout.exists():
            raise RuntimeError(f"Upscayl failed {src.name}: {r.stdout[-400:]}")
        with Image.open(pout) as im:
            big = np.asarray(im.convert("RGBA"), dtype=np.uint8).reshape(-1, 4)
    if d["palette"] is not None:
        idx = map_to_palette(big, d["palette"])
        write_pal_tga(out, desc=raw[17], w=w * S, h=h * S,
                      palette=d["palette"], indices=idx, top_left=top_left)
    else:
        write_rgba_tga(out, desc=raw[17], w=w * S, h=h * S,
                       rgba=big, top_left=top_left)


def main():
    src_dir, out_dir = Path(sys.argv[1]), Path(sys.argv[2])
    names = sys.argv[3:]
    out_dir.mkdir(parents=True, exist_ok=True)
    if not names:
        names = sorted(p.name for p in src_dir.glob("*.tga"))
    for n in names:
        upscale_one(src_dir / n, out_dir / n)
        b = (out_dir / n).read_bytes()
        print(f"  {n}: {struct.unpack_from('<HH', b, 12)}", flush=True)


if __name__ == "__main__":
    main()
