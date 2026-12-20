# Builds the RX-2 tap plugin against the game's own Unity and BepInEx assemblies.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tap\build.ps1
#   powershell ... -File tap\build.ps1 -Deploy
#
# refs\ is repopulated from the game folder on every run, so no assembly is ever committed and the build follows the
# game's Unity version instead of a pinned one. Nothing is copied into the package except our single DLL.

param(
    [string]$GameDir = '<example game folder> 40,000 Rogue Trader',
    [ValidateSet('Debug', 'Release')] [string]$Configuration = 'Release',
    [switch]$Deploy
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not (Test-Path (Join-Path $GameDir 'UnityPlayer.dll'))) { throw "$GameDir has no UnityPlayer.dll: not a Unity game" }

$data = Get-ChildItem $GameDir -Directory -Filter '*_Data' |
    Where-Object { Test-Path (Join-Path $_.FullName 'Managed\UnityEngine.CoreModule.dll') } |
    Select-Object -First 1
if (-not $data) { throw "$GameDir has no *_Data\Managed\UnityEngine.CoreModule.dll" }

$refs = Join-Path $here 'refs'
New-Item -ItemType Directory -Path $refs -Force | Out-Null
# UnityEngine.dll is the facade BepInEx was compiled against (MonoBehaviour is forwarded from it to CoreModule).
$sources = @(
    (Join-Path $GameDir 'BepInEx\core\BepInEx.dll'),
    (Join-Path $GameDir 'BepInEx\core\0Harmony.dll'),
    (Join-Path $data.FullName 'Managed\UnityEngine.dll'),
    (Join-Path $data.FullName 'Managed\UnityEngine.CoreModule.dll'),
    (Join-Path $data.FullName 'Managed\UnityEngine.UI.dll')
)
foreach ($source in $sources) {
    if (-not (Test-Path $source)) { throw "missing reference assembly: $source" }
    Copy-Item $source (Join-Path $refs (Split-Path -Leaf $source)) -Force
}
"refs from $($data.Name) + BepInEx\core"

Push-Location $here
try {
    & dotnet build LltTextTap.csproj -c $Configuration -v minimal --nologo
    if ($LASTEXITCODE -ne 0) { throw "dotnet build failed with $LASTEXITCODE" }

    $dll = Join-Path $here "bin\$Configuration\LltTextTap.dll"
    if (-not (Test-Path $dll)) { throw "build produced no $dll" }
    "built {0:N1} KB -> {1}" -f ((Get-Item $dll).Length / 1KB), $dll

    if ($Deploy) {
        $plugDir = Join-Path $GameDir 'BepInEx\plugins\LltTextTap'
        New-Item -ItemType Directory -Path $plugDir -Force | Out-Null
        Copy-Item $dll (Join-Path $plugDir 'LltTextTap.dll') -Force
        "deployed to $plugDir"
        $xunity = Join-Path $GameDir 'BepInEx\plugins\XUnity.AutoTranslator'
        if (Test-Path $xunity) {
            "WARNING: XUnity is still installed in $xunity - two taps will both run. Rename that folder away for a clean RX-2 number."
        }
    }
}
finally { Pop-Location }
