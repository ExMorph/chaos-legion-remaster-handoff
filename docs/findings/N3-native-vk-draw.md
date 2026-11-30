# N3/N3b — нативный Vulkan: реальный FF-конвейер, draw calls и метрики

Дата: 2026-11-30. Статус: **N3b-технический smoke пройден в тестовой копии**; визуальную
оценку выполняет пользователь.

## Что реализовано

- Полный lifecycle кадра в `VkBackend`: `BeginFrame` (fence, acquire, command
  buffer, render pass), `RecordDraw`, `EndFrame`, `Present` (submit + queue present).
  `BeginScene` открывает кадр, `EndScene` его не закрывает — игра может вызывать
  несколько scene-секций до одного `Present`.
- Минимальный fixed-function конвейер (`nvk_render.h/.cpp`):
  - render pass + framebuffers по swapchain-изображениям, depth-буфер
    (`D16_UNORM` на Intel Arc B580);
  - SPIR-V вершинный шейдер для `FVF=0x1C4` (`XYZRHW|DIFFUSE|SPECULAR|TEX1`,
    stride 32) с преобразованием RHW → NDC и decode `D3DCOLOR` из BGRA;
  - фрагментный шейдер stage 0: `MODULATE`, `SELECTARG1/2`, `TEXTURE/CURRENT/
    DIFFUSE/TFACTOR`, point/linear, wrap/clamp, alpha-test;
  - pipeline cache по topology/attribute layout/cull/depth/blend, sampler cache,
    descriptor cache по `VkImageView`;
  - push constants пользовательского состояния и RHW-преобразования;
  - image barrier `HOST_WRITE → SHADER_READ` для текстур, записанных через
    `LockRect`.
- `DrawPrimitiveUP` теперь не только копирует данные в staging-буфер: каждый draw
  получает отдельный 16-байтно выровненный срез, и команда `vkCmdDraw` записывается
  в активный command buffer. Топология и число вершин выводятся из
  `D3DPRIMITIVETYPE`.
- `SetTexture` кэширует `VkImageView`/`VkImage` через реестр, созданный в
  `CreateTexture8`/`CreateCubeTexture8` (без RTTI, без `dynamic_cast`).
- N2-изображения переведены из `PREINITIALIZED` в `GENERAL`, что позволяет
  совместить прямой CPU-write и sampling.
- glslang-исходники и сгенерированный заголовок:
  `shaders/nvk_ff.vert`, `shaders/nvk_ff.frag`, `shaders/build-shaders.ps1`,
  `include/nvk_shaders.h`.

### N3b (добавлено в тот же день)

- Индексированный путь: `CreateVertexBuffer`/`CreateIndexBuffer` регистрируют
  `VkBuffer` по D3D8-интерфейсу; `SetStreamSource`/`SetIndices` сохраняют
  buffer/stride/base vertex; `DrawPrimitive`, `DrawIndexedPrimitive` и
  `DrawIndexedPrimitiveUP` записывают `vkCmdDraw`/`vkCmdDrawIndexed`.
- `nvk_render.cpp` различает индексированные и неиндексированные draw и считает
  их отдельно (`N3 renderer: ... indexed=...`).
- Frame time: кольцевой буфер на 4096 `Present`, QPC-интервалы и p50/p95/p99/max
  в лог каждые 120 кадров. VRAM: `memory budget` по Vulkan-heap (`DEVICE_LOCAL` /
  `HOST_VISIBLE`) и `N2 memory: allocated` по нашим host-visible аллокациям.

## Диагностика, которая понадобилась по пути

- Первый запуск зависал: игра вызывает `BeginScene` несколько раз до `Present`,
  а `EndScene` закрывал Vulkan-кадр. Исправлено: кадр открывается только если
 не active, закрывается в `Present`.
- Второй запуск зависал в `vkWaitForFences` при первом кадре после пересоздания
  устройства. Введено `m_fenceArmed`: до первого `QueueSubmit` ожидание
  пропускается, дальше — с таймаутом 1 с и предупреждением в лог (не deadlock).
- Трассировка шагов `BeginFrame` включена только при `NVK_TRACE_GAME=1`; в чистом
  прогоне лог остаётся компактным (2632 строки за 60 с).

## Команды

```powershell
& 'RECOMPILE\game\renderhook\native-vk\build-mingw.bat'
& 'RECOMPILE\game\renderhook\native-vk\shaders\build-shaders.ps1'
Remove-Item 'RECOMPILE\game-native-test' -Recurse -Force
& 'RECOMPILE\game\perf-tests\make-native-test.ps1'
& '<TOOLCHAIN_DIR>\smoke-native-clean.ps1'   # 60 с, без NVK_TRACE_GAME/NVK_BREAKS
```

## Результат чистого 60-секундного smoke

- `3360` `Present`; на интервалах 240..2880 и 3240/3360 `avg_fps=62.5`. Провалы:
  960-й (33.2), 3000-й (34.0), плюс восстановление на 1080-м (60.3) и 3120-м
  (60.7) — те же пачки загрузки текстур, что и в N2.
- `Responding=True` на всех замерах 10..60 с; VEH/`ExitProcess` нет.
- `N3 renderer: draws=5807 indexed=0 vertices=33546 skipped=0` — в этом сценарии
  геометрия идёт через `DrawPrimitiveUP` (≈1 draw/кадр, ~6 вершин).
- Frame time на последнем интервале (`n=3357`): `p50=16.03 ms`,
  `p95=17.30 ms`, `p99=25.80 ms`, `max=214.03 ms`. Максимальные выбросы
  совпадают с загрузкой текстур (82.46 → 187.78 → 214.03 ms).
- VRAM-бюджет адаптера: `deviceLocal=12118 MiB`, `hostVisible=32546 MiB`,
  `heaps=2`. Наши аллокации: `allocated=57 MiB` (`mappedBytes=<REDACTED_HASH_PREFIX>`).
- upload/ресурсы на интервале 3000-го `Present`: `textures=55`, `cube=4`,
  `images=78`, `uploadBytes=1433433608`, `uploadCalls=7162`,
  `mappedBytes=<REDACTED_HASH_PREFIX>`, `unsupportedFormats=3`, `failedAllocations=0`.
- Лог: `perf-tests\logs\native\native-vk-clean.log`; скриншот:
  `perf-tests\logs\native\n1-clean-frame.png` (захват рабочего стола; сам игровой
  кадр визуально оценивает пользователь).
- SHA-256 нового `d3d8_native.dll`:
  `<REDACTED_SHA256>`.

Активные хэши после теста неизменны: `ChaosLegion.exe = 42E30A5B9A05869E`,
`d3d8.dll = 0B625F7EE6A27D7C`, `d3d9.dll = 79F0FFE861340BD2`,
`d3d8_backend.dll = 01CF142957B63226`.

## Ограничения / следующий шаг

- Индексированные draw **реализованы, но в этом 60-секундном сценарии не вызваны**:
  `buffers=0`, `streamSource=0`, `setIndices=0`, `indexed=0`. Для проверки основной
  3D-геометрии нужен прогон, который доходит до геймплея/уровня.
- Stage 1+ текстур, vertex/pixel shader handles, туман,
  D24S8 (`unsupportedFormats=3`) остаются вне минимального FF-подмножества.
- RHW-преобразование и blend/cull/depth приближены под наблюдаемое состояние;
  сравнение с DXVK по картинке не проведено.
- p50/p95/p99 и VRAM-бюджет сняты **только для нативного бэкенда** и только в
  этом статичном сценарии; цифры P2 (`p99=67.5…59.4 ms`, `max≈1.5 s`) получены в
  другом эпизоде с вызовом легионеров, поэтому прямое сравнение пока некорректно.
  A/B против DXVK нужно повторять на том же эпизоде. Дальше: N4 (present-эффекты)
  и A/B native vs DXVK на стоковых и X4-ассетах.
