@echo off
setlocal
pushd "%~dp0"
set "result=%errorlevel%"
if not "%result%"=="0" goto finish

cmake --preset release
set "result=%errorlevel%"
if not "%result%"=="0" goto done
cmake --build --preset release
set "result=%errorlevel%"

:done
popd
:finish
if /i "%~1"=="--no-pause" exit /b %result%
if /i "%~2"=="--no-pause" exit /b %result%
pause
exit /b %result%
