# Builds and runs the RX-10 classifier tests with a bare cl.exe. No vcpkg, no packages, no MSBuild project, because
# . must stay buildable without the app's solution. ASCII only: PowerShell 5.1 reads .ps1 as ANSI.
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug'
)

$ErrorActionPreference = 'Stop'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) {
    throw "vswhere not found at $vswhere"
}

$vsPath = & $vswhere -latest -products * -property installationPath
if (-not $vsPath) {
    throw 'No Visual Studio installation found'
}

$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

$root = $PSScriptRoot
$out = Join-Path $root 'build'
if (-not (Test-Path $out)) {
    New-Item -ItemType Directory -Path $out -Force | Out-Null
}

$warnings = if ($Configuration -eq 'Release') { '/W4 /WX' } else { '/W4' }
$flags = "/nologo /std:c++20 /EHsc /permissive- /utf-8 /fp:precise $warnings"

$command = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$root`"",
    "cl $flags /Fo:`"$out\\`" /Fe:`"$out\\classtest.exe`" Classify.cpp ClassifyTest.cpp"
) -join ' && '

Write-Host "building $Configuration ..."
cmd /c $command
if ($LASTEXITCODE -ne 0) {
    throw "build failed with exit code $LASTEXITCODE"
}

# RX-14's adapter contract: detection over a described process image, no game and no Win32 in the loop.
$adapterCommand = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$root`"",
    "cl $flags /Fo:`"$out\\`" /Fe:`"$out\\adaptertest.exe`" TapAdapter.cpp TapAdapterTest.cpp"
) -join ' && '

Write-Host 'building the adapter tests ...'
cmd /c $adapterCommand
if ($LASTEXITCODE -ne 0) {
    throw "adapter build failed with exit code $LASTEXITCODE"
}

# The one program in core/ that talks to Windows: it fills a ProcessImage from a live process, so a refusal can be shown
# against a real program instead of a described one. Read-only, no injection. `version.lib` is the engine-version read.
$probeCommand = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$root`"",
    "cl $flags /Fo:`"$out\\`" /Fe:`"$out\\adapterprobe.exe`" TapAdapter.cpp ProcessImageWin32.cpp AdapterProbe.cpp /link version.lib"
) -join ' && '

Write-Host 'building the adapter probe ...'
cmd /c $probeCommand
if ($LASTEXITCODE -ne 0) {
    throw "probe build failed with exit code $LASTEXITCODE"
}

# M8's other half: the replay of a captured wire file. Separate exe, same classifier, so a capture can be re-run without a
# game and without the shim.
$replayCommand = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$root`"",
    "cl $flags /Fo:`"$out\\`" /Fe:`"$out\\wirereplay.exe`" Classify.cpp WireReplay.cpp"
) -join ' && '

Write-Host "building the wire replay ..."
cmd /c $replayCommand
if ($LASTEXITCODE -ne 0) {
    throw "replay build failed with exit code $LASTEXITCODE"
}
# RX-12's scorer: the same classifier over the same capture, measured against a hand-labelled transcript.
$scoreCommand = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$root`"",
    "cl $flags /Fo:`"$out\\`" /Fe:`"$out\\tapscore.exe`" Classify.cpp TapScore.cpp"
) -join ' && '

Write-Host 'building the transcript scorer ...'
cmd /c $scoreCommand
if ($LASTEXITCODE -ne 0) {
    throw "scorer build failed with exit code $LASTEXITCODE"
}

# RX-13's attach decisions: no handle, no game, so the restart and "already loaded" cases are testable on a machine where
# nothing is running.
$driverTestCommand = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$root`"",
    "cl $flags /Fo:`"$out\\`" /Fe:`"$out\\tapdrivertest.exe`" TapDriver.cpp TapDriverTest.cpp"
) -join ' && '

Write-Host 'building the driver tests ...'
cmd /c $driverTestCommand
if ($LASTEXITCODE -ne 0) {
    throw "driver test build failed with exit code $LASTEXITCODE"
}

# The device itself: pipe server, classifier, the process half and the injector. Win32 lives here, not in TapDriver.cpp.
$driverCommand = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$root`"",
    "cl $flags /Fo:`"$out\\`" /Fe:`"$out\\tapdriver.exe`" Classify.cpp TapAdapter.cpp TapDriver.cpp ProcessImageWin32.cpp TapDriverHost.cpp /link version.lib"
) -join ' && '

Write-Host 'building the driver ...'
cmd /c $driverCommand
if ($LASTEXITCODE -ne 0) {
    throw "driver build failed with exit code $LASTEXITCODE"
}
Write-Host "running ..."
& (Join-Path $out 'classtest.exe')
if ($LASTEXITCODE -ne 0) {
    throw "tests failed with exit code $LASTEXITCODE"
}

Write-Host 'running the adapter tests ...'
& (Join-Path $out 'adaptertest.exe')
if ($LASTEXITCODE -ne 0) {
    throw "adapter tests failed with exit code $LASTEXITCODE"
}

Write-Host 'running the driver tests ...'
& (Join-Path $out 'tapdrivertest.exe')
if ($LASTEXITCODE -ne 0) {
    throw "driver tests failed with exit code $LASTEXITCODE"
}

Write-Host 'classifier tests passed'
Write-Host 'adapter tests passed'
Write-Host 'driver tests passed'
Write-Host "replay: $(Join-Path $out 'wirereplay.exe') <capture.jsonl>"
Write-Host "score:  $(Join-Path $out 'tapscore.exe') <capture.jsonl> <labels.txt> [-v]"
Write-Host "probe:  $(Join-Path $out 'adapterprobe.exe') <process name or pid> [-v]"
Write-Host "driver: $(Join-Path $out 'tapdriver.exe') <process name>            live: pipe + attach"
Write-Host "        $(Join-Path $out 'tapdriver.exe') --replay <capture.jsonl>  no game: pipe equality"
