"""Parse dante_zig_bones.log into per-frame Zig bone matrices.

D3D8 constant banks are row-major 3x4 matrices. The player shader receives
one matrix per bone at c(24 + 3*bone), three consecutive constant registers.
"""

from __future__ import annotations

import re
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
LOG = ROOT / "dante_zig_bones.log"
BASE = 24
BONES = 19

LINE = re.compile(r"tick=(\d+) shader=(0x[0-9A-Fa-f]+) reg=(\d+) count=(\d+)(.*)")
VEC = re.compile(r"c(\d+)=\(([^)]*)\)")


def parse() -> dict[int, dict[int, np.ndarray]]:
    frames: dict[int, dict[int, np.ndarray]] = defaultdict(dict)
    for line in LOG.read_text(errors="replace").splitlines():
        match = LINE.match(line)
        if not match:
            continue
        tick = int(match.group(1))
        shader = int(match.group(2), 16)
        regs = {}
        for vec in VEC.finditer(match.group(5)):
            regs[int(vec.group(1))] = np.fromstring(vec.group(2), sep=",")
        if shader not in (0xB9, 0x9F, 0xA5, 0xA7):
            continue
        for reg in sorted(regs):
            if reg < BASE or reg >= BASE + 3 * BONES or (reg - BASE) % 3:
                continue
            bone = (reg - BASE) // 3
            bank = [regs[reg + i] for i in range(3)]
            if all(vec.size == 4 for vec in bank):
                frames[tick][bone] = np.stack(bank, axis=0)
    return frames


def main() -> None:
    frames = parse()
    if not frames:
        raise SystemExit(f"no bone matrices found in {LOG}")
    ticks = sorted(frames)
    print(f"frames={len(ticks)} ticks={ticks[0]}..{ticks[-1]}")
    present = sorted({bone for frame in frames.values() for bone in frame})
    print(f"bones={present} count={len(present)}")
    for bone in present:
        count = sum(bone in frames[t] for t in ticks)
        print(f"  bone {bone:2d}: {count}/{len(ticks)} frames")
    print("bone 0 translation over time:")
    for tick in ticks[:: max(1, len(ticks) // 10)]:
        matrix = frames[tick].get(0)
        if matrix is not None:
            print(f"  {tick}: {np.round(matrix[:, 3], 2)}")


if __name__ == "__main__":
    main()
