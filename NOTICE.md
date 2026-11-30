# Third-party notices and boundaries

## What is deliberately not included

- `ChaosLegion.exe`, any patched executable, game DLLs, render backends.
- Game textures, models, archives, movies, saves, configuration data.
- Any asset or derivative asset from another game. Earlier experiments used a
  third-party character model; **none of those files or derived binaries are in
  this repository**. The model track is intentionally reframed toward original
  blank rigs / placeholder meshes.
- Vendored Vulkan headers, Wine/MinGW DirectX headers, toolchain binaries,
  DXVK sources or binaries, Upscayl/Real-ESRGAN binaries and models.

Use only your own lawfully obtained copies of the required games and tools.

## Dependencies you provide

| Dependency | Used by | License to check |
|---|---|---|
| Vulkan-Headers | `vulkan/` | Apache-2.0 OR MIT; retain upstream notices |
| MinGW-w64 headers / Wine D3D8 headers | `vulkan/` | Wine headers are LGPL-2.1+; MinGW-w64 has its own terms. This repo only supplies tiny wrapper headers. |
| Python 3.10+ | `x4/`, `model/` | PSF license |
| numpy, Pillow | `x4/tools/` | BSD-3-Clause / HPND respectively |
| Upscayl (+ `ultrasharp-4x` model) | `x4/tools/upscale4x_palette.py` | Proprietary/tool-specific; provide your own installation |
| DXVK (fork) | historical comparison only | Mixed OSS + proprietary notices; not bundled here |

If you redistribute a built DLL, comply with the licenses of every header and
library you linked. This repository does not grant rights to third-party code or
assets.

## Policy

Research only. Do not use pirated sources or bypass DRM/license checks. Keep all
experiments in an isolated copy and make backups before patching executables.
