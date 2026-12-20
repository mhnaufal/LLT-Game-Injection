# RX-3: keeps only the dialogue out of the RX-2 tap's JSONL, and reports the share.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tap\classify.ps1
#   powershell ... -File tap\classify.ps1 -Out "$env:USERPROFILE\Documents\dialogue.txt"
#
# The rules are not guesses: they come from the 2026-11-02 run, grouped by the transform.parent path the tap records.
# Each carrier was inspected and carries exactly one kind of text in Rogue Trader:
#
#   cue     .../SurfaceDialogPCView/.../SurfaceDialogCueView/Text      narration and spoken lines
#   answer  .../SurfaceAnswerPCView/Text                              numbered choices, "1.[Awaken the cogitator]"
#   history .../SurfaceDialogHistoryEntity                            the same lines again, prefixed "Fr13ndS1: "
#   bark    .../OvertipBarkBlockPCView/.../Label                      lines that play over a world object
#   speaker .../SurfaceDialogPCView/.../SpeakerName, .../AnswerName    who is talking
#   vote    .../AnswersGroup/VotesBlockTop/.../Text                   party-vote text
#
# Everything else is UI: HUD numbers, tooltips, loot slots, menus, the loading screen.

param(
    [string]$Tap = (Join-Path $env:USERPROFILE 'Documents\llt-tap.jsonl'),
    [string]$Out = (Join-Path $env:USERPROFILE 'Documents\llt-tap-dialogue.txt'),
    [int]$ShowUiCarriers = 10
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path $Tap)) { throw "no tap output at $Tap" }

# Ordered: the first match wins, so the specific carriers come before the generic ones.
$rules = @(
    @{ Label = 'cue';     Pattern = 'SurfaceDialogCueView/Text|CuePlace/Divider2/Text' },
    @{ Label = 'answer';  Pattern = 'SurfaceAnswerPCView/Text' },
    @{ Label = 'history'; Pattern = 'SurfaceDialogHistoryEntity' },
    @{ Label = 'bark';    Pattern = 'OvertipBarkBlockPCView|BarkMovedContainer/BarkLabel' },
    @{ Label = 'speaker'; Pattern = 'SurfaceDialogPCView/.*(SpeakerName|AnswerName)$' },
    @{ Label = 'vote';    Pattern = 'AnswersGroup/VotesBlockTop' }
)

# A text can appear on several paths - "Pasqal" is both a party-member label and the dialogue speaker - so a text is
# kept with its most dialogue-like label rather than the first one seen. Lower number wins.
$labelPriority = @{ cue = 0; answer = 1; speaker = 2; bark = 3; history = 4; placeholder = 5; vote = 6; ui = 7 }

function Clean([string]$text) {
    if (-not $text) { return '' }
    return (($text -replace '<[^>]*>', '') -replace '\s+', ' ').Trim()
}

function Classify([string]$path) {
    $normalized = $path -replace '\(Clone\)', ''
    foreach ($rule in $rules) {
        if ($normalized -match $rule.Pattern) { return $rule.Label }
    }
    return 'ui'
}

# Developer placeholders that never render on screen but arrive on the same carriers. XUnity's README lists the first
# three; the rest are exact strings this run produced on a dialogue path (2026-11-02).
$placeholderPattern = 'Bark text|Hint text|^Text$|^New Text$|^WW$|^0\.Option$|^Option$|^Unit Name$|^Character name$|^\$\$ Damage$|^Action descrtiption$|^Skill check description$|^Turn ends in s$|^\[?[^\]]*name$'

$entries = New-Object System.Collections.Generic.List[object]
foreach ($line in Get-Content $Tap -Encoding UTF8) {
    if (-not $line.Trim()) { continue }
    $entry = $line | ConvertFrom-Json
    $plain = Clean $entry.text
    if (-not $plain) { continue }
    $label = Classify $entry.path
    if ($label -ne 'ui' -and $plain -match $placeholderPattern) { $label = 'placeholder' }
    $entries.Add([pscustomobject]@{
        Stamp = [datetimeoffset]::FromUnixTimeMilliseconds([int64]$entry.t).ToLocalTime()
        Hook  = $entry.hook
        Path  = $entry.path
        Text  = $plain
        Label = $label
    })
}

$all = $entries | Sort-Object Stamp
$distinct = @{}
foreach ($e in $all) {
    if (-not $distinct.ContainsKey($e.Text)) { $distinct[$e.Text] = $e; continue }
    if ($labelPriority[$e.Label] -lt $labelPriority[$distinct[$e.Text].Label]) { $distinct[$e.Text] = $e }
}

$byLabel = $distinct.Values | Group-Object Label | Sort-Object Count -Descending
$dialogueLabels = @('cue', 'answer', 'bark', 'speaker')
$dialogue = @($distinct.Values | Where-Object { $dialogueLabels -contains $_.Label })
$history = @($distinct.Values | Where-Object { $_.Label -eq 'history' })
$ui = @($distinct.Values | Where-Object { $_.Label -eq 'ui' })
$placeholder = @($distinct.Values | Where-Object { $_.Label -eq 'placeholder' })

"input      : {0} line(s), {1} distinct text(s)" -f $all.Count, $distinct.Count
""
"label      distinct"
foreach ($g in $byLabel) { "  {0,-9} {1,5}" -f $g.Name, $g.Count }
""
"dialogue   : {0} distinct ({1:N1}% of distinct texts), history duplicates excluded" -f $dialogue.Count, (100 * $dialogue.Count / $distinct.Count)
"history    : {0} duplicate line(s) of the same choices, prefixed with the player name" -f $history.Count
"placeholder: {0} developer string(s) that never render, on otherwise-dialogue paths" -f $placeholder.Count
"ui         : {0} distinct ({1:N1}%)" -f $ui.Count, (100 * $ui.Count / $distinct.Count)
""

if ($ui.Count -and $ShowUiCarriers -gt 0) {
    "top UI carriers (still noise, but named so a later rule can target them):"
    $ui | ForEach-Object { $_.Path -replace '\(Clone\)', '' -replace '/[^/]*\s\(\d+\)', '/#' } |
        Group-Object | Sort-Object Count -Descending | Select-Object -First $ShowUiCarriers |
        ForEach-Object { "  {0,3}  {1}" -f $_.Count, $_.Name }
    ""
}

# The filtered transcript: dialogue only, in time order, one row per distinct line. A text can appear on more than one
# path, so this walks the same distinct set the counts above use, not the raw entries - otherwise a line first seen on a
# UI path and later on a dialogue one is written without being counted.
$written = 0
foreach ($e in ($distinct.Values | Sort-Object Stamp)) {
    if (-not ($dialogueLabels -contains $e.Label)) { continue }
    Add-Content -Path $Out -Value ("{0}`t{1}`t{2}" -f $e.Stamp.ToString('HH:mm:ss.fff'), $e.Label, $e.Text) -Encoding UTF8
    $written++
}
"wrote {0} line(s) -> {1}" -f $written, $Out
