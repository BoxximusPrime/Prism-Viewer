@echo off
setlocal
set "renderer_argument="
set "occlusion_argument="
set "metrics_argument="
set "metrics_mode="
set "no_pause="
:arguments
if "%~1"=="" goto launch
if /i "%~1"=="--indexed-indirect" (
    set "renderer_argument=--indexed-indirect"
) else if /i "%~1"=="--no-occlusion" (
    set "occlusion_argument=--no-occlusion"
) else if /i "%~1"=="--metrics" (
    set "metrics_mode=1"
) else if /i "%~1"=="--no-pause" (
    set "no_pause=1"
) else (
    echo Usage: run.bat [--indexed-indirect] [--metrics] [--no-occlusion] [--no-pause]
    exit /b 1
)
shift /1
goto arguments

:launch
pushd "%~dp0"
set "result=%errorlevel%"
if not "%result%"=="0" goto finish

if not exist "build\release\Release\prism.exe" goto missing
if not exist "build\release\scene_vs.dxil" goto missing
if not exist "build\release\scene_ps.dxil" goto missing
if not exist "build\release\probe_sky_vs.dxil" goto missing
if not exist "build\release\probe_sky_ps.dxil" goto missing
if not exist "build\release\probe_filter.dxil" goto missing
if not exist "build\release\tone_vs.dxil" goto missing
if not exist "build\release\tone_ps.dxil" goto missing
if defined renderer_argument if not exist "build\release\scene_indirect_vs.dxil" goto missing
if defined renderer_argument if not exist "build\release\scene_indirect_ps.dxil" goto missing
if defined renderer_argument if not exist "build\release\scene_indirect_cull.dxil" goto missing
if not exist "build\release\ui_vs.dxil" goto missing
if not exist "build\release\ui_ps.dxil" goto missing
if not exist "build\release\glass_down.dxil" goto missing
if not exist "build\release\glass_h.dxil" goto missing
if not exist "build\release\glass_v.dxil" goto missing
if not exist "build\release\glass_vs.dxil" goto missing
if not exist "build\release\glass_ps.dxil" goto missing
if not defined metrics_mode goto run
set "stamp="
for /f %%i in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss-fffffff"') do set "stamp=%%i"
if not defined stamp goto metrics_failed
if not exist "build\metrics\" mkdir "build\metrics" 2>nul
if not exist "build\metrics\" goto metrics_failed
set "metrics_argument=--metrics build\metrics\%stamp%-frames.csv"
echo Metrics: "%cd%\build\metrics\%stamp%-frames.csv"
:run
"build\release\Release\prism.exe" %renderer_argument% %metrics_argument% %occlusion_argument%
set "result=%errorlevel%"
goto done

:metrics_failed
echo Prism could not prepare the metrics output folder or timestamp.
set "result=1"
goto done
:missing
echo Prism has not been built yet. Run build.bat first.
set "result=1"
:done
popd
:finish
if "%result%"=="0" goto no_pause
if defined no_pause goto no_pause
pause
:no_pause
exit /b %result%
