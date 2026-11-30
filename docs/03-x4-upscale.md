# Трек 3 — честный 4× апскейл текстур

## Цель

Увеличить «сырые» TIM/TGA-текстуры в 4× **без** обрезки и без «upscale + возврат
разрешения», сохранив размер элементов на экране. Движок выводит размеры квадов из
размеров текстуры, поэтому одних новых TGA недостаточно — нужны патчи exe/таблиц.

## Проверенное состояние

- `TIM\TITLE`, `TIM\OPT`, `TIM\GAMEOVER` — 4× подтверждено визуально в рабочей копии.
- `TIM\INTER`: `IBG*` — 4×, остальное — как было.
- `TIM\COCK` — сток 1× (эксперимент откачен); UV-патч требует доводки.
- Патчи exe: IBG (деление позиций на 4), TITLE+GAMEOVER (деление размера квада на 4),
  EXP-fix; центрирование списка уровней — опционально и по умолчанию выключено.

Детали адресов, байтов и cave-раскладок — в
[`x4/docs/UPSCALE-4X-HANDOFF.md`](../x4/docs/UPSCALE-4X-HANDOFF.md). Это game-derived
данные: сверяйте их со своей версией exe.

## Ключевое правило конвертера

Обычный `folder_4x.py` **не годится**: он пересобирает адаптивную палитру и ставит
`desc=0x20`, теряя alpha палитры и origin bit. Нужно:

1. декодировать исходный TGA через `x4/cltools/textures.py`;
2. апскейлить RGBA через Upscayl `ultrasharp-4x`;
3. для палитровых — сопоставить каждый пиксель с **исходной** палитрой с весом alpha
   (`ALPHA_WEIGHT_SQ=16`, int32 distance);
4. записать TGA с исходной палитрой, `desc`, `clen`, размерами ×4;
5. верифицировать: палитра/desc совпадают, размеры ×4.

## Команды

```powershell
$env:UPSCAYL_BIN = '<upscayl>\bin\upscayl-bin.exe'
$env:UPSCAYL_MODELS = '<upscayl>\models'

python x4/tools/upscale4x_palette.py <src_dir> <out_dir> [NAME ...]
python x4/tools/verify4x.py <src_dir> <out_dir>
python x4/tools/x4_patcher.py --exe <your-exe> --check
python x4/tools/x4_patcher.py --exe <your-exe> --apply
python x4/tools/x4_patcher.py --exe <your-exe> --revert
```

Файлы `title_4x_palette.py` и `verify4x.py` в staging-версии всё ещё могут содержать
примеры путей; перед публикацией они должны использовать CLI/env. Скрипт
`x4_patcher.py` делает бэкап и сайдкар и идемпотентен.

## Acceptance

- Размер elements on screen не меняется; нет обрезки в левый верхний угол.
- Палитра, alpha, `desc`, `cmap_bits` и `clen` сохранены; 32-bit TGA — BGRA.
- `--check` после `--apply` показывает ожидаемый набор патчей; `--revert` восстанавливает exe.
- Визуальную проверку делает человек.
- Никакие TGA/CPC/PAC/EXE из игры не добавляются в репозиторий.
