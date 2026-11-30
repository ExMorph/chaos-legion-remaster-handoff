# Нативный D3D8 → Vulkan бэкенд (TASK N)

Дата: 2026-11-29. Обновление: 2026-11-30 (N1 smoke, N2 resource/upload,
N3/N3b draw + indexed path + frame-time/VRAM metrics).
Основание: выбор пользователя — «нативный
Vulkan-бэкенд»; симптом — подтормаживания с X4-текстурами непостоянного характера
(иногда в бою, иногда просто фризы местами).

## 1. Решение и границы

Выбран **не полный рекомпилятор движка**, а замена рендер-бэкенда при сохранении
игровой логики, EXE, ALG, сохранений и API-шва `renderhook`.

Текущий путь:

```text
ChaosLegion.exe → d3d8.dll (x86 proxy) → d3d8_backend.dll (DXVK fork) → d3d9.dll → Vulkan
```

Целевой путь:

```text
ChaosLegion.exe → d3d8.dll (x86 proxy, без изменений) → d3d8_native.dll (новый) → Vulkan
```

Причины:

1. Двойной перевод API (`D3D8 → D3D9 → Vulkan`) добавляет CPU-накладные расходы.
2. X4-текстуры увеличивают рабочий набор текстур; часть проблем похожа на
   VRAM/upload-пики, а не на нехватку FSR.
3. In-shader FSR не даёт прироста FPS; render-scale помогает только при упирании
   в fill rate. Поэтому FSR откладывается и станет частью present-этапа N4.

## 2. Что НЕ входит в TASK N

- перенос игровой логики/AI/ботов из `recomp\pc\`;
- замена `ChaosLegion.exe` на x64-рантайм;
- изменение исходной игры `<GAME_COPY>`;
- копирование ассетов DMC3;
- перезапись активных `d3d8.dll`, `d3d8_backend.dll`, `d3d9.dll`.

Это остаётся будущими задачами. TASK N — только рендерный слой.

## 3. Рабочее место и инструменты

Код: `RECOMPILE\game\renderhook\native-vk\` (внутри изолированной копии).

Инструменты, подтверждённые на этом ПК:

| Инструмент | Путь / версия |
|---|---|
| Компилятор | MinGW i686 GCC 16.2, `<MINGW_TOOLCHAIN>\mingw32\bin` |
| Meson | `<PYTHON_DIR>\Scripts\meson.exe`, 1.12.1 |
| Ninja | `<PYTHON_DIR>\Scripts\ninja.exe` |
| GLSLang | `<GLSLANG_TOOLCHAIN>\bin` |
| Эталонный форк | `<DXVK_SOURCE>`, ветка `renderhook-post`, HEAD `1958e6c` |
| Пример сборки | `<DXVK_SOURCE>\build-and-install.bat`, `build-win32-local.txt` |

`cl.exe` не в PATH; используется тот же MinGW-стек, что и текущий DXVK-форк.

## 4. Архитектура по слоям

```text
native-vk/
  include/        <- D3D8-совместимые заголовки и внутренние интерфейсы
  src/
    d3d8_main.cpp     <- экспорты D3D8, Direct3D8Create
    d3d8_device.cpp   <- устройство, ресурсы, состояния
    vk_device.cpp     <- Vulkan instance/device/queues (переиспользовать из DXVK)
    vk_swapchain.cpp  <- swapchain/present (переиспользовать present-blitter)
    vk_resource.cpp   <- текстуры, upload, mips (N2); VRAM-бюджет и аллокации
    nvk_render.cpp    <- FVF / fixed-function → SPIR-V, pipeline cache (N3/N3b)
    vk_device.cpp     <- frame time p50/p95/p99 и heap budget (N3b)
  shaders/        <- GLSL → SPIR-V через glslang
  meson.build
  README.md
```

Переиспользовать из DXVK-форка можно инфраструктуру Vulkan-устройства, swapchain,
image/sampler/descriptor/pipeline cache, компиляцию шейдеров и present-blitter.
Придётся написать заново **D3D8-уровень**: COM-интерфейсы, FVF-разбор,
texture stage state, fixed-function состояние и ownership ресурсов.

## 5. Фазы

| Фаза | Результат | Acceptance |
|---|---|---|
| **N0** | инвентарь реально вызываемых D3D8-методов и переиспользуемых частей DXVK | отчёт с путями; всё неподтверждённое помечено |
| **N1** | DLL экспортирует `Direct3DCreate8`, создаёт Vulkan-устройство, показывает очищенный кадр/swapchain | загрузка без краша, лог устройства, скриншот кадра; **достигнуто 2026-11-30 в тестовой копии, см. `findings\N1-native-vk-smoke.md`** |
| **N2** | текстуры/буферы: create, upload, mip, bind | лог upload bytes; сцена с текстурами без артефактов — **не достигнуто**, т.к. нет pipeline/draw (перенесено в N3) |
| **N3/N3b** | fixed-function FVF + draw calls, state track, индексированная геометрия | геометрия совпадает с DXVK-эталоном; индексированный путь реализован, но не проверен в геймплее |
| **N4** | present/пост-эффекты (FXAA, позже FSR через наработки TASK M) | картинка не хуже текущего FXAA-пресета |
| **N5** | сравнение производительности | p50/p95/p99 и upload-пики лучше или равны DXVK; метрики нативной стороны сняты, A/B pending |

## 6. Измерение до и после

Обязательные метрики:

- frame time p50 / p95 / p99 — **реализовано в N3b** (`vk_device.cpp`, кольцо
  4096 кадров, лог каждые 120 `Present`);
- число и объём `CreateTexture` / upload за кадр — с N2;
- число draw calls и смен состояний — с N2, индексированные draw считаются отдельно с N3b;
- время `Present` — пока только косвенно, через интервалы `Present`/frame time;
- использованный VRAM-бюджет — **реализовано в N3b**: heap-лимиты Vulkan и
  сумма наших host-visible аллокаций.

Сравнивать: текущий DXVK-бэкенд vs нативный бэкенд, со стоковыми и X4-текстурами.
Нативная сторона метрик снята (см. `findings\N3-native-vk-draw.md`); A/B против
DXVK ещё не выполнен, поэтому выводы о причине фризов остаются гипотезами.

## 7. Риски

| Риск | Проверка |
|---|---|
| D3D8 FVF отличается от D3D9 | лог FVF-кодов и сравнение вершинных деклараций |
| Texture stage state D3D8 не совпадает с D3D9 | построить таблицу состояний из логов/трассировки |
| Игра использует редкие D3D8-вызовы | N0-инвентарь + dynamic fallback на DXVK |
| Порядок загрузки backend- DLL в прокси | проверить `proxy.cpp`; не перезаписывать активный файл |
| X4-текстуры упираются в VRAM, а не в API | метрики upload/VRAM из §6 |
| Сборка под x86 MinGW | повторить рецепт `build-win32-local.txt` |
| Визуальная регрессия | A/B-скриншоты и человек |

## 8. Статус

- Решение пользователя зафиксировано.
- Инвентарь D3D8 API завершён (`findings\N0-d3d8-api-inventory.md`).
- LAA обсуждён отдельно: текущий exe — x86 PE32 без бита `0x20`; LAA можно
  протестировать на копии, но amd64 не входит в TASK N (`findings\N0a-laa-and-64bit.md`).
- **Перед N1 выполняются P0/P1**: `docs\PERF-TEST-PLAN.md` и `game\perf-tests\`.
  Причина — сначала нужно локализовать фризы по слоям; главный новый подозреваемый
  — `d3d9.textureMemory` / unmap-путь 32-битного DXVK.
- Код написан и собран: `game\renderhook\native-vk\` (raw Vulkan, x86, статическая
  линковка). В тестовой копии `game-native-test\` бэкенд подменяет DXVK.
- **N1 завершён 2026-11-30**: 60-секундный smoke без вылетов, 3360 `Present`,
  swapchain 640x500/640x480, устройство Intel Arc B580, лог и скриншот очищенного
  кадра. Подробности, хэши и ограничения — `findings\N1-native-vk-smoke.md`.
- **N2 (ресурсы) реализован 2026-11-30**: host-visible Vulkan-текстуры/mip и
  буферы, staging `DrawPrimitiveUP`, счётчики upload/draw/SetTexture. 60-секундный
  smoke в тестовой копии стабилен на 62.5, кроме пачки загрузки ~33 текстур
  на интервале 3000-го `Present`; детали — `findings\N2-native-vk-upload.md`.
- **N3/N3b технически реализован 2026-11-30**: минимальный FF-конвейер для FVF
  `0x1C4` (SPIR-V, render pass, pipeline/sampler/descriptor cache, push constants),
  реальные `vkCmdDraw`/`vkCmdDrawIndexed`, индексированный путь через
  `SetStreamSource`/`SetIndices`/буферы, frame time p50/p95/p99 и VRAM-бюджет.
  60-секундный чистый smoke: 3360 Present, `draws=5807 indexed=0 vertices=33546
  skipped=0`, `p50=16.03 ms`, `p95=17.30 ms`, `p99=25.80 ms`, `max=214.03 ms`,
  heap `deviceLocal=12118 MiB` / `hostVisible=32546 MiB`, наши аллокации 57 MiB.
  Детали — `findings\N3-native-vk-draw.md`. Индексированный путь в этом сценарии
  не вызывался; stage 1+, визуальное сравнение и A/B против DXVK остаются открытыми.
- Активные DLL и игра не изменялись; все изменения — внутри `RECOMPILE\game\renderhook\native-vk\`.

> Этот документ — живой план. После N0 добавить конкретный список экспортов и
> обновить §4/§5 под реальные данные.
