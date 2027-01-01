@echo off
setlocal
set "PY=python"
if exist "%~dp0python\python.exe" set "PY=%~dp0python\python.exe"
"%PY%" "%~dp0pc\office.py" %*
exit /b %errorlevel%
