# Puts BepInEx + XUnity.AutoTranslator into a Unity game folder and points XUnity at endpoint.ps1.
#
#   powershell -File install.ps1 -GameDir "D:\SteamLibrary\steamapps\common\Warhammer 40,000 Rogue Trader"
#   powershell -File install.ps1 -GameDir <same> -Uninstall
#
# Single-player games only: never an online title or one with anti-cheat. Research branch only; nothing here ships.
# Downloads land in a fresh folder under %TEMP% and are extracted from there; nothing is run from it.

param(
    [Parameter(Mandatory)] [string]$GameDir,
    [int]$Port = 7070,
    [string]$From = 'en',
    [string]$To = 'ja',
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path (Join-Path $GameDir 'UnityPlayer.dll'))) { throw "$GameDir has no UnityPlayer.dll: not a Unity game" }

$added = @('BepInEx', 'winhttp.dll', 'doorstop_config.ini', '.doorstop_version', 'changelog.txt', 'AutoTranslator')
if ($Uninstall) {
    foreach ($name in $added) {
        $path = Join-Path $GameDir $name
        if (Test-Path $path) { Remove-Item $path -Recurse -Force; "removed $name" }
    }
    return
}

$il2cpp = Test-Path (Join-Path $GameDir 'GameAssembly.dll')
"backend: $(if ($il2cpp) { 'IL2CPP' } else { 'Mono' })"

# Pinned versions, so a rerun gets the same files. IL2CPP needs a BepInEx 6 bleeding-edge build (XUnity's README:
# built against BE #704); Mono uses BepInEx 5.
$xunityVersion = '5.6.3.1'
if ($il2cpp) {
    $bepinexUrl = 'https://builds.bepinex.dev/projects/bepinex_be/704/BepInEx-Unity.IL2CPP-win-x64-6.0.0-be.704%2B6b38cee.zip'
    $xunityUrl = "https://github.com/bbepis/XUnity.AutoTranslator/releases/download/v$xunityVersion/XUnity.AutoTranslator-BepInEx-IL2CPP-$xunityVersion.zip"
} else {
    $bepinexUrl = 'https://github.com/BepInEx/BepInEx/releases/download/v5.4.23.6/BepInEx_win_x64_5.4.23.6.zip'
    $xunityUrl = "https://github.com/bbepis/XUnity.AutoTranslator/releases/download/v$xunityVersion/XUnity.AutoTranslator-BepInEx-$xunityVersion.zip"
}

$work = Join-Path $env:TEMP ("llt-xunity-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
foreach ($url in @($bepinexUrl, $xunityUrl)) {
    $zip = Join-Path $work ([System.IO.Path]::GetFileName([System.Uri]::UnescapeDataString(([uri]$url).AbsolutePath)))
    "download $url"
    Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
    "  sha256 $((Get-FileHash $zip -Algorithm SHA256).Hash)  $([math]::Round((Get-Item $zip).Length / 1KB)) KB"
    Expand-Archive -Path $zip -DestinationPath $GameDir -Force
}

# XUnity writes its config on first launch; writing it first means the first launch already talks to the endpoint.
$configDir = Join-Path $GameDir 'BepInEx\config'
New-Item -ItemType Directory -Path $configDir -Force | Out-Null
@"
[Service]
Endpoint=CustomTranslate
FallbackEndpoint=

[General]
Language=$To
FromLanguage=$From

[Custom]
Url=http://127.0.0.1:$Port/

[Behaviour]
MaxCharactersPerTranslation=2500
EnableTranslationScoping=True
HandleRichText=False
"@ | Set-Content -Path (Join-Path $configDir 'AutoTranslatorConfig.ini') -Encoding UTF8

"installed into $GameDir"
"next: run endpoint.ps1 -Port $Port, then start the game. BepInEx\LogOutput.log says whether the plugin loaded."
