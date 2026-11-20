@echo off
setlocal
rem Reviewer-only CCS Python launcher, same entry point as tools/ccs_probe.py.
set PYTHONDONTWRITEBYTECODE=1
set TEMP=%~dp0..\build\fw\temp
set TMP=%TEMP%
call C:\ti\ccs2100\ccs\scripting\python\run.bat "%~dp0dma_abort_watch.py" %*
exit /b %errorlevel%
