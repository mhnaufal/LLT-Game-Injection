# Follows the RX-2 tap's JSONL file and writes a readable transcript while the game runs.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tap\tap-endpoint.ps1
#
# This used to be a TCP listener on 7071. It is a file follower now, because the socket is what lost two whole runs: a
# connect that never returned blocked the tap's writer thread, so 1884 lines were queued and 78 reached disk. The file is
# the tap's only sink and an append costs 0.09 ms, so there is nothing for a network hop to buy.
#
# The tap writes Documents\llt-tap.jsonl itself; this only reads it, so it can start before or after the game, be stopped
# at any time, and be re-run without touching the tap.

param(
    [string]$Tap = (Join-Path $env:USERPROFILE 'Documents\llt-tap.jsonl'),
    [string]$Out = (Join-Path $env:USERPROFILE 'Documents\llt-tap.txt'),
    [int]$FromStart = 0
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path $Tap)) { "waiting for $Tap to appear..." }

"following $Tap  ->  $Out"
"Ctrl+C to stop; the tap keeps writing whether this runs or not."

$seen = @{}
$skip = $FromStart
Get-Content -Path $Tap -Wait -Encoding UTF8 -ErrorAction SilentlyContinue | ForEach-Object {
    if ($skip -gt 0) { $skip--; return }
    $line = $_
    if (-not $line.Trim()) { return }

    try { $entry = $line | ConvertFrom-Json }
    catch { "unparsed: $line"; return }

    # Same treatment endpoint.ps1 gives XUnity's strings: TMP markup off, whitespace collapsed, one row per distinct
    # text (a dialogue history panel re-sets lines that already arrived).
    $plain = (($entry.text -replace '<[^>]*>', '') -replace '\s+', ' ').Trim()
    if (-not $plain -or $seen.ContainsKey($plain)) { return }
    $seen[$plain] = $true

    $stamp = [datetimeoffset]::FromUnixTimeMilliseconds([int64]$entry.t).ToLocalTime().ToString('HH:mm:ss.fff')
    Add-Content -Path $Out -Value ("{0}`t{1}`t{2}`t{3}" -f $stamp, $entry.hook, $entry.path, $plain) -Encoding UTF8
    "{0}  {1}  {2}" -f $stamp, $entry.path, $plain
}
