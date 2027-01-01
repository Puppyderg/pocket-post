@echo off
if "%~1"=="" (echo Drag a .cia file onto this.& pause & exit /b)
setlocal
set "PY=python"
if exist "%~dp0python\python.exe" set "PY=%~dp0python\python.exe"
"%PY%" "%~dp0pc\pocket_post.py" install_cia "local_path=%~1"
pause
