# TASK N2 — нативный D3D8 → Vulkan: ресурсы и upload (2026-11-30)

Статус: **ресурсный слой и счётчики реализованы и прошли 60-секундный smoke
в тестовой копии** (confirmed). Визуальная часть N2 (`сцена с текстурами без
артефактов`) **не достигнута**: конвейер, FVF и fixed-function state ещё не
рисуют геометрию. Поэтому картинка по-прежнему очищенный кадр, а выводы о
фризах остаются технической гипотезой до N3.

## 1. Что добавлено

| Файл | Роль |
|---|---|
| `game\renderhook\native-vk\include\vk_resource.h` | `N2Stats`, `VkGpuImage`, `VkGpuBuffer`, `VkTextureResource`, mapping D3D8→Vulkan |
| `game\renderhook\native-vk\src\vk_resource.cpp` | host-visible image/buffer allocation, Lock/Unlock tracking, логи счётчиков |
| `game\renderhook\native-vk\src\d3d8_stubs.cpp` | текстуры/кубы/буферы теперь создают Vulkan-ресурсы; CPU-fallback для неподдерживаемых форматов |
| `game\renderhook\native-vk\src\d3d8_device.cpp` | вызовы create redirect, счётчики draw/SetTexture, staging payload для `DrawPrimitiveUP` |
| `game\renderhook\native-vk\src\vk_device.cpp` | `N2 stats` в лог каждые 600 `Present` и при shutdown |
| `game\renderhook\native-vk\include\vk_loader.h`, `src\vk_loader.cpp` | динамическая загрузка недостающих Vulkan-функций через `vkGetInstanceProcAddr` |

Подробности реализации:

- Текстуры: один host-visible линейно тайленый `VkImage` на mip-уровень и грань
  куба. Уровни создаются сразу (для `Levels=0` число уровней ограничено 14 и
  размером текстуры). `LockRect` мапит память напрямую; `UnlockRect` учитывает
  грязные байты.
- Буферы: host-visible `VkBuffer` для vertex/index; `Lock` мапит память,
  `Unlock` учитывает запись. В текущем 60-секундном прогоне игра не создаёт
  vertex/index buffer (`buffers=0`) — основной путь `DrawPrimitiveUP`.
- `DrawPrimitiveUP`: полезная нагрузка копируется в один переиспользуемый
  `VkGpuBuffer`; размер растёт по степеням двойки. Реального draw/pipeline нет.
- Счётчики: `textures`, `cubeTextures`, `buffers`, `images`, `uploadBytes`,
  `uploadCalls`, `mappedBytes`, `unsupportedFormats`, `failedAllocations`,
  `drawCalls`, `drawPrimitiveUpCalls`, `drawIndexedCalls`, `drawPrimitiveCalls`,
  `upBytes`, `maxUpBytes`, `setTextureCalls`, `setStreamSourceCalls`.
- `vkFlushMappedMemoryRanges` намеренно **не** вызывается: все N2-аллокации
  `HOST_COHERENT`. С вызовом flush на каждом `Unlock` в первом прогоне память
  память процесса росла до 0,399 ГБ и были провалы `avg_fps` (34.8, 33.6,
  35.0, 29.1); после удаления flush 60-секундный прогон стабилен на 62.5,
  кроме одного описанного ниже всплеска загрузки текстур.

Поддерживаемые форматы: `A8R8G8B8`, `X8R8G8B8`, `R5G6B5`, `A1R5G5B5`,
`X1R5G5B5`, `A8`, `L8`, `V8U8`. По инвентарю N0 игра использует `0x15`
(177), `0x16` (13), `0x17` (4), `0x4B` D24S8 (3); три D24S8-текстуры получают
CPU-fallback (`unsupportedFormats=3`, `failedAllocations=0`).

## 2. Воспроизведение

```powershell
& 'RECOMPILE\game\renderhook\native-vk\build-mingw.bat'
Remove-Item 'RECOMPILE\game-native-test' -Recurse -Force
& 'RECOMPILE\game\perf-tests\make-native-test.ps1'
& '<TOOLCHAIN_DIR>\smoke-native-clean.ps1'
```

Чистый прогон: без `NVK_TRACE_GAME` и `NVK_BREAKS`. Лог:
`game\perf-tests\logs\native\native-vk-clean.log`.

## 3. Результат чистого прогона (60 с, сцена 1)

| Метрика | Значение |
|---|---|
| Время жизни | 60,1 с, `Responding=True` на всех замерах |
| `Present` | 3360; `avg_fps=62.5` на всех интервалах, кроме 3000-го (33.9) |
| Память private | 0,146 ГБ (10 с) → 0,195 ГБ (20 с) → 0,188–0,195 ГБ (60 с) |
| Working set | 0,135 → 0,178–0,183 ГБ |
| Текстуры / кубы / изображения | 88 / 4 / 109 к концу прогона |
| Upload | 1 449 136 896 байт, 7205 unlock-событий |
| Mapped CPU-память ресурсов | 65 257 472 байт |
| Draw calls | 5802, все через `DrawPrimitiveUP`; `DrawIndexedPrimitive=0` |
| UP-полезная нагрузка | 1 020 672 байт, максимум 192 байта на вызов |
| `SetTexture` | 19 115 058 вызовов (~318k/кадр при 60 fps) |
| Ошибки | `failedAllocations=0`, VEH/`ExitProcess` в логе нет |

Счётчики снимаются каждые 600 `Present`; между 2400 и 3000 загружается пачка
из ~33 текстур (3× `512x512` fmt `0x16` и ~30× `512x64` fmt `0x15`), `images`
растёт 76→109, `uploadBytes` — ~1,16→~1,45 ГБ. Интервал с 3000-м `Present`
имеет `avg_fps=33.9`, после чего счётчик снова 62.5. Это **hypothesis** (по
временной корреляции): hitch связан с синхронным созданием/загрузкой
пачки текстур, а не с периодическим flush. Точный frame-time p95/p99 ещё не снят.

## 4. Хэши

| Файл | SHA-256 |
|---|---|
| `game\ChaosLegion.exe` | `42E30A5B9A05869E...` (без изменений) |
| `game\d3d8.dll` | `0B625F7EE6A27D7C...` (без изменений) |
| `game\d3d9.dll` | `79F0FFE861340BD2...` (без изменений) |
| `game\d3d8_backend.dll` | `01CF142957B63226...` (без изменений, активный DXVK) |
| `native-vk\build\d3d8_native.dll` | `<REDACTED_SHA256>` |
| `game-native-test\d3d8_backend.dll` | тот же хэш (только тестовая копия) |

Перед изменениями выполнены `x4_patcher.py --check`,
`python -m cltools vulkan status`, сверка SHA-256; `mod_kit.py` в этом дереве
не найден. Активная игра и исходные каталоги `<GAME_COPY>`,
`<GAME_COPY>` не изменялись.

## 5. Ограничения и следующий шаг

- Картинка остаётся очищенным кадром: N2 создаёт и загружает ресурсы, но не
  строит pipeline/descriptor/draw. Сравнение с DXVK по геометрии невозможно.
- `SetStreamSource=0`, `CreateVertexBuffer=0` в этом прогоне — буферный путь
  реализован, но не покрыт игровым сценарием; нужен более длинный прогон или
  другая локация для проверки.
- Mip-уровни создаются, но НЕ связаны в одну цепочку и не фильтруются: N3
  должен перевести изображения в `GENERAL`, создать sampler/descriptor и
  привязать level 0 (далее — mip chain).
- D24S8 (3 текстуры) остаётся на CPU-fallback; для depth/stencil нужен отдельный
  image view и aspect в N3.
- Следующий шаг — **N3**: FVF/fixed-function state tracker, вершинный шейдер,
  привязка текстур и реальные draw calls. Только после появления сцены имеет
  смысл снимать p50/p95/p99 и сравнивать с DXVK на стоковых и X4-ассетах.
