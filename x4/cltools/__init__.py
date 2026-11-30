"""cltools — утилиты для разбора и правки Chaos Legion (PC).

Модули:
  exe_balance — таблица опыта легионов в .exe + профили/патчи
  alg         — файлы ALG (эффекты/камера/дроп)
  textures    — TGA<->PNG и встроенные текстуры в .cpc/.pac
  cpc         — модели .cpc (заголовок/секции/встроенные текстуры)
  uitex       — таблицы размеров UI-текстур в .exe
  renderer    — переключение рендер-бэкенда (Vulkan/DXVK или dgVoodoo)
"""

__all__ = ["exe_balance", "alg", "textures", "cpc", "uitex", "renderer"]
__version__ = "0.1.0"
