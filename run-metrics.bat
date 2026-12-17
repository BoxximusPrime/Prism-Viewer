@echo off
setlocal
call "%~dp0run.bat" --metrics %*
exit /b %errorlevel%
