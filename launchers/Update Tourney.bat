@echo off
rem Tourney mode, one step: downloads the latest OpenSmash-Tourney.zip from the tourney releases and installs it when
rem it differs from the game in place (or tourney mode was never installed), keeping the unzipped files in the
rem OpenSmash folder's "Tourney" folder (Tourney Server.bat is there for the organizer). Install puts a copy of this file
rem in the OpenSmash folder: double-click it there for every update (or use the tourney update button in the game's menu).
rem The work is tourney\update.ps1 (tools/tourney_update.ps1), run from a copy in %TEMP% since the update replaces it;
rem none beside this file: the latest is downloaded (the release's tourney-setup.ps1). See docs\TOURNEY.md.
setlocal
rem (where this file is: the updater looks for the OpenSmash folder there and in the folder above)
set "TOURNEY_FROM=%~dp0."
set "TOURNEY_FOLDER="
set "UPD=%TEMP%\tourney_update.ps1"
set "SRC=%~dp0tourney\update.ps1"
if not exist "%SRC%" set "SRC=%~dp0Tourney\tourney\update.ps1"
if not exist "%SRC%" goto fetch
copy /y "%SRC%" "%UPD%" >nul
if errorlevel 1 goto fetch
goto run
:fetch
echo Downloading the tourney updater...
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "$ProgressPreference = 'SilentlyContinue'; [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor 3072; Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/almoamenahmed/OpenSmash-Ultimate/releases/latest/download/tourney-setup.ps1' -OutFile $env:UPD"
if errorlevel 1 goto failed
:run
rem (one line: the update may replace this file while it runs, and cmd reads a batch file line by line)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%UPD%" -Pause & exit /b
:failed
echo.
echo The updater could not be downloaded (see above). Check the internet connection, then run this again.
echo.
pause
exit /b 1
