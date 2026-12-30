@echo off
rem Gets libjuice 1.7.6 and applies our changes to it. Needs git. Run once, before link\build.bat.
setlocal
cd /d "%~dp0"
if exist deps\libjuice (echo deps\libjuice is already there. & exit /b 0)
git clone -q -c advice.detachedHead=false --depth 1 -b v1.7.6 https://github.com/paullouisageneau/libjuice deps\libjuice || exit /b 1
git -C deps\libjuice apply --ignore-whitespace "%~dp0patches\libjuice.patch" || exit /b 1
echo Ready: now run link\build.bat
