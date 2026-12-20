@echo off
rem The organizer only: starts the game as the tourney's server member (SSBU_TOURNEY_SERVER=1) in a relay room, the
rem log in build\tourney_server.log. Everyone else just joins the room as usual. Needs Install Tourney.bat first.
rem Run it from the unzipped OpenSmash-Tourney folder (beside its tourney folder) or a git checkout's launchers folder.
rem See docs\TOURNEY.md.
setlocal
set "SCRIPT=%~dp0tourney\install.ps1"
if not exist "%SCRIPT%" set "SCRIPT=%~dp0..\tools\tourney_install.ps1"
if not exist "%SCRIPT%" goto nozip
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%" -Server %*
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
