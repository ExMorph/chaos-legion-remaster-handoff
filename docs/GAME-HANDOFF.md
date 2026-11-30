# Chaos Legion renderhook — handoff (29.11.2026)

> Обновление приоритета 29.11.2026: FSR отложен. Сначала замеры и A/B фризов
> с X4-текстурами (`..\docs\PERF-TEST-PLAN.md`, `perf-tests\`), затем нативный
> D3D8→Vulkan бэкенд (`..\docs\NATIVE-VK-BACKEND.md`). Ниже — исторический статус
> рендера/RT; цифры `renderScale=0.67 / FSR=1` в доступных логах не подтверждены.

## Цель
Глубоко модифицировать рендер Chaos Legion (PC) через собственный x86 `d3d8.dll`-прокси
и форк DXVK v3.2. Текущий приоритет: локализация фризов X4 и нативный D3D8→Vulkan;
FSR/upscaling и пост-обработка отложены, RT-тени — экспериментальное направление.
Прокси остаётся x86/`__stdcall`; бэкенд заменяемый (сейчас DXVK, раньше dgVoodoo).

> **Обновление 30.11.2026:** в `renderhook\native-vk\` собран нативный x86
> `d3d8_native.dll` (D3D8 → Vulkan без D3D9/DXVK). В изолированной копии
> `RECOMPILE\game-native-test\` он проходит 60-секундный smoke: swapchain
> 640x500/640x480, 3360 `Present`, без вылетов. Дальше в тот же день проверен
> N2: текстуры/mip/буферы на host-visible Vulkan-памяти, staging
> `DrawPrimitiveUP`, счётчики upload/draw/SetTexture; 60-секундный smoke стабилен
> на 62.5, кроме пачки загрузки ~33 текстур на интервале 3000-го `Present`.
> **N3/N3b реализован 30.11.2026**: минимальный FF-конвейер (FVF `0x1C4`, SPIR-V,
> render pass, pipeline/sampler/descriptor cache), `vkCmdDraw`/`vkCmdDrawIndexed`,
> индексированный путь (`SetStreamSource`/`SetIndices`/буферы), frame time p50/p95/p99
> и VRAM-бюджет. 60-секундный чистый smoke: 3360 Present, `draws=5807 indexed=0
> vertices=33546 skipped=0`, `p50=16.03 ms`, `p95=17.30 ms`, `p99=25.80 ms`,
> `max=214.03 ms`, аллокации 57 MiB при heap 12118/32546 MiB, без вылетов.
> Индексированный путь в этом сценарии не вызывался; stage 1+ пока не рендерится;
> картинку оценивает пользователь.
> Активные `ChaosLegion.exe`, `d3d8.dll`, `d3d8_backend.dll`, `d3d9.dll`
> **не трогались**. Детали: `..\docs\findings\N1-native-vk-smoke.md`,
> `..\docs\findings\N2-native-vk-upload.md`, `..\docs\findings\N3-native-vk-draw.md`.

## Архитектура
```
ChaosLegion.exe
  -> d3d8.dll            x86-прокси (сборка renderhook/build-x86/Release)
  -> d3d8_backend.dll    форк DXVK v3.2 (D3D8-часть)
  -> d3d9.dll            форк DXVK v3.2 (D3D9 + Vulkan WSI/present)
  -> Vulkan (Intel Arc B580)
```
RT-мост — отдельный **x64**-процесс (`rtbridge64/rt_bridge64.exe`), потому что 32-битный
Vulkan ICD не поддерживает ray tracing. Обмен данными — через файлы в каталоге игры.

## Что работает и подтверждено
- Прокси и DXVK собираются и запускаются, игра стартует и идёт в геймплей.
- Цензус рендера: presents ~17707, DrawIndexedPrimitive ~1.24M, DrawPrimitiveUP ~2.17M,
  `textures_set` ~11.8M, RTT 512x512 / 1024x1024.
- Захват геометрии в прокси: `rt_capture.bin` ~1.6 МБ, ~45 000 треугольников в world space.
- Пост-чейн в present-шейдере: color grade, sharpen, FXAA, дешёвый bloom.
  Saturation/contrast/gamma по умолчанию = 1.0 (identity).
- FSR 1.0 EASU порт на GLSL: `DXVK_RENDER_SCALE=0.67` даёт backbuffer 1286x724 при
  swapchain 1920x1080; в логе `renderhook: present params - renderScale=0.67, FSR=1, ...`.
  **Визуальное подтверждение от пользователя ещё не получено.**
- x64 RT-мост: BLAS строится (45 504 треугольника), ray query работает, пишет
  `rt_shadow.bin` 256x192 R8.
- Интеграция `rt_shadow.bin` в present подтверждена численно: с искусственно чёрной
  картой средняя яркость центра кадра 99.9 -> 0.
- Выбор камеры исправлен: прокси выбирает view/proj-пару, под которой рисуется больше
  всего треугольников (раньше бралась последняя пара от fullscreen/UI-прохода).
  Камера стала `origin=(-72,-162,-251)` вместо `(0,0,-1)`; затенено 1438/49152 пикселей.
- Пользователь подтвердил: «какая-то тень есть, но непонятно к чему она привязана».
  => RT-тени **не готовы**, привязка/совмещение систем координат не решены.

## Текущее состояние RT (заморожено, не трогать до отдельной задачи)
- `run-rt-shadow.bat` запускает мост + игру; `DXVK_RT_SHADOW_STRENGTH=1.0` для заметности.
- Лаунчер удаляет `rt_bridge64.exit` перед стартом (иначе мост сразу выходит).
- Мост читает `rt_capture.bin` и `rt_camera.bin`, пишет `rt_shadow.bin` (атомарно через `.tmp`).
- Известные проблемы:
  - тень не привязана к объектам/камере в геймплее однозначно;
  - `rt_camera.bin` — статический снимок камеры, обновляется прокси раз в 30 presents;
  - захваченная геометрия включает треугольники из всех проходов, возможен mismatch систем координат;
  - в `d3d9.dll` оставлены отладочные дампы `rt_vsconst.bin` / `rt_transform.bin`
    (пишутся каждые 60/120 вызовов) — перед релизом убрать или спрятать за env.

## Форматы файлов моста
- `rt_capture.bin`: `u32 magic=0x52485447`, `u32 version=1`, `u32 triangles`, `u32 reserved`,
  затем `triangles*9` float world-space (x,y,z на вершину).
- `rt_camera.bin` (100 байт): `u32 magic=0x31435452` (`RTC1`), `u32 version=1`,
  `u32 frame`, `u32 width`, `u32 height`, `float invViewProj[16]`, `float lightDir[4]`.
  Матрица — D3D row-major `inverse(view*proj)`; в GLSL `mat4(invViewProj)*vec4(ndc,z,1)`
  даёт корректный D3D-unproject (GLSL читает row-major как transpose).
- `rt_camera_debug.txt`: `frame, slot, weight, generations` — диагностика выбора камеры.
- `rt_shadow.bin` (49172 байт): `u32 magic=0x31535452`, `u32 version=1`, `u32 frame`,
  `u32 width=256`, `u32 height=192`, затем `256*192` байт R8.
- `rt_vsconst.bin`, `rt_transform.bin` — временные диагностические дампы DXVK.

## Переменные окружения
- Прокси: `RENDERHOOK_CENSUS`, `RENDERHOOK_RT_CAPTURE`, `RENDERHOOK_RT_MAX_TRIANGLES`,
  `RENDERHOOK_RT_LIGHT=x,y,z`, `RENDERHOOK_RT_WIDTH`, `RENDERHOOK_RT_HEIGHT`.
- DXVK post/FSR: `DXVK_RENDER_SCALE` (0.25..1, не рекомендуется для этой игры),
  `DXVK_FSR_SCALE` (0.25..1, in-shader downsample, backbuffer остаётся native),
  `DXVK_POST_FSR`,
  `DXVK_POST_SATURATION/CONTRAST/GAMMA/SHARPEN/FXAA/BLOOM/BLOOM_THRESHOLD`.
  `DXVK_POST_FSR` имеет смысл только при `DXVK_RENDER_SCALE < 1`.
- DXVK RT: `DXVK_RENDERHOOK_RT=1` (опционально, без него Vulkan как в стоке),
  `DXVK_RT_SHADOW`, `DXVK_RT_SHADOW_STRENGTH`.
- Мост: `RENDERHOOK_RT_MAX_DISTANCE` (default 500), `RENDERHOOK_RT_SHADOW_DARKNESS`
  (default 0.55), `--seconds=N` или файл `rt_bridge64.exit`.

## Сборка
DXVK (branch `renderhook-post`, `<DXVK_SOURCE>`):
```
PATH = <MINGW_TOOLCHAIN>\mingw32\bin;
       <PYTHON_DIR>\Lib\site-packages\ninja\data\bin;
       <GLSLANG_TOOLCHAIN>\bin
ninja -C build32
copy build32\src\d3d8\d3d8.dll     <GAME_COPY>\d3d8_backend.dll
copy build32\src\d3d9\d3d9.dll     <GAME_COPY>\d3d9.dll
```
Прокси: `renderhook\build.bat` (MSVC x86), результат `renderhook\build-x86\Release\d3d8.dll`
копируется в `<GAME_COPY>\d3d8.dll`.
Мост: `rtbridge64\build.bat` (MSVC x64 + glslangValidator), результат
`rtbridge64\rt_bridge64.exe`, `rtbridge64\rt_shadow.spv`.

## Коммиты DXVK (ветка renderhook-post, не запушены)
`6a9fcec` post-chain, `7196c30` FSR EASU, `a3ffb55` BLAS, `89d6184` ray-query smoke,
`cf69b68` диагностика render scale/FSR/RT, `f5715c9` RT-shadow в present + диагностика камеры,
`3925a9d` исправлена константа отрицательного лепестка EASU,
`03a950b` масштабирование `m_srcRect` present-области при `DXVK_RENDER_SCALE < 1`,
`43f12a5` удалено повторное масштабирование viewport/scissor,
`0bb0b8a` POSITION_T/RHW-координаты игры convertятся с native-размерами при
`DXVK_RENDER_SCALE < 1` (иначе fullscreen-блит сцены обрезается до верхнего
левого квадрата и растягивается),
`1958e6c` in-shader downsample+upscale через `DXVK_FSR_SCALE` без изменения
размера backbuffer. FSR в итоге отключён пользователем, рабочий режим — FXAA.

## Лаунчеры
- `run-dxvk.bat` — база без пост-эффектов.
- `run-aa.bat` — **рабочий**: native + FXAA, FSR/render-scale выключены.
- `run-dxvk-post.bat` — тот же рабочий пресент.
- `run-rt-capture.bat`, `run-rt-bl.bat`, `run-rt-shadow.bat` — RT-эксперимент.
- `run-fsr-a/b/c.bat`, `run-fsr-aa.bat`, `run-dxvk-fsr.bat` — ARCHIVED, FSR выключен.

## Откат
- backend: `copy /y d3d8_backend.dxvk-release.bak d3d8_backend.dll`
- прокси: `del d3d8.dll` + `ren d3d8_backend.dll d3d8.dll`
- dgVoodoo: `copy /y d3d8_backend.dgvoodoo.bak d3d8_backend.dll`

## FSR — ИТОГ (29.11.2026): ОТКЛЮЧЕНО, используется обычный FXAA
- Пользователь решил: **обычное сглаживание пока достаточно**, FSR не прижился.
- Рабочий пресент: `run-aa.bat` (и `run-dxvk-post.bat`):
  `DXVK_RENDER_SCALE=1`, `DXVK_FSR_SCALE=0`, `DXVK_POST_FSR=0`,
  `DXVK_POST_FXAA=1`, остальные эффекты 0, цветокоррекция identity.
- Все `run-fsr-*.bat` и `run-dxvk-fsr.bat` перезаписаны в безопасный конфиг с
  пометкой ARCHIVED, чтобы нельзя было случайно запустить stale-настройки
  (в том числе `DXVK_FSR_SCALE=1` / `DXVK_POST_FXAA=2`, с которыми эффект FSR
  был не виден).

### Почему FSR не сработал (для будущей попытки)
1. `DXVK_RENDER_SCALE < 1` (настоящий downscale): игра сама ставит viewport
   в размере уменьшенного backbuffer; двойное масштабирование исправлено
   (`43f12a5`), RHW-координаты приведены к нативным (`0bb0b8a`), но **эффекты
   игры рисуются в верхнем левом квадрате** — у 3D-сцены и эффектов разные
   системы координат. 0.5 — мыло, 0.67 — компромисс, но «не идеально».
2. `DXVK_FSR_SCALE` (`1958e6c`, in-shader downsample без изменения backbuffer):
   эффекты не обрезаются, но визуальный эффект слабо заметен; при 1:1 EASU
   фактически бесполезен (это upscaler, а не AA).
3. RCAS не реализован. XeSS — отдельная задача (нужны бинарники Intel XeSS SDK).

Код FSR оставлен в DXVK и выключен по умолчанию, чтобы не потерять наработки.
Saturation/contrast/gamma по умолчанию = 1.0, не поднимать.

## Модкит: переключатель Vulkan (29.11.2026)
- В `cpc-lab/cltools/renderer.py` добавлено управление бэкендом по SHA-256:
  `python -m cltools vulkan status|on|off|launcher|update`; то же в GUI —
  вкладка **Renderer**. Бинарники лежат в `<game>/render-backends/`,
  журнал переключений — `last-switch.json`.
- `run-vulkan.bat` генерируется модкитом и ставит рабочий пресет: native +
  `DXVK_POST_FXAA=1`, FSR/render-scale выключены, цвет identity, RT выключен.
- Переключение запрещено, пока `ChaosLegion.exe` запущен; dgVoodoo-режим
  паркует DXVK `d3d9.dll` в `render-backends/d3d9.vulkan-backup.dll`.
- Подробные инструкции, план по XeSS и список артефактов для рекомпиляции:
  `cpc-lab/docs/VULKAN-AND-XESS.md`.
- Итог по XeSS: самый простой путь — in-present реализация без смены размера
  backbuffer (визуальный эффект, без FPS); настоящий выигрыш требует сначала
  починить координаты эффектов при `DXVK_RENDER_SCALE < 1`.

## EXE: совместимость-патчи v1.03 + dege texture fix (29.11.2026, восстановлено)
- `<REFERENCE_EXE>` (`<REDACTED_HASH_PREFIX>…`) — пользовательский эталон: официальный
  патч v1.03 + правка dege от порчи текстур на современных GPU. От стока его
  отличают 24 участка / 89 байт: PE-заголовок `0x978`, `0x9E8..0x9EC`, код-кава
  `0xB10..0xB91`, `0x2960`, `0x2CB5`, `0x1104C6`.
- EXE, собранный модкитом в 02:45 (`<REDACTED_HASH_PREFIX>…`), **потерял все 24 правки**:
  widescreen/4×-патчи остались, а compat-правки вернулись к стоку. Манифест
  при этом указывал `sourceSha256 = <REDACTED_HASH_PREFIX>…` (`dante-mod\ChaosLegionX4.exe`),
  где эти правки были, — то есть результат собирался не из заявленного источника.
- Восстановлено точечной вставкой эталонных 89 байт в текущий EXE:
  `ChaosLegion.exe` = `<REDACTED_HASH_PREFIX>…`. Widescreen/IBG/TITLE/COCK UV/EXP при этом
  проверены (`cpc-lab/probes/x4_patcher.py --check`) и не изменились.
- Бэкап сломанной сборки: `ChaosLegion.before-compat-restore.exe` (`<REDACTED_HASH_PREFIX>…`).
- В `ChaosLegion.exe.modkit.json` добавлен блок `compatRestored` с эталонным
  хешем. **При любой будущей пересборке EXE проверять наличие этих 24 участков**
  и не собирать из `ChaosLegion_original.exe` без последующего восстановления.
- `dante-mod\ChaosLegion.exe` (`<REDACTED_HASH_PREFIX>…`) и `dante-mod\ChaosLegionX4.exe`
  (`<REDACTED_HASH_PREFIX>…`) compat-правки сохранили; игра, запущенная через `dante-mod`,
  проблем с текстурами не имела.

## Расследование: размытие/падение резкости на отдалении (29.11.2026, в работе)
- Жалоба: «размытие и понижение разрешения на дистанции от камеры/игрока».
- Что уже установлено из кода DXVK-форка (`<DXVK_SOURCE>`):
  - `DXVK_POST_FXAA=1.0` в `dxvk_present_common.glsl:186-229` — не лёгкий фильтр,
    а полная замена центрального пикселя усреднёнными соседями (радиус до ~4 px
    в экранных пикселях). На мелких/далёких деталях это съедает резкость сильнее,
    чем на ближних. `DXVK_POST_SHARPEN=0` — компенсации нет.
  - При `DXVK_RENDER_SCALE=1` / `DXVK_POST_FSR=0` скрытого downsample нет;
    bloom и цвет в дефолте identity. Значит, подозреваются FXAA и/или выбор
    мипов/анизотропия в `d3d9_device.cpp:7268-7308` (`BindSampler`).
  - Есть env- knobs без пересборки: `d3d9.samplerAnisotropy`,
    `d3d9.samplerLodBias` (added к игровому bias), `d3d9.clampNegativeLodBias`
    (по умолчанию `false`). Передаются через `DXVK_CONFIG=key=value;key=value`.
- **ВРЕМЕННАЯ ДИАГНОСТИКА, НУЖНО ОТКАТИТЬ:** в `renderhook/src/proxy.cpp`
  `HookSetTextureStageState` пишет в trace `(type, value)` вместо `(stage, type)`,
  а `HookCreateTexture` — тег 100 `(mip levels, width)` вместо `(width, height)`.
  Исходник-бэкап: `proxy.cpp.before-tss-values`. Установленный диагностический
  `d3d8.dll` = `<REDACTED_HASH_PREFIX>…`; оригинальный = `<REDACTED_HASH_PREFIX>…`
  (бэкап `d3d8.dll.before-tss-diag`). После снятия логов откатить proxy.cpp и
  пересобрать/поставить обычный DLL.
  Логи читать: `python cpc-lab/probes/decode_tss_trace.py`.
- A/B-лаунчеры в корне (все стартуют корневой EXE, при `DXVK_RENDER_SCALE=1`):
  `ab-no-fxaa.bat` (пост выключен), `ab-aniso16.bat` (+ AF x16),
  `ab-lodbias.bat` (+ LOD bias -1), `ab-combo.bat` (кандидат: FXAA 0.5 +
  sharpen 0.15 + LOD -1 + AF x16). Между запусками закрывать игру.

### Что показал разбор ассетов/движка
- 4× применён **почти только к UI**: `TIM\TITLE` (5), `TIM\OPT` (12),
  `TIM\GAMEOVER` (1), `TIM\INTER` (31 IBG + часть ICM/II/IP/IMAP), частично
  `TIM\COCK` (смесь 1024/2048 и стоковых 256).
- **Мир остался 1×**: `IHT\` — 1508 TGA (1258 × 512×128, 195 × 192×192,
  54 × 256×40); `model\cpc` — 168 файлов, встроенные TGA в основном 256×256,
  64×64, 512×512; `BG\*.pac` — сток. `TIM\CAPTION/EXTRA/MC/SPECIAL/STAGE/ITEM/
  MINIMAP/MES_*/ENV/pc` тоже стоковые.
- Значит, размытие на отдалении — это главным образом **минимизация стоковых
  мировых текстур**, а не побочка 4×-апскейла UI. 4×-текстуры при этом дают
  «рябь» без мипов (документировано в `RENDER-OPTIONS.md`).
- Обёртка движка `0x5106E1` (`CreateTexture`) передаёт `levels` в D3D8 как есть
  (`-1` превращается в `0` = полная цепочка). Что реально передают вызывающие —
  неизвестно; именно это и меряет временная диагностика (тег 100).
- Если у мировых текстур окажется `levels=1`, то `samplerLodBias` и
  `samplerAnisotropy` **не подействуют** (`d3d9_device.cpp:7289-7308`: ветка
  LOD/aniso выполняется только при `MipLevels > 1` и `mipFilter != NONE`),
  и лечение потребует правки кода — генерация мипов при загрузке или
  принудительная фильтрация. dgVoodoo-автоген мипов убирал рябь, но темнил
  персонажей; причину темнения надо проверять отдельно (возможно, сRGB).
- EXE-патчи (`0x40E210`, `0x42D642`, `0x411D62/7F`, EXP) влияют только на UI-
  позиции/UV/размер; патчей LOD/fog, влияющих на дистанцию, не найдено.

### Замеры диагностического proxy (19.11.2026, корневая версия)
Игра запускалась через `ab-no-fxaa.bat` из корня; прочитано 30 346 записей
`SetTextureStageState` (`python cpc-lab/probes/decode_tss_trace.py`):
- `MAGFILTER` / `MINFILTER`: LINEAR 1987, POINT 570
- `MIPFILTER`: LINEAR 756, NONE 512 → трилинейная фильтрация активна
- `MIPMAPLODBIAS`: **+0.0000** (512)
- `MAXMIPLEVEL`: **0** (512)
- `MAXANISOTROPY`: **1** (512) → анизотропия выключена
- Вывод: игра сама не смещает LOD; «радиус падения разрешения» — это
  обычный выбор более грубых мипов при минификации **без анизотропии**.
  На наклонных поверхностях это выглядит как раннее размытие вдали.
- Тег 100 (CreateTexture levels) в кольцевом буфере перезаписан за 1–2 минуты
  игры (1.35 млрд записей, ёмкость 65 280); для замера levels нужен короткий
  запуск до появления меню. Для лечения пока достаточно того, что
  `MIPFILTER=LINEAR` и `MINFILTER=LINEAR` → override анизотропии в DXVK
  применим (`d3d9_device.cpp:7293-7299`).
- Декодер: **тег `T_SetTextureStageState` = 13**, не 28.
