@echo off
rem Builds the installer, build\releases\Prism-<version>-<commit>-Setup.exe, from the staged viewer. Run stage.bat first.
rem Needs NSIS (winget install NSIS.NSIS).
setlocal
cd /d "%~dp0"
if not exist build\stage\Prism\prism.exe (echo Run stage.bat first.& exit /b 1)
rem makensis on the PATH, or where NSIS's own installer recorded it.
set MAKENSIS=makensis
where makensis >nul 2>nul && goto found
for /f "usebackq delims=" %%d in (`powershell -NoProfile -Command "(Get-ItemProperty HKLM:\Software\WOW6432Node\NSIS,HKLM:\Software\NSIS -ErrorAction SilentlyContinue | Select-Object -First 1).'(default)'"`) do set MAKENSIS="%%d\makensis.exe"
if not exist %MAKENSIS% (echo NSIS not found: winget install NSIS.NSIS& exit /b 1)
:found
for /f "usebackq delims=" %%n in (`powershell -NoProfile -Command "(Get-Item build\stage\Prism\prism.exe).VersionInfo.FileVersion"`) do set VERSION=%%n
for /f "usebackq delims=" %%n in (`powershell -NoProfile -Command "$v=(Get-Item build\stage\Prism\prism.exe).VersionInfo.FileVersion; $c=((Select-String -Path build\release\generated\prism_version.h -Pattern PRISM_COMMIT).Line -split [char]34)[1]; $v+[char]45+$c"`) do set BUILD=%%n
if not exist build\releases mkdir build\releases
%MAKENSIS% /V2 /DVERSION=%VERSION% /DBUILD=%BUILD% /DSOURCE=%~dp0build\stage\Prism /DOUTFILE=%~dp0build\releases\Prism-%BUILD%-Setup.exe installer\prism.nsi
if errorlevel 1 exit /b 1
echo Installer: %~dp0build\releases\Prism-%BUILD%-Setup.exe
