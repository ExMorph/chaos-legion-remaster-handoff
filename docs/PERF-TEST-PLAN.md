# Порядок устранения фризов и матрица тестов (2026-11-29)

Цель: найти причину редких фризов с X4-текстурами **до** какого-либо архитектурного
переезда, зафиксировать результаты и только потом решать, что чинить в коде.

Главное изменение подхода: сначала **P0/P1 — измерения и A/B без правки бинарников**,
потом **P2 — инструментация**, и только затем **P3 — нативный D3D8→Vulkan бэкенд**
(TASK N).

## 0. Что уже подтверждено

- Активный пресет (`run-aa.bat` / `run-vulkan.bat`): `DXVK_RENDER_SCALE=1`,
  `DXVK_FSR_SCALE=0`, `DXVK_POST_FSR=0`, `DXVK_POST_FXAA=1`, RT выключен.
- `x4_patcher.py --check`: IBG/TITLE/EXP/COCK UV применены; `4x UI-pack: нет`
  по историческому baseline. Если пользователь добавил реальный 4×-пак текстур,
  это надо отметить в протоколе как отдельный факт.
- `ChaosLegion.exe` — x86 PE32, `LAA` сброшен (`Characteristics=0x010F`, байты
  `0F 01` по `0x936`).
- В логах DXVK есть инвалидация shader cache из-за устаревшего `version.h`:
  `Cache was created with DXVK version v3.2, but current version is
  v3.2-10-g0bb0b8a+. Discarding old cache.`
- В 32-битной сборке DXVK активен `DXVK_USE_UNMAPPABLE_MEMORY`. Порог
  `d3d9.textureMemory` по умолчанию = **100 МБ**; при превышении LRU-текстуры
  размапиваются (`d3d9_device.cpp:9180-9197`). Это очень правдоподобный источник
  периодических фризов при увеличенных текстурах.
- Игра делает 591 468 `DrawPrimitiveUP` и 347 249 `DrawIndexedPrimitive`;
  `DrawPrimitive` = 0. UP-путь и `Lock/Unlock` прокси не инструментированы.
- В форке доступны опции: `d3d9.textureMemory`, `d3d9.maxAvailableMemory`,
  `d3d9.samplerAnisotropy`, `d3d9.samplerLodBias`, `d3d9.maxFrameLatency`,
  `d3d9.allowDirectBufferMapping`, `d3d9.forceDrawTimeBufferUpload`,
  `d3d9.cachedWriteOnlyBuffers`, `DXVK_HUD=frametimes,memory,gpuload,fps`.

## 1. Что НЕ делать первым

- Не ставить FSR как лечение: in-shader FSR не уменьшает работу рендера.
- Не переписывать прокси/бэкенд ради «чистоты архитектуры», пока неизвестно,
  какой слой даёт пик.
- Не переводить в amd64: это полноценный порт, несовместимый с текущими x86-хуками.
- Не трогать активные `d3d8.dll`, `d3d8_backend.dll`, `d3d9.dll` и активный exe.

## 2. Правильный порядок

### P0 — Safety / baseline (уже выполнено)

1. SHA-256 exe и DLL, `x4_patcher.py --check`, `cltools vulkan status`.
2. Зафиксировать версию DXVK-форка и факт stale `version.h`.
3. Сохранить эталонный скриншот и лог рабочего пресета.

### P1 — Параметрические A/B без правки кода

Запускать **один и тот же эпизод** (один и тот же уровень/бой/маршрут), 3 повтора
на вариант, по возможности с тёплым shader cache. Записывать всё в CSV.

| Вариант | Команда / env | Проверяемая гипотеза |
|---|---|---|
| V00 baseline | `run-aa.bat` | эталон: FXAA=1, textureMemory=100 |
| V01 no post | `ab-no-fxaa.bat` | FXAA даёт пик/просадку? |
| V02 textureMemory=0 | `run-variant.bat tm0 "d3d9.textureMemory=0" 1 0` | фризы от unmap/remap текстур? |
| V03 textureMemory=256 | `run-variant.bat tm256 "d3d9.textureMemory=256" 1 0` | большой mapped-бюджет помогает? |
| V04 aniso16 | `ab-aniso16.bat` | фильтрация/анизотропия даёт пик? |
| V05 lod bias -1 | `ab-lodbias.bat` | выбор MIP-уровня даёт пик? |
| V06 combo | `ab-combo.bat` | сумма FXAA 0.5 + sharpen 0.15 + LOD -1 + aniso 16 |
| V07 frame latency 1 | `run-variant.bat lat1 "d3d9.maxFrameLatency=1" 1 0` | очередь кадров/задержкаpresentation? |
| V08 no direct map | `run-variant.bat nodmap "d3d9.allowDirectBufferMapping=false" 1 0` | UP-буферы/direct mapping дают пик? |
| V09 draw-time upload | `run-variant.bat dtu "d3d9.forceDrawTimeBufferUpload=true" 1 0` | отложенный upload даёт пик? |
| V10 LAA on | тестовая копия exe через `perf-tests\make-laa-copy.py` | упирание в 2 ГБ VA? |
| V11 HUD diagnostic | любой вариант с последним аргументом `1` | визуальный `frametimes/memory/gpuload/fps` |

HUD использовать **только для диагностики**: он сам добавляет оверhead и не годится
для абсолютного сравнения FPS. Для сравнения — CSV без HUD.

### P2 — Инструментация (после P1)

1. Добавить в отдельную тестовую сборку прокси/бэкенда:
   frame time p50/p95/p99/max, `CreateTexture`/upload bytes за кадр, draw calls,
   время `Present`, число unmap/remap текстур.
2. Починить `version.h` в форке, чтобы shader cache не инвалидировался при каждой
   пересборке. Зафиксировать новый `DXVK: ...` в логе.
3. Снять value-level census: `(stage,type,value)` TSS, `(state,value)` RS,
   `CreateTexture(levels/usage/format/pool)`, типы примитивов, `pp` как 12 DWORD.
   Сейчас часть аргументов в `proxy.cpp` временно перепутана.

### P3 — Нативный D3D8→Vulkan бэкенд (TASK N)

Только после P1/P2. Цель: убрать двойной перевод `D3D8 → D3D9 → Vulkan`, оставить
x86-процесс и API-шов `renderhook`. Первый кадр: `Clear` + один `DrawPrimitiveUP`.
Затем текстуры/mips/upload (N2), FF/FVF (N3), present и пост (N4).

### P4 — Пост-эффекты / FSR

FSR и FXAA — после стабилизации P3. FSR решает только fill rate, а не фризы от
текстур/аплоадов.

## 3. Как фиксировать результаты

Шаблон: `game\perf-tests\results-template.csv`.

Обязательные поля для каждой строки:

- `variant`, `run`, `texture_pack`, `laa`;
- `exe_sha`, `d3d8_sha`, `d3d9_sha`, `dxvk_config`, `fxaa`, `hud`;
- `p50_ms`, `p95_ms`, `p99_ms`, `max_ms` (если есть инструментация/HUD);
- `vm_gb`, `private_gb`, `ws_gb`, `cpu_s` (из `sample-ps.ps1`);
- `notes`, `screenshot_sha`, `log_path`.

Минимум для P1 без инструментации: `vm_gb/private_gb/ws_gb`, субъективная оценка
фикса/фриза, скриншот, хэши и точный env варианта.

## 4. Правила решения

| Наблюдение | Вывод | Действие |
|---|---|---|
| V02 или V03 убирает фризы | mapped-texture budget / unmap churn | оставить конфиг или чинить в N2 |
| V01 убирает фризы | стоимость post/FXAA | выключить FXAA или оптимизировать present |
| V04/V05 меняет картину | фильтрация/MIP | подобрать aniso/lod, затем зафиксировать |
| V09 помогает | отложенный upload | чинить буферный путь в N2/N3 |
| V10 помогает и VM близок к 2 ГБ | VA-предел | оставить LAA на тестовом exe |
| Ничего не помогает, CPU высокий | перевод API / state churn | переходить к TASK N |
| HUD показывает скачок memory/gpuload в момент фриза | VRAM/apload | N2, а не FSR |

## 5. Vulkan или DX11?

- **Vulkan**: игра уже заканчивает рендер в Vulkan через DXVK. Вопрос лишь в том,
  оставить ли двойной перевод `D3D8 → D3D9 → Vulkan` или сделать прямой
  `D3D8 → Vulkan`. Прямой переход — это и есть TASK N; он оправдан **после** P1/P2,
  потому что убирает лишний слой и даёт контроль над текстурами, но сам по себе
  не доказывает причину фризов.
- **DX11**: **нет**. В D3D11 нет fixed-function; весь FF-путь игры пришлось бы
  эмулировать шейдерами, при этом DXVK всё равно переведёт D3D11 в Vulkan. Больше
  работы, больше слоёв, строже связывание ресурсов, выигрыша нет. Текущий форк
  вообще собирает только `d3d8 + d3d9`.
- **Нативный D3D9 вместо DXVK**: тоже нет — это шаг назад по совместимости с
  современным GPU и потеря DXVK-инструментария.

> Все файлы в `perf-tests\` и этот документ созданы без изменения активных DLL,
> exe и исходной игры.
