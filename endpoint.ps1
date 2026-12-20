# XUnity.AutoTranslator's CustomTranslate endpoint, as a transcript tap.
#
#   powershell -File endpoint.ps1 [-Port 7070] [-Out "$env:USERPROFILE\Documents\llt-unity-transcript.txt"]
#
# XUnity sends GET /?from=ja&to=en&text=... for every string the game sets on a Text/TMP component and shows whatever
# body comes back. This answers with the original text (so the game looks unchanged) and appends each new line, with
# a timestamp, to the transcript file. A TcpListener rather than HttpListener: no URL ACL, no admin.

param(
    [int]$Port = 7070,
    [string]$Out = (Join-Path $env:USERPROFILE 'Documents\llt-unity-transcript.txt')
)

$ErrorActionPreference = 'Stop'
$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $Port)
$listener.Start()
"listening on http://127.0.0.1:$Port/  ->  $Out"
$seen = @{}

try {
    while ($true) {
        $client = $listener.AcceptTcpClient()
        try {
            $stream = $client.GetStream()
            $reader = [System.IO.StreamReader]::new($stream, [System.Text.Encoding]::ASCII, $false, 8192, $true)
            $requestLine = $reader.ReadLine()
            while (($line = $reader.ReadLine()) -ne $null -and $line -ne '') { }

            $text = ''
            $from = ''
            $to = ''
            if ($requestLine -match '^GET\s+(\S+)') {
                $query = ($Matches[1] -split '\?', 2)[1]
                foreach ($pair in ($query -split '&')) {
                    $kv = $pair -split '=', 2
                    if ($kv.Count -ne 2) { continue }
                    $value = [System.Uri]::UnescapeDataString($kv[1].Replace('+', ' '))
                    switch ($kv[0]) { 'text' { $text = $value } 'from' { $from = $value } 'to' { $to = $value } }
                }
            }

            # With HandleRichText=False a line arrives whole but tagged (<color>, <link>, <indent>), and the dialogue
            # history re-sets the same line in an extra wrapper. Logged and deduplicated on the plain text; the reply
            # below is still the original, so the game draws its own markup.
            $plain = (($text -replace '<[^>]*>', '') -replace '\s+', ' ').Trim()
            if ($plain -and -not $seen.ContainsKey($plain)) {
                $seen[$plain] = $true
                $stamp = Get-Date -Format 'HH:mm:ss.fff'
                $oneLine = $plain
                Add-Content -Path $Out -Value "$stamp`t$from>$to`t$oneLine" -Encoding UTF8
                "$stamp  $oneLine"
            }

            $body = [System.Text.Encoding]::UTF8.GetBytes($text)
            $head = [System.Text.Encoding]::ASCII.GetBytes(
                "HTTP/1.1 200 OK`r`nContent-Type: text/plain; charset=utf-8`r`nContent-Length: $($body.Length)`r`nConnection: close`r`n`r`n")
            $stream.Write($head, 0, $head.Length)
            $stream.Write($body, 0, $body.Length)
        }
        catch {
            "request failed: $($_.Exception.Message)"
        }
        finally {
            $client.Close()
        }
    }
}
finally {
    $listener.Stop()
}
