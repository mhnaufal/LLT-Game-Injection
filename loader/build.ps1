# RX-5: builds the injector, the native loader and the managed tap into out\.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File loader\build.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File loader\build.ps1 -SkipManaged   (no game needed; used by CI)
#
# Output, 3 files, no BepInEx and no Harmony anywhere:
#   out\llt-inject.exe        injects a dll into a running process
#   out\LltTap.Native.dll     finds the game's Mono and starts the managed tap
#   out\LltTap.Managed.dll    the polling tap itself (needs UnityEngine assemblies: skipped with -SkipManaged)
#
# refs\ is refreshed from the game folder on every run so nothing Unity or BepInEx is committed.

param(
    [string]$GameDir = '<example game folder> 40,000 Rogue Trader',
    [ValidateSet('Debug', 'Release')] [string]$Configuration = 'Release',
    # CI has no game install, so no UnityEngine assemblies: build only the three native outputs.
    [switch]$SkipManaged
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$out = Join-Path $here 'out'
New-Item -ItemType Directory -Path $out -Force | Out-Null

# --- toolchain ----------------------------------------------------------------------------------------------------------
# vswhere first: finds Visual Studio 2022, 2026 and the Build Tools alike, in any edition, wherever it was installed.
# GitHub's windows-latest runner has no 2022 Community folder, so the plain paths below are only a fallback for an
# installation that has no vswhere.exe.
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
if (-not $vcvars) { throw "no vcvars64.bat found; install the VS C++ workload (Desktop development with C++)" }

# --- references for the managed half ------------------------------------------------------------------------------------
$refs = Join-Path $here 'refs'
if (-not $SkipManaged) {
    $data = Get-ChildItem $GameDir -Directory -Filter '*_Data' |
        Where-Object { Test-Path (Join-Path $_.FullName 'Managed\UnityEngine.CoreModule.dll') } |
        Select-Object -First 1
    if (-not $data) { throw "$GameDir has no *_Data\Managed\UnityEngine.CoreModule.dll" }

    New-Item -ItemType Directory -Path $refs -Force | Out-Null
    foreach ($name in 'UnityEngine.dll', 'UnityEngine.CoreModule.dll') {
        Copy-Item (Join-Path $data.FullName "Managed\$name") (Join-Path $refs $name) -Force
    }
    "refs from $($data.Name)"
}

# --- native: injector + loader ------------------------------------------------------------------------------------------
$compile = @(
    "call `"$vcvars`" >nul",
    "cd /d `"$here`"",
    "cl /nologo /W4 /EHsc /O2 /MT /DUNICODE /D_UNICODE llt-inject.cpp /link /OUT:`"$(Join-Path $out 'llt-inject.exe')`"",
    "cl /nologo /W4 /EHsc /O2 /MT /LD LltTapNative.cpp /link /OUT:`"$(Join-Path $out 'LltTap.Native.dll')`"",
    "cl /nologo /W4 /EHsc /O2 /MT /LD /D_CRT_SECURE_NO_WARNINGS /I third_party\minhook\include LltTapIl2Cpp.cpp third_party\minhook\src\hook.c third_party\minhook\src\buffer.c third_party\minhook\src\trampoline.c third_party\minhook\src\hde\hde64.c /link /OUT:`"$(Join-Path $out 'LltTap.Il2Cpp.dll')`" psapi.lib"
) -join ' && '

cmd /c $compile
if ($LASTEXITCODE -ne 0) { throw "native build failed with $LASTEXITCODE" }

# --- managed: the tap ---------------------------------------------------------------------------------------------------
if (-not $SkipManaged) {
    Push-Location (Join-Path $here 'managed')
    try {
        & dotnet build LltTap.Managed.csproj -c $Configuration -v minimal --nologo
        if ($LASTEXITCODE -ne 0) { throw "managed build failed with $LASTEXITCODE" }
        Copy-Item (Join-Path $here "managed\bin\$Configuration\LltTap.Managed.dll") $out -Force
    }
    finally { Pop-Location }
}
else {
    Write-Host 'managed tap skipped (-SkipManaged): out\LltTap.Managed.dll was not built'
}

"--- built ---"
Get-ChildItem $out | ForEach-Object { "  {0,-24} {1,8:N1} KB" -f $_.Name, ($_.Length / 1KB) }
@"

Inject into a RUNNING game (no restart, nothing copied into the game folder):

  .\out\llt-inject.exe WH40KRT .\out\LltTap.Native.dll

Then read:
  %USERPROFILE%\Documents\llt-tap-injected.jsonl   the capture
  %USERPROFILE%\Documents\llt-tap-injected-log.txt what the loader and the pump did
"@
