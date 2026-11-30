# Chaos Legion remaster research handoff

Этот репозиторий — **чистый исследовательский handoff**, чтобы сторонний человек мог
продолжить одно из трёх независимых направлений. Здесь **нет** игровых exe/DLL,
текстур, моделей, архивов, сохранений и файлов из других игр. Бинарные ассеты нужно
получать только из своей законно приобретённой копии Chaos Legion.

## Три направления

| Трек | Что уже есть | Документ |
|---|---|---|
| **Vulkan** | нативный x86 `D3D8 → Vulkan` бэкенд: swapchain, текстуры/upload, FF-конвейер, `vkCmdDraw`/`vkCmdDrawIndexed`, p50/p95/p99 и VRAM-бюджет | [`docs/01-vulkan.md`](docs/01-vulkan.md) |
| **Замена модели** | рантайм-подмена меша через D3D8-прокси; формат вершины и костные константы описаны. Целевой ассет — **оригинальная болванка/пустые кости**, не персонаж из другой игры | [`docs/02-model-replacement.md`](docs/02-model-replacement.md) |
| **X4-апскейл текстур** | пайплайн честного 4× TIM/TGA с сохранением палитры, alpha и origin bit; патчер exe для UI-квадов | [`docs/03-x4-upscale.md`](docs/03-x4-upscale.md) |

Общий индекс прежних находок — [`docs/00-INDEX.md`](docs/00-INDEX.md), текущий
технический срез — [`docs/GAME-HANDOFF.md`](docs/GAME-HANDOFF.md), Convention для
агентов — [`docs/AGENT-TASK-PACKS.md`](docs/AGENT-TASK-PACKS.md).

## Правила

1. Работать только с **законно owned** копией игры, в отдельной тестовой папке.
2. Не публиковать и не копировать в этот репозиторий ассеты игры или другой игры.
3. Не использовать пиратские источники и обходы DRM/лицензионных ограничений.
4. Перед правкой exe — бэкап; перед сборкой бэкенда — сверка своего состояния.
5. Визуальную оценку картинки делает человек; автоматические smoke-тесты только технические.

## Лицензии

- Исходный код в `vulkan/`, `x4/tools/`, `model/tools/` — **MIT** ([`LICENSE`](LICENSE)).
- Документация `*.md` — **CC BY 4.0** ([`LICENSE-DOCS.md`](LICENSE-DOCS.md)).
- Сторонние зависимости **не включены**; их лицензии и способ подключения описаны
  в [`NOTICE.md`](NOTICE.md).

## Быстрый старт по Vulkan

```powershell
# 1) Install Vulkan-Headers and a 32-bit MinGW-w64 toolchain.
# 2) Point env vars at them.
$env:VULKAN_INCLUDE_DIR = '<vulkan-headers>\include'
$env:MINGW_CXX = '<mingw-w64>\bin\i686-w64-mingw32-g++.exe'

# 3) Build. No game DLLs are bundled or overwritten.
& '.\vulkan\build-mingw-public.bat'
```

Детали и acceptance criteria — [`docs/01-vulkan.md`](docs/01-vulkan.md).
