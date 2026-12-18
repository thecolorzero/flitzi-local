# Encoder-Test: Maschine starten, Farbbalken, Encoder-Ausgang anlegen, ffmpeg liest 3 s aus der Pipe → Datei muss Bild enthalten
$ErrorActionPreference = 'Stop'
$ff = Join-Path $env:RUNNER_TEMP 'ff'
if (-not (Test-Path "$ff\bin\ffmpeg.exe")) {
  Invoke-WebRequest -Uri 'https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-lgpl.zip' -OutFile "$env:RUNNER_TEMP\ff.zip"
  Expand-Archive "$env:RUNNER_TEMP\ff.zip" -DestinationPath "$env:RUNNER_TEMP\ffx" -Force
  $d = Get-ChildItem "$env:RUNNER_TEMP\ffx" -Directory | Select-Object -First 1; Move-Item $d.FullName $ff
}
$p = Start-Process -FilePath (Resolve-Path 'flitzi-engine.exe') -ArgumentList '--pipe','fztest','--warp','--log',"$env:RUNNER_TEMP\eng.log" -PassThru -NoNewWindow
Start-Sleep -Seconds 2
$c = New-Object System.IO.Pipes.NamedPipeClientStream('.', 'fztest', [System.IO.Pipes.PipeDirection]::InOut)
$c.Connect(10000); $w = New-Object System.IO.StreamWriter($c); $w.AutoFlush = $true; $r = New-Object System.IO.StreamReader($c)
function Send($j) { $w.WriteLine($j); $line = $r.ReadLine(); Write-Host "> $j  < $line"; return $line }
Send '{"id":1,"c":"format","w":640,"h":360,"fps":25,"den":1}' | Out-Null
Send '{"id":2,"c":"cut","src":1000}' | Out-Null
$e = Send '{"id":3,"c":"enc","src":0}' | ConvertFrom-Json
Send ('{"id":6,"c":"delay","out":' + $e.win + ',"ms":200}') | Out-Null
Send '{"id":7,"c":"dlymode","mode":2}' | Out-Null
$out = "$env:RUNNER_TEMP\enc-test.mkv"
& "$ff\bin\ffmpeg.exe" -hide_banner -loglevel warning -y -f rawvideo -pix_fmt uyvy422 -video_size 640x360 -framerate 25 -i $e.pipe -t 3 -c:v mpeg4 -q:v 5 $out
Start-Sleep -Milliseconds 300
$o = Send '{"id":4,"c":"outs"}'
$dm = Send '{"id":8,"c":"dlymode"}' | ConvertFrom-Json
if ($dm.ramMB -lt 1) { throw "Delay-Puffer im Arbeitsspeicher wurde nicht angelegt" }
$ol = ($o | ConvertFrom-Json).list[0]; if ($ol.sent -lt 50) { throw "Encoder mit Delay: zu wenige Bilder ($($ol.sent))" }
# Ton der Maschine: Farbbalken auf Program → 1-kHz-Testton muss aus der Ton-Pipe kommen (Pegel um -20 dBFS)
$au = Send '{"id":9,"c":"audio","tone":true}' | ConvertFrom-Json
$ap = New-Object System.IO.Pipes.NamedPipeClientStream('.', 'fztest-aud', [System.IO.Pipes.PipeDirection]::In); $ap.Connect(5000)
$buf = New-Object byte[] 384000; $got = 0; $sw = [Diagnostics.Stopwatch]::StartNew()
while ($got -lt $buf.Length -and $sw.ElapsedMilliseconds -lt 5000) { $n = $ap.Read($buf, $got, $buf.Length - $got); if ($n -le 0) { break }; $got += $n }
$ap.Dispose(); $pk = 0.0; for ($k = 0; $k -lt $got - 3; $k += 4) { $v = [Math]::Abs([BitConverter]::ToSingle($buf, $k)); if ($v -gt $pk) { $pk = $v } }
Write-Host "Ton-Pipe: $got Byte, Spitze $pk"
if ($got -lt 96000) { throw "Ton-Pipe liefert zu wenig ($got Byte in 5 s)" }
if ($pk -lt 0.05 -or $pk -gt 0.2) { throw "Testton falsch: Spitze $pk (erwartet ~0.1)" }
$am = Send '{"id":10,"c":"audio"}' | ConvertFrom-Json; if ($am.L -lt -30) { throw "Summen-Pegel fehlt ($($am.L) dB)" }
# Notbetrieb: Takt-Schleife 1,5 s anhalten → Wächter muss es merken, danach läuft der Takt weiter
Send '{"id":11,"c":"hang","ms":1500}' | Out-Null; Start-Sleep -Milliseconds 900
$h1 = Send '{"id":12,"c":"stats"}' | ConvertFrom-Json; if (-not $h1.notbetrieb) { throw "Notbetrieb hat den Hänger nicht erkannt (beat $($h1.beatMs) ms)" }
Start-Sleep -Milliseconds 1500; $h2 = Send '{"id":13,"c":"stats"}' | ConvertFrom-Json
if ($h2.notbetrieb -or $h2.notCount -lt 1) { throw "Notbetrieb endet nicht sauber" }
# Bild-im-Bild: Program schwarz, Balken in der rechten Hälfte → links schwarz, rechts Balken
Send '{"id":14,"c":"cut","src":-1}' | Out-Null; Send '{"id":15,"c":"pip","slot":0,"src":1000,"x":0.5,"y":0,"w":0.5,"h":1,"cut":1}' | Out-Null; Start-Sleep -Milliseconds 400
$pp = Send '{"id":16,"c":"probe","pts":[0.25,0.5,0.52,0.3]}' | ConvertFrom-Json; Write-Host "PiP: $($pp.px | ConvertTo-Json -Compress)"
if ($pp.px[0][0] -gt 10 -or $pp.px[1][0] -lt 150) { throw "Bild-im-Bild falsch: $($pp.px | ConvertTo-Json -Compress)" }
Send '{"id":5,"c":"quit"}' | Out-Null
Start-Sleep -Seconds 1; if (-not $p.HasExited) { $p.Kill() }
$size = (Get-Item $out).Length; Write-Host "Datei: $size Byte"
& "$ff\bin\ffprobe.exe" -hide_banner -v error -count_frames -select_streams v:0 -show_entries stream=nb_read_frames,width,height -of csv=p=0 $out
if ($size -lt 20000) { Get-Content "$env:RUNNER_TEMP\eng.log" -Tail 30; throw "Encoder-Test: Datei zu klein" }
Write-Host 'Encoder-Test OK'
