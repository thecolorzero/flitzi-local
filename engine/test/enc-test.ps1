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
Send '{"id":5,"c":"quit"}' | Out-Null
Start-Sleep -Seconds 1; if (-not $p.HasExited) { $p.Kill() }
$size = (Get-Item $out).Length; Write-Host "Datei: $size Byte"
& "$ff\bin\ffprobe.exe" -hide_banner -v error -count_frames -select_streams v:0 -show_entries stream=nb_read_frames,width,height -of csv=p=0 $out
if ($size -lt 20000) { Get-Content "$env:RUNNER_TEMP\eng.log" -Tail 30; throw "Encoder-Test: Datei zu klein" }
Write-Host 'Encoder-Test OK'
