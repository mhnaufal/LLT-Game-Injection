# RX-3b: what the game's own dialogue view held, against what the path filter kept.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tap\compare-model.ps1
#
# Ground truth is llt-tap-model.jsonl: ModelDump.cs asks the live SurfaceDialogPCView for every TMP text underneath it,
# so those are the lines the dialogue panel was actually showing. The filter's answer is llt-tap-dialogue.txt, produced by
# classify.ps1 from the same run.
#
# Barks are excluded from the truth set on purpose: they live under the Overtips layer, not under the dialogue view, so
# their absence says nothing about the filter.

param(
    [string]$Model = (Join-Path $env:USERPROFILE 'Documents\llt-tap-model.jsonl'),
    [string]$Dialogue = (Join-Path $env:USERPROFILE 'Documents\llt-tap-dialogue.txt'),
    [int]$ShowSamples = 15
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path $Model)) { throw "no model dump at $Model - run the game with the tap deployed" }
if (-not (Test-Path $Dialogue)) { throw "no filtered transcript at $Dialogue - run classify.ps1 first" }

function Clean([string]$text) {
    if (-not $text) { return '' }
    return (($text -replace '<[^>]*>', '') -replace '\s+', ' ').Trim()
}

# Truth: every distinct text the dialogue view contained, from every dump.
$truth = @{}
foreach ($line in Get-Content $Model -Encoding UTF8) {
    if (-not $line.Trim()) { continue }
    $dump = $line | ConvertFrom-Json
    foreach ($pair in $dump.texts) {
        $split = $pair.IndexOf(' => ')
        if ($split -lt 0) { continue }
        $path = $pair.Substring(0, $split)
        $text = Clean $pair.Substring($split + 4)
        if ($text -and -not $truth.ContainsKey($text)) { $truth[$text] = $path }
    }
}

# Filter: label and text, from the transcript classify.ps1 wrote.
$found = @{}
$byLabel = @{}
foreach ($line in Get-Content $Dialogue -Encoding UTF8) {
    if (-not $line.Trim()) { continue }
    $fields = $line -split "`t"
    if ($fields.Count -lt 3) { continue }
    $text = Clean $fields[2]
    if (-not $text) { continue }
    $found[$text] = $fields[1]
    $byLabel[$fields[1]] = 1 + ($byLabel[$fields[1]] -as [int])
}

$hit = @($truth.Keys | Where-Object { $found.ContainsKey($_) })
$missed = @($truth.Keys | Where-Object { -not $found.ContainsKey($_) })
$extra = @($found.Keys | Where-Object { -not $truth.ContainsKey($_) })

"truth (texts the dialogue view held) : {0}" -f $truth.Count
"filter kept                         : {0}" -f $found.Count
"  recall   : {0} of {1} ({2:N1}%)" -f $hit.Count, $truth.Count, (100 * $hit.Count / $truth.Count)
"  missed   : {0}" -f $missed.Count
"  extra    : {0} (barks and history rows live outside the view, so some extras are expected)" -f $extra.Count
"filter labels: " + (($byLabel.GetEnumerator() | Sort-Object Value -Descending | ForEach-Object { "$($_.Key)=$($_.Value)" }) -join ', ')

if ($missed.Count -and $ShowSamples -gt 0) {
    ""
    "MISSED - real dialogue the filter dropped, with the path the model reported:"
    $missed | Select-Object -First $ShowSamples | ForEach-Object {
        "  " + $_.Substring(0, [Math]::Min(100, $_.Length))
        "      " + ($truth[$_] -replace '\(Clone\)', '')
    }
}

if ($extra.Count -and $ShowSamples -gt 0) {
    ""
    "EXTRA - kept by the filter, absent from the view:"
    $extra | Select-Object -First $ShowSamples | ForEach-Object {
        "  [{0}] {1}" -f $found[$_], $_.Substring(0, [Math]::Min(95, $_.Length))
    }
}
