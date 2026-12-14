@echo off
setlocal
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
cd /d "%ROOT%"

set "PY_EXE="
set "PY_ARGS="
if exist "%ROOT%\tools\portable\python\python.exe" (
    set "PY_EXE=%ROOT%\tools\portable\python\python.exe"
) else (
    where python >nul 2>&1 && set "PY_EXE=python"
)

if "%PY_EXE%"=="" (
    where py >nul 2>&1 && (
        set "PY_EXE=py"
        set "PY_ARGS=-3"
    )
)

if "%PY_EXE%"=="" (
    echo [ERROR] Python 3 was not found.
    echo Run "Shadow Hearts Nocturne Setup.cmd" once to install the portable toolchain,
    echo or install Python 3 from https://www.python.org/downloads/
    pause
    exit /b 1
)

if not exist "%ROOT%\scripts\nocturne_mod_studio.py" (
    echo [ERROR] Missing scripts\nocturne_mod_studio.py
    pause
    exit /b 1
)

echo Launching Shadow Hearts: Nocturne - Mod Studio (Beta)...
"%PY_EXE%" %PY_ARGS% -X utf8 "%ROOT%\scripts\nocturne_mod_studio.py" --install-dir "%ROOT%" %*
endlocal
