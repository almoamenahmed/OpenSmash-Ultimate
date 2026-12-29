@echo off
rem Tourney mode, one step: downloads the latest OpenSmash-Tourney.zip from the tourney releases, unpacks it into
rem the OpenSmash folder's "Tourney" folder (Tourney Server.bat is there for the organizer) and installs it.
rem Install Tourney.bat puts a copy of this file in the OpenSmash folder: double-click it there for every update.
rem The PowerShell part is below the #PS-START line. See docs\TOURNEY.md.
setlocal
set "UPD_SELF=%~f0"
rem (one line: the install may replace this file while it runs, and cmd reads a batch file line by line)
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "$s = [IO.File]::ReadAllText($env:UPD_SELF); $i = $s.LastIndexOf('#PS-' + 'START'); Invoke-Expression $s.Substring($i)" & echo. & pause & exit /b

#PS-START
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$url = 'https://github.com/almoamenahmed/OpenSmash-Ultimate/releases/latest/download/OpenSmash-Tourney.zip'
function Is-Install([string]$d) { $d -and (Test-Path -LiteralPath (Join-Path $d 'build\ssbu.exe') -PathType Leaf) }
# (the version build\tourney.txt names, '' when none - or when build\ssbu.exe is no longer the exe it put there: a
#  launcher rebuild, e.g. HDR's plugins, puts the official one back, and the tourney needs installing again)
function Installed([string]$root) {
    $f = Join-Path $root 'build\tourney.txt'
    if (-not (Test-Path -LiteralPath $f)) { return '' }
    $v = ''; $sha = ''
    foreach ($l in Get-Content -LiteralPath $f) {
        if ($l -match '^version\s+(\S+)') { $v = $Matches[1] }
        if ($l -match '^sha256\s+(\S+)') { $sha = $Matches[1] }
    }
    $exe = Join-Path $root 'build\ssbu.exe'
    if ($sha -and (Test-Path -LiteralPath $exe) -and (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash -ne $sha) {
        Write-Host "build\ssbu.exe is no longer the tourney one ($v was installed; an OpenSmash rebuild replaced it): installing again."
        return ''
    }
    return $v
}
# (the OpenSmash folder: this file's, the one above it (run from <OpenSmash>\Tourney), else the launcher's own note of it;
#  none: the installer finds it or asks)
function Find-Root {
    $here = Split-Path -Parent $env:UPD_SELF
    $c = @($here, (Split-Path -Parent $here))
    try {
        $f = Join-Path $env:LOCALAPPDATA 'OpenSmash\project_folder.txt'
        if (Test-Path -LiteralPath $f) { $c += @(Get-Content -LiteralPath $f -Encoding UTF8 -TotalCount 1)[0].Trim().Trim('"') }
    } catch { }
    foreach ($d in $c) { if (Is-Install $d) { return $d } }
    return $null
}
# (the zip's exe for this install's instruction set, its SHA-256)
function Zip-Sha([string]$x, [string]$root) {
    $isa = 'avx2'
    $f = Join-Path $root 'build\isa.txt'
    if (Test-Path -LiteralPath $f) { $l = @(Get-Content -LiteralPath $f -TotalCount 1); if ($l.Count) { $isa = $l[0].Trim() } }
    $e = Join-Path $x "tourney\$isa\ssbu.exe"
    if (Test-Path -LiteralPath $e) { return (Get-FileHash -LiteralPath $e -Algorithm SHA256).Hash }
    return ''
}
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $here = Split-Path -Parent $env:UPD_SELF
    # (the OpenSmash folder: this file's, or the one above when it runs from the Tourney folder; else the installer finds it)
    $root = Find-Root
    if (Get-Process -Name ssbu -ErrorAction SilentlyContinue) { throw 'The game is running: close it, then run this again.' }

    $work = Join-Path $env:TEMP 'OpenSmash-Tourney-update'
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    $zip = Join-Path $work 'OpenSmash-Tourney.zip'
    Write-Host 'Downloading the latest tourney update...'
    Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $zip
    $x = Join-Path $work 'x'
    Expand-Archive -LiteralPath $zip -DestinationPath $x -Force
    $new = (@(Get-Content -LiteralPath (Join-Path $x 'tourney\version.txt') -TotalCount 1) + @(''))[0].Trim()
    $cur = if ($root) { Installed $root } else { '' }
    Write-Host "Latest: $new   Installed: $(if ($cur) { $cur } else { 'none' })"

    $inst = Join-Path $x 'tourney\install.ps1'
    $args2 = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $inst)
    if ($root) { $args2 += @('-Folder', $root) }
    $same = $false
    if ($root -and $cur) {
        $exe = Join-Path $root 'build\ssbu.exe'
        $same = (Zip-Sha $x $root) -eq (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
    }
    if ($same) {
        Write-Host 'Already up to date: nothing to install.'
    } else {
        & powershell.exe @args2
        if ($LASTEXITCODE -ne 0) { throw 'The install did not finish (see above). Nothing else was changed.' }
        if (-not $root) { $root = Find-Root }
    }

    # (the unpacked zip kept in <OpenSmash>\Tourney: Tourney Server.bat and Uninstall Tourney.bat for later)
    if ($root) {
        $keep = Join-Path $root 'Tourney'
        New-Item -ItemType Directory -Force -Path $keep | Out-Null
        Copy-Item -Path (Join-Path $x '*') -Destination $keep -Recurse -Force
        Get-ChildItem -LiteralPath $keep -Recurse -File | ForEach-Object { try { Unblock-File -LiteralPath $_.FullName } catch { } }
        Write-Host ''
        Write-Host "Done. Tourney $new is installed in $root."
        Write-Host 'Next time, double-click "Update Tourney.bat" in that folder again.'
    }
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    exit 0
} catch {
    Write-Host ''
    Write-Host $_.Exception.Message
    exit 1
}
