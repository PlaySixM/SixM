# 0.2.41.1: players are told why they cannot join or why the server closed.
#  1. A server with --min-client-version above this client refuses it with "Update required" (Reason::version, tag 8),
#     lists the minimum in its status reply, and refuses an older hello that names no release (0.2.41) the same way.
#  2. A server whose minimum this client meets admits it (its release is logged), and when the server stops every
#     connected player gets Reason::closing with the closing sentence before the connection ends.
param([string]$Server,[string]$Client)
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-notices-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Launch($exe,$arguments,$name) {
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle
    $processes.Add($p)
    return $p
}
function Rows($name) { @(Get-Content "$run/$name.jsonl" -ErrorAction SilentlyContinue | Where-Object {$_ -match '^\{.*\}$'} | ConvertFrom-Json) }
function Check($value,$why){if(!$value){throw "$why (evidence $run)"}}
function AwaitEvent($name,$event,$count=1,$ms=8000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{
        $rows=@(Rows $name | Where-Object event -eq $event)
        if($rows.Count -ge $count){return $rows[-1]}
        Start-Sleep -Milliseconds 25
    }while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function ReadFrame($reader) {
    $size=$reader.ReadUInt32()
    Check ($size -gt 0 -and $size -le 65536) 'invalid server frame size'
    $data=$reader.ReadBytes($size)
    Check ($data.Length -eq $size) 'truncated server frame'
    return ,$data
}
try{
    # 1. Update required.
    $s=Launch $Server @('--port','0','--hz','20','--diagnostics-ms','0','--min-client-version','99.0') 'strict'
    $port=(AwaitEvent strict listen).port
    $q=Launch $Client @('--port',$port,'--query','1','--timeout-ms','3000') 'query'
    Check ($q.WaitForExit(10000)) 'status query did not return'
    $status=AwaitEvent query status
    Check ($status.min_client_version -eq '99.0') 'status lists min_client_version'
    $c=Launch $Client @('--port',$port,'--duration-ms','3000') 'refused'
    Check ($c.WaitForExit(15000)) 'refused client did not return'; $c.Refresh()
    $rejected=AwaitEvent refused rejected
    Check ($c.ExitCode -ne 0 -and $rejected.reason -eq 1) 'client refused with Reason::version'
    Check ($rejected.detail -eq 'Update required: this server needs SixM 99.0 or newer. Restart SixM to update.') "update sentence: $($rejected.detail)"
    Check ((Get-Content "$run/refused.err" -Raw) -match 'Update required') 'client error names Update required'
    Check (@(Rows refused | Where-Object event -eq active).Count -eq 0) 'refused client never active'
    # An older client's hello (no tag 10) gets the same sentence.
    $tcp=[Net.Sockets.TcpClient]::new('127.0.0.1',$port)
    try{
        $stream=$tcp.GetStream();$stream.ReadTimeout=5000
        $reader=[IO.BinaryReader]::new($stream);$writer=[IO.BinaryWriter]::new($stream)
        $writer.Write([uint32](1+8*5));$writer.Write([byte]1)
        foreach($f in @(1,0,2,1,0)){$writer.Write([uint64]$f)}  # major, min minor, minor, caps, inventory
        $writer.Flush()
        $frame=ReadFrame $reader
        Check ($frame[0] -eq 13 -and [BitConverter]::ToUInt64($frame,1) -eq 1 -and $frame[9] -eq 8) 'old hello refused with a version reason and tag 8'
        $n=[BitConverter]::ToUInt16($frame,10)
        $text=[Text.Encoding]::ASCII.GetString($frame,12,$n)
        Check ($text -like 'Update required:*') "old hello sentence: $text"
    }finally{$tcp.Dispose()}
    Stop-Process -Id $s.Id -Force -ErrorAction SilentlyContinue

    # 2. Admitted, then told why the server closes.
    $s=Launch $Server @('--port','0','--hz','20','--diagnostics-ms','0','--min-client-version','0.2.41.1','--run-ms','6000') 'closing'
    $port=(AwaitEvent closing listen).port
    $c=Launch $Client @('--port',$port,'--duration-ms','60000') 'player'
    $null=AwaitEvent player active
    $admit=AwaitEvent closing admit
    $expected = [regex]::Match((Get-Content -Raw -LiteralPath "$PSScriptRoot/../shared/release.hpp"), 'clientRelease\s*=\s*"([0-9.]+)"')
    Check ($expected.Success -and $admit.release -ceq $expected.Groups[1].Value) "server logs the client release: $($admit.release)"
    Check ($s.WaitForExit(20000)) 'server did not stop'
    Check ($c.WaitForExit(15000)) 'client did not end after the server closed'; $c.Refresh()
    $told=AwaitEvent closing closing_notice
    Check ($told.players -eq 1) 'server told the connected player'
    $rejected=AwaitEvent player rejected
    Check ($rejected.reason -eq 10 -and $rejected.detail -eq 'The server is restarting. Reconnect in a minute.') "closing reason: $($rejected.reason) $($rejected.detail)"
    Write-Output "server notices passed (evidence $run)"
}finally{
    foreach($p in $processes){if(!$p.HasExited){Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue}}
}
