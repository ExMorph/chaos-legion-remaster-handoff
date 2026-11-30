@echo off
setlocal
set "ROOT=%~dp0"

if "%MINGW_CXX%"=="" set "MINGW_CXX=i686-w64-mingw32-g++.exe"
if "%VULKAN_INCLUDE_DIR%"=="" (
  echo set VULKAN_INCLUDE_DIR to the directory containing vulkan\vulkan.h
  exit /b 1
)

if not exist "%ROOT%build" mkdir "%ROOT%build"

"%MINGW_CXX%" -std=c++20 -O2 -m32 -Wall -Wextra ^
  -Wno-missing-field-initializers -Wno-cast-function-type ^
  -fno-exceptions -fno-rtti ^
  -I"%ROOT%include" -I"%ROOT%compat\include" -I"%VULKAN_INCLUDE_DIR%" ^
  -shared -static -static-libgcc -static-libstdc++ ^
  -o "%ROOT%build\d3d8_native.dll" ^
  "%ROOT%src\d3d8_main.cpp" ^
  "%ROOT%src\vk_loader.cpp" ^
  "%ROOT%src\nvk_log.cpp" ^
  "%ROOT%src\vk_device.cpp" ^
  "%ROOT%src\vk_resource.cpp" ^
  "%ROOT%src\nvk_render.cpp" ^
  "%ROOT%src\d3d8_device.cpp" ^
  "%ROOT%src\d3d8_stubs.cpp" ^
  "%ROOT%res\d3d8_native.def" -luuid
if errorlevel 1 exit /b 1

echo.
echo [native-vk] built: %ROOT%build\d3d8_native.dll
endlocal
