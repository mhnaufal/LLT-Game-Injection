# Compares the RX-2 tap against the XUnity oracle for one run.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tap\compare.ps1 -OracleBaseline 153
#
# Both sides are reduced the same way before comparing - TMP markup stripped, whitespace collapsed, duplicates removed -
# because the two recorders dedupe differently (the tap per component instance, endpoint.ps1 by text). Set -OracleBaseline
# to the oracle's line count before the run so only new lines are counted; 0 compares the whole file.

param(
    [string]$Tap = (Join-Path $env:USERPROFILE 'Documents\llt-tap.jsonl'),
    [string]$Oracle = (Join-Path $env:USERPROFILE 'Documents\llt-unity-transcript.txt'),
    [int]$OracleBaseline = 0,
    [int]$ShowSamples = 12
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path $Tap)) { throw "no tap output at $Tap" }
if (-not (Test-Path $Oracle)) { throw "no oracle transcript at $Oracle" }

function Clean([string]$text) {
    if (-not $text) { return '' }
    return (($text -replace '<[^>]*>', '') -replace '\s+', ' ').Trim()
}

$mine = @{}
$hooks = @{}
# -Encoding UTF8 matters: the tap writes BOM-less UTF-8 and PS 5.1 decodes that as ANSI by default, which turns an
# em-dash into three characters and makes every non-ASCII line look different from the oracle's.
foreach ($line in Get-Content $Tap -Encoding UTF8) {
    if (-not $line.Trim()) { continue }
    $entry = $line | ConvertFrom-Json
    if ($entry.hook) { $hooks[$entry.hook] = 1 + ($hooks[$entry.hook] -as [int]) }
    $plain = Clean $entry.text
    if ($plain) { $mine[$plain] = $entry.path }
}

$theirs = @{}
foreach ($line in (Get-Content $Oracle -Encoding UTF8 | Select-Object -Skip $OracleBaseline)) {
    $fields = $line -split "`t"
    if ($fields.Count -lt 3) { continue }
    $plain = Clean $fields[2]
    if ($plain) { $theirs[$plain] = $true }
}

$common = @($mine.Keys | Where-Object { $theirs.ContainsKey($_) })
$oracleOnly = @($theirs.Keys | Where-Object { -not $mine.ContainsKey($_) })
$tapOnly = @($mine.Keys | Where-Object { -not $theirs.ContainsKey($_) })

"tap      : {0} distinct line(s)" -f $mine.Count
"oracle   : {0} distinct line(s) (from output line {1})" -f $theirs.Count, $OracleBaseline
"common   : {0}" -f $common.Count
"oracle-only : {0}" -f $oracleOnly.Count
"tap-only    : {0}" -f $tapOnly.Count
""
"hook labels that fired:"
$hooks.GetEnumerator() | Sort-Object Value -Descending | ForEach-Object { "  {0,-20} {1}" -f $_.Key, $_.Value }

if ($oracleOnly.Count -and $ShowSamples -gt 0) {
    ""
    "first $ShowSamples oracle-only line(s) - a hook we are missing, or XUnity-only filtering:"
    $oracleOnly | Select-Object -First $ShowSamples | ForEach-Object { "  " + $_.Substring(0, [Math]::Min(120, $_.Length)) }
}

if ($tapOnly.Count -and $ShowSamples -gt 0) {
    ""
    "first $ShowSamples tap-only line(s) - with the path RX-3 classifies on:"
    $tapOnly | Select-Object -First $ShowSamples | ForEach-Object {
        "  {0}`n      {1}" -f $_.Substring(0, [Math]::Min(100, $_.Length)), $mine[$_]
    }
}
