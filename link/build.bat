@echo off
rem Builds out\ConvictionLink.exe (the window) and out\link-console.exe (tests, codes swapped by hand).
rem Needs Visual Studio 2022 or later (or its Build Tools) with the x86 C++ tools, and setup.bat run once.
setlocal
cd /d "%~dp0"
if not exist "..\deps\libjuice\src" (echo Run setup.bat first. & exit /b 1)
set "VS="
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%I"
if not defined VS (echo Visual Studio's C++ tools were not found. & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
if not exist out\obj mkdir out\obj
if not exist out\objs mkdir out\objs
set "J=..\deps\libjuice"
set "C=/nologo /O2 /MT /DNDEBUG /DJUICE_STATIC /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS /I%J%\include"
set "L=ws2_32.lib bcrypt.lib user32.lib"
cl %C% /W3 /DNO_SERVER /MP /wd4244 /wd4267 /I%J%\include\juice /c %J%\src\*.c /Foout\obj\ || exit /b 1
cl %C% /W4 /EHsc /std:c++17 src\console.cpp out\obj\*.obj /Foout\ /Feout\link-console.exe /link %L% /Brepro || exit /b 1
if exist src\app.cpp (
  rc /nologo /fo out\app.res src\app.rc || exit /b 1
  cl %C% /W4 /EHsc /std:c++17 /utf-8 src\app.cpp out\app.res out\obj\*.obj /Foout\ /Feout\ConvictionLink.exe /link /SUBSYSTEM:WINDOWS /MANIFEST:NO %L% gdi32.lib gdiplus.lib winhttp.lib shell32.lib dwmapi.lib comctl32.lib /Brepro || exit /b 1
)
rem libjuice's own relay server, so the relay can be tested without the internet
cl %C% /W3 /MP /wd4244 /wd4267 /I%J%\include\juice /c %J%\src\*.c /Foout\objs\ || exit /b 1
cl %C% /W4 tests\relay.c out\objs\*.obj /Foout\ /Feout\test-relay.exe /link ws2_32.lib bcrypt.lib || exit /b 1
out\link-console.exe --selftest
