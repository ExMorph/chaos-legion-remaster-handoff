"""Chaos Legion — X4 Textures Patcher.

Применяет к ChaosLegion.exe патчи для честного 4x-апскейла текстур
(размер элементов на экране остаётся прежним):

  * IBG 4x         — деление позиций фона на 4 (0x40E210 -> cave 0x5335D0)
  * TITLE+GAMEOVER — деление размера квада на 4 (0x42D642 -> динамическая
                     пещера в свободной области .text)
  * EXP-fix        — правка таблицы опыта (0x1BBF24 = 2 500 000)
  * WS-level       — экспериментальное центрирование списка уровней
                     (0x590574 = 15.0, 0x590578 = 255.0); по умолчанию
                     выключено: сдвигает и другие элементы UI
  * COCK UV×4      — 10 точек UV в 0x4116E0/0x411830/0x411A70; выключено по
                     умолчанию: панель/диск встают правильно, но полосы
                     LIFE/SOUL и цифры EXP/SMASH ещё требуют настройки

Пещера TITLE размещается динамически в самой большой свободной (нулевой)
области .text — это позволяет сосуществовать с widescreen-патчем и другими
модами, которые тоже используют свободное место.  IBG-пещера фиксирована
(0x5335D0) и другими модами не используется.

Патчер идемпотентный, умеет откатывать только свои правки (по сайдкару
с исходными байтами) и делать полный бэкап.

CLI:
  X4TexturesPatcher.exe --exe PATH --apply
  X4TexturesPatcher.exe --exe PATH --revert
  X4TexturesPatcher.exe --exe PATH --check

Без аргументов открывается окно.
"""
from __future__ import annotations

import json
import os
import struct
import sys
from pathlib import Path

APP_TITLE = "Chaos Legion — X4 Textures Patcher"
DEFAULT_EXE = os.environ.get("CHAOSLEGION_EXE", "ChaosLegion.exe")
IB = 0x400000

# --- IBG (фиксированные адреса) --------------------------------------------
IBG_HOOK_OFF = 0x0E210
IBG_HOOK_OLD = bytes.fromhex("8d541ef88d442ff8")
IBG_HOOK_NEW = bytes.fromhex("e9bb531200909090")
IBG_CAVE_OFF = 0x1335D0
IBG_CAVE_OLD = bytes([0xCC]) * 19
IBG_CAVE_NEW = bytes.fromhex(
    "c1eb02" "c1ed02" "8d541ef8" "8d442ff8" "e935acedff")

# --- TITLE + GAMEOVER (динамическая пещера) --------------------------------
TITLE_HOOK_OFF = 0x02D642
TITLE_HOOK_OLD = bytes.fromhex("5e83c408c3")
TITLE_SIG = bytes.fromhex("8d86208998ff")   # lea eax,[esi-0x6776E0]
OBJ_LO = 0x6776E0
OBJ_HI = 0x6779D8
TITLE_CONST_OFF = 0x40                      # константа 0.25 после рутины

EXP_OFFSET = 0x1BBF24
EXP_VALUE = 2_500_000
EXP_NAME = "EXP-fix (2 500 000)"

# --- Widescreen: центрирование списка уровней ------------------------------
# Константы сдвига 2D-вершин в пещере 0x5A45D0.
# 0x590564 оставляем стоковым (240) -- это общий фон/сцена.
WS_LEVEL_NAME = "Центрирование списка уровней (widescreen)"
WS_LEVEL_PATCH = {
    0x190574: 15.0,   # VA 0x590574: fsub для 0x5B82C4 / fadd для 0x5B82C8
    0x190578: 255.0,  # VA 0x590578: fadd для 0x5B82CC
}

# --- COCK UV×4 (экспериментальный профиль, по умолчанию выключен) -------------
# Только UV из спрайтовой таблицы [esi+0]/[esi+4]/[esi+8]/[esi+0xC].
# Экранные координаты ([esp+...]) НЕ трогаем: они давали элементы крупнее.
COCK_UV_NAME = "COCK UV×4 (панель, полосы LIFE/SOUL с каймой, цифры)"
COCK_UV_VA = (
    0x411763, 0x411798, 0x4117CF, 0x4117DC,  # 0x4116E0 (панель)
    0x4119B7, 0x4119C4, 0x411A01, 0x411A0E,  # 0x411830 (LIFE/SOUL/EXP/SMASH-спрайты)
    0x41012E, 0x410173, 0x4101B8,            # 0x40FEE0 (UV полосы LIFE)
    0x411224, 0x411258, 0x41129B, 0x4112AB,  # 0x411150 (кайма/трек SOUL, тайлы)
    0x411439, 0x411449, 0x41148D, 0x41149D,  # 0x411320 (тайлы полосы легионеров)
    0x411D62, 0x411D7F,                      # 0x411A70 (диск/ободок панели)
    0x4132FA, 0x413307, 0x41335F, 0x41336C,  # 0x412FD0 (рендер цифр) UV-сайты
    0x4133B2, 0x4133C7,
    0x41342E, 0x41343B, 0x41347F, 0x41348F,
)
COCK_UV_OLD = bytes.fromhex("d80d28145900")
COCK_UV_NEW = bytes.fromhex("d80d64145900")

SIDECAR_SUFFIX = ".x4patch.json"
BACKUP_SUFFIX = ".x4bak"

TEXT_LO, TEXT_HI = 0x1000, 0x191000


# --- построение рутины TITLE ----------------------------------------------
def build_title_routine(cave_va: int, const_va: int) -> bytes:
    c = bytearray()
    c += b"\x8d\x86" + struct.pack("<i", -OBJ_LO)        # lea eax,[esi-0x6776E0]
    c += b"\x3d" + struct.pack("<I", OBJ_HI - OBJ_LO)    # cmp eax,0x2F8
    jae = len(c)
    c += b"\x73\x00"                                      # jae skip
    c += b"\xd9\x46\x28"                                  # fld  [esi+0x28]
    c += b"\xd8\x66\x04"                                  # fsub [esi+4]
    c += b"\xd8\x0d" + struct.pack("<I", const_va)        # fmul [c25]
    c += b"\xd8\x46\x04"                                  # fadd [esi+4]
    c += b"\xd9\x5e\x28"                                  # fstp [esi+0x28]
    c += b"\xd9\x46\x2c"                                  # fld  [esi+0x2C]
    c += b"\xd8\x66\x08"                                  # fsub [esi+8]
    c += b"\xd8\x0d" + struct.pack("<I", const_va)        # fmul [c25]
    c += b"\xd8\x46\x08"                                  # fadd [esi+8]
    c += b"\xd9\x5e\x2c"                                  # fstp [esi+0x2C]
    skip = len(c)
    c[jae + 1] = (skip - (jae + 2)) & 0xFF
    c += TITLE_HOOK_OLD                                   # pop esi; add esp,8; ret
    return bytes(c)


def find_free(data: bytes, need: int) -> tuple[int, int] | None:
    """Самый большой нулевой прогон в .text (файловый офсет, длина)."""
    best = None
    i = TEXT_LO
    while i < TEXT_HI:
        if data[i] == 0:
            j = i
            while j < TEXT_HI and data[j] == 0:
                j += 1
            if j - i >= need and (best is None or (j - i) > best[1]):
                best = (i, j - i)
            i = j
        else:
            i += 1
    return best


def title_target(data: bytes) -> int | None:
    """Куда указывает хук TITLE, если он есть (файловый офсет пещеры)."""
    if data[TITLE_HOOK_OFF] != 0xE9:
        return None
    rel = struct.unpack_from("<i", data, TITLE_HOOK_OFF + 1)[0]
    tgt_va = (TITLE_HOOK_OFF + IB) + 5 + rel
    off = tgt_va - IB
    if 0 <= off < len(data) and data[off:off + 6] == TITLE_SIG:
        return off
    return None


# --- состояние -------------------------------------------------------------
def _state_path(exe: Path) -> Path:
    return exe.with_name(exe.name + SIDECAR_SUFFIX)


def _backup_path(exe: Path) -> Path:
    return exe.with_name(exe.name + BACKUP_SUFFIX)


def check(data: bytes) -> dict:
    ibg = (data[IBG_HOOK_OFF:IBG_HOOK_OFF + len(IBG_HOOK_NEW)] == IBG_HOOK_NEW
           and data[IBG_CAVE_OFF:IBG_CAVE_OFF + len(IBG_CAVE_NEW)] == IBG_CAVE_NEW)
    title = title_target(data) is not None
    exp = struct.unpack_from("<I", data, EXP_OFFSET)[0] == EXP_VALUE
    wslevel = all(struct.unpack_from("<f", data, off)[0] == val
                  for off, val in WS_LEVEL_PATCH.items())
    cockuv = all(data[va - IB:va - IB + len(COCK_UV_NEW)] == COCK_UV_NEW
                 for va in COCK_UV_VA)
    return {"ibg": ibg, "title": title, "exp": exp,
            "wslevel": wslevel, "cockuv": cockuv}


# --- применение / откат ----------------------------------------------------
def apply(exe: Path, enabled: set[str], log=print) -> bool:
    if not exe.exists():
        log(f"Нет файла: {exe}")
        return False
    data = bytearray(exe.read_bytes())

    state = {}
    sp = _state_path(exe)
    if sp.exists():
        try:
            state = json.loads(sp.read_text(encoding="utf-8"))
        except Exception:
            state = {}

    changed = False

    if "ibg" in enabled:
        for off, old, new, key in (
                (IBG_HOOK_OFF, IBG_HOOK_OLD, IBG_HOOK_NEW, "hook"),
                (IBG_CAVE_OFF, IBG_CAVE_OLD, IBG_CAVE_NEW, "cave")):
            state.setdefault("ibg", {})[key] = old.hex()
            cur = bytes(data[off:off + len(new)])
            if cur == new:
                continue
            if cur != old:
                log(f"  !! IBG: {off:#x} неожиданные байты {cur.hex(' ')} — пропуск")
                continue
            data[off:off + len(new)] = new
            changed = True
            log(f"  IBG: {off:#x} записано {new.hex(' ')}")

    if "title" in enabled:
        state.setdefault("title", {})["hook"] = TITLE_HOOK_OLD.hex()
        cur = bytes(data[TITLE_HOOK_OFF:TITLE_HOOK_OFF + 5])
        already = title_target(data)
        if already is not None:
            log("  TITLE+GAMEOVER: уже применён")
        elif cur != TITLE_HOOK_OLD:
            log(f"  !! TITLE: 0x2D642 неожиданные байты {cur.hex(' ')} — пропуск")
        else:
            need = TITLE_CONST_OFF + 4
            free = find_free(data, need)
            if free is None:
                log("  !! TITLE: нет свободного места в .text")
            else:
                cave_off, _ln = free
                cave_va = cave_off + IB
                const_va = cave_va + TITLE_CONST_OFF
                routine = build_title_routine(cave_va, const_va)
                blob = bytearray(routine) + bytes(TITLE_CONST_OFF - len(routine) + 4)
                struct.pack_into("<f", blob, TITLE_CONST_OFF, 0.25)
                state["title"]["cave_off"] = cave_off
                state["title"]["cave_old"] = bytes(data[cave_off:cave_off + len(blob)]).hex()
                data[cave_off:cave_off + len(blob)] = blob
                data[TITLE_HOOK_OFF:TITLE_HOOK_OFF + 5] = (
                    b"\xe9" + struct.pack("<i", cave_va - (TITLE_HOOK_OFF + IB + 5)))
                changed = True
                log(f"  TITLE+GAMEOVER: пещера {cave_va:#x}, хук 0x2D642")

    if "exp" in enabled:
        cur = struct.unpack_from("<I", data, EXP_OFFSET)[0]
        if cur != EXP_VALUE:
            state.setdefault("exp", {})["orig"] = cur
            struct.pack_into("<I", data, EXP_OFFSET, EXP_VALUE)
            changed = True
            log(f"  {EXP_NAME}: 0x1BBF24 {cur} -> {EXP_VALUE}")

    if "wslevel" in enabled:
        node = state.setdefault("wslevel", {})
        if all(struct.unpack_from("<f", data, off)[0] == val
               for off, val in WS_LEVEL_PATCH.items()):
            log(f"  {WS_LEVEL_NAME}: уже применён")
        else:
            for off, val in WS_LEVEL_PATCH.items():
                va = off + IB
                cur = struct.unpack_from("<f", data, off)[0]
                node.setdefault(str(off), cur)
                struct.pack_into("<f", data, off, val)
                changed = True
                log(f"  {WS_LEVEL_NAME}: {va:#x} {cur} -> {val}")

    if "cockuv" in enabled:
        node = state.setdefault("cockuv", {})
        for va in COCK_UV_VA:
            off = va - IB
            key = hex(off)
            cur = bytes(data[off:off + len(COCK_UV_NEW)])
            if cur == COCK_UV_NEW:
                continue
            if cur != COCK_UV_OLD:
                log(f"  !! COCK UV: {va:#x} неожиданные байты {cur.hex(' ')} — пропуск")
                continue
            node.setdefault(key, COCK_UV_OLD.hex())
            data[off:off + len(COCK_UV_NEW)] = COCK_UV_NEW
            changed = True
            log(f"  COCK UV: {va:#x} записано {COCK_UV_NEW.hex(' ')}")

    sp.write_text(json.dumps(state, indent=1), encoding="utf-8")
    if not changed:
        log("Все выбранные патчи уже применены.")
        return True

    bp = _backup_path(exe)
    if not bp.exists():
        bp.write_bytes(exe.read_bytes())
        log(f"  бэкап: {bp}")

    exe.write_bytes(data)
    log("Готово.")
    return True


def revert_wslevel(exe: Path, log=print) -> bool:
    """Откатить только центрирование уровней, не трогая остальные патчи."""
    sp = _state_path(exe)
    if not sp.exists():
        log("Нет сайдкара — откат невозможен.")
        return False
    state = json.loads(sp.read_text(encoding="utf-8"))
    if "wslevel" not in state:
        log(f"  {WS_LEVEL_NAME}: не применён")
        return True
    data = bytearray(exe.read_bytes())
    for off_s, old in state["wslevel"].items():
        struct.pack_into("<f", data, int(off_s), old)
    state.pop("wslevel")
    exe.write_bytes(data)
    sp.write_text(json.dumps(state, indent=1), encoding="utf-8")
    log(f"  {WS_LEVEL_NAME}: восстановлено (остальные патчи не тронуты)")
    return True


def revert(exe: Path, log=print) -> bool:
    sp = _state_path(exe)
    if not sp.exists():
        log("Нет сайдкара — откат невозможен.")
        return False
    state = json.loads(sp.read_text(encoding="utf-8"))
    data = bytearray(exe.read_bytes())

    if "ibg" in state:
        data[IBG_HOOK_OFF:IBG_HOOK_OFF + len(IBG_HOOK_OLD)] = bytes.fromhex(
            state["ibg"]["hook"])
        data[IBG_CAVE_OFF:IBG_CAVE_OFF + len(IBG_CAVE_OLD)] = bytes.fromhex(
            state["ibg"]["cave"])
        log("  IBG: восстановлено")
    if "title" in state:
        data[TITLE_HOOK_OFF:TITLE_HOOK_OFF + 5] = bytes.fromhex(state["title"]["hook"])
        co = state["title"].get("cave_off")
        if co is not None:
            old = bytes.fromhex(state["title"]["cave_old"])
            data[co:co + len(old)] = old
        log("  TITLE+GAMEOVER: восстановлено")
    if "exp" in state:
        struct.pack_into("<I", data, EXP_OFFSET, state["exp"]["orig"])
        log(f"  {EXP_NAME}: восстановлено {state['exp']['orig']}")
    if "wslevel" in state:
        for off_s, old in state["wslevel"].items():
            struct.pack_into("<f", data, int(off_s), old)
        log(f"  {WS_LEVEL_NAME}: восстановлено")
    if "cockuv" in state:
        for off_s, old in state["cockuv"].items():
            off = int(off_s, 0)
            data[off:off + len(COCK_UV_OLD)] = bytes.fromhex(old)
        log(f"  {COCK_UV_NAME}: восстановлено")

    exe.write_bytes(data)
    sp.unlink(missing_ok=True)
    log("Откат выполнен.")
    return True


# --- CLI -------------------------------------------------------------------
def _cli(argv) -> int:
    exe = Path(DEFAULT_EXE)
    mode = None
    with_exp = True
    with_wslevel = False  # по умолчанию выключено: сдвигает и другие элементы UI
    with_cockuv = False   # по умолчанию выключено: 1-2 элемента ещё не на месте
    args = list(argv)
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--exe" and i + 1 < len(args):
            exe = Path(args[i + 1]); i += 2; continue
        if a == "--revert-wslevel":
            mode = "revert_wslevel"; i += 1; continue
        if a in ("--apply", "--revert", "--check"):
            mode = a[2:]; i += 1; continue
        if a == "--no-exp":
            with_exp = False; i += 1; continue
        if a == "--wslevel":
            with_wslevel = True; i += 1; continue
        if a == "--cockuv":
            with_cockuv = True; i += 1; continue
        i += 1
    if mode is None:
        return -1
    if not exe.exists():
        print("Нет файла:", exe)
        return 2
    if mode == "check":
        st = check(exe.read_bytes())
        print(f"  IBG 4x: {'ПРИМЕНЁН' if st['ibg'] else 'нет'}")
        print(f"  TITLE+GAMEOVER 4x: {'ПРИМЕНЁН' if st['title'] else 'нет'}")
        print(f"  {EXP_NAME}: {'ПРИМЕНЁН' if st['exp'] else 'нет'}")
        print(f"  {WS_LEVEL_NAME}: {'ПРИМЕНЁН' if st['wslevel'] else 'нет'}")
        print(f"  {COCK_UV_NAME}: {'ПРИМЕНЁН' if st['cockuv'] else 'нет'}")
        return 0
    if mode == "apply":
        en = {"ibg", "title"} | ({"exp"} if with_exp else set()) | (
            {"wslevel"} if with_wslevel else set()) | (
            {"cockuv"} if with_cockuv else set())
        return 0 if apply(exe, en) else 1
    if mode == "revert":
        return 0 if revert(exe) else 1
    if mode == "revert_wslevel":
        return 0 if revert_wslevel(exe) else 1
    return -1


# --- GUI -------------------------------------------------------------------
def _gui() -> int:
    import tkinter as tk
    from tkinter import filedialog, ttk

    root = tk.Tk()
    root.title(APP_TITLE)
    root.geometry("640x480")

    exe_var = tk.StringVar(value=DEFAULT_EXE if Path(DEFAULT_EXE).exists() else "")
    v_ibg = tk.BooleanVar(value=True)
    v_title = tk.BooleanVar(value=True)
    v_exp = tk.BooleanVar(value=True)
    v_wslevel = tk.BooleanVar(value=False)  # экспериментальный патч, по умолчанию выключен
    v_cockuv = tk.BooleanVar(value=False)   # COCK UV×4: ещё не доведен до конца

    top = ttk.Frame(root, padding=8)
    top.pack(fill="x")
    ttk.Label(top, text="ChaosLegion.exe:").pack(side="left")
    ttk.Entry(top, textvariable=exe_var).pack(side="left", fill="x", expand=True, padx=6)

    def browse():
        p = filedialog.askopenfilename(
            title="Выбери ChaosLegion.exe",
            filetypes=[("Executable", "*.exe"), ("Все файлы", "*.*")])
        if p:
            exe_var.set(p)
            do_check()

    ttk.Button(top, text="Обзор…", command=browse).pack(side="left")

    mid = ttk.LabelFrame(root, text="Патчи", padding=8)
    mid.pack(fill="x", padx=8)
    ttk.Checkbutton(mid, text="IBG 4x (позиции фона)", variable=v_ibg).pack(anchor="w")
    ttk.Checkbutton(mid, text="TITLE + GAMEOVER 4x (размер квада)",
                    variable=v_title).pack(anchor="w")
    ttk.Checkbutton(mid, text=EXP_NAME, variable=v_exp).pack(anchor="w")
    ttk.Checkbutton(mid, text=WS_LEVEL_NAME, variable=v_wslevel).pack(anchor="w")
    ttk.Checkbutton(mid, text=COCK_UV_NAME, variable=v_cockuv).pack(anchor="w")

    log = tk.Text(root, height=14, wrap="word")
    log.pack(fill="both", expand=True, padx=8, pady=6)

    def out(msg):
        log.insert("end", str(msg) + "\n")
        log.see("end")
        root.update_idletasks()

    def target() -> Path:
        return Path(exe_var.get())

    def do_check():
        log.delete("1.0", "end")
        exe = target()
        if not exe.exists():
            out("Нет файла: " + str(exe)); return
        st = check(exe.read_bytes())
        out(f"  IBG 4x: {'ПРИМЕНЁН' if st['ibg'] else 'нет'}")
        out(f"  TITLE + GAMEOVER 4x: {'ПРИМЕНЁН' if st['title'] else 'нет'}")
        out(f"  {EXP_NAME}: {'ПРИМЕНЁН' if st['exp'] else 'нет'}")
        out(f"  {WS_LEVEL_NAME}: {'ПРИМЕНЁН' if st['wslevel'] else 'нет'}")
        out(f"  {COCK_UV_NAME}: {'ПРИМЕНЁН' if st['cockuv'] else 'нет'}")

    def do_apply():
        log.delete("1.0", "end")
        en = set()
        if v_ibg.get():
            en.add("ibg")
        if v_title.get():
            en.add("title")
        if v_exp.get():
            en.add("exp")
        if v_wslevel.get():
            en.add("wslevel")
        if v_cockuv.get():
            en.add("cockuv")
        out("Применяю патчи…")
        try:
            apply(target(), en, out)
        except PermissionError:
            out("Ошибка: файл занят (закрой игру) или нет прав.")
        except Exception as e:  # noqa: BLE001
            out(f"Ошибка: {e}")
        out("--- состояние ---")
        do_check()

    def do_revert():
        log.delete("1.0", "end")
        out("Откатываю…")
        try:
            revert(target(), out)
        except PermissionError:
            out("Ошибка: файл занят (закрой игру) или нет прав.")
        except Exception as e:  # noqa: BLE001
            out(f"Ошибка: {e}")
        out("--- состояние ---")
        do_check()

    btns = ttk.Frame(root, padding=8)
    btns.pack(fill="x")
    ttk.Button(btns, text="Проверить", command=do_check).pack(side="left")
    ttk.Button(btns, text="Применить", command=do_apply).pack(side="left", padx=6)
    ttk.Button(btns, text="Откатить", command=do_revert).pack(side="left")

    out(APP_TITLE)
    out("Выбери exe игры и нажми «Применить».")
    out("Пещера TITLE ставится в свободную область — совместимо с widescreen.")
    do_check()
    root.mainloop()
    return 0


def main() -> int:
    rc = _cli(sys.argv[1:])
    if rc >= 0:
        return rc
    return _gui()


if __name__ == "__main__":
    sys.exit(main())
