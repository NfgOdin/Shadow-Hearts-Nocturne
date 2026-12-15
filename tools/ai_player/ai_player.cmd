@echo off
rem Written by NFG. Runs the AI Player with the repo's portable Python if it is there, else the one on PATH.
setlocal
set "PY=%~dp0..\portable\python\python.exe"
if not exist "%PY%" set "PY=python"
"%PY%" "%~dp0run.py" %*
