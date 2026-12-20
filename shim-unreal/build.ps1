# RX-11 M0: builds the Unreal shim DLL. ASCII only: PowerShell 5.1 reads .ps1 as ANSI.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File shim-unreal\build.ps1
#
# Output: out\LltUnrealShim.dll
# Reuses the MinHook and the injector already vendored under ..\loader, so there is no new dependency and no new licence.
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$loader = Join-Path (Split-Path -Parent $here) 'loader'
$out = Join-Path $here 'out'
New-Item -ItemType Directory -Path $out -Force | Out-Null

# vswhere first: finds Visual Studio 2022, 2026 and the Build Tools alike, in any edition. The plain paths below are a
# fallback for an installation that has no vswhere.exe (GitHub's windows-latest runner has no 2022 Community folder).
$vcvars = $null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path $vswhere) {
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
        Select-Object -First 1
    if ($vsPath) {
        $candidate = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
        if (Test-Path $candidate) { $vcvars = $candidate }
    }
}
if (-not $vcvars) {
    $vcvars = @(
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    ) | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $vcvars) { throw 'no vcvars64.bat found; install the VS C++ workload (Desktop development with C++)' }

$minhook = Join-Path $loader 'third_party\minhook'
foreach ($required in @(
    (Join-Path $minhook 'include\MinHook.h'),
    (Join-Path $minhook 'src\hook.c'),
    (Join-Path $minhook 'src\buffer.c'),
    (Join-Path $minhook 'src\trampoline.c'),
    (Join-Path $minhook 'src\hde\hde64.c'))) {
    if (-not (Test-Path $required)) { throw "missing vendored dependency: $required" }
}

$optimise = if ($Configuration -eq 'Release') { '/O2' } else { '/Od /RTC1' }
$std = '/std:c++20'
$sources = @(
    'UnrealShim.cpp',
    'SigScan.cpp',
    "`"$(Join-Path $minhook 'src\hook.c')`"",
    "`"$(Join-Path $minhook 'src\buffer.c')`"",
    "`"$(Join-Path $minhook 'src\trampoline.c')`"",
    "`"$(Join-Path $minhook 'src\hde\hde64.c')`""
) -join ' '

$command = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$here`"",
    # advapi32 is for RegGetValueW: the shell's real Documents path, which is not %USERPROFILE%\Documents when the profile
    # is redirected (RX-15 M10d -- on M-A the old path existed and was read-only, so the shim loaded with no log at all).
    "cl /nologo /W4 /EHsc $std $optimise /MT /LD /DUNICODE /D_UNICODE /I `"$(Join-Path $minhook 'include')`" $sources /link /OUT:`"$(Join-Path $out 'LltUnrealShim.dll')`" advapi32.lib"
) -join ' && '

Write-Host "building $Configuration ..."
cmd /c $command
if ($LASTEXITCODE -ne 0) { throw "shim build failed with exit code $LASTEXITCODE" }

# The same scanner, as a console tool, so signatures can be derived from the exe on disk without launching the game.
$toolCommand = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$here`"",
    "cl /nologo /W4 /EHsc $std $optimise /MT /DLLT_SIGSCAN_MAIN SigScan.cpp /link /OUT:`"$(Join-Path $out 'llt-sigscan.exe')`""
) -join ' && '

Write-Host "building the offline scanner ..."
cmd /c $toolCommand
if ($LASTEXITCODE -ne 0) { throw "sigscan build failed with exit code $LASTEXITCODE" }

"--- built ---"
Get-ChildItem $out | ForEach-Object { "  {0,-24} {1,8:N1} KB" -f $_.Name, ($_.Length / 1KB) }

# The injector is built by the sibling loader project, not here. Say so up front rather than letting inject.ps1 fail with a
# message pointing at this script.
$injector = Join-Path $loader 'out\llt-inject.exe'
if (-not (Test-Path $injector)) {
    Write-Host ""
    Write-Host "NOTE: the injector is missing. Build it with:"
    Write-Host "  powershell -NoProfile -ExecutionPolicy Bypass -File $(Join-Path $loader 'build.ps1')"
}
@"

Inject into a RUNNING game (RX-11 M0-M6):

  powershell -NoProfile -ExecutionPolicy Bypass -File inject.ps1

It waits for the process, injects, and prints the new diagnostics. Close the game before re-testing a rebuild:
LoadLibrary on an already-loaded module does not run DllMain again, so a second inject does nothing.

Gates, in order:
  M0  SIZE MATCHES the independent tool, and a tick count that keeps rising
  M2  ACCEPTED array at RVA 0x5F9C9B0 with score 6/6
  M4  the self-referential class object resolves to exactly "Class"
  M5  exactly one TextBlock and one RichTextBlock in /Script/UMG
Then `diag text` lines, which are the actual widgets and their text.
"@
