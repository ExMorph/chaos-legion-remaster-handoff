# native-vk source bundle

Содержит только наши исходники, GLSL, сгенерированный `nvk_shaders.h` и def-файл.

```text
src/       D3D8 device/stubs и Vulkan backend
include/   наши заголовки
compat/    тонкие wrapper-headers для D3D8 из вашего тулчейна
shaders/   GLSL + build-shaders.ps1 (опционально)
res/       d3d8_native.def
build/     сюда падает собранная DLL (не коммитить)
```

Сборка: [`build-mingw-public.bat`](build-mingw-public.bat), требования и test protocol —
[`../docs/01-vulkan.md`](../docs/01-vulkan.md). third-party заголовки и бинарники не
включены; см. [`../NOTICE.md`](../NOTICE.md).
