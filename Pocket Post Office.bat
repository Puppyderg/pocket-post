@echo off
setlocal
set "PY=pythonw"
if exist "%~dp0python\pythonw.exe" set "PY=%~dp0python\pythonw.exe"
start "" "%PY%" "%~dp0pc\office.py"
