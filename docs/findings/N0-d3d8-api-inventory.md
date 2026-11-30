# TASK N0 — Инвентарь D3D8 API и переиспользуемых частей DXVK (2026-11-29)

Анализ только на чтение. Файлы не изменялись. Пути DXVK — от
`<DXVK_SOURCE>\`. Пути renderhook — от `RECOMPILE\game\renderhook\`.

## 1. Что перехватывает текущий прокси

Источники: `src/proxy.cpp`, `src/hooks.cpp`, `src/hooks.h`, `src/d3d8_min.h`,
`src/trace.h`, `res/d3d8.def`. Индексы — абсолютные слоты vtable (IUnknown = 0..2),
 calling convention `__stdcall`.

| Метод / слот | Trace tag | Census в `renderhook.log` | Статус |
|---|---|---|---|
| `Direct3DCreate8` (экспорт) | `T_Create8=1` | `OnDirect3DCreate8` → `sdkVersion=0xDC` | перехват + патч `CreateDevice` |
| `ValidatePixelShader`, `ValidateVertexShader`, `DebugSetMute` | — | — | только форвард |
| `IDirect3D8::CreateDevice` (15) | `T_CreateDevice=2`, `T_DeviceCreated=3` | `OnDeviceCreated` → DumpPresentParams | патч device-vtable |
| `Present` (15) | `T_Present=5` | `m_presents` + строка каждые 300 кадров + RT capture | счётчик |
| `Reset` (14) | `T_Reset=4` | `OnReset` → DumpPresentParams | лог параметров |
| `BeginScene` (34) | `T_BeginScene=6` | `OnBeginScene` есть, реализации в `CensusHooks` нет | только trace |
| `EndScene` (35) | `T_EndScene=7` | `OnEndScene` есть, реализации нет | только trace |
| `Clear` (36) | `T_Clear=8` | `m_clearFlags` | счётчик/таблица |
| `SetTransform` (37) | `T_SetTransform=9` | `m_transforms`, уникальные `state`, RT capture | счётчик |
| `SetViewport` (40) | `T_SetViewport=10` | `m_viewports` (в summary не печатается) | счётчик |
| `SetRenderState` (50) | `T_SetRenderState=11` | `m_states`, `m_renderStates` только при census | счётчик |
| `SetTexture` (61) | `T_SetTexture=12` | `m_textures` | счётчик |
| `SetTextureStageState` (63) | `T_SetTextureStageState=13` | `m_tss`, `m_tssTypes` при census | счётчик;во временной диагностике пишется `(type,value)` вместо `(stage,type)` |
| `SetRenderTarget` (31) | `T_SetRenderTarget=14` | `m_rtPasses` (только non-null) | счётчик |
| `CreateTexture` (20) | tag 100 | `m_texFormats` при census | счётчик; временно `(levels,width)` вместо `T_CreateTexture=15` |
| `CreateVertexBuffer` (23) | `T_CreateVertexBuffer=16` | `m_fvf` при census | счётчик |
| `CreateIndexBuffer` (24) | — | `m_indexFormats` при census | счётчик без trace |
| `CreateRenderTarget` (25) | `T_CreateTexture=15` | `m_rtSizes` | счётчик; тег переиспользован |
| `CreateDepthStencilSurface` (26) | — | `OnCreateRenderTarget` → `m_rtSizes` | счётчик без trace |
| `CreateVertexShader` (75) | — | `m_vsCreated` | счётчик без trace |
| `SetVertexShader` (76) | — | `m_vsHandles`, `RtCapture.SetFvf()` | счётчик без trace |
| `CreatePixelShader` (87) | — | `m_psCreated` | счётчик без trace |
| `SetPixelShader` (88) | — | `m_psHandles` | счётчик без trace |
| `SetStreamSource` (83) | — | `m_strides` | счётчик без trace |
| `DrawPrimitive` (70) | `T_DrawPrimitive=17` | `m_draws` | счётчик |
| `DrawIndexedPrimitive` (71) | `T_DrawIndexedPrimitive=18` | `m_drawsIndexed` | счётчик |
| `DrawPrimitiveUP` (72) | `T_DrawPrimitiveUP=19` | `m_drawsUp`, RT capture | счётчик |
| `DrawIndexedPrimitiveUP` (73) | `T_DrawIndexedPrimitiveUP=20` | `m_drawsIndexedUp`, RT capture | счётчик |

Не перехватываются, хотя объявлены: `Dev_SetIndices=85`,
`ID3D3DSwapChain8::Present=3`. Остальные COM-методы (QI/AddRef/Release, `Lock`,
`Get*`, `SetVertexShaderConstant`, `SetLight`, `SetMaterial`,
`CreateCubeTexture`, `CreateVolumeTexture` и т.д.) идут транзитом в бэкенд.

Структура только одна: `d3d8::PresentParameters8` — 12 DWORD. `d3d8_min.h`
явно не использует `<d3d8.h>`.

Экспорты `res/d3d8.def`: `Direct3DCreate8@4`, `ValidatePixelShader@16`,
`ValidateVertexShader@20`, `DebugSetMute@0` (в DXVK-форке те же 4 с ординалами 2–5).

## 2. Что реально использует игра

Источники: `game/renderhook.log` (census 29.11, 5471 present),
`game/ChaosLegion_d3d8.log`, `game/ChaosLegion_d3d9.log`.

| Возможность | Факт | Вердикт |
|---|---|---|
| FVF / vertex format | `SetVertexShader`: `0x1C4` (XYZRHW\|DIFFUSE\|TEX1) — 384072; `0x112` (XYZ\|NORMAL\|TEX1) — 2868; `0x5404D2`, `0x540412`; `CreateVertexBuffer` FVF = 0 во всех 158 случаях | FVF приходит через `SetVertexShader`, не через `CreateVertexBuffer`. Stride: `0x4C=76`, `0x64=100`, `0x44=68` |
| Index buffers | 158 create, только формат `0x65` = `D3DFMT_INDEX16` | 16-bit индексы |
| Draw paths | `DrawPrimitive=0`, `DrawIndexedPrimitive=347249`, `DrawPrimitiveUP=591468`, `DrawIndexedPrimitiveUP=0` | UP-путь доминирует; типы примитивов не агрегированы |
| Texture stage state | Типы 1–6, `0xB`, `0xD..0x15`, `0x18`, `0x19`. BUMPENV/ARG0/RESULTARG не найдены | Комбайны и фильтры подтверждены; значения частично из временного trace: `LINEAR 1987 / POINT 570`, `MIP LINEAR 756 / NONE 512`, `LODBIAS 0`, `MAXMIPLEVEL 0`, `MAXANISOTROPY 1` |
| Texture formats | `0x15` A8R8G8B8 (177), `0x16` X8R8G8B8 (13), `0x17` R5G6B5 (4), `0x4B` D24S8 (3) | P8/A8P8, cubemap/volume логами не подтверждены |
| Render targets | `render-to-texture passes=318206`; размеры `512x512 : 4` | RTT подтверждён; формат не логируется |
| Depth/stencil | `EnableAutoDepthStencil=true`, `AutoDepthStencilFormat=0x4B`; clear flags `0x7` (5435), `0x3` (4161); RS `0x34..0x3B` | Depth+stencil подтверждены; значения — нет |
| Alpha/blend | RS `0xF`, `0x18`, `0x19`, `0x13/0x14`, `0x1B`, `0xAB` | Вызовы подтверждены; factor/op/ref — нет |
| Fog | RS `0x1C`, `0x22..0x26`, `0x30`, `0x8C` | Табличный и вершинный туман подтверждены; модели — нет |
| Lighting/material | RS `0x89`, `0x8B`, `0x8D`, `0x8E`, `0x8F`, `0x91..0x94`, `0x1D`, `0x97`, `0x98`, `0xA7`, `0xAA` | Fixed-function T&L/blend подтверждены; значения — нет |
| Shaders | `vertex shaders created=124`, `pixel shaders created=32`; `SetPixelShader=0` — 1986071 раз, плюс `0x15`, `0x19`, `0x1B`. Логи: `Unhandled D3DVSD_STREAMTESSMASK`, `Unhandled D3DVSD_TOKEN_TESSELLATOR`, `Unimplemented D3DRS_LINEPATTERN`, `Unhandled render state 26` | Есть и FF, и программируемый путь; токены тесселяции игнорируются |
| Present parameters | `640x505` windowed → `640x480` windowed → `640x480` fullscreen; fmt `0x16`, count=1, MSAA=0, SwapEffect=1, depth=true D24S8, interval=0 | Подтверждено; 1920×1080 только в старом census |
| Не подтверждено | point sprites, реальные clip-plane биты, wrap-режимы, bump-env, `COLORARG0/ALPHAARG0/RESULTARG`, cubemap/volume, ZBIAS, multisample mask, типы примитивов в UP, device type/behavior flags | явно «не подтверждено логами» |

## 3. Что переиспользовать из DXVK

| Путь | Модуль | Переиспользовать | Писать заново |
|---|---|---|---|
| `src/dxvk/dxvk_instance.*`, `dxvk_adapter.*`, `dxvk_options.*` | `DxvkInstance`, `DxvkAdapter` | Vulkan instance, выбор GPU, features/extensions, memory types, `createDevice` | D3D8-капы/форматы через `GetDeviceCaps`/`CheckDeviceFormat` |
| `src/dxvk/dxvk_device.*`, `dxvk_queue.*`, `dxvk_cmdlist.*`, `dxvk_context.*`, `dxvk_barrier.*`, `dxvk_staging.*`, `dxvk_memory.*` | `DxvkDevice`, queue, context | Устройство, очереди, команды, upload, барьеры, аллокации | D3D8 resource lifetime, `Lock/Unlock`, pool/usage |
| `src/dxvk/dxvk_image.*`, `dxvk_format.*`, `dxvk_framebuffer.*`, `dxvk_renderpass.*`, `dxvk_meta_{copy,blit,clear,mipgen,resolve}.*` | image/RT/depth | Текстуры, RTT, depth, MIP, clear/blit/resolve | D3D8-таблица форматов P8/A8P8/16-bit, палитровый upload |
| `src/dxvk/dxvk_sampler.*`, `dxvk_descriptor*.{h,cpp}` | `DxvkSampler` | Кеш сэмплеров, дескрипторы | Маппинг `D3DTSS_*` → sampler (`src/d3d8/d3d8_util.h:170-188`) |
| `src/dxvk/dxvk_shader*.{h,cpp}`, `dxvk_pipemanager.*`, `dxvk_pipelayout.*`, `src/spirv/`, `subprojects/dxbc-spirv/` | shader IR → SPIR-V | Компилятор/кеш | D3D8 VS 1.0/1.1 и PS 1.1–1.4 front-end, разбор `D3DVSD_*` |
| `src/d3d8/d3d8_shader.cpp:140-309`, `d3d8_util.h:190-204`, `d3d8_format.h`, `d3d8_caps.h` | текущий D3D8→D3D9 переводчик | Парсер `D3DVSD_TOKEN_*`, `IsFVF`/`GetShaderHandle`, `GetFormatStride`, `ZBIAS_SCALE` | Retarget на Vulkan; поддержать `TESSELLATOR`/`STREAMTESSMASK` |
| `src/d3d9/d3d9_fixed_function.*`, `src/d3d9/shaders/d3d9_fixed_function_*` | FF-генерация | Алгоритм комбайнов, alpha test, fog, lighting, vertex blend как эталон | Перенос на D3D8-нумерацию TSS/RS и 8 стадий |
| `src/d3d9/d3d9_shader.cpp`, `d3d9_shader_analysis.*` | DXBC lowering | `eLegacyAlphaTest`, `eLegacyFog`, `eLegacyClipPlanes`, `eLegacySamplerState`, `eLegacyTextureStage` | Адаптация под D3D8-константы |
| `src/dxvk/dxvk_presenter.*` | WSI | Swapchain, acquire/present, frame pacing, recreation | `PresentParameters8`, Reset, D3D8 swap-effect |
| `src/dxvk/dxvk_swapchain_blitter.*`, `src/dxvk/shaders/dxvk_present_*.glsl`, `dxvk_renderhook_fsr.glsl`, `dxvk_renderhook.h` | present + пост | blit/FXAA/SAT/CON/GAMMA/BLOOM/FSR/RT-shadow | Подключить свой backbuffer вместо D3D9-swapchain |
| `src/dxvk/hud/*` | HUD | Оверлей, если нужен | ImGui в исходниках не найден; нужен свой бэкенд |

Писать с нуля: COM/vtable `IDirect3D8`/`Device8`/Texture/Surface/VB/IB/SwapChain
с `__stdcall`; state-machine RS/TSS/FVF; FF-шейдеры под D3D8; `DrawPrimitiveUP`;
`Lock/Unlock`; `Get*/Check*` caps; Reset/device-lost.

## 4. Минимальный скелет PoC

Экспорты (x86 `__stdcall`): `Direct3DCreate8`, `ValidatePixelShader`,
`ValidateVertexShader`, `DebugSetMute`.

Порядок:

1. `DllMain` → лог/state.
2. `Direct3DCreate8(0xDC)` → `IDirect3D8` с реализацией/патчем `CreateDevice` (слот 15).
3. Игра запрашивает `GetAdapterCount`, `GetAdapterDisplayMode`, `EnumAdapterModes`,
   `GetDeviceCaps`, `CheckDeviceType/Format` — в прокси не перехватываются, но нужны.
4. `CreateDevice` → `DxvkInstance` → `DxvkAdapter` → `DxvkDevice` →
   `Presenter(hDeviceWindow, X8R8G8B8, 640×480)` → backbuffer + depth D24S8.
5. Кадр: `BeginScene` → `SetTransform` → `SetStreamSource`/`SetIndices` →
   `SetVertexShader(FVF/handle)` → `SetTexture`/`SetTextureStageState`/
   `SetRenderState` → `Clear` → `DrawPrimitiveUP` → `EndScene`.
6. `Present`: acquire swapchain image → backbuffer через `DxvkSwapchainBlitter`
   (пока FXAA) → submit → `presentImage` → `signalFrame`.
7. `Reset(pp)`: пересоздать swapchain/backbuffer/depth по тем же путям.

## 5. Риски несовместимости

| # | Риск | Подтверждение | Проверка |
|---|---|---|---|
| 1 | Токены тесселяции `D3DVSD` игнорируются | `ChaosLegion_d3d8.log`; `d3d8_shader.cpp:178-186,233-242` | дампить 124 declaration, посчитать токены, parity-кадр |
| 2 | TSS D3D8 ≠ D3D9 sampler state | `d3d8_util.h:170-188`; типы 1–6, `0xB`, `0xD..0x15`, `0x18`, `0x19` | снять `(stage,type,value)` после отката временного тега; сравнить с `d3d9_fixed_function` |
| 3 | FVF vs shader handle | `d3d8_util.h:190-204`; `0x1C4`, `0x112`, `0x5404xx`, stride 76/100/68 | логировать `IsFVF(handle)` и ожидаемый размер вершины |
| 4 | D3D8-специфика RS: `ALPHAREF` int, `ZBIAS` int 0..16, fog table, `LOCALVIEWER`, `NORMALIZENORMALS`, `MATERIALSOURCE` | `d8caps.h:8-10`, `d3d8_device.cpp:1388-1391` | value-level census RS, скриншот с FXAA=0 |
| 5 | Форматы/палитры | лог: только `0x15/0x16/0x17/0x4B`; ассеты палитровые по `REVERSE-ENGINEERING-FACTS.md` | восстановить тег `CreateTexture`, логировать `levels/usage/format/pool`, прогнать P8/A8P8 |
| 6 | UP-путь и `Lock/Unlock` | 591k `DrawPrimitiveUP`, прокси не ловит `Lock` | хеш payload одного UP-батча, проверить базовый индекс |
| 7 | `PresentParameters8` layout и Reset | 12 DWORD, windowed 1→0, interval=0, `IMMEDIATE_KHR` | дампить `pp` как 12 raw DWORD, сравнить swapchain после Reset |

## 6. Итог — что делать первым

1. **Снять value-level baseline**: откатить временную диагностику в `proxy.cpp`
   и записать `(stage,type,value)` TSS, `(state,value)` RS,
   `CreateTexture(levels/usage/format/pool)`, типы примитивов и `pp` как 12 DWORD.
2. **Parity-эталон**: один и тот же `_scene` с текущим DXVK-стеком — скриншот +
   хеш кадра, FXAA=0, `DXVK_RENDER_SCALE=1`.
3. **Собрать скелет `native-vk` как x86 DLL с 4 экспортами**, внутри — готовый
   `DxvkInstance/Adapter/Device/Presenter/SwapchainBlitter`; первая цель —
   заменить бэкенд и нарисовать один кадр через `Clear` + один `DrawPrimitiveUP`.
4. **Переносить FF по частоте**: сначала `SetVertexShader=0x1C4` и
   `SetPixelShader=0`, затем `MIPFILTER=LINEAR`/`MAXANISOTROPY=1`, потом 124 VS/32 PS.
5. **Не трогать RT-мост и FSR** до parity по базовому кадру.

> Ни один файл при подготовке отчёта не изменялся.
