# TASK N1 — нативный D3D8 → Vulkan: первый рабочий smoke (2026-11-30)

Статус: **N1 достигнут в тестовой копии** (confirmed). Игра инициализируется через
новый бэкенд, открывает swapchain, рисует очищенные кадры и держится 60 с без
вылетов. Это **только каркас**: геометрия, текстуры и state tracker ещё не
реализованы, поэтому картинка — однотонная заливка, а цифры FPS ниже — это
скорость `Present()`, не игровой FPS.

## 1. Что проверялось

Тестовая копия: `RECOMPILE\game-native-test\` (создаётся
`game\perf-tests\make-native-test.ps1`, не активная игра).

Цепочка в тесте:

```text
ChaosLegion.exe (x86, без изменений)
  -> d3d8.dll  (x86 renderhook proxy, без изменений)
  -> d3d8_backend.dll = d3d8_native.dll (новый, raw Vulkan)
  -> vulkan-1.dll (динамическая загрузка через LoadLibraryA)
```

Активные файлы в `RECOMPILE\game\` не перезаписывались. SHA-256 (первые 16):

| Файл | SHA-256 | Статус |
|---|---|---|
| `game\ChaosLegion.exe` | `42E30A5B9A05869E` | без изменений |
| `game\d3d8.dll` | `0B625F7EE6A27D7C` | без изменений |
| `game\d3d9.dll` | `79F0FFE861340BD2` | без изменений |
| `game\d3d8_backend.dll` | `01CF142957B63226` | без изменений (DXVK) |
| `native-vk\build\d3d8_native.dll` | `B7ADF0202BC7158B…` (полный `<REDACTED_SHA256>`) | новая сборка |
| `game-native-test\d3d8_backend.dll` | тот же хэш | тестовая подмена |

Экспорты DLL проверены через `objdump -p`: `Direct3DCreate8@4`,
`ValidatePixelShader@16`, `ValidateVertexShader@20`, `DebugSetMute@0`.
Сборка статическая: `-static -static-libgcc -static-libstdc++` (без неё
`LoadLibrary` падал из-за `libgcc_s_dw2-1.dll` / `libstdc++-6.dll` /
`libwinpthread-1.dll`).

## 2. Команды воспроизведения

```powershell
& 'RECOMPILE\game\renderhook\native-vk\build-mingw.bat'
Remove-Item 'RECOMPILE\game-native-test' -Recurse -Force
& 'RECOMPILE\game\perf-tests\make-native-test.ps1'
& '<TOOLCHAIN_DIR>\smoke-native-clean.ps1'   # 60 с, без NVK_TRACE_GAME / NVK_BREAKS
```

Логи: `game\perf-tests\logs\native\native-vk-clean.log`,
`native-vk-shot.log`, `1-clean-frame.png` (скриншот очищенного кадра,
центр окна — однотонный RGB 22,22,22).

## 3. Результат чистого прогона (60 с)

| Метрика | Значение |
|---|---|
| Время жизни | 60,2 с, процесс работал до остановки тестом |
| Вызовов `Present` | 3360, внутренний счётчик `avg_fps=62.5` |
| Память private | 0,139 ГБ (10 с) → 0,187 ГБ (20 с) → 0,181–0,187 ГБ (60 с) |
| Working set | 0,128 → 0,171–0,176 ГБ |
| `Responding` | `True` на всех замерах |
| Исключения / `ExitProcess` в логе | 0 / 0 |
| Устройство | `Intel(R) Arc(TM) B580 Graphics (8086:e20b)`, API 1.4.359 |
| Swapchain | 640x500 windowed → 640x480 fullscreen, `format=44`, `presentMode=0`, 2 image |

В логе один раз проваливается счётчик до `avg_fps=34.2` на интервале 3000-го
`Present`, затем возвращается к 62.5. Позже в N2 этот же интервал совпал с
синхронной загрузкой пачки из ~33 текстур (hypothesis, см.
`N2-native-vk-upload.md` §3). Это **не** замер фризов геймплея.

## 4. Что пришлось исправить, чтобы дойти до кадров

1. **Падение в cleanup при ~5 с** (`AV eip=<REDACTED_HASH_PREFIX>`, обращение по нулю).
   Причина: `GetRenderTarget` / `GetDepthStencilSurface` возвращали `nullptr`,
   поля `framework+0x14` и `framework+0x1c` оставались нулевыми, а цикл очистки
   игры делал `call *0x8(%ecx)` по нулевому указателю. Исправлено: оба метода
   возвращают валидную stub-поверхность. Сразу после этого игра дошла до
   `BeginScene` / `Present` и прожила ~25 с.
2. **`0xC0000409` на ~25 с.** Причина: `GetBackBuffer` создавал новую surface
   (~1,2 МБ) каждый кадр, а `Release()` её не удалял — 32-битное адресное
   пространство иссякло. Исправлено: кэш поверхностей по
   `(width,height,format)` в `d3d8_stubs.cpp` (16 слотов).
3. **Порча стека при старте.** Сигнатуры `ValidatePixelShader` /
   `ValidateVertexShader` не совпадали с stdcall-прототипами экспортов;
   исправлено на `(const DWORD*, const void*, BOOL, char**)` и
   `(const DWORD*, const DWORD*, const void*, BOOL, char**)`.
4. **Диагностика.** Внешний отладчик игра детектит (`event 3` / exit thread),
   поэтому использованы in-process `int3` + VEH. Важный факт: Windows сообщает
   в `CONTEXT.Eip` адрес самой инструкции `int3` (без `+1`). Брейкпоинты
   (адреса `0x004e218d`, `0x004e21a9`, `0x00401930`, `0x00401943`,
   `0x00401985`, `0x004019b0`, `0x0053efe0`, `0x0053efe9`) и IAT-хуки
   включаются только при `NVK_BREAKS=1` / `NVK_TRACE_GAME=1`; в обычном прогоне
   не активны. VEH оставляет лог исключений, но в чистом прогоне событий нет.

## 5. Ограничения — что ещё НЕ сделано

- `IDirect3DDevice8` — заглушки: draw calls, state, FVF, light/material,
  texture stage state не реализованы. `CreateTexture` / `CreateVertexBuffer` /
  `CreateIndexBuffer` / pixel/vertex shader возвращают stub-объекты.
- Картинка — очищенный кадр; сравнение с DXVK по геометрии/текстурам невозможно.
- `GetDeviceCaps` возвращает минимально заполненную структуру; часть `Check*`
  методов всегда возвращает `D3D_OK`. Этого достаточно для старта, но не для
  точной эмуляции.
- Нет метрик p50/p95/p99 frame time, upload bytes, draw calls и VRAM-бюджета
  из §6 `NATIVE-VK-BACKEND.md`; сравнение с DXVK по фризам не проведено.
- Решение о фризах X4 остаётся открытым: контроль без Vulkan показал, что
  стаглы даёт текущий DXVK-стек (`P2-no-vulkan-control.md`), но нативный
  бэкенд пока не рисует сцену.

## 6. Следующий шаг

**N2** — реальный texture upload + mip-цепочки и буферы (с приоритетом путей
`DrawPrimitiveUP` и `DrawIndexedPrimitive`, см. `N0-d3d8-api-inventory.md` §2),
затем N3 — FVF/fixed-function state tracker и draw calls. Только после появления
реальной картинки имеет смысл мерить p95/p99 и сравнивать с DXVK на X4-ассетах.
