param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client,[int]$Clients=4,[int]$Seconds=20,[int]$Hz=20)
# Headless CPU cost of the client and server processes: a local server and $Clients stand-in clients (mock adapter,
# no game) for $Seconds. Prints each process's CPU time as a percentage of one core, and the bytes each client
# received per second. Used for docs/PERFORMANCE.md; run it against two builds to compare them.
$ErrorActionPreference='Stop'
$run=Join-Path ([IO.Path]::GetTempPath()) ('sixm-cpu-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$procs=@()
function Launch($exe,$arguments,$name){
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle;$script:procs+=$p;return $p
}
try{
    $s=Launch $Server @('--port','0','--hz',$Hz,'--diagnostics-ms','1000') 'server'
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{Start-Sleep -Milliseconds 100;$listen=Get-Content "$run/server.jsonl" -ErrorAction SilentlyContinue | Where-Object {$_ -match '"event":"listen"'} | Select-Object -First 1}while(!$listen -and $clock.ElapsedMilliseconds -lt 10000)
    if(!$listen){throw "server did not listen ($run)"}
    $port=($listen | ConvertFrom-Json).port
    $cs=@(1..$Clients | ForEach-Object {Launch $Client @('--port',$port,'--duration-ms',(($Seconds+5)*1000)) "client$_"})
    Start-Sleep -Seconds 3  # joined and streaming
    $all=@($s)+$cs
    $t0=@($all | ForEach-Object {$_.Refresh();$_.TotalProcessorTime.TotalMilliseconds})
    $w=[Diagnostics.Stopwatch]::StartNew()
    Start-Sleep -Seconds $Seconds
    $t1=@($all | ForEach-Object {$_.Refresh();$_.TotalProcessorTime.TotalMilliseconds})
    $wall=$w.Elapsed.TotalMilliseconds
    $pct=for($i=0;$i -lt $all.Count;$i++){100*($t1[$i]-$t0[$i])/$wall}
    $clientPct=($pct | Select-Object -Skip 1 | Measure-Object -Average).Average
    "server cpu {0:N2}% of a core; client cpu avg {1:N2}% of a core (each of {2}, {3} s, server {4} Hz)" -f $pct[0],$clientPct,$Clients,$Seconds,$Hz
    $diag=Get-Content "$run/server.jsonl" | Where-Object {$_ -match '"event":"diagnostics"'} | Select-Object -Last 1
    if($diag){"server diagnostics: $diag"}
}finally{
    $procs | Where-Object {!$_.HasExited} | ForEach-Object {Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue}
    Remove-Item -Recurse -Force $run -ErrorAction SilentlyContinue
}
