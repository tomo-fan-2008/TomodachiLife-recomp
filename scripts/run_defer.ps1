# Run the built game with the TOMO_VK_INVAL_DEFER=1 toggle (the invalidate defer A/B),
# started detached (like `start /B` in run.bat) with all game text output (stdout+stderr,
# merged) logged to ./DEBUGLOGS/<name>.log at the repo root.
#   powershell -File scripts/run_defer.ps1 [name] [elf]  (name defaults to a timestamp; elf optional)
param([string]$Name = (Get-Date -Format 'yyyyMMdd_HHmm'))
$ErrorActionPreference = 'Stop'

# Repository root (the script lives in scripts\).
$repo = Split-Path -Parent $PSScriptRoot
$work = "$repo\build\work"
$dump = "$repo\build\dump"

# The dump can also be named in build\config\launcher.ini (game = ...).
$ini = "$repo\build\config\launcher.ini"
if (Test-Path $ini) {
    $g = Select-String -Path $ini -Pattern '^\s*game\s*=\s*([^;#]*?)\s*$' | Select-Object -First 1
    if ($g) { $dump = $g.Matches[0].Groups[1].Value }
}

# The play exe: refreshed from the native build copy (the build can relink while it runs).
$exe = "$work\tomodachi_play.exe"
$native = "$work\tomodachi_native.exe"
if (Test-Path $native) { Copy-Item $native $exe -Force }
if (-not (Test-Path $exe)) { $exe = "$repo\build\tomodachi_play.exe" }
if (-not (Test-Path $exe)) { throw "The game exe was not found (looked in $work and $repo\build)." }

# The game ELF: an argument wins, otherwise the dump's exefs, otherwise build\binaries\*\main.elf.
$elf = $null
if ($args.Count -gt 0) {
    $elf = $args[0]
    if (-not (Test-Path $elf)) { throw "The game ELF argument was not found: $elf" }
}
else {
    $elf = "$dump\exefs\main.elf"
    if (-not (Test-Path $elf)) {
        $c = Get-ChildItem -Path "$repo\build\binaries" -Filter 'main.elf' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($c) { $elf = $c.FullName }
    }
}
if (-not $elf) { throw "The game ELF (main.elf) was not found." }

# The usual player setup (same as "Run Tomo.bat" / run.bat), plus this script's flag.
# The defer only affects the Vulkan back end, so ask for Vulkan unless already set.
if (-not $env:SSBU_RENDERER) { $env:SSBU_RENDERER = 'vk' }
$env:TOMO_VK_INVAL_DEFER = '1'
$env:SSBU_ERROR_DIALOG = '0'
$env:SSBU_ROMFS = "$dump\romfs"
$env:SSBU_USERDATA = "$repo\build\userdata"
$env:SSBU_OS_CONSOLE_CORES = '1'
$env:SSBU_KEYBOARD_PLAYER = '1'
$env:SSBU_SHOW = '1'
$env:SSBU_REC = "$work\play_$Name.rec"
if (Test-Path "$repo\build\sysdata\fonts") { $env:SSBU_FONTS = "$repo\build\sysdata\fonts" }
# Performance options on (these are the code defaults; set explicitly so an inherited =0 cannot slow you down).
$env:SSBU_VK_DEFER_MUT = '1'
$env:SSBU_VK_LIVEIDX = '1'
$env:SSBU_VK_BXSKIP = '1'
# Every profiler + needless logger off (so an inherited switch cannot skew the run).
$env:SSBU_VK_DRAWPROF = '0'
$env:SSBU_VK_GPUTIME = '0'
$env:SSBU_VK_PASSTIME = '0'
$env:SSBU_VK_FLASHLOG = '0'
$env:SSBU_VK_STALLLOG = '0'
$env:SSBU_VK_HOLDLOG = '0'
$env:SSBU_VK_CSCAN_LOG = '0'
$env:SSBU_VK_RTLOG = '0'
$env:SSBU_VK_UILOG = '0'
# IMGLOG, GLSTATS, PREPPROF and NODRAW are removed (like `set "X="` in a batch):
# their checks are presence-based, so leaving them defined (even empty) would switch them on.
foreach ($v in 'SSBU_VK_IMGLOG', 'SSBU_GLSTATS', 'TOMO_PREPPROF', 'SSBU_VK_NODRAW') {
    if (Test-Path "Env:\$v") { Remove-Item "Env:\$v" -ErrorAction SilentlyContinue }
}

# ./DEBUGLOGS at the repo root, with one (timestamped) log.
$debugLogs = "$repo\DEBUGLOGS"
if (-not (Test-Path $debugLogs)) { New-Item -ItemType Directory -Path $debugLogs -Force | Out-Null }
$log = Join-Path $debugLogs ("{0}.log" -f $Name)

# Start the game detached, with stdout+stderr merged into the log.
# cmd's redirections are applied to the detached process (start /B inherits the redirected handles);
# Start-Process refuses the same file for both RedirectStandardOutput and RedirectStandardError.
$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = 'cmd.exe'
$psi.Arguments = '/c start "" /B "{0}" "{1}" > "{2}" 2>&1' -f $exe, $elf, $log
$psi.WorkingDirectory = $work
$psi.UseShellExecute = $false
$psi.CreateNoWindow = $true
$p = [System.Diagnostics.Process]::Start($psi)
Write-Output ("started pid {0}: exe {1}, elf {2}, log {3}" -f $p.Id, $exe, $elf, $log)
