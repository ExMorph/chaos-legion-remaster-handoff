"""Разбор кольцевого буфера mesh_cap в набор вызовов с вершинами.
Использование: python probes/mesh_read.py out/frameA.bin
"""
import json, struct, sys
from pathlib import Path

SLOTS = 4096
MAXV = 31
ENTRY = 20 + MAXV * 36

def load(path):
    raw = Path(path).read_bytes()
    out = []
    for i in range(SLOTS):
        e = raw[i*ENTRY:(i+1)*ENTRY]
        ret, a1, a2, cnt, buf = struct.unpack_from("<5I", e, 0)
        if ret == 0 or cnt == 0 or cnt > MAXV:
            continue
        verts = struct.unpack_from("<%df" % (cnt*9), e, 20)
        out.append({"slot": i, "ret": ret, "a1": a1, "a2": a2, "cnt": cnt,
                    "buf": buf, "verts": verts})
    return out

if __name__ == "__main__":
    calls = load(sys.argv[1])
    print("вызовов с данными:", len(calls))
    from collections import Counter
    byret = Counter(c["ret"] for c in calls)
    for r, n in byret.most_common(12):
        sub = [c for c in calls if c["ret"] == r]
        tot = sum(c["cnt"] for c in sub)
        print("  ret=%#010x calls=%4d verts=%6d" % (r, n, tot))
