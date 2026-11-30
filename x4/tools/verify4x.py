"""Verify that 4x TGA files kept palette, desc and dimensions."""
from __future__ import annotations

import argparse
import struct
from pathlib import Path


def verify(src: Path, out: Path) -> int:
    bad = 0
    for p in sorted(src.glob("*.tga")):
        q = out / p.name
        if not q.exists():
            print(p.name, "MISSING 4x")
            bad += 1
            continue
        a, b = p.read_bytes(), q.read_bytes()
        ca = struct.unpack_from("<H", a, 5)[0]
        cb = struct.unpack_from("<H", b, 5)[0]
        pa = a[18:18 + ca * 4]
        pb = b[18:18 + cb * 4]
        wa, ha = struct.unpack_from("<HH", a, 12)
        wb, hb = struct.unpack_from("<HH", b, 12)
        ok = (ca == cb and pa == pb and a[17] == b[17]
              and wb == wa * 4 and hb == ha * 4)
        if not ok:
            bad += 1
        print(f"{p.name:16s} {wa}x{ha}->{wb}x{hb} desc {a[17]:#04x}->{b[17]:#04x} "
              f"pal_eq={pa == pb} type {a[2]}->{b[2]} clen {ca}->{cb} ok={ok}")
    return bad


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("src_dir")
    ap.add_argument("out_dir")
    args = ap.parse_args()
    raise SystemExit(1 if verify(Path(args.src_dir), Path(args.out_dir)) else 0)