@echo off
setlocal
cd /d "%~dp0"
rem Builds build\interop_test.exe and the Softimage add-on in workgroup\Addons\XsiVulkanViewport.
rem XSISDK_ROOT may point at another Softimage SDK; the default is Softimage 2015 SP2.
if not defined XSISDK_ROOT set "XSISDK_ROOT=C:\Program Files\Autodesk\Softimage 2015 SP2\XSISDK"
where cl >nul 2>nul || call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
rem "build.bat plugin" builds only the add-on (no test programs): quicker while working on it
if not exist build\test mkdir build\test
if not exist build\plugin mkdir build\plugin
if not defined PLUGDIR set "PLUGDIR=workgroup\Addons\XsiVulkanViewport\Application\Plugins"
if not exist "%PLUGDIR%" mkdir "%PLUGDIR%"
rem (a package builds the Microsoft runtime into the add-on: CRT=/MT)
if not defined CRT set "CRT=/MD"
set "COMMON=src\gl_api.cpp src\interop.cpp src\environment.cpp src\color_lut.cpp src\match_cycles.cpp src\fx_graph.cpp src\displace.cpp"
if /i "%~1"=="plugin" goto plugin

cl /nologo /MP /W4 /EHsc /std:c++17 /O2 /MD /wd4100 /I third_party\vulkan /I src /Fo:build\test\ src\interop_test.cpp %COMMON% /Fe:build\interop_test.exe /link opengl32.lib user32.lib gdi32.lib
if errorlevel 1 goto fail
cl /nologo /MP /W4 /EHsc /std:c++17 /O2 /MD /wd4100 /I third_party\vulkan /I src /Fo:build\test\ src\volume_match.cpp %COMMON% /Fe:build\volume_match.exe /link opengl32.lib user32.lib gdi32.lib
if errorlevel 1 goto fail

:plugin
if not exist "%XSISDK_ROOT%\include\xsi_application.h" (
  echo Softimage SDK not found at "%XSISDK_ROOT%": the add-on was not built.
  goto fail
)
cl /nologo /MP /W3 /EHsc /std:c++17 /O2 %CRT% /LD /D_WINDOWS /DWIN64 /I third_party\vulkan /I src /I third_party\sky\include /I "%XSISDK_ROOT%\include" /Fo:build\plugin\ src\plugin.cpp src\xsi_definitions.cpp src\scene_mirror.cpp src\instance_place.cpp src\scene_timing.cpp src\megascans.cpp src\render_stall.cpp src\image_file.cpp src\isolation.cpp src\color_mix.cpp src\xsi_textures.cpp src\xsi_shaders.cpp src\ies.cpp src\fx_tree.cpp src\volume_graph.cpp src\sky_texture.cpp third_party\sky\source\sky_hosek.cpp third_party\sky\source\sky_multiple_scattering.cpp third_party\sky\source\sky_single_scattering.cpp %COMMON% /Fe:"%PLUGDIR%\XsiVulkanViewport.64.dll" /link /IMPLIB:build\plugin\XsiVulkanViewport.lib /LIBPATH:"%XSISDK_ROOT%\lib\nt-x86-64" sicppsdk.lib sicoresdk.lib opengl32.lib user32.lib gdi32.lib ole32.lib windowscodecs.lib
if errorlevel 1 goto fail
if /i "%~1"=="plugin" (echo Built: %PLUGDIR%\XsiVulkanViewport.64.dll & exit /b 0)
cl /nologo /MP /W4 /EHsc /std:c++17 /O2 /MD /wd4100 /I src /Fo:build\test\ src\fx_test.cpp src\fx_graph.cpp /Fe:build\fx_test.exe
if errorlevel 1 goto fail
build\fx_test.exe
if errorlevel 1 goto fail
cl /nologo /MP /W4 /EHsc /std:c++17 /O2 /MD /I src /Fo:build\test\ src\displace_test.cpp src\displace.cpp /Fe:build\displace_test.exe
if errorlevel 1 goto fail
build\displace_test.exe
if errorlevel 1 goto fail
cl /nologo /MP /W4 /EHsc /std:c++17 /O2 /MD /I src /Fo:build\test\ src\volume_graph_test.cpp src\volume_graph.cpp src\color_mix.cpp /Fe:build\volume_graph_test.exe
if errorlevel 1 goto fail
cl /nologo /MP /W3 /EHsc /std:c++17 /O2 /MD /I src /I third_party\sky\include /Fo:build\test\ src\sky_test.cpp src\sky_texture.cpp third_party\sky\source\sky_hosek.cpp third_party\sky\source\sky_multiple_scattering.cpp third_party\sky\source\sky_single_scattering.cpp /Fe:build\sky_test.exe
if errorlevel 1 goto fail
cl /nologo /MP /W3 /EHsc /std:c++17 /O2 /MD /I src /Fo:build\test\ src\bevel_test.cpp /Fe:build\bevel_test.exe
if errorlevel 1 goto fail
cl /nologo /MP /W3 /EHsc /std:c++17 /O2 /MD /I src /Fo:build\test\ src\ies_test.cpp src\ies.cpp /Fe:build\ies_test.exe
if errorlevel 1 goto fail
build\ies_test.exe
if errorlevel 1 goto fail
build\bevel_test.exe
if errorlevel 1 goto fail
build\sky_test.exe
if errorlevel 1 goto fail
build\volume_graph_test.exe
if errorlevel 1 goto fail
cl /nologo /MP /W4 /EHsc /std:c++17 /O2 /MD /I src /Fo:build\test\ src\xsi_textures_test.cpp src\xsi_textures.cpp src\xsi_shaders.cpp /Fe:build\xsi_textures_test.exe
if errorlevel 1 goto fail
build\xsi_textures_test.exe
if errorlevel 1 goto fail
rem (calls the installed render core: see "Softimage freeze during imports" in README.md)
cl /nologo /MP /W4 /EHsc /std:c++17 /O2 /MD /I src /Fo:build\test\ src\render_stall_test.cpp src\render_stall.cpp /Fe:build\render_stall_test.exe
if errorlevel 1 goto fail
echo Built: build\interop_test.exe and %PLUGDIR%\XsiVulkanViewport.64.dll
exit /b 0
:fail
echo Build failed
exit /b 1
