# Трек 1 — нативный D3D8 → Vulkan

## Статус

Реализован и технически проверен в изолированной копии уровень **N3b**:

- swapchain Vulkan, lifetime кадра до `Present`, fence/arming после пересоздания устройства;
- N2-ресурсы: текстуры/mip/cube/буферы, `LockRect`/`Lock`, staging `DrawPrimitiveUP`;
- N3: минимальный fixed-function конвейер для `FVF=0x1C4`, SPIR-V, render pass/depth,
  pipeline/sampler/descriptor cache, push constants;
- N3b: `CreateVertexBuffer`/`CreateIndexBuffer`, `SetStreamSource`/`SetIndices`,
  `vkCmdDraw`/`vkCmdDrawIndexed`, счётчики indexed draw;
- метрики: интервалы `Present` через QPC, p50/p95/p99/max, heap budget Vulkan и сумма
  host-visible аллокаций.

Последний чистый 60-секундный smoke: 3360 `Present`, `draws=5807 indexed=0
vertices=33546 skipped=0`, `p50=16.03 ms`, `p95=17.30 ms`, `p99=25.80 ms`,
`max=214.03 ms`, аллокации ~57 MiB. Лог: [`logs/native-vk-clean.log`](../logs/native-vk-clean.log).
Индексированный путь **реализован, но в этом сценарии не вызывался** — нужен прогон
до уровня/геймплея. Статический A/B против DXVK позже показал `indexed=8987` в одном
из прогонов, но с `skipped=1596`; подробности —
[`findings/N3b-static-ab.md`](findings/N3b-static-ab.md).

## Что НЕ сделано

- геймплейный прогон с основной 3D-геометрией и индексированными draw;
- stage 1+ текстур, вершинные/пиксельные shader handles, туман, D24S8 (CPU fallback);
- полный трекер FF-состояний;
- present-эффекты (FXAA/FSR) — N4;
- A/B против DXVK на одном и том же эпизоде (P2: вызов легионеров).

## Статический A/B против DXVK

На одном и том же статическом входе валидные нативные прогоны дали
`p95=16.9…18.2 мс`, `p99=25.5…32.5 мс`, `avg=57…59 FPS` против `p95=29…37 мс`,
`p99=46…51 мс`, `avg=42…49 FPS` у DXVK. Но `max` остался ~1.5 с у обоих бэкендов
и в основном без D3D8-создания ресурсов — гипотеза «стаглы вызывает DXVK» не
подтвердилась. Один прогон также выявил дефект после `Reset` (present прекратился).
Подробности и таблица — [`findings/N3b-static-ab.md`](findings/N3b-static-ab.md).

## Сборка

В репозитории **нет** Vulkan/DirectX хедеров и готовой DLL. Подготовьте:

1. 32-bit MinGW-w64 (`i686-w64-mingw32-g++`);
2. Vulkan-Headers с `vulkan/vulkan.h`;
3. D3D8-заголовки от вашего тулчейна (MinGW/Wine) — репозиторий содержит только
   тонкие wrapper-файлы `vulkan/compat/include/native/directx/*.h`;
4. при изменении GLSL — `glslangValidator` (обычная сборка использует уже
   сгенерированный `include/nvk_shaders.h`).

```powershell
$env:VULKAN_INCLUDE_DIR = '<vulkan-headers>\include'
$env:MINGW_CXX = '<mingw-w64>\bin\i686-w64-mingw32-g++.exe'
& '.\vulkan\build-mingw-public.bat'
```

Результат — `vulkan\build\d3d8_native.dll`. Не копируйте его в активную игру без
отдельного решения и визуальной проверки человеком.

## Тест-протокол

1. Создать изолированную копию своей законной игры.
2. Заменить в копии `d3d8_backend.dll` на собранный бэкенд; активную игру не трогать.
3. Запуск без `NVK_TRACE_GAME` / `NVK_BREAKS`: чистый smoke 60 с.
4. Проверить в логе: `presents`, `frameMs p50/p95/p99/max`, `memory budget`,
   `N2 memory`, `N3 renderer: ... indexed=...`, `Responding=True`, отсутствие
   VEH/`ExitProcess`.
5. A/B: тот же эпизод, те же ассеты, стоковые и X4, DXVK vs native.

## Acceptance following work

- N4: present-эффект не ухудшает картинку относительно текущего FXAA-пресета.
- N5: p50/p95/p99 и upload-пики нативного бэкенда не хуже DXVK на одном эпизоде.
- Индексированный путь: `indexed > 0` в реальном геймплее, без skipped draw.
- Визуальное сравнение с DXVK выполняет человек.

Подробности: [`NATIVE-VK-BACKEND.md`](NATIVE-VK-BACKEND.md) и
[`findings/N3-native-vk-draw.md`](findings/N3-native-vk-draw.md).
