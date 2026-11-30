"""Read the one-shot RHMD mesh dump written by renderhook's meshdump feature.

Usage: python _work/probe/rhmd_parse.py rh_meshdump.bin
"""
from __future__ import annotations

import collections
import struct
import sys
from dataclasses import dataclass
from pathlib import Path


@dataclass
class Draw:
    tag: str
    frame: int
    primitive_type: int
    min_index: int
    vertex_count: int
    start_index: int
    primitive_count: int
    stride: int
    fvf: int
    vb: int
    ib: int
    texture0: int
    base_vertex: int
    world: tuple[float, ...]
    vertices: bytes
    indices: bytes


def parse(path: Path) -> list[Draw]:
    data = path.read_bytes()
    if len(data) < 8 or data[:4] != b"RHMD":
        raise ValueError("not an RHMD mesh dump")
    version, = struct.unpack_from("<I", data, 4)
    if version != 1:
        raise ValueError(f"unsupported RHMD version {version}")

    draws: list[Draw] = []
    offset = 8
    fixed_size = 12 * 4 + 48 * 4
    while offset < len(data):
        if len(data) - offset < 4 + fixed_size + 4:
            raise ValueError(f"truncated draw header at 0x{offset:x}")
        tag = data[offset:offset + 4].decode("ascii", errors="replace").strip()
        offset += 4
        values = struct.unpack_from("<12I", data, offset)
        offset += 12 * 4
        matrices = struct.unpack_from("<48f", data, offset)
        offset += 48 * 4

        vb_len, = struct.unpack_from("<I", data, offset)
        offset += 4
        if vb_len > len(data) - offset:
            raise ValueError(f"truncated vertex payload at 0x{offset:x}")
        vertices = data[offset:offset + vb_len]
        offset += vb_len
        if len(data) - offset < 4:
            raise ValueError(f"missing index payload length at 0x{offset:x}")
        encoded_ib_len, = struct.unpack_from("<I", data, offset)
        offset += 4
        ib_len = encoded_ib_len & 0x7fffffff
        if ib_len > len(data) - offset:
            raise ValueError(f"truncated index payload at 0x{offset:x}")
        indices = data[offset:offset + ib_len]
        offset += ib_len

        (frame, primitive_type, min_index, vertex_count, start_index,
         primitive_count, stride, fvf, vb, ib, texture0, base_vertex) = values
        draws.append(Draw(tag, frame, primitive_type, min_index, vertex_count,
                          start_index, primitive_count, stride, fvf, vb, ib,
                          texture0, base_vertex, matrices[:16], vertices, indices))
    return draws


def bounds(draw: Draw) -> str:
    # D3DFVF_XYZ and D3DFVF_XYZRHW both store x/y/z at byte offset zero.
    if draw.stride < 12 or not (draw.fvf & 0x6):
        return "shader/unknown"
    count = min(draw.vertex_count, len(draw.vertices) // draw.stride)
    if not count:
        return "empty"
    lo = [float("inf")] * 3
    hi = [float("-inf")] * 3
    for i in range(count):
        xyz = struct.unpack_from("<3f", draw.vertices, i * draw.stride)
        for axis, value in enumerate(xyz):
            if value == value and abs(value) < 1e20:
                lo[axis] = min(lo[axis], value)
                hi[axis] = max(hi[axis], value)
    if any(v == float("inf") for v in lo):
        return "invalid"
    return "[" + ", ".join(f"{a:.2f}..{b:.2f}" for a, b in zip(lo, hi)) + "]"


def main() -> None:
    path = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("rh_meshdump.bin")
    draws = parse(path)
    if not draws:
        print("records=0")
        return
    print(f"records={len(draws)} frames={min(d.frame for d in draws)}..{max(d.frame for d in draws)}")
    for label, key in (
        ("tags", lambda d: d.tag),
        ("stride", lambda d: d.stride),
        ("FVF/shader", lambda d: f"0x{d.fvf:08x}"),
    ):
        counts = collections.Counter(key(d) for d in draws)
        print(label + ": " + ", ".join(f"{name}={count}" for name, count in counts.most_common(16)))

    print("largest draws (verts, prims, bytes, tag, FVF, stride, texture, world xyz, bounds):")
    ranked = sorted(draws, key=lambda d: (d.vertex_count, d.primitive_count, len(d.vertices)), reverse=True)
    for d in ranked[:24]:
        world_pos = tuple(round(x, 3) for x in d.world[12:15])
        print(f"  {d.vertex_count:5d} {d.primitive_count:5d} {len(d.vertices):7d} "
              f"{d.tag:4s} 0x{d.fvf:08x} {d.stride:3d} tex={d.texture0:08x} "
              f"world={world_pos!s:24s} {bounds(d)}")


if __name__ == "__main__":
    main()
