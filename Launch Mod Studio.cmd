@echo off
setlocal
cd /d "%~dp0"

set "PY_EXE="
if exist "%~dp0tools\portable\python\python.exe" (
    set "PY_EXE=%~dp0tools\portable\python\python.exe"
) else (
    where python >nul 2>&1 && set "PY_EXE=python"
)

if "%PY_EXE%"=="" (
    where py >nul 2>&1 && set "PY_EXE=py -3"
)

if "%PY_EXE%"=="" (
    echo [ERROR] Python 3 was not found.
    echo Run "Shadow Hearts Nocturne Setup.cmd" once to install the portable toolchain,
    echo or install Python 3 from https://www.python.org/downloads/
    pause
    exit /b 1
)

if not exist "%~dp0scripts\nocturne_mod_studio.py" (
    echo [ERROR] Missing scripts\nocturne_mod_studio.py
    pause
    exit /b 1
)

echo Launching Shadow Hearts: Nocturne — Mod Studio (Beta)...
%PY_EXE% "%~dp0scripts\nocturne_mod_studio.py" --install-dir "%~dp0" %*
endlocal
