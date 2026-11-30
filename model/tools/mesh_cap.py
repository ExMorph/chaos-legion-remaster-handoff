"""Дамп вершин через хук FUN_004071a0: копирует вершинный буфер каждого вызова
в кольцевой буфер внутри процесса игры.

Формат записи (ENTRY=1136 байт):
  +0  ret, +4 a1, +8 a2, +0xC count(<=31), +0x10 bufptr, +0x14: count x 9 x f32

Использование:
  python probes/mesh_cap.py apply     # вешает хук
  python probes/mesh_cap.py grab out/frame1.bin   # читает кольцо в файл
  python probes/mesh_cap.py revert    # снимает хук
"""
import ctypes, json, struct, sys, time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

HOOK_VA = 0x4071A0
CAVE_VA = 0x590800
ORIG = bytes.fromhex("a194096700")          # mov eax,[0x670994]
SLOTS = 4096
MAXV = 31
ENTRY = 20 + MAXV * 36                      # 1136
STATE = Path(__file__).resolve().parent.parent / "out" / "mesh_cap_state.json"

import ctypes.wintypes as wt
k32 = ctypes.windll.kernel32

PROC = "ChaosLegion.exe"

def pid():
    # без psutil: через toolhelp
    k32_ = k32
    TH32CS_SNAPPROCESS = 2
    class PROCESSENTRY32(ctypes.Structure):
        _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD),
                    ("th32ProcessID", wt.DWORD), ("th32DefaultHeapID", ctypes.c_void_p),
                    ("th32ModuleID", wt.DWORD), ("cntThreads", wt.DWORD),
                    ("th32ParentProcessID", wt.DWORD), ("pcPriClassBase", ctypes.c_long),
                    ("dwFlags", wt.DWORD), ("szExeFile", ctypes.c_char * 260)]
    snap = k32_.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    pe = PROCESSENTRY32(); pe.dwSize = ctypes.sizeof(PROCESSENTRY32)
    try:
        ok = k32_.Process32First(snap, ctypes.byref(pe))
        while ok:
            if pe.szExeFile.decode(errors="ignore").lower() == PROC.lower():
                return pe.th32ProcessID
            ok = k32_.Process32Next(snap, ctypes.byref(pe))
    finally:
        k32_.CloseHandle(snap)
    return None

def handle():
    p = pid()
    if p is None:
        raise RuntimeError("игра не запущена")
    h = k32.OpenProcess(0x1F0FFF, False, p)
    if not h:
        raise RuntimeError("OpenProcess failed")
    return h

def read(h, va, n):
    b = ctypes.create_string_buffer(n)
    if not k32.ReadProcessMemory(h, ctypes.c_void_p(va), b, n, None):
        raise RuntimeError("read failed %#x" % va)
    return bytes(b.raw)

def write(h, va, data):
    page = va & ~0xFFF
    old = ctypes.c_ulong()
    k32.VirtualProtectEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                     ctypes.c_size_t, ctypes.c_ulong,
                                     ctypes.POINTER(ctypes.c_ulong)]
    if not k32.VirtualProtectEx(h, ctypes.c_void_p(page), 0x1000, 0x40, ctypes.byref(old)):
        raise RuntimeError("VirtualProtectEx failed")
    try:
        if not k32.WriteProcessMemory(h, ctypes.c_void_p(va), data, len(data), None):
            raise RuntimeError("write failed")
    finally:
        k32.VirtualProtectEx(h, ctypes.c_void_p(page), 0x1000, old, ctypes.byref(ctypes.c_ulong()))

def alloc_scratch(h, size):
    k32.VirtualAllocEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                   ctypes.c_size_t, ctypes.c_ulong, ctypes.c_ulong]
    k32.VirtualAllocEx.restype = ctypes.c_void_p
    a = k32.VirtualAllocEx(h, None, size, 0x3000, 0x04)
    if not a:
        raise RuntimeError("VirtualAllocEx failed")
    return a

def build_cave(idx_va, data_va):
    c = bytearray()
    c += b"\x60"                       # pushad
    c += b"\x9c"                       # pushfd
    c += b"\x8b\x44\x24\x24"           # mov eax,[esp+0x24] ret
    c += b"\x8b\x4c\x24\x28"           # mov ecx,[esp+0x28] a1
    c += b"\x8b\x54\x24\x2c"           # mov edx,[esp+0x2c] a2
    c += b"\x8b\x5c\x24\x30"           # mov ebx,[esp+0x30] a3 buf
    c += b"\x8b\x74\x24\x34"           # mov esi,[esp+0x34] count
    c += b"\x8b\x2d" + struct.pack("<I", idx_va)      # mov ebp,[idx]
    c += b"\xff\x05" + struct.pack("<I", idx_va)      # inc dword [idx]
    c += b"\x81\xe5" + struct.pack("<I", SLOTS - 1)   # and ebp,SLOTS-1
    c += b"\x69\xed" + struct.pack("<I", ENTRY)       # imul ebp,ebp,ENTRY
    c += b"\x81\xc5" + struct.pack("<I", data_va)     # add ebp,data_va
    c += b"\x89\x45\x00"               # [ebp+0]=ret
    c += b"\x89\x4d\x04"               # [ebp+4]=a1
    c += b"\x89\x55\x08"               # [ebp+8]=a2
    c += b"\x89\x75\x0c"               # [ebp+0xC]=count
    c += b"\x89\x5d\x10"               # [ebp+0x10]=bufptr
    # clamp count to MAXV
    c += b"\x83\xfe" + bytes([MAXV])   # cmp esi,MAXV
    c += b"\x76\x05"                   # jbe +5
    c += b"\xbe" + struct.pack("<I", MAXV)  # mov esi,MAXV
    # ecx = esi*9
    c += b"\x8b\xce"                   # mov ecx,esi
    c += b"\x6b\xc9\x09"               # imul ecx,ecx,9
    c += b"\x8b\xf3"                   # mov esi,ebx  (src = buf)
    c += b"\x8d\xbd" + struct.pack("<i", 0x14)  # lea edi,[ebp+0x14]
    c += b"\xf3\xa5"                   # rep movsd
    c += b"\x9d"                       # popfd
    c += b"\x61"                       # popad
    c += ORIG                          # mov eax,[0x670994]
    back = (HOOK_VA + 5) - (CAVE_VA + len(c) + 5)
    c += b"\xe9" + struct.pack("<i", back)
    return bytes(c)

def apply():
    h = handle()
    try:
        cur = read(h, HOOK_VA, 5)
        if cur != ORIG:
            raise RuntimeError("hook site уже пропатчен или exe не тот: %s" % cur.hex())
        cave = read(h, CAVE_VA, 16)
        print("cave bytes:", cave.hex())
        scratch = alloc_scratch(h, 0x10 + SLOTS * ENTRY)
        write(h, scratch, b"\0" * 16)
        code = build_cave(scratch, scratch + 0x10)
        write(h, CAVE_VA, code)
        write(h, HOOK_VA, b"\xe9" + struct.pack("<i", CAVE_VA - (HOOK_VA + 5)))
        STATE.write_text(json.dumps({"scratch": hex(scratch), "slots": SLOTS, "entry": ENTRY}))
        print("armed. scratch=%#x entry=%d code=%d" % (scratch, ENTRY, len(code)))
    finally:
        k32.CloseHandle(h)

def revert():
    h = handle()
    try:
        write(h, HOOK_VA, ORIG)
        print("reverted")
    finally:
        k32.CloseHandle(h)

def grab(path):
    st = json.loads(STATE.read_text())
    scratch = int(st["scratch"], 0)
    h = handle()
    try:
        idx = struct.unpack("<I", read(h, scratch, 4))[0]
        raw = read(h, scratch + 0x10, SLOTS * ENTRY)
    finally:
        k32.CloseHandle(h)
    Path(path).write_bytes(raw)
    print("grabbed idx=%d -> %s (%d bytes)" % (idx, path, len(raw)))

def zero():
    st = json.loads(STATE.read_text())
    scratch = int(st["scratch"], 0)
    h = handle()
    try:
        write(h, scratch, b"\0" * 16)
        print("idx cleared")
    finally:
        k32.CloseHandle(h)

if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "apply": apply()
    elif cmd == "revert": revert()
    elif cmd == "grab": grab(sys.argv[2])
    elif cmd == "zero": zero()
    else: print(__doc__)
