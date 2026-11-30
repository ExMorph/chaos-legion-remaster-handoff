"""Текстуры: TGA<->PNG и встроенные TGA в .cpc / .pac.

Все «сырые» текстуры игры — обычные TGA (2405 палитровых 8-бит, 32-бит, RLE).
Модели .cpc и архивы стадий .pac содержат встроенные TGA (подтверждено).
"""
from __future__ import annotations

import io
import os
import struct
import subprocess
import tempfile
from pathlib import Path

try:
    from PIL import Image
except Exception:  # pragma: no cover
    Image = None

TGA_HEADER = 18
_IMG_TYPES = (1, 2, 3, 9, 10, 11)
_BPP = (8, 15, 16, 24, 32)


def tga_size(data: bytes, off: int) -> int | None:
    """Полный размер TGA-блока по офсету или None, если это не TGA."""
    if off + TGA_HEADER > len(data):
        return None
    idlen = data[off]
    cmap_type = data[off + 1]
    img_type = data[off + 2]
    cmap_len = struct.unpack_from("<H", data, off + 5)[0]
    cmap_bits = data[off + 7]
    w, h = struct.unpack_from("<HH", data, off + 12)
    bpp = data[off + 16]

    if cmap_type not in (0, 1) or img_type not in _IMG_TYPES:
        return None
    if bpp not in _BPP or w < 16 or h < 16 or w > 4096 or h > 4096:
        return None
    if cmap_type == 1 and cmap_bits not in (24, 32):
        return None
    if cmap_type == 0 and cmap_bits != 0:
        return None

    header = TGA_HEADER + idlen + (cmap_len * cmap_bits // 8 if cmap_type else 0)
    psize = bpp // 8
    pos = off + header
    total_px = w * h

    if img_type in (1, 2, 3):        # без сжатия
        size = total_px * psize
    else:                             # RLE (9,10,11)
        size = 0
        done = 0
        while done < total_px:
            if pos >= len(data):
                return None
            pkt = data[pos]
            pos += 1
            cnt = (pkt & 0x7F) + 1
            size += 1 + (psize if (pkt & 0x80) else psize * cnt)
            if pkt & 0x80:
                pos += psize
            else:
                pos += psize * cnt
            done += cnt
    end = off + header + size
    if end > len(data):
        return None
    return end - off


def _decodes(data: bytes, off: int, size: int, w: int, h: int) -> bool:
    """Проверка через Pillow: блок действительно декодируется в w x h?"""
    if Image is None:
        return True
    try:
        with Image.open(io.BytesIO(data[off:off + size])) as im:
            im.load()
            return im.size == (w, h)
    except Exception:
        return False


def find_embedded(data: bytes, min_pixels: int = 4096, min_dim: int = 32,
                  verify: bool = True):
    """Найти все встроенные TGA. Возвращает список dict(offset,size,w,h,bpp).

    min_dim/min_pixels отсекают ложные срабатывания (RLE-подобные куски
    геометрии); verify дополнительно проверяет декодирование через Pillow.
    """
    found = []
    off = 0
    n = len(data)
    while off < n - TGA_HEADER:
        size = tga_size(data, off)
        if size:
            w, h = struct.unpack_from("<HH", data, off + 12)
            if (w >= min_dim and h >= min_dim and w * h >= min_pixels
                    and (not verify or _decodes(data, off, size, w, h))):
                found.append({"offset": off, "size": size,
                              "w": w, "h": h, "bpp": data[off + 16],
                              "type": data[off + 2]})
                off += size
                continue
        off += 1
    return found


def extract_embedded(path: str | Path, outdir: str | Path,
                     prefix: str | None = None) -> list[Path]:
    src = Path(path)
    data = src.read_bytes()
    outdir = Path(outdir)
    outdir.mkdir(parents=True, exist_ok=True)
    prefix = prefix or src.stem
    written = []
    for i, t in enumerate(find_embedded(data)):
        blob = data[t["offset"]:t["offset"] + t["size"]]
        dest = outdir / f"{prefix}_{i:02d}_{t['w']}x{t['h']}_{t['bpp']}.tga"
        dest.write_bytes(blob)
        written.append(dest)
    return written


def reinject_embedded(path: str | Path, offset: int, tga_path: str | Path,
                      out: str | Path | None = None):
    """Заменить встроенную TGA на новую (только тот же размер)."""
    src = Path(path)
    data = bytearray(src.read_bytes())
    new = Path(tga_path).read_bytes()
    old_size = tga_size(data, offset)
    if old_size is None:
        raise ValueError(f"нет TGA по офсету {offset:#x}")
    if len(new) != old_size:
        raise ValueError(f"размер не совпадает: было {old_size}, стало {len(new)}. "
                         "Сохраните исходный формат/размер.")
    data[offset:offset + old_size] = new
    dest = Path(out) if out else src
    if out is None:
        src.with_suffix(src.suffix + ".bak").write_bytes(src.read_bytes())
    dest.write_bytes(data)
    return dest


def tga_to_png(tga_path: str | Path, png_path: str | Path | None = None):
    if Image is None:
        raise RuntimeError("нужен Pillow (pip install pillow)")
    src = Path(tga_path)
    dest = Path(png_path) if png_path else src.with_suffix(".png")
    d = decode_tga(src.read_bytes())
    rgba = (d["rgba"] if d["rgba"] is not None
            else _indices_to_rgba(d["indices"], d["palette"]))
    Image.frombytes("RGBA", (d["w"], d["h"]), rgba).save(dest)
    return dest


TGA_FOOTER = b"TRUEVISION-XFILE.\x00"


def strip_tga_footer(data: bytes) -> bytes:
    """Убрать 26-байтовый footer TGA 2.0, если он есть (игра его не ждёт)."""
    if data[-len(TGA_FOOTER):] == TGA_FOOTER:
        return data[:-26]
    return data


def decode_tga(data: bytes) -> dict:
    """Собственный декодер TGA (типы 1/2/3/9/10/11, bpp 8/16/24/32).

    Pillow не читает часть палитровых TGA игры, поэтому разбираем сами.
    Возвращает dict(w, h, palette|None, indices|None, rgba).
    """
    idlen, cmap_type, itype = data[0], data[1], data[2]
    cmap_first, cmap_len, cmap_bits = struct.unpack_from("<HHB", data, 3)
    w, h = struct.unpack_from("<HH", data, 12)
    bpp, desc = data[16], data[17]
    top_left = bool(desc & 0x20)
    pos = TGA_HEADER + idlen

    palette = None
    if cmap_type == 1:
        eb = cmap_bits // 8
        pal = []
        for _ in range(cmap_len):
            e = data[pos:pos + eb]
            pos += eb
            if eb == 4:
                b, g, r, a = e[0], e[1], e[2], e[3]
            elif eb == 3:
                b, g, r, a = e[0], e[1], e[2], 255
            else:
                v = e[0] | (e[1] << 8)
                r = (v >> 10 & 0x1F) * 255 // 31
                g = (v >> 5 & 0x1F) * 255 // 31
                b = (v & 0x1F) * 255 // 31
                a = 255
            pal.append((r, g, b, a))
        palette = pal

    psize = bpp // 8
    n = w * h
    raw = bytearray()
    if itype in (9, 10, 11):
        while len(raw) < n * psize:
            pkt = data[pos]
            pos += 1
            cnt = (pkt & 0x7F) + 1
            if pkt & 0x80:
                px = data[pos:pos + psize]
                pos += psize
                raw += px * cnt
            else:
                raw += data[pos:pos + psize * cnt]
                pos += psize * cnt
    else:
        raw = bytearray(data[pos:pos + n * psize])

    rows = [raw[y * w * psize:(y + 1) * w * psize] for y in range(h)]
    if not top_left:
        rows = rows[::-1]
    body = b"".join(rows)

    if cmap_type == 1 and bpp == 8:
        return {"w": w, "h": h, "palette": palette, "indices": bytes(body),
                "rgba": None}

    rgba = bytearray(n * 4)
    for i in range(n):
        px = body[i * psize:(i + 1) * psize]
        if psize == 4:
            b, g, r, a = px[0], px[1], px[2], px[3]
        elif psize == 3:
            b, g, r = px[0], px[1], px[2]
            a = 255
        else:  # 16-bit
            v = px[0] | (px[1] << 8)
            r = (v >> 10 & 0x1F) * 255 // 31
            g = (v >> 5 & 0x1F) * 255 // 31
            b = (v & 0x1F) * 255 // 31
            a = 255
        rgba[i * 4:i * 4 + 4] = bytes((r, g, b, a))
    return {"w": w, "h": h, "palette": None, "indices": None, "rgba": bytes(rgba)}


def encode_tga(w: int, h: int, *, palette=None, indices=None, rgba=None,
               top_left: bool = True) -> bytes:
    """Собрать несжатый TGA (тип 2 или 1 при наличии палитры)."""
    desc = 0x20 if top_left else 0x00
    if palette is not None and indices is not None:
        cmap_len = len(palette)
        header = struct.pack("<BBBHHBHHHHBB", 0, 1, 1, 0, cmap_len, 32,
                             0, 0, w, h, 8, desc)
        pal = bytearray()
        for r, g, b, a in palette:
            pal += bytes((b, g, r, a))
        pal += bytes(4 * (256 - cmap_len)) if cmap_len < 256 else b""
        rows = [indices[y * w:(y + 1) * w] for y in range(h)]
        if not top_left:
            rows = rows[::-1]
        return header + bytes(pal) + b"".join(rows)
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0,
                         0, 0, w, h, 32, desc)
    rows = [rgba[y * w * 4:(y + 1) * w * 4] for y in range(h)]
    if not top_left:
        rows = rows[::-1]
    return header + b"".join(rows)


def _resize_rgba(rgba: bytes, w: int, h: int, S: int, mode: str) -> bytes:
    if Image is None:
        raise RuntimeError("нужен Pillow (pip install pillow)")
    f = {"nearest": Image.NEAREST, "bilinear": Image.BILINEAR,
         "lanczos": Image.LANCZOS}.get(mode, Image.NEAREST)
    im = Image.frombytes("RGBA", (w, h), rgba).resize((w * S, h * S), f)
    return im.tobytes()


def upscale_tga_bytes(data: bytes, scale: int = 2, mode: str = "nearest",
                      diagnostic: bool = False) -> bytes:
    """Увеличить TGA (в памяти) в `scale` раз, сохранив формат."""
    d = decode_tga(data)
    w, h, S = d["w"], d["h"], scale
    palettized = d["palette"] is not None
    rgba_src = (d["rgba"] if d["rgba"] is not None
                else _indices_to_rgba(d["indices"], d["palette"]))

    if diagnostic:
        out = bytearray(b"\xff\x00\xff\xff" * (w * S * h * S))
        for y in range(h):
            for x in range(w):
                s = (y * w + x) * 4
                o = (y * w * S + x) * 4
                out[o:o + 4] = rgba_src[s:s + 4]
        if palettized:
            idx, pal = _quantize(out, w * S, h * S)
            return encode_tga(w * S, h * S, palette=pal, indices=idx)
        return encode_tga(w * S, h * S, rgba=bytes(out))

    if palettized and mode == "nearest":
        idx = d["indices"]
        big = bytearray(w * S * h * S)
        for y in range(h):
            for x in range(w):
                v = idx[y * w + x]
                for dy in range(S):
                    row = (y * S + dy) * w * S + x * S
                    for dx in range(S):
                        big[row + dx] = v
        return encode_tga(w * S, h * S, palette=d["palette"], indices=bytes(big))

    out = _resize_rgba(rgba_src, w, h, S, mode)
    if palettized:
        idx, pal = _quantize(out, w * S, h * S)
        return encode_tga(w * S, h * S, palette=pal, indices=idx)
    return encode_tga(w * S, h * S, rgba=out)


def upscale_tga(src: str | Path, dst: str | Path, scale: int = 2,
                mode: str = "nearest", diagnostic: bool = False):
    """Увеличить TGA в `scale` раз, сохранив формат (палитру/глубину).

    mode: nearest | bilinear | lanczos. Для палитровых текстур nearest
    сохраняет палитру точно, остальные режимы — ресемплинг + квантование в 256
    цветов.
    diagnostic: оригинал в левом-верхнем углу, остальное — ярко-розовым.
    """
    src, dst = Path(src), Path(dst)
    out = upscale_tga_bytes(src.read_bytes(), scale, mode, diagnostic)
    _write(dst, out)
    d = decode_tga(out)
    bpp = 8 if d["palette"] is not None else 32
    return dst, (d["w"], d["h"]), bpp


def _write(path, data: bytes):
    Path(path).write_bytes(data)
    return data


def _indices_to_rgba(indices: bytes, palette) -> bytes:
    out = bytearray(len(indices) * 4)
    for i, v in enumerate(indices):
        r, g, b, a = palette[v] if v < len(palette) else (0, 0, 0, 255)
        out[i * 4:i * 4 + 4] = bytes((r, g, b, a))
    return bytes(out)


def _quantize(rgba: bytes, w: int, h: int):
    """RGBA -> 8-бит индексы + палитра (через Pillow, если доступен)."""
    if Image is not None:
        im = Image.frombytes("RGBA", (w, h), rgba)
        p = im.convert("P", palette=Image.ADAPTIVE, colors=256)
        pal = p.getpalette() or []
        if len(pal) < 768:
            pal = pal + [0] * (768 - len(pal))
        palette = [(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2], 255)
                   for i in range(256)]
        return p.tobytes(), palette
    # fallback: простая 3-3-2 квантизация
    pal = []
    for i in range(256):
        r = (i >> 5) * 255 // 7
        g = ((i >> 2) & 7) * 255 // 7
        b = (i & 3) * 255 // 3
        pal.append((r, g, b, 255))
    idx = bytes(((rgba[i * 4] >> 5) << 5) | ((rgba[i * 4 + 1] >> 5) << 2)
                | (rgba[i * 4 + 2] >> 6) for i in range(w * h))
    return idx, pal


def png_to_tga(png_path: str | Path, tga_path: str | Path,
               bpp: int = 32, rle: bool = False, strip_footer: bool = True):
    """PNG -> TGA с сохранением исходной глубины/типа (по умолчанию 32-бит)."""
    if Image is None:
        raise RuntimeError("нужен Pillow (pip install pillow)")
    img = Image.open(png_path)
    if bpp == 32:
        img = img.convert("RGBA")
    elif bpp == 24:
        img = img.convert("RGB")
    elif bpp == 8:
        img = img.convert("P")
    img.save(tga_path, format="TGA", rle=rle)
    if strip_footer:
        p = Path(tga_path)
        p.write_bytes(strip_tga_footer(p.read_bytes()))
    return Path(tga_path)


def replace_embedded(path: str | Path, offset: int, new_tga: bytes,
                     out: str | Path | None = None, allow_resize: bool = False):
    """Заменить встроенную TGA. При allow_resize файл может вырасти.

    Безопасно, если TGA — последняя секция контейнера (типично для .cpc).
    """
    src = Path(path)
    data = bytearray(src.read_bytes())
    old = tga_size(data, offset)
    if old is None:
        raise ValueError(f"нет TGA по офсету {offset:#x}")
    if not allow_resize and len(new_tga) != old:
        raise ValueError(f"размер не совпадает: было {old}, стало {len(new_tga)}")
    data = data[:offset] + bytearray(new_tga) + data[offset + old:]
    dest = Path(out) if out else src
    if out is None:
        src.with_suffix(src.suffix + ".bak").write_bytes(src.read_bytes())
    dest.write_bytes(data)
    return dest


def upscale_embedded(path: str | Path, offset: int, out: str | Path | None = None,
                     scale: int = 2, mode: str = "lanczos",
                     diagnostic: bool = False):
    """Увеличить встроенную в контейнер TGA в `scale` раз."""
    data = Path(path).read_bytes()
    old = tga_size(data, offset)
    if old is None:
        raise ValueError(f"нет TGA по офсету {offset:#x}")
    new = upscale_tga_bytes(data[offset:offset + old], scale, mode, diagnostic)
    dest = replace_embedded(path, offset, new, out, allow_resize=True)
    d = decode_tga(new)
    return dest, (d["w"], d["h"])


def batch_upscale_embedded(indir: str | Path, outdir: str | Path, scale: int = 2,
                           mode: str = "lanczos", pattern: str = "*.cpc",
                           tail_tolerance: int = 0x40):
    """Увеличить встроенные текстуры во всех контейнерах папки.

    Размер меняется только у текстуры, лежащей в конце файла (последняя
    секция); иначе файл пропускается. Возвращает список
    (имя, изменено, пропущено, примечание).
    """
    indir, outdir = Path(indir), Path(outdir)
    outdir.mkdir(parents=True, exist_ok=True)
    report = []
    for src in sorted(indir.rglob(pattern)):
        data = bytearray(src.read_bytes())
        texs = find_embedded(data)
        if not texs:
            report.append((src.name, 0, 0, "нет текстур"))
            continue
        last = texs[-1]
        if last["offset"] + last["size"] < len(data) - tail_tolerance:
            report.append((src.name, 0, len(texs), "текстура не последняя"))
            continue
        blob = data[last["offset"]:last["offset"] + last["size"]]
        new = upscale_tga_bytes(bytes(blob), scale, mode)
        data = data[:last["offset"]] + bytearray(new) + data[last["offset"] + last["size"]:]
        (outdir / src.name).write_bytes(data)
        d = decode_tga(new)
        report.append((src.name, 1, len(texs) - 1, f"{d['w']}x{d['h']}"))
    return report


# ---------------------------------------------------- Real-ESRGAN (нейросеть)
ESRGAN_DIR = Path(__file__).resolve().parent.parent / "tools" / "realesrgan"
ESRGAN_EXE = ESRGAN_DIR / "realesrgan-ncnn-vulkan.exe"
AI_MODELS = ["realesrgan-x4plus", "realesrgan-x4plus-anime",
             "realesr-animevideov3-x2", "realesr-animevideov3-x3",
             "realesr-animevideov3-x4"]


def ai_upscale_image(src, dst, scale: int = 4, model: str = "realesrgan-x4plus"):
    """Нейросетевой апскейл изображения через Real-ESRGAN (ncnn-vulkan)."""
    if not ESRGAN_EXE.exists():
        raise RuntimeError(f"не найден Real-ESRGAN: {ESRGAN_EXE}")
    subprocess.run([str(ESRGAN_EXE), "-i", str(src), "-o", str(dst),
                    "-s", str(scale), "-n", model],
                   cwd=str(ESRGAN_DIR), check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return Path(dst)


def _blob_to_png(blob: bytes, png):
    d = decode_tga(blob)
    rgba = (d["rgba"] if d["rgba"] is not None
            else _indices_to_rgba(d["indices"], d["palette"]))
    Image.frombytes("RGBA", (d["w"], d["h"]), rgba).save(png)
    return d


def _png_to_tga_bytes(png, palettized: bool = False) -> bytes:
    img = Image.open(png)
    if palettized:
        p = img.convert("RGB").convert("P", palette=Image.ADAPTIVE, colors=256)
        pal = p.getpalette() or []
        if len(pal) < 768:
            pal = pal + [0] * (768 - len(pal))
        palette = [(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2], 255)
                   for i in range(256)]
        return encode_tga(p.width, p.height, palette=palette, indices=p.tobytes())
    return encode_tga(img.width, img.height, rgba=img.convert("RGBA").tobytes())


def png_to_tga_bytes(png_path: str | Path, palettized: bool = False) -> bytes:
    """PNG -> байты TGA (для замены встроенных текстур)."""
    return _png_to_tga_bytes(png_path, palettized)


def ai_upscale_embedded(path: str | Path, offset: int, out: str | Path | None = None,
                        scale: int = 4, model: str = "realesrgan-x4plus"):
    """Нейросетевой апскейл встроенной текстуры контейнера."""
    data = Path(path).read_bytes()
    old = tga_size(data, offset)
    if old is None:
        raise ValueError(f"нет TGA по офсету {offset:#x}")
    blob = data[offset:offset + old]
    palettized = decode_tga(blob)["palette"] is not None
    with tempfile.TemporaryDirectory() as td:
        pin, pout = Path(td) / "in.png", Path(td) / "out.png"
        _blob_to_png(blob, pin)
        ai_upscale_image(pin, pout, scale, model)
        new = _png_to_tga_bytes(pout, palettized)
    dest = replace_embedded(path, offset, new, out, allow_resize=True)
    d = decode_tga(new)
    return dest, (d["w"], d["h"])


def ai_upscale_tga(src: str | Path, dst: str | Path, scale: int = 4,
                   model: str = "realesrgan-x4plus"):
    """Нейросетевой апскейл обычной TGA (формат сохраняется)."""
    blob = Path(src).read_bytes()
    palettized = decode_tga(blob)["palette"] is not None
    with tempfile.TemporaryDirectory() as td:
        pin, pout = Path(td) / "in.png", Path(td) / "out.png"
        _blob_to_png(blob, pin)
        ai_upscale_image(pin, pout, scale, model)
        new = _png_to_tga_bytes(pout, palettized)
    Path(dst).write_bytes(new)
    d = decode_tga(new)
    return dst, (d["w"], d["h"])


# ---------------------------------------------------- Upscayl (UltraSharp и др.)
UPSCAYL_BIN = Path(os.environ.get("UPSCAYL_BIN", "upscayl-bin.exe"))
UPSCAYL_MODELS_DIR = Path(os.environ.get("UPSCAYL_MODELS", "models"))
UPSCAYL_MODELS = ["ultrasharp-4x", "upscayl-standard-4x", "upscayl-lite-4x",
                  "high-fidelity-4x", "digital-art-4x", "remacri-4x",
                  "ultramix-balanced-4x"]


def upscayl_image(src, dst, model: str = "ultrasharp-4x"):
    """4x-апскейл изображения через Upscayl (ncnn-vulkan)."""
    if not UPSCAYL_BIN.exists():
        raise RuntimeError(f"не найден Upscayl: {UPSCAYL_BIN}")
    if model not in UPSCAYL_MODELS:
        raise ValueError(f"неизвестная модель Upscayl: {model}")
    subprocess.run([str(UPSCAYL_BIN), "-i", str(src), "-o", str(dst),
                    "-m", str(UPSCAYL_MODELS_DIR), "-n", model,
                    "-f", "png", "-c", "0"],
                   cwd=str(UPSCAYL_BIN.parent), check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return Path(dst)


def upscayl_upscale_embedded(path: str | Path, offset: int,
                             out: str | Path | None = None,
                             model: str = "ultrasharp-4x"):
    """Upscayl 4x встроенной TGA контейнера (формат сохраняется)."""
    data = Path(path).read_bytes()
    old = tga_size(data, offset)
    if old is None:
        raise ValueError(f"нет TGA по офсету {offset:#x}")
    blob = data[offset:offset + old]
    palettized = decode_tga(blob)["palette"] is not None
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
        pin, pout = Path(td) / "in.png", Path(td) / "out.png"
        _blob_to_png(blob, pin)
        upscayl_image(pin, pout, model)
        new = _png_to_tga_bytes(pout, palettized)
    dest = replace_embedded(path, offset, new, out, allow_resize=True)
    d = decode_tga(new)
    return dest, (d["w"], d["h"])


def upscayl_upscale_tga(src: str | Path, dst: str | Path,
                        model: str = "ultrasharp-4x"):
    """Upscayl 4x обычной TGA (формат сохраняется)."""
    blob = Path(src).read_bytes()
    palettized = decode_tga(blob)["palette"] is not None
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
        pin, pout = Path(td) / "in.png", Path(td) / "out.png"
        _blob_to_png(blob, pin)
        upscayl_image(pin, pout, model)
        new = _png_to_tga_bytes(pout, palettized)
    Path(dst).write_bytes(new)
    d = decode_tga(new)
    return dst, (d["w"], d["h"])


def ai_batch_embedded(indir: str | Path, outdir: str | Path, scale: int = 4,
                      model: str = "realesrgan-x4plus", pattern: str = "*.cpc",
                      tail_tolerance: int = 0x40):
    """Нейросетевой апскейл встроенных текстур во всех контейнерах папки."""
    indir, outdir = Path(indir), Path(outdir)
    outdir.mkdir(parents=True, exist_ok=True)
    report = []
    for src in sorted(indir.rglob(pattern)):
        data = bytearray(src.read_bytes())
        texs = find_embedded(data)
        if not texs:
            report.append((src.name, "нет текстур"))
            continue
        last = texs[-1]
        if last["offset"] + last["size"] < len(data) - tail_tolerance:
            report.append((src.name, "текстура не последняя"))
            continue
        blob = bytes(data[last["offset"]:last["offset"] + last["size"]])
        try:
            with tempfile.TemporaryDirectory() as td:
                pin, pout = Path(td) / "in.png", Path(td) / "out.png"
                _blob_to_png(blob, pin)
                ai_upscale_image(pin, pout, scale, model)
                new = _png_to_tga_bytes(pout, False)
            data = (data[:last["offset"]] + bytearray(new)
                    + data[last["offset"] + last["size"]:])
            (outdir / src.name).write_bytes(data)
            d = decode_tga(new)
            report.append((src.name, f"{d['w']}x{d['h']}"))
        except Exception as e:  # noqa: BLE001
            report.append((src.name, f"ошибка: {e}"))
    return report


def ai_refine_bytes(blob: bytes, scale: int = 4, model: str = "realesrgan-x4plus",
                    out_bpp: int | None = None) -> bytes:
    """Нейросеть увеличивает, затем возврат к исходному размеру.

    Даёт более чёткую текстуру ТОГО ЖЕ размера — обходит фиксированные
    размеры UI-текстур. out_bpp: 8 (палитра) или 32; по умолчанию как у файла.
    """
    d = decode_tga(blob)
    w, h = d["w"], d["h"]
    with tempfile.TemporaryDirectory() as td:
        pin, pout = Path(td) / "in.png", Path(td) / "out.png"
        _blob_to_png(blob, pin)
        ai_upscale_image(pin, pout, scale, model)
        img = Image.open(pout).resize((w, h), Image.LANCZOS)
        if out_bpp is None:
            out_bpp = 8 if d["palette"] is not None else 32
        if out_bpp == 8:
            p = img.convert("RGB").convert("P", palette=Image.ADAPTIVE, colors=256)
            pal = p.getpalette()
            palette = [(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2], 255)
                       for i in range(256)]
            return encode_tga(w, h, palette=palette, indices=p.tobytes())
        return encode_tga(w, h, rgba=img.convert("RGBA").tobytes())


def ai_refine_tga(src: str | Path, dst: str | Path, scale: int = 4,
                  model: str = "realesrgan-x4plus", out_bpp: int | None = None):
    """AI-уточнение обычной TGA (размер не меняется)."""
    Path(dst).write_bytes(ai_refine_bytes(Path(src).read_bytes(), scale, model,
                                          out_bpp))
    return Path(dst)


def ai_refine_embedded(path: str | Path, offset: int, out: str | Path | None = None,
                       scale: int = 4, model: str = "realesrgan-x4plus",
                       out_bpp: int | None = None):
    """AI-уточнение встроенной текстуры (размер не меняется)."""
    data = Path(path).read_bytes()
    old = tga_size(data, offset)
    if old is None:
        raise ValueError(f"нет TGA по офсету {offset:#x}")
    new = ai_refine_bytes(data[offset:offset + old], scale, model, out_bpp)
    return replace_embedded(path, offset, new, out, allow_resize=False)


def scan_dir(root: str | Path):
    """Статистика TGA по дереву каталогов."""
    import collections
    stats = collections.Counter()
    for p in Path(root).rglob("*.tga"):
        try:
            b = p.read_bytes()
        except OSError:
            continue
        key = (b[2], b[1], b[16], b[7])
        stats[key] += 1
    return stats
