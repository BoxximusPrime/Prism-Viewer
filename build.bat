@echo off
setlocal
pushd "%~dp0"
set "result=%errorlevel%"
if not "%result%"=="0" goto finish

cmake --preset release
set "result=%errorlevel%"
if not "%result%"=="0" goto done
rem Compile up to 12 files at once (cl adds _CL_ to its options). Not MSBuild's UseMultiToolTask: it skipped files that needed compiling.
set "_CL_=/MP12"
cmake --build --preset release
set "result=%errorlevel%"

:done
popd
:finish
if /i "%~1"=="--no-pause" exit /b %result%
if /i "%~2"=="--no-pause" exit /b %result%
pause
exit /b %result%
