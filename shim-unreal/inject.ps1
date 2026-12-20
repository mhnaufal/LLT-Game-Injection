# RX-11 M0: waits for the game, injects our shim, then prints what the shim wrote. ASCII only: PS 5.1 reads .ps1 as ANSI.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File shim-unreal\inject.ps1
#
# The game must be RUNNING (main menu is enough). This waits for the process rather than asking you to race it, because
# "inject while the game is up" is the one step that cannot be done before launch.
[CmdletBinding()]
param(
    [string]$ProcessName = 'Train-Win64-Shipping',
    [int]$TimeoutSeconds = 300,
    [int]$SearchTimeoutSeconds = 120
)

$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$injector = Join-Path $here '..\loader\out\llt-inject.exe'
$shim = Join-Path $here 'out\LltUnrealShim.dll'
$diag = Join-Path $env:USERPROFILE 'Documents\llt-unreal-shim.log'

foreach ($required in @($injector, $shim)) {
    if (-not (Test-Path $required)) {
        # Name the script that actually builds the missing piece. "run build.ps1 first" sent a run to this folder's
        # build.ps1, which does not build the injector at all -- it lives in ..\loader.
        $hint = if ($required -eq $injector) {
            "powershell -NoProfile -ExecutionPolicy Bypass -File $((Join-Path $here '..\loader\build.ps1'))"
        } else {
            "powershell -NoProfile -ExecutionPolicy Bypass -File $((Join-Path $here 'build.ps1'))"
        }
        throw "missing: $required`nbuild it with: $hint"
    }
}

Write-Host "waiting up to $TimeoutSeconds s for $ProcessName ..."
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
$process = $null
while ((Get-Date) -lt $deadline) {
    $process = Get-Process -Name $ProcessName -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($process) { break }
    Start-Sleep -Milliseconds 500
}

if (-not $process) { throw "$ProcessName never started within $TimeoutSeconds s" }

Write-Host "found $ProcessName (pid $($process.Id))"

# LoadLibrary on a module that is already loaded returns the existing handle and does not run DllMain again, so a second
# inject into the same session silently produces nothing. Say so instead of pretending to have injected.
$alreadyLoaded = $process.Modules | Where-Object { $_.ModuleName -like 'LltUnrealShim*' }
if ($alreadyLoaded) {
    Write-Host "shim is ALREADY loaded in pid $($process.Id) - a second inject would do nothing."
    Write-Host "diagnostics from that injection are below. To test a rebuild, close the game and start it again."
    Write-Host "--- $diag ---"
    if (Test-Path $diag) { Get-Content $diag } else { Write-Host "(no diagnostics at $diag)" }
    return
}

# Read the log from this offset instead of deleting it: a loaded shim holds the file open, and deleting it also loses
# whatever the previous run proved.
$before = 0
if (Test-Path $diag) { $before = (Get-Item $diag).Length }

Write-Host "injecting $([System.IO.Path]::GetFileName($shim)) ..."
& $injector $process.Id $shim
$injectResult = $LASTEXITCODE
Write-Host "injector exit code: $injectResult"
if ($injectResult -ne 0) {
    throw "injection failed with $injectResult (9 = CreateRemoteThread refused, 5 = access denied; check the game is not elevated)"
}

if (-not (Test-Path $diag)) {
    throw "no diagnostics at $diag - the DLL loaded but its thread did not write; check the game's own log for a loader error"
}

# Shared read: the shim writes this file while the game runs.
function Read-NewDiagnostics {
    $stream = [System.IO.File]::Open($diag, 'Open', 'Read', 'ReadWrite')
    try {
        [void]$stream.Seek($before, 'Begin')
        $reader = New-Object System.IO.StreamReader($stream)
        return $reader.ReadToEnd()
    }
    finally { $stream.Dispose() }
}

# The search runs on the game thread, so it happens when the game next pumps messages, not when we inject. Waiting a fixed
# number of seconds was wrong: at the main menu the first message pump can be seconds away, and the search at tick 60 had
# not run when the log was read. Wait for the marker instead, with a stated limit.
$searchMarker = 'diag search: finished|M2 REFUSED|M2 complete'
Write-Host "waiting up to $SearchTimeoutSeconds s for the game-thread search ..."
$newText = Read-NewDiagnostics
$deadline = (Get-Date).AddSeconds($SearchTimeoutSeconds)
while ((Get-Date) -lt $deadline) {
    if ($newText -match $searchMarker) { break }
    Start-Sleep -Milliseconds 500
    $newText = Read-NewDiagnostics
}

Write-Host "--- new diagnostics (byte $before onwards) ---"
Write-Host $newText

if ($newText -notmatch 'SIZE MATCHES the independent tool') { throw "M0 gate FAILED: image size did not match 0x66B5000" }
if ($newText -notmatch 'diag tick: first tick on thread') { throw "M0 gate FAILED: no game-thread tick" }

if ($newText -notmatch $searchMarker) {
    $lastTick = ($newText -split "`n" | Where-Object { $_ -match 'diag tick: (\d+) ticks' } | Select-Object -Last 1)
    Write-Host "M0 gate PASSED"
    Write-Host "search has NOT run yet in $SearchTimeoutSeconds s. Last tick line: $lastTick"
    Write-Host "leave the game running, then re-read $diag (no need to re-inject)."
    return
}

if ($newText -match 'M2 complete') { Write-Host "M2 gate PASSED" }
elseif ($newText -match 'M2 REFUSED') { Write-Host "M2 refused - read the score lines above" }
else { Write-Host "M1 gate PASSED" }

# M4 and M5 run inside the same tick-5 block, so they are already in this text when the search marker matched.
if ($newText -match 'predicted "Class": MATCH') {
    Write-Host "M4 gate PASSED"
}
elseif ($newText -match 'predicted "Class": DIFFERS') {
    Write-Host "M4 gate FAILED: names resolve to something other than Class - M6 would read garbage"
}

if ($newText -match 'M5 class gate PASSED') { Write-Host "M5 gate PASSED" }
elseif ($newText -match 'M5 REFUSED') { Write-Host "M5 refused - read the class lines above" }

Write-Host ""
Write-Host "widget scans keep running in the game (every 300 ticks, capped at 60). Re-read $diag to see them."
