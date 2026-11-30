# Chaos Legion Remaster — инструменты правки

Набор утилит для разбора и модификации PC-версии **Chaos Legion** (Capcom, 2003).
Разведка форматов — в [`docs/FORMAT-NOTES.md`](docs/FORMAT-NOTES.md).

## Установка

Нужен Python 3.10+; для работы с текстурами — Pillow:

```powershell
pip install pillow
```

Запуск: `python -m cltools <команда>` (из корня проекта).

## Команды

### Таблица опыта легионов в .exe

```powershell
python -m cltools exp table  <exe> [--start 0x1BBDB0 --end 0x1BC160]
python -m cltools exp apply  <exe> --profile jp [--out new.exe] [--no-rename]
python -m cltools exp check  <exe>
python -m cltools exp fix    <exe> [--out new.exe]
python -m cltools exp diff   <exe_a> <exe_b>
```

* Регион таблицы: `0x001BBDB0..0x001BC15F`, значения — int32 LE.
* Профили: `original` (сток) и `jp` (значения JP-ребаланса, получены точным
  диффом exe). В `jp` значение `0x1BBF24` **исправлено** на `2 500 000` —
  в выпущенном ребалансе там ошибочно `19 277 216` (недоработка патча).
* `apply` без `--out` пишет на месте и делает `.bak`.
* Профиль `jp` также переименовывает гребень `ULTIMATE CREST` → `THANATOS CREST`
  (`0x001BC194`).
* `check` предупреждает о ошибочном значении `0x1BBF24` в готовом exe,
  `fix` — исправляет его на месте.

### Файлы ALG (эффекты / камера / дроп)

```powershell
python -m cltools alg info   <file>
python -m cltools alg dump   <file> <start> [--len 0x100] [--type u8|u16|u32|i32|f32]
python -m cltools alg get    <file> <offset> [--type u32]
python -m cltools alg set    <file> <offset> <value> [--type u32] [--out new]
python -m cltools alg export <file> --out map.json --range 0x4900:0x4B00:f32
python -m cltools alg import <file> map.json [--out new]
```

Известные регионы `P00.ALG`: эффекты удара `0x3F0..0x4BF`, дроп опыта/душ
`0x2D60..0x4D6F`, камера `0x4900..0x4AFF`.

### Текстуры

```powershell
python -m cltools tex stats   <dir>
python -m cltools tex to-png  <file.tga | dir>
python -m cltools tex to-tga  <file.png> <file.tga> [--bpp 8|24|32] [--rle]
python -m cltools tex upscale <in.tga> <out.tga> [--scale 2] [--mode nearest|bilinear|lanczos] [--diagnostic]
python -m cltools tex upscale-embedded <file.cpc> <offset> [--scale 2] [--mode lanczos] [--out new.cpc]
python -m cltools tex batch-embedded <indir> <outdir> [--scale 2] [--pattern *.cpc]
python -m cltools tex ai-tga <in.tga> <out.tga> [--scale 2|3|4] [--model ...]
python -m cltools tex ai-embedded <file.cpc> <offset> [--scale 2|3|4] [--model ...] [--out new.cpc]
python -m cltools tex ai-batch <indir> <outdir> [--scale 2|3|4] [--pattern *.cpc]
python -m cltools tex extract <file.cpc | file.pac> <outdir>
python -m cltools tex inject  <file> <offset> <file.tga> [--out new]
```

* «Сырые» текстуры игры (2446 шт. в `TIM\` и `IHT\`) — обычные TGA; заменяются
  напрямую с сохранением формата/размера.
* Модели `.cpc` и архивы `.pac` содержат **встроенные TGA** — `extract` их
  вынимает, `inject` возвращает на место (только тот же размер).
* `to-tga` автоматически убирает 26-байтовый footer TGA 2.0, который добавляет
  Pillow, чтобы размер совпал с оригиналом.
* `upscale` увеличивает TGA, **сохраняя формат** (8-бит палитру / 32-бит).
  `--diagnostic` кладёт оригинал в левый-верхний угол, остальное заливает
  ярко-розовым — так видно, показывает ли игра всё изображение или только
  исходный фрагмент.
* `ai-*` — **нейросетевой** апскейл через Real-ESRGAN (ncnn-vulkan),
  бинарник и модели в `tools\realesrgan\`. Даёт реальные детали, в отличие от
  интерполяции (`upscale`). Требуется Vulkan-совместимая видеокарта.
* Палитровые TGA читаются **собственным декодером** (`textures.decode_tga`),
  потому что Pillow не открывает часть таких файлов игры.

### Размеры UI-текстур в exe

```powershell
python -m cltools uitex list <exe> [--filter IBG]
python -m cltools uitex set  <exe> <name> <w> <h> [--out new.exe]
```

Часть UI-текстур (`TIM\INTER\IBG*_08` и др.) берёт размер **из таблицы в exe**
(`0x5B1D90`, запись 20 байт: `name_ptr, ?, ?, u16 w, u16 h, u8 log2w, u8 log2h`).
Поэтому их апскейл обрезается — нужно поправить `w/h` в таблице (`uitex set`).
У текстур `TIM\COCK\*` такой таблицы нет — их размер берётся из заголовка TGA.

## Рендер-бэкенд: Vulkan / dgVoodoo

```powershell
python -m cltools vulkan status
python -m cltools vulkan on                  # DXVK-форк (пост-эффекты)
python -m cltools vulkan on --variant release # стоковый DXVK v3.2
python -m cltools vulkan off                 # dgVoodoo
python -m cltools vulkan launcher            # (пере)создать run-vulkan.bat
python -m cltools vulkan update --d3d8 <build32/src/d3d8/d3d8.dll> --d3d9 <build32/src/d3d9/d3d9.dll>
```

То же самое в GUI — вкладка **Renderer**. Бинарники хранятся в
`<game>/render-backends/`, текущий режим и хеши — в `last-switch.json`.
Переключение запрещено, пока игра запущена. Полные инструкции, план по XeSS и
список заготовок для рекомпиляции: [`docs/VULKAN-AND-XESS.md`](docs/VULKAN-AND-XESS.md).

## Сборка exe

```powershell
pip install pyinstaller
python -m PyInstaller --noconfirm --clean --onefile --windowed ^
    --name ChaosLegionTools --paths . --collect-submodules cltools packaging\launcher_gui.py
python -m PyInstaller --noconfirm --clean --onefile --console ^
    --name ChaosLegionCLI --paths . --collect-submodules cltools packaging\launcher_cli.py
```

Результат — в `dist\`: `ChaosLegionTools.exe` (GUI) и `ChaosLegionCLI.exe` (CLI).

### Модели .cpc
```powershell
python -m cltools cpc info <file.cpc>
python -m cltools cpc tex  <file.cpc>
python -m cltools cpc obj  <file.cpc> <out.obj> [--section 0x21140]
```

`info` — счётчики, таблица офсетов, секции. `tex` — встроенные TGA.
`obj` — эвристический экспорт float-троек как точек (не полноценная геометрия;
точный разбор вершин требует Ghidra).

## Проверено

* `exp apply --profile jp` даёт файл, идентичный `ChaosLegion_JP_Rebalance.exe`
  во всём регионе опыта.
* Цикл текстур: `extract` → PNG → TGA → `inject` сохраняет размер файла и
  повторно извлекается корректно (`y000.cpc`, 256×256, offset `0x90B80`).

## GUI

```powershell
python -m cltools.gui
```

Вкладки: **EXP (exe)** — таблица опыта с правкой по двойному клику, профили,
кнопка `Fix 0x1BBF24`, дифф; **ALG** — hex + типизированные get/set и
экспорт/импорт JSON; **Textures** — извлечение/замена встроенных и «сырых» TGA,
превью, пакетная конвертация; **Models (.cpc)** — счётчики, секции, текстуры;
**Renderer** — включение Vulkan (DXVK) / dgVoodoo и генерация `run-vulkan.bat`.

## Известные ограничения

* Секции `.cpc` содержат «запечённые» указатели (`0x0C30xxxx`) — полный разбор
  геометрии/скелета требует Ghidra.
* Формат секций `.ALG` (заголовок/таблица указателей) не декодирован до конца;
  редактор работает с диапазонами и типизированными значениями.
* Увеличение разрешения текстуры игра не принимает (см. `docs/FORMAT-NOTES.md`,
  раздел «Разрешение текстур») — движок использует фиксированные размеры/страницы.
