@echo off
rem Lays out the packaged viewer in build\stage\Prism from the last release build (CMake's install rules):
rem prism.exe and its libraries, shaders, ui, data and licenses. Run build.bat first. The build's prism.exe,
rem prism.map and prism.pdb are kept in build\symbols\<version>-<commit>, to read testers' crash reports with.
setlocal
cd /d "%~dp0"
if exist build\stage\Prism rmdir /s /q build\stage\Prism
cmake --install build\release --config Release --prefix build\stage\Prism --component viewer
if errorlevel 1 exit /b 1
for /f "usebackq delims=" %%n in (`powershell -NoProfile -Command "$v=(Get-Item build\release\Release\prism.exe).VersionInfo.FileVersion; $c=((Select-String -Path build\release\generated\prism_version.h -Pattern PRISM_COMMIT).Line -split [char]34)[1]; $v+[char]45+$c"`) do set BUILD=%%n
if not exist build\symbols\%BUILD% mkdir build\symbols\%BUILD%
copy /y build\release\Release\prism.exe build\symbols\%BUILD%\ >nul
copy /y build\release\Release\prism.map build\symbols\%BUILD%\ >nul
if exist build\release\Release\prism.pdb copy /y build\release\Release\prism.pdb build\symbols\%BUILD%\ >nul
echo Staged %BUILD% in %~dp0build\stage\Prism
echo Symbols in %~dp0build\symbols\%BUILD%
