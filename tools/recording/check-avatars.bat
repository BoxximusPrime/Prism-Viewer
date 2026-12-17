@echo off
setlocal
pushd "%~dp0..\.."
if errorlevel 1 exit /b 1
if not exist "build\release\Release\prism.exe" goto missing
for /f %%i in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss-ffff"') do set "stamp=%%i"
if not defined stamp goto missing
set "base=build\avatars-live-%stamp%"
"build\release\Release\prism.exe" --indexed-indirect --adaptive-streaming --no-evidence-image --record-seconds 310 --record-world "%base%.events" --metrics "%base%.csv" --mesh-evidence "%base%" --asset-diagnostics "%base%.asset-issues.json"
set "result=%errorlevel%"
goto done
:missing
echo Run build.bat first.
set "result=1"
:done
popd
if not "%result%"=="0" pause
exit /b %result%
