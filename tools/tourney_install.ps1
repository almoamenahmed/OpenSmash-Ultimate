# Tourney mode for an OpenSmash release install, from OpenSmash-Tourney.zip (.github/workflows/tourney-release.yml): what
# "Install Tourney.bat", "Uninstall Tourney.bat" and "Tourney Server.bat" run. In the zip it is tourney\install.ps1, beside
# tourney\avx2\ and tourney\x86-64-v2\ (each ssbu.exe, SDL3.dll, isa.txt, commit.txt: the runtime of the tourney branch,
# built with --game-dll as runtime-release.yml builds a release's).
#
#   (no switch)  put the tourney runtime in place: build\ssbu.exe and SDL3.dll, as tools/runtime_fetch.py does with a
#                release's, for the instruction set of build\isa.txt. The ones there are kept in build\pre-tourney\ first
#                (not when they are already ours: build\tourney.txt names the SHA-256 of the exe put there), and are put
#                back when the new exe does not take this install's game library (ssbu --game-library: 0 it does, 4 not).
#   -Uninstall   build\pre-tourney\ back, build\tourney.txt and the backup removed.
#   -Server      (the organizer) the game started as the tourney's server member, in a relay room.
#   -Folder      the OpenSmash folder (else found: this script's folders, the launcher's project_folder.txt, OpenSmash.exe
#                running or its shortcuts, common folders, then a folder picker).
#   -Live        (with -Folder: the game's own update, tools/tourney_update.ps1 -Live) install while the game runs: the
#                running build\ssbu.exe / SDL3.dll are renamed aside (*.tourney-old, Windows lets a running program's file
#                be renamed, not replaced) and the new ones put in their place; the game then starts itself again.
#                The renamed ones are deleted by the next install, once nothing runs them.
#   -Find        only say the OpenSmash folder found, as a line FOLDER=<dir> (exit 0; none: exit 2), the folder picker
#                only with -Pick (tools/tourney_update.ps1, the first-time setup).
#
# What it does not write, on purpose:
#  - build\build_commit.txt (runtime_fetch.py placed() writes the runtime's commit there): our commit is not the sources',
#    so the launcher would say "the game was not rebuilt after the update" (OpenSmash.Core/StaleGame.cs not_rebuilt). The
#    exe is built with SSBU_BUILD_COMMIT_CHECK=0, its marker left unwritten, which tools/build_commit.py reason() and
#    OpenSmash.Core/BuildCommit.cs Behind() take as "the files' dates decide"; so it is dated after the sources (Install).
#  - build\isa.txt: the same first line as the one there by construction; CI's says "told" (SSBU_ISA), a player's need not.
# Windows PowerShell 5.1; nothing is deleted but what this script made.
param(
    [switch]$Uninstall,
    [switch]$Server,
    [string]$Folder,
    [switch]$Find,
    [switch]$Pick,
    [switch]$Live
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$Replaced = @('ssbu.exe', 'SDL3.dll')                                  # what goes in from the zip
$Kept = @('ssbu.exe', 'SDL3.dll', 'isa.txt', 'build_commit.txt')       # what build\pre-tourney\ keeps
$DefaultRelay = '47.14.23.118:39420'

function Say([string]$text) { Write-Host $text }

function Is-Install([string]$dir) {
    if (-not $dir) { return $false }
    try { return (Test-Path -LiteralPath (Join-Path $dir 'build\ssbu.exe') -PathType Leaf) } catch { return $false }
}

function Normal([string]$dir) {
    # (a build folder chosen: its parent)
    if ($dir -and (Split-Path -Leaf $dir) -ieq 'build' -and -not (Is-Install $dir) -and (Is-Install (Split-Path -Parent $dir))) {
        return (Split-Path -Parent $dir)
    }
    return $dir
}

function Candidates {
    $out = New-Object System.Collections.Generic.List[string]
    # this script's own folders and the ones above (a zip unpacked into the OpenSmash folder, or the repo's tools\)
    $d = $PSScriptRoot
    while ($d) { $out.Add($d); $up = Split-Path -Parent $d; if ($up -eq $d) { break }; $d = $up }
    # the launcher's (OpenSmash.Launcher/ProjectSetup.cs Remembered: %LOCALAPPDATA%\OpenSmash\project_folder.txt)
    try {
        $f = Join-Path $env:LOCALAPPDATA 'OpenSmash\project_folder.txt'
        if (Test-Path -LiteralPath $f) {
            $line = @(Get-Content -LiteralPath $f -Encoding UTF8 -TotalCount 1)
            if ($line.Count -gt 0) { $out.Add($line[0].Trim().Trim('"')) }
        }
    } catch { }
    # a launcher that is running (its folder is the install: ProjectSetup.cs ExeRoot)
    try {
        foreach ($p in @(Get-Process -Name OpenSmash -ErrorAction SilentlyContinue)) {
            if ($p.Path) { $out.Add((Split-Path -Parent $p.Path)) }
        }
    } catch { }
    # its shortcuts (ProjectSetup.cs: the desktop and the Start menu)
    try {
        $shell = New-Object -ComObject WScript.Shell
        foreach ($dir in @([Environment]::GetFolderPath('DesktopDirectory'), [Environment]::GetFolderPath('Programs'),
                           [Environment]::GetFolderPath('CommonDesktopDirectory'))) {
            if (-not $dir -or -not (Test-Path -LiteralPath $dir)) { continue }
            foreach ($lnk in @(Get-ChildItem -LiteralPath $dir -Filter '*.lnk' -Recurse -Depth 1 -ErrorAction SilentlyContinue)) {
                if ($lnk.Name -notlike '*Smash*') { continue }
                $t = $shell.CreateShortcut($lnk.FullName)
                if ($t.WorkingDirectory) { $out.Add($t.WorkingDirectory) }
                if ($t.TargetPath) { $out.Add((Split-Path -Parent $t.TargetPath)) }
            }
        }
    } catch { }
    # common folders
    $home_ = $env:USERPROFILE
    $bases = @($home_, ($home_ + '\Desktop'), ($home_ + '\Downloads'), ($home_ + '\Documents'), ($home_ + '\Games'),
               $env:LOCALAPPDATA, 'C:\', 'D:\', 'E:\', 'C:\Games', 'D:\Games')
    foreach ($b in $bases) {
        if (-not $b) { continue }
        # ([IO.Path]::Combine: Join-Path stops at a drive this PC does not have)
        foreach ($n in @('OpenSmash', 'OpenSmash-Ultimate', 'OpenSmash Ultimate', 'OpenSmash\OpenSmash')) { $out.Add([IO.Path]::Combine($b, $n)) }
    }
    return $out
}

function Find-Install {
    if ($Folder) {
        $f = Normal $Folder
        if (Is-Install $f) { return (Resolve-Path -LiteralPath $f).Path }
        throw "$Folder has no build\ssbu.exe: that is not an OpenSmash folder with a built game."
    }
    $seen = @{}
    $found = New-Object System.Collections.Generic.List[string]
    foreach ($c in (Candidates)) {
        if (-not $c) { continue }
        $c = Normal $c
        if (-not (Is-Install $c)) { continue }
        $full = (Resolve-Path -LiteralPath $c).Path.TrimEnd('\')
        if ($seen.ContainsKey($full.ToLowerInvariant())) { continue }
        $seen[$full.ToLowerInvariant()] = 1
        $found.Add($full)
    }
    # a release install first (it has the game library), else the first found (said below why it cannot take this)
    foreach ($f in $found) { if (Test-Path -LiteralPath (Join-Path $f 'build\ssbu_game.dll')) { return $f } }
    if ($found.Count -gt 0) { return $found[0] }
    if ($Find -and -not $Pick) { return $null }
    Say 'OpenSmash was not found by itself. Choose your OpenSmash folder (the one with OpenSmash.exe and the build folder).'
    Add-Type -AssemblyName System.Windows.Forms
    while ($true) {
        $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
        $dlg.Description = 'Choose your OpenSmash folder (the one that holds OpenSmash.exe and the build folder)'
        $dlg.ShowNewFolderButton = $false
        if ($dlg.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { throw 'No folder chosen: nothing changed.' }
        $f = Normal $dlg.SelectedPath
        if (Is-Install $f) { return (Resolve-Path -LiteralPath $f).Path }
        Say "$($dlg.SelectedPath) has no build\ssbu.exe. Choose the OpenSmash folder itself."
    }
}

function Game-Running {
    return @(Get-Process -Name ssbu, ssbu_new -ErrorAction SilentlyContinue).Count -gt 0
}

function Sha([string]$path) { return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() }

# build\tourney.txt: "key value" lines (version, commit, isa, sha256, installed); $null when there is none
function Read-Mark([string]$build) {
    $f = Join-Path $build 'tourney.txt'
    if (-not (Test-Path -LiteralPath $f)) { return $null }
    $d = @{}
    foreach ($line in @(Get-Content -LiteralPath $f)) {
        $t = $line.Trim()
        if (-not $t -or $t.StartsWith('#')) { continue }
        $i = $t.IndexOf(' ')
        if ($i -gt 0) { $d[$t.Substring(0, $i)] = $t.Substring($i + 1).Trim() }
    }
    return $d
}

# the exe there is the one this script put there (its SHA-256 is the mark's)
function Is-Ours([string]$build) {
    $m = Read-Mark $build
    $exe = Join-Path $build 'ssbu.exe'
    return ($null -ne $m -and $m.ContainsKey('sha256') -and (Test-Path -LiteralPath $exe) -and (Sha $exe) -eq $m['sha256'])
}

# A tourney exe with no mark (an install cut short: the window closed during the check, a file locked): 2 one of this
# zip's, never kept in build\pre-tourney as "the original"; 1 its build commit left unwritten (SSBU_BUILD_COMMIT_CHECK=0,
# as every tourney zip's; a release's is written), which does not replace a backup there; 0 neither.
function Tourney-Exe([string]$exe) {
    if (-not (Test-Path -LiteralPath $exe)) { return 0 }
    $h = Sha $exe
    foreach ($z in @(Get-ChildItem -LiteralPath $PSScriptRoot -Directory -ErrorAction SilentlyContinue)) {
        $e = Join-Path $z.FullName 'ssbu.exe'
        if ((Test-Path -LiteralPath $e) -and (Sha $e) -eq $h) { return 2 }
    }
    $text = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($exe))   # (tools/build_commit.py MARKER, UNSET)
    if ($text.Contains('SSBU-BUILD-COMMIT:' + ('?' * 40))) { return 1 }
    return 0
}

# ssbu --game-library: 0 the runtime takes this install's game library, 4 it does not (runtime/host.c), -1 no answer
function Check-Library([string]$exe) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = '--game-library'
    $psi.WorkingDirectory = Split-Path -Parent $exe
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $p = [System.Diagnostics.Process]::Start($psi)
    $out = $p.StandardOutput.ReadToEndAsync()
    $err = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit(120000)) {
        try { $p.Kill() } catch { }
        try { [void]$p.WaitForExit(15000) } catch { }   # (gone before its file is put back)
        return @(-1, 'it did not answer within 2 minutes')
    }
    $p.WaitForExit()
    return @($p.ExitCode, ($out.Result + $err.Result).Trim())
}

# $from (build\pre-tourney, or its last\ for an earlier tourney version) back into build; a file held a moment (antivirus
# reading the new exe) is tried again for up to 10 s
function Restore([string]$build, [string[]]$names, [string]$from = '') {
    $backup = if ($from) { $from } else { Join-Path $build 'pre-tourney' }
    foreach ($n in $names) {
        $b = Join-Path $backup $n
        if (-not (Test-Path -LiteralPath $b)) { continue }
        $dst = Join-Path $build $n
        # (-Live: the one there may be the running game's - left when it is the same already, else renamed aside)
        if ($Live -and (Test-Path -LiteralPath $dst) -and (Sha $dst) -eq (Sha $b)) { continue }
        for ($i = 0; ; $i++) {
            try { Put-File $b $dst; break }
            catch { if ($i -ge 20) { throw }; Start-Sleep -Milliseconds 500 }
        }
    }
}

function Remove-Backup([string]$build) {
    $backup = Join-Path $build 'pre-tourney'
    if (-not (Test-Path -LiteralPath $backup)) { return }
    foreach ($n in $Kept) {
        $b = Join-Path $backup $n
        if (Test-Path -LiteralPath $b) { Remove-Item -LiteralPath $b -Force }
    }
    $last = Join-Path $backup 'last'
    if (Test-Path -LiteralPath $last) { Remove-Item -LiteralPath $last -Recurse -Force }
    if (@(Get-ChildItem -LiteralPath $backup -Force).Count -eq 0) { Remove-Item -LiteralPath $backup -Force }
}

# The newest file of runtime\ and tools\ (tools/skyline.py game_link_reason / needs_build compare the exe's date with
# them); $null with none
# The files tools/skyline.py game_link_reason does not count (its NOT_BUILT and NOT_BUILT_UPDATE lists, read from it):
# counted here, they moved the exe's date for nothing, and that alone made the launcher rebuild HDR's plugins
# (hdr.py _left_after_build goes by the exe's exact date) - which also put the official exe back (2026-12-29).
function Not-Built([string]$root) {
    $out = New-Object System.Collections.Generic.List[string]
    # (0.6.5 builds the lists in code - added tuples, the "windows" ones, SAME_PROGRAM by hash: the install's own Python says)
    $pys = @((Join-Path $root 'deps\venv\Scripts\python.exe'), (Join-Path $root 'deps\python\python.exe'))
    foreach ($py in $pys) {
        if (-not (Test-Path -LiteralPath $py)) { continue }
        try {
            $code = 'import sys; sys.path.insert(0, sys.argv[1]); import skyline; print(chr(10).join(skyline.NOT_BUILT))'
            Push-Location -LiteralPath $root
            try { $lines = @(& $py -c $code (Join-Path $root 'tools') 2>$null) } finally { Pop-Location }
            if ($LASTEXITCODE -eq 0 -and $lines.Count -gt 10) {
                foreach ($l in $lines) { if ($l.Trim()) { $out.Add($l.Trim()) } }
                return $out
            }
        } catch { }
    }
    # (else read from the file: every string of the NOT_BUILT, NOT_BUILT_UPDATE and SAME_PROGRAM assignments and the
    #  "windows" entry of OTHER_SYSTEMS, comments left out - a "(" in one cut 0.6.5's list short)
    try {
        $text = New-Object System.Text.StringBuilder
        foreach ($line in [IO.File]::ReadAllLines((Join-Path $root 'tools\skyline.py'))) {
            $q = 0; $cut = $line.Length
            for ($k = 0; $k -lt $line.Length; $k++) {
                if ($line[$k] -eq '"') { $q++ } elseif ($line[$k] -eq '#' -and $q % 2 -eq 0) { $cut = $k; break }
            }
            [void]$text.AppendLine($line.Substring(0, $cut))
        }
        $py = $text.ToString()
        $pat = '(?ms)^(?:NOT_BUILT(?:_UPDATE)?\s*\+?=\s*\((.*?)\)|SAME_PROGRAM\s*=\s*\{(.*?)\}|OTHER_SYSTEMS\s*=\s*\{\s*"windows"\s*:\s*\((.*?)\))'
        foreach ($m in [regex]::Matches($py, $pat)) {
            $body = $m.Groups[1].Value + $m.Groups[2].Value + $m.Groups[3].Value
            foreach ($q in [regex]::Matches($body, '"((?:tools|runtime)/[^"]+)"')) { $out.Add($q.Groups[1].Value) }
        }
    } catch { }
    return $out
}

function Newest-Source([string]$root) {
    $newest = $null
    $skip = Not-Built $root
    $rootLen = ([IO.Path]::GetFullPath($root)).TrimEnd('\').Length + 1
    foreach ($top in @('runtime', 'tools')) {
        $d = Join-Path $root $top
        if (-not (Test-Path -LiteralPath $d)) { continue }
        foreach ($f in @(Get-ChildItem -LiteralPath $d -File -Recurse -Force -ErrorAction SilentlyContinue)) {
            if ($f.FullName -match '\\(\.|__pycache__)') { continue }
            $n = $f.Name
            if ($n.Contains('.before-') -or $n.EndsWith('.orig') -or $n.EndsWith('.pyc')) { continue }
            $rel = $f.FullName.Substring($rootLen).Replace('\', '/')
            $out = $false
            foreach ($p in $skip) { if ($rel.StartsWith($p, [StringComparison]::Ordinal)) { $out = $true; break } }
            if ($out) { continue }
            if ($null -eq $newest -or $f.LastWriteTime -gt $newest) { $newest = $f.LastWriteTime }
        }
    }
    return $newest
}

# (Python's os.path.getmtime of a file dated $t, as hdr.py compares it)
function Py-Mtime([datetime]$t) {
    $ticks = $t.ToUniversalTime().Ticks - 621355968000000000
    $sec = [math]::Floor($ticks / 10000000)
    return [double]$sec + [double](($ticks - $sec * 10000000) * 100) * 1e-9
}

# HDR's note of the link reason its last plugin build could not clear holds the exe's date: moved with it, or HDR's
# next start rebuilds its plugins - and that build puts the official exe back over the tourney one.
function Move-HdrNote([string]$root, [datetime]$old, [datetime]$new) {
    $f = Join-Path $root 'dump\hdr\plugins_left.json'
    if (-not (Test-Path -LiteralPath $f)) { return }
    try {
        $j = [IO.File]::ReadAllText($f) | ConvertFrom-Json
        if ([math]::Abs([double]$j.program - (Py-Mtime $old)) -gt 0.000002) { return }
        $j.program = Py-Mtime $new
        $reason = ($j.reason | ConvertTo-Json -Compress)
        $text = '{"reason": ' + $reason + ', "program": ' + ([double]$j.program).ToString('R', [Globalization.CultureInfo]::InvariantCulture) + '}'
        [IO.File]::WriteAllText($f, $text, (New-Object System.Text.UTF8Encoding($false)))
    } catch { }
}

# (every file under $from into $to, folders made, the downloaded mark taken off)
function Copy-Tree([string]$from, [string]$to) {
    $n = ([IO.Path]::GetFullPath($from)).TrimEnd('\', '/').Length + 1
    foreach ($f in @(Get-ChildItem -LiteralPath $from -Recurse -File -Force)) {
        $dst = Join-Path $to $f.FullName.Substring($n)
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent $dst))
        Copy-Item -LiteralPath $f.FullName -Destination $dst -Force
        try { Unblock-File -LiteralPath $dst } catch { }
    }
}

# The unzipped zip this script runs from, kept in <OpenSmash>\Tourney: Tourney Server.bat for the organizer, and
# tourney\update.ps1, which the game's tourney update button and Update Tourney.bat run. Only the zip's own files (it may
# have been unzipped straight into Downloads), and not when it is that folder already or holds it (unzipped into the
# OpenSmash folder itself), nor from the repo's tools\.
function Keep-Zip([string]$root) {
    if ((Split-Path -Leaf $PSScriptRoot) -ne 'tourney' -or -not (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'version.txt'))) { return }
    $sep = [IO.Path]::DirectorySeparatorChar
    $zip = ([IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))).TrimEnd('\', '/')
    $keep = ([IO.Path]::GetFullPath((Join-Path $root 'Tourney'))).TrimEnd('\', '/')
    if ($zip -ieq $keep -or ($keep + $sep).StartsWith($zip + $sep, [StringComparison]::OrdinalIgnoreCase) -or
        ($zip + $sep).StartsWith($keep + $sep, [StringComparison]::OrdinalIgnoreCase)) { return }
    try {
        [void][IO.Directory]::CreateDirectory($keep)
        foreach ($n in @('Install Tourney.bat', 'Uninstall Tourney.bat', 'Update Tourney.bat', 'Tourney Server.bat', 'README.txt')) {
            $f = Join-Path $zip $n
            if (Test-Path -LiteralPath $f) {
                Copy-Item -LiteralPath $f -Destination (Join-Path $keep $n) -Force
                try { Unblock-File -LiteralPath (Join-Path $keep $n) } catch { }
            }
        }
        Copy-Tree $PSScriptRoot (Join-Path $keep 'tourney')
    } catch { Say "(the tourney files could not be kept in ${keep}: $($_.Exception.Message))" }
}

# (-Live) $src copied in beside $dst first, then $dst (it may be running) renamed aside and the copy renamed into its
# place: build\ssbu.exe is missing only between two renames, should the update be cut short. Else a plain copy.
function Put-File([string]$src, [string]$dst) {
    if (-not $Live -or -not (Test-Path -LiteralPath $dst)) { Copy-Item -LiteralPath $src -Destination $dst -Force; return }
    $new = "$dst.tourney-new"
    Copy-Item -LiteralPath $src -Destination $new -Force
    $aside = "$dst.tourney-old"
    if (Test-Path -LiteralPath $aside) {
        try { Remove-Item -LiteralPath $aside -Force } catch { $aside = "$dst.tourney-old-$([DateTime]::Now.Ticks)" }
    }
    Move-Item -LiteralPath $dst -Destination $aside -Force
    try { Move-Item -LiteralPath $new -Destination $dst -Force }
    catch { try { Move-Item -LiteralPath $aside -Destination $dst -Force } catch { }; throw }
}

# (the files -Live renamed aside, once no game runs them: left when still in use)
function Remove-Aside([string]$build) {
    foreach ($f in @(Get-ChildItem -LiteralPath $build -File -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -like '*.tourney-old*' -or $_.Name -like '*.tourney-new' })) {
        try { Remove-Item -LiteralPath $f.FullName -Force } catch { }
    }
}

function Install([string]$root) {
    $build = Join-Path $root 'build'
    $exe = Join-Path $build 'ssbu.exe'
    Say "OpenSmash: $root"
    if (-not (Test-Path -LiteralPath (Join-Path $build 'ssbu_game.dll'))) {
        throw ("This OpenSmash has no build\ssbu_game.dll: its game is compiled into ssbu.exe (a git or source install), " +
               "so the tourney files cannot be dropped in. Reinstall with the OpenSmash launcher (OpenSmash.exe), or ask the organizer.")
    }
    if (-not $Live -and (Game-Running)) { throw 'The game (ssbu.exe) is running: close it, then run this again.' }
    Remove-Aside $build
    $isa = 'avx2'
    $isaFile = Join-Path $build 'isa.txt'
    if (Test-Path -LiteralPath $isaFile) {
        $first = @(Get-Content -LiteralPath $isaFile -TotalCount 1)
        $isa = if ($first.Count -gt 0) { $first[0].Trim() } else { '' }
        if ($isa -ne 'avx2' -and $isa -ne 'x86-64-v2') {
            throw "build\isa.txt says '$isa', not avx2 or x86-64-v2: rebuild OpenSmash with its launcher, then run this again."
        }
    }
    $payload = Join-Path $PSScriptRoot $isa
    if (-not (Test-Path -LiteralPath (Join-Path $payload 'ssbu.exe'))) {
        throw "There is no $isa\ssbu.exe beside this script: run Install Tourney.bat from the unzipped OpenSmash-Tourney.zip."
    }
    $version = 'tourney'
    $vf = Join-Path $PSScriptRoot 'version.txt'
    if (Test-Path -LiteralPath $vf) { $version = (@(Get-Content -LiteralPath $vf -TotalCount 1) + @(''))[0].Trim() }
    $commit = ''
    $cf = Join-Path $payload 'commit.txt'
    if (Test-Path -LiteralPath $cf) { $commit = (@(Get-Content -LiteralPath $cf -TotalCount 1) + @(''))[0].Trim() }

    # (the launcher's rebuild check goes by dates for this exe: one a mod change already needed must not be hidden)
    $before = (Get-Item -LiteralPath $exe).LastWriteTime
    $patches = Join-Path $root 'dump\skyline\patches.txt'
    if ((Test-Path -LiteralPath $patches) -and (Get-Item -LiteralPath $patches).LastWriteTime -gt $before) {
        throw ("Your mods changed since the game was last built (dump\skyline\patches.txt is newer): press Play in the " +
               "OpenSmash launcher once and let it rebuild (UPDATE PLUGINS / HDR's plugins), close the game, then run this " +
               "(or Update Tourney.bat) again. Nothing changed.")
    }

    # the official runtime kept, unless what is there is already ours (a second run, or a newer tourney zip) or a
    # tourney exe whose install was cut short (never kept as the original)
    $backup = Join-Path $build 'pre-tourney'
    $last = Join-Path $backup 'last'
    $mark = Join-Path $build 'tourney.txt'
    $wasOurs = Is-Ours $build
    $oldMark = $null
    if ($wasOurs) {
        # (an earlier tourney version: put back if this one does not fit)
        New-Item -ItemType Directory -Force -Path $last | Out-Null
        foreach ($n in $Replaced) {
            $src = Join-Path $build $n
            if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination (Join-Path $last $n) -Force }
        }
        $oldMark = @(Get-Content -LiteralPath $mark)
    } elseif (($kind = Tourney-Exe $exe) -eq 2 -or ($kind -eq 1 -and (Test-Path -LiteralPath (Join-Path $backup 'ssbu.exe')))) {
        Say 'build\ssbu.exe is already a tourney build (an earlier install did not finish): build\pre-tourney is left as it is.'
    } else {
        New-Item -ItemType Directory -Force -Path $backup | Out-Null
        foreach ($n in $Kept) {
            $src = Join-Path $build $n
            $dst = Join-Path $backup $n
            if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination $dst -Force }
            elseif (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Force }   # (an older backup's)
        }
        Say "The current runtime is kept in build\pre-tourney."
    }
    if (-not (Test-Path -LiteralPath (Join-Path $backup 'ssbu.exe'))) {
        throw ('build\pre-tourney\ssbu.exe is missing, so the original could not be put back later: nothing changed. ' +
               'Use Repair in the OpenSmash launcher settings, then run this again.')
    }
    # newer than the sources (tools/skyline.py needs_build goes by the dates for an exe whose commit is not written), and
    # never older than the exe it replaces
    $date = Get-Date
    $src_ = Newest-Source $root
    if ($null -ne $src_) { $date = $src_.AddSeconds(2) }
    if ($before -gt $date) { $date = $before }
    else { $date = $date.AddTicks(-($date.Ticks % 10000000)).AddSeconds(1) }   # (whole seconds: Move-HdrNote's float exact)

    $undo = {
        if ($wasOurs) {
            Restore $build $Replaced $last
            Set-Content -LiteralPath $mark -Value $oldMark -Encoding ASCII
        } else {
            Restore $build $Replaced
            if (Test-Path -LiteralPath $mark) { Remove-Item -LiteralPath $mark -Force }
        }
        if (Test-Path -LiteralPath $last) { Remove-Item -LiteralPath $last -Recurse -Force }
    }
    $backAs = if ($wasOurs) { 'Your earlier tourney version is still installed.' } else { 'Your OpenSmash is back as it was.' }
    try {
        foreach ($n in $Replaced) {
            $src = Join-Path $payload $n
            if (-not (Test-Path -LiteralPath $src)) { continue }
            $dst = Join-Path $build $n
            Put-File $src $dst
            try { Unblock-File -LiteralPath $dst } catch { }   # (downloaded: no "from the internet" mark on the game's files)
            (Get-Item -LiteralPath $dst).LastWriteTime = $date
        }
        # (the mark before the check: an install cut short is still ours on the next run, its backup kept)
        $lines = @('# OpenSmash-Tourney.zip put build\ssbu.exe and SDL3.dll here (tools/tourney_install.ps1); build\pre-tourney holds the originals',
                   "version $version", "commit $commit", "isa $isa", "sha256 $(Sha $exe)", "installed $((Get-Date).ToString('yyyy-MM-dd HH:mm'))")
        Set-Content -LiteralPath $mark -Value $lines -Encoding ASCII
        $said = Check-Library $exe
        if ($said[0] -eq 0 -and $date -ne $before) { Move-HdrNote $root $before $date }
    } catch {
        $why = $_.Exception.Message
        try { & $undo } catch { throw "The tourney files could not be put in place ($why), and putting yours back failed too ($($_.Exception.Message)). Close the game and any antivirus scan, then run Uninstall Tourney.bat." }
        throw "The tourney files could not be put in place ($why). $backAs"
    }
    if ($said[0] -ne 0) {
        try { & $undo } catch { throw "Tourney mode was NOT installed, and putting yours back failed ($($_.Exception.Message)). Run Uninstall Tourney.bat." }
        $why = "the check ended with code $($said[0])"
        if ($said[0] -eq 4) { $why = ('this tourney build was made for another OpenSmash version (its game library refused it). ' + "Update OpenSmash in its launcher (this tourney needs $(if ($version) { $version } else { 'the newest' }) on the newest OpenSmash), let it finish, close it, then run Update Tourney.bat again") }
        if ($said[0] -eq -1) { $why = $said[1] } elseif ($said[1]) { Say $said[1] }
        if ($said[0] -eq 4) { $script:InstallCode = 4 }   # (update.ps1 and the game tell "update OpenSmash first")
        throw ("Tourney mode was NOT installed: $why. $backAs " +
               "If your OpenSmash is older than this tourney's, update OpenSmash in its launcher first; if newer, wait for a new tourney zip.")
    }
    if (Test-Path -LiteralPath $last) { Remove-Item -LiteralPath $last -Recurse -Force }
    Keep-Zip $root
    # (Update Tourney.bat in the OpenSmash folder: later updates are one double-click)
    $upd = Join-Path (Split-Path -Parent $PSScriptRoot) 'Update Tourney.bat'
    if (Test-Path -LiteralPath $upd) {
        try {
            $dst = Join-Path $root 'Update Tourney.bat'
            if ($upd -ne $dst) { Copy-Item -LiteralPath $upd -Destination $dst -Force }
            try { Unblock-File -LiteralPath $dst } catch { }
        } catch { Say "(Update Tourney.bat could not be put in ${root}: $($_.Exception.Message))" }
    }
    Make-Shortcut $root
    Say ''
    Say "Tourney mode installed ($version, $isa). Start OpenSmash as usual, join the room, then Online > Tourney."
    Say 'Updates install by themselves when the game starts (it then restarts once). Or: the Update Tourney shortcut on the desktop.'
}

# (v13) "Update Tourney" on the desktop: <root>\Update Tourney.bat, the launcher's icon. Not named *Smash* (-Find takes
# those for OpenSmash's own). Made again each install (the folder may have moved); env TOURNEY_NO_SHORTCUT=1: none.
function Shortcut-Path {
    $d = [Environment]::GetFolderPath('DesktopDirectory')
    if (-not $d -or -not (Test-Path -LiteralPath $d)) { return $null }
    return (Join-Path $d 'Update Tourney.lnk')
}
function Make-Shortcut([string]$root) {
    if ($env:TOURNEY_NO_SHORTCUT -eq '1') { return }
    $bat = Join-Path $root 'Update Tourney.bat'
    $lnk = Shortcut-Path
    if (-not $lnk -or -not (Test-Path -LiteralPath $bat)) { return }
    try {
        $shell = New-Object -ComObject WScript.Shell
        $s = $shell.CreateShortcut($lnk)
        $s.TargetPath = $bat
        $s.WorkingDirectory = $root
        $s.Description = 'Update OpenSmash tourney mode to the newest release'
        $icon = Join-Path $root 'OpenSmash.exe'
        if (Test-Path -LiteralPath $icon) { $s.IconLocation = "$icon,0" }
        $s.Save()
        Say "Desktop shortcut: Update Tourney (runs Update Tourney.bat in $root)."
    } catch { Say "(the desktop shortcut could not be made: $($_.Exception.Message))" }
}
function Remove-Shortcut([string]$root) {
    $lnk = Shortcut-Path
    if (-not $lnk -or -not (Test-Path -LiteralPath $lnk)) { return }
    try {
        $t = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk).TargetPath
        if ($t -and ([IO.Path]::GetFullPath($t)) -eq ([IO.Path]::GetFullPath((Join-Path $root 'Update Tourney.bat')))) {
            Remove-Item -LiteralPath $lnk -Force
            Say 'The Update Tourney desktop shortcut is removed.'
        }
    } catch { }
}

function Uninstall-Tourney([string]$root) {
    $build = Join-Path $root 'build'
    $mark = Join-Path $build 'tourney.txt'
    $backup = Join-Path $build 'pre-tourney'
    Say "OpenSmash: $root"
    if (Game-Running) { throw 'The game (ssbu.exe) is running: close it, then run this again.' }
    if (-not (Test-Path -LiteralPath $mark) -and -not (Test-Path -LiteralPath $backup)) {
        Say 'Tourney mode is not installed here: nothing to undo.'
        return
    }
    if (Is-Ours $build) {
        if (-not (Test-Path -LiteralPath (Join-Path $backup 'ssbu.exe'))) {
            throw 'build\pre-tourney\ssbu.exe is missing: the original cannot be put back. Use Repair in the OpenSmash launcher settings.'
        }
        Restore $build $Replaced
        Say 'The original runtime is back.'
    } else {
        Say 'The game is no longer the tourney one (an OpenSmash update put its own back): it is left as it is.'
    }
    if (Test-Path -LiteralPath $mark) { Remove-Item -LiteralPath $mark -Force }
    Remove-Shortcut $root
    Remove-Aside $build
    Remove-Backup $build
    Say ''
    Say 'Tourney mode uninstalled.'
}

# "host [room]" / a name, from the file the launcher writes (OpenSmash.Launcher/Program.cs GameFolder.ConfigFile)
function Config-Line([string]$root, [string]$name) {
    $inFolder = Join-Path $root "config\$name"
    $f = if ((Test-Path -LiteralPath (Join-Path $root 'config\version.ini')) -and (Test-Path -LiteralPath $inFolder)) { $inFolder } else { Join-Path $root $name }
    if (-not (Test-Path -LiteralPath $f)) { return '' }
    # (comment lines skipped, as the game's settings_line_read: runtime/hle_settings.c first_line)
    foreach ($line in @(Get-Content -LiteralPath $f)) { $t = $line.Trim(); if ($t -and -not $t.StartsWith('#')) { return $t } }
    return ''
}

function Ask([string]$prompt, [string]$default) {
    $v = Read-Host "$prompt [$default]"
    if ($v -and $v.Trim()) { return $v.Trim() }
    return $default
}

function Start-Server([string]$root) {
    $build = Join-Path $root 'build'
    Say "OpenSmash: $root"
    if (-not (Is-Ours $build)) {   # (an organizer's own build of the tourney branch is fine too: said, not refused)
        Say 'build\ssbu.exe is not the tourney zip''s: run Install Tourney.bat first, unless this is your own build of the tourney branch.'
        if ((Read-Host 'Start it anyway? (y/N)') -notmatch '^[yY]') { throw 'Nothing started.' }
    }
    if (Game-Running) { throw 'The game (ssbu.exe) is running: close it, then run this again.' }
    $relay = $DefaultRelay
    $room = 'smash'
    $words = @((Config-Line $root 'online_server.txt') -split '\s+' | Where-Object { $_ })
    # (only a relay address: not host / auto / lan / off / na / eu, net_relay.c configure_from_files)
    if ($words.Count -ge 1 -and $words[0] -match '^[0-9A-Za-z.\-]+(:\d+)?$' -and $words[0] -match '[.:]') {
        $relay = $words[0]
        if ($words.Count -ge 2) { $room = $words[1] }
        Say "Your online_server.txt says: relay $relay, room $room."
    } else {
        Say "Your online_server.txt names no relay room: the defaults below are the usual relay and room `"$room`". Type the room everyone is in."
    }
    $name = Config-Line $root 'online_name.txt'
    if (-not $name) { $name = $env:USERNAME }
    Say 'Tourney server: this game hosts the tourney for everyone in the room. Only the organizer runs this.'
    $relay = Ask "Relay address" $relay
    $room = Ask "Room name (the same as everyone's)" $room
    $name = Ask "Your player name" $name
    # as the launcher's start (Program.cs ClearedVars): nothing of an earlier Host / Join
    foreach ($v in @('SSBU_NET_BACKEND', 'SSBU_NET_HOST', 'SSBU_NET_BIND', 'SSBU_NET_DIRECT', 'SSBU_NET_PORT', 'SSBU_PRIVATE_PLAY')) {
        Remove-Item -LiteralPath "Env:$v" -ErrorAction SilentlyContinue
    }
    $env:SSBU_TOURNEY_SERVER = '1'   # (the server member: the in-game game server, the bracket, the events and rules)
    if (-not $env:SSBU_NET_LOG) { $env:SSBU_NET_LOG = '1' }
    $env:SSBU_NET_RELAY = $relay
    $env:SSBU_NET_ROOM = $room
    $env:SSBU_NET_NAME = $name
    # (no --online: with it, the settings menu's "Restart now" drops SSBU_NET_RELAY / ROOM / NAME and the restarted game
    # takes online_server.txt's room, leaving the tourney's - runtime/hle_settings.c settings_restart. Rollback is on
    # all the same with SSBU_NET_RELAY set: net_relay.c net_rollback_default)
    Start-Process -FilePath "$env:ComSpec" -WorkingDirectory $root -WindowStyle Minimized `
        -ArgumentList '/c build\ssbu.exe dump\modules --status 30 > build\tourney_server.log 2>&1'
    Say ''
    Say "Starting the game as the tourney server, room `"$room`" at $relay (log: build\tourney_server.log)."
    Say 'In the game: Online > Tourney once everyone has joined the room. Keep this game open for the whole tourney.'
    Say 'It starts when everyone in the room has opened Online > Tourney (a list at the top right shows who is missing),'
    Say 'or at once with F12 in this game, or 10 minutes after the first join.'
}

try {
    if ($Find) {
        $root = Find-Install
        if ($root) { Write-Output "FOLDER=$root"; exit 0 }
        exit 2
    }
    $root = Find-Install
    if ($Uninstall) { Uninstall-Tourney $root }
    elseif ($Server) { Start-Server $root }
    else { Install $root }
    exit 0
} catch {
    Say ''
    Say $_.Exception.Message
    if ($script:InstallCode -eq 4) { exit 4 }
    exit 1
}
