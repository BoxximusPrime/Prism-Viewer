@echo off
setlocal
pushd "%~dp0..\.."
set "result=%errorlevel%"
if not "%result%"=="0" goto finish

if not exist "build\release\Release\prism.exe" goto missing
if not exist "build\release\scene_vs.dxil" goto missing
if not exist "build\release\scene_ps.dxil" goto missing
if not exist "build\release\ui_vs.dxil" goto missing
if not exist "build\release\ui_ps.dxil" goto missing
if not exist "build\release\glass_down.dxil" goto missing
if not exist "build\release\glass_h.dxil" goto missing
if not exist "build\release\glass_v.dxil" goto missing
if not exist "build\release\glass_vs.dxil" goto missing
if not exist "build\release\glass_ps.dxil" goto missing
for /f %%i in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss-ffff"') do set "stamp=%%i"
if not defined stamp goto missing
set "base=build\avatars-%stamp%"
"build\release\Release\prism.exe" --record-seconds 310 --record-world "%base%.events" --mesh-evidence "%base%" --asset-bundle "%base%-assets"
set "result=%errorlevel%"
goto done

:missing
echo Prism could not start. Run build.bat first.
set "result=1"
:done
popd
:finish
if not "%result%"=="0" if /i not "%~1"=="--no-pause" pause
exit /b %result%
