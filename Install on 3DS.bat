@echo off
if "%~1"=="" (echo Drag a .cia file onto this.& pause & exit /b)
python "%~dp0pc\pocket_post.py" install_cia "local_path=%~1"
pause
