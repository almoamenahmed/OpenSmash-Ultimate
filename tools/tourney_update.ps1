# Tourney mode: the one updater and first-time setup (docs/TOURNEY.md). It downloads the latest OpenSmash-Tourney.zip,
# installs it with the zip's own tourney\install.ps1 when it differs from the build\ssbu.exe in place (or tourney mode
# was never installed), and keeps the unzipped files in <OpenSmash>\Tourney (Tourney Server.bat for the organizer,
# tourney\update.ps1 = this file, which the game's tourney update button runs).
#
# Where it is:  this repo's tools/tourney_update.ps1; in the zip tourney\update.ps1; in each release also the asset
#               tourney-setup.ps1 (.github/workflows/tourney-release.yml). Three ways to run it:
#   1. first-time setup, pasted into PowerShell (no file, no parameters; settings from environment variables):
#        [Net.ServicePointManager]::SecurityProtocol = 'Tls12'; irm https://github.com/almoamenahmed/OpenSmash-Ultimate/releases/latest/download/tourney-setup.ps1 | iex
#   2. "Update Tourney.bat" (launchers/): powershell.exe -File %TEMP%\tourney_update.ps1 -Pause
#   3. the game itself (v13: a newer one found as it starts, or its tourney update button): powershell.exe -NoProfile
#        -ExecutionPolicy Bypass -File %TEMP%\tourney_update.ps1 -Folder "<OpenSmash>" -Live, hidden, its output in
#        build\tourney_update.log; the game goes on meanwhile and starts itself again once it is installed.
#      (v12's button: -WaitPid <the game's pid> -Restart, the game closed first.)
# Whoever starts it from <OpenSmash>\Tourney\tourney\update.ps1 copies it to %TEMP% first and runs the copy: the update
# replaces <OpenSmash>\Tourney\* , this file included.
#
# Parameters (as file; -Name value or -Name:value):
#   -Folder <dir>   the OpenSmash folder (refused when it has no build\ssbu.exe). Else (env TOURNEY_FOLDER) found:
#                   -From <dir> (env TOURNEY_FROM: where the caller lives, e.g. the bat's folder) and the folder above
#                   it, this file's folders, %LOCALAPPDATA%\OpenSmash\project_folder.txt, then the zip's install.ps1
#                   -Find (running launcher, shortcuts, common folders) and its folder picker.
#   -WaitPid <n>    wait up to 60 s for that process (the game) to exit first; without it, a running game is refused.
#   -Restart        then start <OpenSmash>\OpenSmash.exe (the launcher), detached, unless one is open already (after a
#                   failure too, once Enter is pressed: the game is as it was).
#   -Live           install while the game runs (the zip's install.ps1 -Live: the running files renamed aside); no
#                   waiting, no questions. Needs -Folder.
#   -Pause          wait for Enter at the end (always on failure with -WaitPid), so the window stays readable.
# Env TOURNEY_ZIP_URL: another zip (a URL or a local file) instead of the latest release's.
# Exit code 0: installed or up to date; 1: failed or nothing to install into. Windows PowerShell 5.1, ASCII only.

function Invoke-TourneyUpdate {
    param(
        [string]$Folder,
        [string]$From,
        [int]$WaitPid = 0,
        [switch]$Restart,
        [switch]$Live,
        [switch]$Pause,
        [string]$Self
    )
    $ErrorActionPreference = 'Stop'
    $ProgressPreference = 'SilentlyContinue'
    $url = 'https://github.com/almoamenahmed/OpenSmash-Ultimate/releases/latest/download/OpenSmash-Tourney.zip'
    if ($env:TOURNEY_ZIP_URL) { $url = $env:TOURNEY_ZIP_URL }
    if (-not $Folder -and $env:TOURNEY_FOLDER) { $Folder = $env:TOURNEY_FOLDER }
    if (-not $From -and $env:TOURNEY_FROM) { $From = $env:TOURNEY_FROM }

    function Full([string]$d) { $f = [IO.Path]::GetFullPath($d); if ($f.Length -gt 3) { $f = $f.TrimEnd('\', '/') }; return $f }
    function Is-Install([string]$d) {
        if (-not $d) { return $false }
        try { return (Test-Path -LiteralPath (Join-Path $d 'build\ssbu.exe') -PathType Leaf) } catch { return $false }
    }
    function Game-Running { return @(Get-Process -Name ssbu, ssbu_new -ErrorAction SilentlyContinue).Count -gt 0 }
    # (.NET, not Get-FileHash / Expand-Archive: those come from script modules (.psm1), which a pasted irm | iex run in a
    #  Windows PowerShell whose execution policy is the default Restricted cannot load)
    function Sha([string]$p) {
        $h = [Security.Cryptography.SHA256]::Create(); $s = [IO.File]::OpenRead($p)
        try { return [BitConverter]::ToString($h.ComputeHash($s)).Replace('-', '') } finally { $s.Dispose(); $h.Dispose() }
    }
    # (the version build\tourney.txt names, '' when none - or when build\ssbu.exe is no longer the exe it put there: a
    #  launcher rebuild, e.g. HDR's plugins, puts the official one back, and the tourney needs installing again)
    function Installed([string]$root) {
        $f = Join-Path $root 'build\tourney.txt'
        if (-not (Test-Path -LiteralPath $f)) { return '' }
        $v = ''; $sha = ''
        foreach ($l in @(Get-Content -LiteralPath $f)) {
            if ($l -match '^version\s+(\S+)') { $v = $Matches[1] }
            if ($l -match '^sha256\s+(\S+)') { $sha = $Matches[1] }
        }
        $exe = Join-Path $root 'build\ssbu.exe'
        if ($sha -and (Test-Path -LiteralPath $exe) -and (Sha $exe) -ne $sha) {
            Write-Host "build\ssbu.exe is no longer the tourney one ($v was installed; an OpenSmash rebuild replaced it): installing again."
            return ''
        }
        return $v
    }
    # (the OpenSmash folder from what is known here; $null: the zip's install.ps1 looks further)
    function Find-Root {
        if ($Folder) {
            if (Is-Install $Folder) { return (Full $Folder) }
            throw "$Folder has no build\ssbu.exe: that is not an OpenSmash folder with a built game."
        }
        $c = New-Object System.Collections.Generic.List[string]
        foreach ($start in @($From, $(if ($Self) { Split-Path -Parent $Self }))) {
            $d = $start
            for ($i = 0; $d -and $i -lt 3; $i++) { $c.Add($d); $d = Split-Path -Parent $d }
        }
        try {
            $f = Join-Path $env:LOCALAPPDATA 'OpenSmash\project_folder.txt'
            if (Test-Path -LiteralPath $f) { $c.Add(@(Get-Content -LiteralPath $f -Encoding UTF8 -TotalCount 1)[0].Trim().Trim('"')) }
        } catch { }
        foreach ($d in $c) { if (Is-Install $d) { return (Full $d) } }
        return $null
    }
    function Isa([string]$root) {
        $f = Join-Path $root 'build\isa.txt'
        if (Test-Path -LiteralPath $f) { $l = @(Get-Content -LiteralPath $f -TotalCount 1); if ($l.Count -and $l[0].Trim()) { return $l[0].Trim() } }
        return 'avx2'
    }
    # (every file under $from into $to, folders made, the downloaded mark taken off)
    function Copy-Tree([string]$from, [string]$to) {
        $n = (Full $from).Length + 1
        foreach ($f in @(Get-ChildItem -LiteralPath $from -Recurse -File -Force)) {
            $dst = Join-Path $to $f.FullName.Substring($n)
            [void][IO.Directory]::CreateDirectory((Split-Path -Parent $dst))
            Copy-Item -LiteralPath $f.FullName -Destination $dst -Force
            try { Unblock-File -LiteralPath $dst } catch { }
        }
    }
    # (Windows PowerShell for the zip's install.ps1, whatever runs this; elsewhere this one, for tests)
    function PS-Exe {
        if ($env:SystemRoot) {
            $p = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
            if (Test-Path -LiteralPath $p) { return $p }
        }
        return (Get-Process -Id $PID).Path
    }
    # (the launcher, detached; not when one is open already: its single-instance check would end the new one unseen)
    function Start-Launcher([string]$root) {
        $launcher = Join-Path $root 'OpenSmash.exe'
        if (-not (Test-Path -LiteralPath $launcher)) { Write-Host "(no OpenSmash.exe in $root to start: start OpenSmash as usual)"; return }
        if (@(Get-Process -Name OpenSmash -ErrorAction SilentlyContinue).Count -gt 0) { Write-Host 'OpenSmash is still open: press Play there.'; return }
        Write-Host 'Starting OpenSmash...'
        $si = New-Object System.Diagnostics.ProcessStartInfo
        $si.FileName = $launcher; $si.WorkingDirectory = $root; $si.UseShellExecute = $true
        [void][Diagnostics.Process]::Start($si)
    }
    function Run-Install([string]$inst, [string[]]$more) {
        $a = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $inst) + $more
        & (PS-Exe) @a | Out-Host   # (its lines shown, not returned)
        return $LASTEXITCODE
    }

    $code = 1
    $work = $null
    $root = $null
    $restarted = $false
    # (one update at a time: a hidden one from the game may still run when the game was closed meanwhile)
    $lock = $null
    try {
        $lock = New-Object System.Threading.Mutex($false, 'Local\OpenSmashTourneyUpdate')
        $mine = $false
        try { $mine = $lock.WaitOne(0) } catch [System.Threading.AbandonedMutexException] { $mine = $true }
        if (-not $mine) {
            $lock.Dispose(); $lock = $null
            Write-Host 'Another tourney update is running (maybe from the game, in the background): wait a minute, then try again.'
            if ($Pause) { try { [void](Read-Host 'Press Enter to close') } catch { } }
            return 1
        }
    } catch { $lock = $null }
    try {
        [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
        Write-Host 'OpenSmash tourney mode: update / setup'
        if ($Live) {
            Write-Host "($((Get-Date).ToString('yyyy-MM-dd HH:mm:ss')), from the game: installed while it runs)"
            if (-not $Folder) { throw '-Live needs -Folder.' }
        } elseif ($WaitPid -gt 0) {
            Write-Host 'Waiting for the game to close...'
            $end = (Get-Date).AddSeconds(60)
            while ((Get-Date) -lt $end -and ((Get-Process -Id $WaitPid -ErrorAction SilentlyContinue) -or (Game-Running))) {
                Start-Sleep -Milliseconds 500
            }
            if (Game-Running) { throw 'The game is still running after 60 s: close it, then run Update Tourney.bat (or the update button) again.' }
            Start-Sleep -Milliseconds 500   # (its files let go)
        } elseif (Game-Running) {
            throw 'The game is running: close it, then run this again.'
        }
        $root = Find-Root

        $tmp = if ($env:TEMP) { $env:TEMP } else { [IO.Path]::GetTempPath() }
        $work = Join-Path $tmp 'OpenSmash-Tourney-update'
        if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
        [void][IO.Directory]::CreateDirectory($work)
        $zip = Join-Path $work 'OpenSmash-Tourney.zip'
        Write-Host 'Downloading the latest tourney release...'
        if (Test-Path -LiteralPath $url -PathType Leaf) { Copy-Item -LiteralPath $url -Destination $zip }
        else { Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $zip }
        $x = Join-Path $work 'x'
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [IO.Compression.ZipFile]::ExtractToDirectory($zip, $x)
        Get-ChildItem -LiteralPath $x -Recurse -File | ForEach-Object { try { Unblock-File -LiteralPath $_.FullName } catch { } }
        $inst = Join-Path $x 'tourney\install.ps1'
        if (-not (Test-Path -LiteralPath $inst)) { throw 'The download has no tourney\install.ps1: try again later.' }
        $new = (@(Get-Content -LiteralPath (Join-Path $x 'tourney\version.txt') -TotalCount 1) + @(''))[0].Trim()

        # (not found here: the installer's wider search, then - asked - its folder picker)
        if (-not $root) {
            $out = @(& (PS-Exe) -NoProfile -ExecutionPolicy Bypass -File $inst -Find)
            foreach ($l in $out) { if ("$l" -match '^FOLDER=(.+)$') { $root = $Matches[1].Trim() } }
        }
        if (-not $root) {
            Write-Host ''
            Write-Host 'OpenSmash was not found. Install OpenSmash itself first, with its own launcher (OpenSmash.exe):'
            Write-Host '  https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/releases - see its docs/INSTALL.md (it needs your own game dump).'
            Write-Host 'Build/play it once, then run this again.'
            if ($WaitPid -le 0 -and -not $Live -and [Environment]::UserInteractive) {
                Write-Host ''
                Write-Host 'Already installed in another folder? Choose it in the window that opens (Cancel to stop).'
                $out = @(& (PS-Exe) -NoProfile -ExecutionPolicy Bypass -File $inst -Find -Pick)
                foreach ($l in $out) { if ("$l" -match '^FOLDER=(.+)$') { $root = $Matches[1].Trim() } elseif ("$l".Trim()) { Write-Host $l } }
            }
            if (-not $root) { return 1 }
        }

        $hadMark = Test-Path -LiteralPath (Join-Path $root 'build\tourney.txt')
        $cur = Installed $root
        Write-Host "OpenSmash: $root"
        Write-Host "Latest: $new   Installed: $(if ($cur) { $cur } else { 'none' })"
        $same = $false
        if ($cur) {
            $e = Join-Path $x ('tourney\' + (Isa $root) + '\ssbu.exe')
            $same = (Test-Path -LiteralPath $e) -and (Sha $e) -eq (Sha (Join-Path $root 'build\ssbu.exe'))
        }
        if ($same) {
            Write-Host 'Already up to date: nothing to install.'
        } else {
            $rc = Run-Install $inst $(if ($Live) { @('-Folder', $root, '-Live') } else { @('-Folder', $root) })
            if ($rc -eq 4) {
                $script:UpdateCode = 4
                throw ('This tourney version needs a newer OpenSmash. Open the OpenSmash launcher, let it update and finish its ' +
                       'build, close the game, then run Update Tourney (the desktop shortcut). Nothing else was changed.')
            }
            if ($rc -ne 0) { throw 'The install did not finish (see above). Nothing else was changed.' }
        }

        # (the unpacked zip kept in <OpenSmash>\Tourney: Tourney Server.bat, Uninstall Tourney.bat, tourney\update.ps1;
        #  and Update Tourney.bat in the OpenSmash folder, the newest)
        $keep = Join-Path $root 'Tourney'
        try { Copy-Tree $x $keep } catch { Write-Host "(the tourney files could not all be kept in ${keep}: $($_.Exception.Message))" }
        $bat = Join-Path $x 'Update Tourney.bat'
        if (Test-Path -LiteralPath $bat) {
            try {
                Copy-Item -LiteralPath $bat -Destination (Join-Path $root 'Update Tourney.bat') -Force
                try { Unblock-File -LiteralPath (Join-Path $root 'Update Tourney.bat') } catch { }
            } catch { Write-Host "(Update Tourney.bat could not be put in ${root}: $($_.Exception.Message))" }
        }
        Write-Host ''
        if (-not $same) {
            Write-Host "Done. $new is installed in $root."
            if (-not $hadMark) {
                Write-Host '  Updates: by themselves when the game starts, or the Update Tourney shortcut on the desktop.'
                Write-Host "  Organizer: ""Tourney Server.bat"" is in $keep."
            }
        }
        if ($Restart -and -not $Live) { $restarted = $true; Start-Launcher $root }
        $code = 0
    } catch {
        Write-Host ''
        Write-Host $_.Exception.Message
        $code = if ($script:UpdateCode -eq 4) { 4 } else { 1 }
    } finally {
        if ($work) { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
        if ($lock) { try { $lock.ReleaseMutex() } catch { }; $lock.Dispose() }
        if (-not $Live -and ($Pause -or ($code -ne 0 -and $WaitPid -gt 0))) {
            Write-Host ''
            try { [void](Read-Host 'Press Enter to close') } catch { }
        }
        # (the game closed itself for this: back to the launcher after a failure too, the game as it was)
        if ($Restart -and -not $Live -and -not $restarted -and $root -and -not (Game-Running)) { try { Start-Launcher $root } catch { } }
    }
    return $code
}

# (as a file: its arguments; pasted / irm | iex: no arguments, the environment variables above)
$tuFile = $MyInvocation.MyCommand.CommandType -eq 'ExternalScript' -and $MyInvocation.MyCommand.Path -and
          ([IO.File]::ReadAllText($MyInvocation.MyCommand.Path)).Contains('function Invoke-TourneyUpdate')
$tuArgs = @{}
if ($tuFile) {
    $tuArgs['Self'] = $MyInvocation.MyCommand.Path
    $tuList = @($args)
    for ($tuI = 0; $tuI -lt $tuList.Count; $tuI++) {
        $tuA = "$($tuList[$tuI])"
        if ($tuA -notmatch '^-(\w+):?(.*)$') { continue }
        $tuName = $Matches[1]; $tuVal = $Matches[2]
        switch ($tuName) {
            { $_ -in 'Restart', 'Live', 'Pause' } { $tuArgs[$tuName] = $true; break }
            { $_ -in 'Folder', 'From', 'WaitPid' } {
                if (-not $tuVal -and $tuI + 1 -lt $tuList.Count -and "$($tuList[$tuI + 1])" -notmatch '^-[A-Za-z]') { $tuI++; $tuVal = "$($tuList[$tuI])" }
                if ($tuVal) { if ($tuName -eq 'WaitPid') { $tuArgs[$tuName] = [int]$tuVal } else { $tuArgs[$tuName] = $tuVal } }
                break
            }
            default { Write-Host "(unknown option -$tuName left out)" }
        }
    }
}
$tuCode = Invoke-TourneyUpdate @tuArgs
if ($tuFile) { exit $tuCode }
