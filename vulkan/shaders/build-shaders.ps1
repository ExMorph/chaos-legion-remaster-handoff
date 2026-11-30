$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSCommandPath
$glslang = '<GLSLANG_TOOLCHAIN>\bin\glslangValidator.exe'
$header = Join-Path (Split-Path -Parent $root) 'include\nvk_shaders.h'

& $glslang -V (Join-Path $root 'nvk_ff.vert') -o (Join-Path $root 'nvk_ff.vert.spv')
if ($LASTEXITCODE -ne 0) { throw 'vertex shader compilation failed' }
& $glslang -V (Join-Path $root 'nvk_ff.frag') -o (Join-Path $root 'nvk_ff.frag.spv')
if ($LASTEXITCODE -ne 0) { throw 'fragment shader compilation failed' }

$lines = @('#pragma once', '', '// Generated from shaders/*.spv by build-shaders.ps1. Do not edit by hand.', '#include <cstdint>', '', 'namespace nvk {', '')
foreach ($pair in @(@('nvk_ff_vert_spv', 'nvk_ff.vert.spv'), @('nvk_ff_frag_spv', 'nvk_ff.frag.spv'))) {
  $name = $pair[0]
  $bytes = [System.IO.File]::ReadAllBytes((Join-Path $root $pair[1]))
  $words = @()
  for ($i = 0; $i -lt $bytes.Length; $i += 4) {
    $words += [System.BitConverter]::ToUInt32($bytes, $i).ToString()
  }
  $lines += "static const uint32_t $name[] = {"
  for ($i = 0; $i -lt $words.Length; $i += 12) {
    $chunk = $words[$i..([Math]::Min($i + 11, $words.Length - 1))] -join ', '
    $lines += "  $chunk,"
  }
  $lines += '};'
  $lines += ''
}
$lines += '}  // namespace nvk'
$lines += ''
[System.IO.File]::WriteAllLines($header, $lines, [System.Text.UTF8Encoding]::new($false))
Write-Output "[nvk] shaders -> $header"
