@echo off
rem Tourney mode for an OpenSmash installed with its launcher: puts the tourney runtime (OpenSmash-Tourney.zip) into
rem the OpenSmash folder, keeping the original in build\pre-tourney. Double-click it in the unzipped folder.
rem See docs\TOURNEY.md.
setlocal
set "SCRIPT=%~dp0tourney\install.ps1"
if not exist "%SCRIPT%" set "SCRIPT=%~dp0..\tools\tourney_install.ps1"
if not exist "%SCRIPT%" goto nozip
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%" %*
set "RESULT=%ERRORLEVEL%"
echo.
pause
exit /b %RESULT%
:nozip
echo Unzip OpenSmash-Tourney.zip first (right-click it, Extract All), then double-click this file
echo in the unzipped folder. Started from inside the zip, it cannot find tourney\install.ps1.
echo.
pause
exit /b 1
