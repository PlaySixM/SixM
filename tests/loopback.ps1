param([string]$Server,[string]$Client,[string]$MsixProbe)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/observed-client.ps1"
$run=Join-Path (Get-Location) ('evidence-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Launch($exe,$arguments,$name) {
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle
    $processes.Add($p)
    return $p
}
function Rows($name) { @(Get-Content "$run/$name.jsonl" | Where-Object {$_ -match '^\{.*\}$'} | ConvertFrom-Json) }
function Check($value,$why){if(!$value){throw "$why (evidence $run)"}}
function Finish($p,$name){Check ($p.WaitForExit(60000)) "$name timeout";$p.Refresh();Check ($p.ExitCode -eq 0) "$name failed $(Get-Content "$run/$name.err")"}
function AwaitEvent($name,$event,$count=1){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{
        $rows=@(Rows $name | Where-Object event -eq $event)
        if($rows.Count -ge $count){return $rows[-1]}
        Start-Sleep -Milliseconds 25
    }while($clock.ElapsedMilliseconds -lt 6500)
    throw "$name missing $event"
}
function BadFrame([byte[]]$data,$reason){
    $tcp=[Net.Sockets.TcpClient]::new('127.0.0.1',$port)
    try{
        $s=$tcp.GetStream();$s.ReadTimeout=3000
        $s.Write($data,0,$data.Length)
        $r=[IO.BinaryReader]::new($s)
        Check (($r.ReadUInt32() -eq 9) -and ($r.ReadByte() -eq 13) -and ($r.ReadUInt64() -eq $reason)) "wrong rejection $reason"
    }finally{$tcp.Dispose()}
}
function ReadFrame($reader) {
    $size=$reader.ReadUInt32()
    Check ($size -gt 0 -and $size -le 65536) 'invalid server frame size'
    $data=$reader.ReadBytes($size)
    Check ($data.Length -eq $size) 'truncated server frame'
    return ,$data
}
function SendRecord($writer,[byte]$kind,[uint64[]]$fields) {
    $writer.Write([uint32](1+8*$fields.Length))
    $writer.Write($kind)
    foreach($field in $fields){$writer.Write($field)}
    $writer.Flush()
}
function SilentActivePeer {
    $tcp=[Net.Sockets.TcpClient]::new('127.0.0.1',$port)
    try{
        $stream=$tcp.GetStream()
        $stream.ReadTimeout=6500
        $reader=[IO.BinaryReader]::new($stream)
        $writer=[IO.BinaryWriter]::new($stream)
        SendRecord $writer 1 @(1,0,0,1,0)
        $welcome=ReadFrame $reader
        Check ($welcome[0] -eq 2 -and [BitConverter]::ToUInt64($welcome,9) -eq 0) 'older minor negotiation'
        $session=[BitConverter]::ToUInt64($welcome,25)
        SendRecord $writer 3 @($session)
        $end=ReadFrame $reader
        Check ($end[0] -eq 5) 'expected empty baseline'
        SendRecord $writer 6 @($session,([BitConverter]::ToUInt64($end,9)))
        $enter=ReadFrame $reader
        $ready=ReadFrame $reader
        Check ($enter[0] -eq 4 -and $ready[0] -eq 7) 'silent peer did not join'
        $clock=[Diagnostics.Stopwatch]::StartNew()
        do{$record=ReadFrame $reader}while($record[0] -eq 9 -and $clock.ElapsedMilliseconds -lt 6500)
        Check ($record[0] -eq 13 -and [BitConverter]::ToUInt64($record,1) -eq 6) 'missing active timeout'
    }finally{$tcp.Dispose()}
}
try{
    $serverArgs=@('--port','0','--hz','30','--diagnostics-ms','350','--join-wait-ms','5000','--hello-wait-ms','5000','--max-hello-waiting','4')
    $clientArgs=@()
    if($MsixProbe){
        $tokenFile=Join-Path $run 'ticket'
        [IO.File]::WriteAllText($tokenFile,[guid]::NewGuid().ToString('N'))
        $clientArgs=@('--transport','msix','--token-file',('"' + $tokenFile + '"'))
        $serverArgs+=$clientArgs+@('--dev-cert','1')
    }
    $s=Launch $Server $serverArgs 'server'
    $listen=AwaitEvent server listen
    $port=$listen.port
    $clientArgs+=@('--port',$port)
    if($MsixProbe){$clientArgs+=@('--pin',$listen.pin)}
    $a=Start-ObservedClient $Client ($clientArgs+@('--reload-ms','650')) "$run/a"
    $b=Start-ObservedClient $Client $clientArgs "$run/b"
    $aa=AwaitEvent a active;$bb=AwaitEvent b active
    $deadline=[datetime]::UtcNow.AddSeconds(12)
    do{
        $aRows=@(Rows a)
        $bRows=@(Rows b)
        $aRemote=@($aRows | Where-Object {$_.event -eq 'remote' -and $_.entity -eq $bb.entity})
        $bRemote=@($bRows | Where-Object {$_.event -eq 'remote' -and $_.entity -eq $aa.entity})
        $restoredCount=0
        $worldReady=$false
        foreach($row in $aRows){
            if($row.event -eq 'world_ready'){$worldReady=$true}
            if($worldReady -and $row.event -eq 'remote' -and $row.entity -eq $bb.entity){$restoredCount++}
        }
        if($restoredCount -gt 1 -and @($aRemote.x | Select-Object -Unique).Count -gt 3 -and @($bRemote.x | Select-Object -Unique).Count -gt 3 -and $aRemote.heading -contains 90 -and $bRemote.heading -contains 90){break}
        if($a.p.HasExited -or $b.p.HasExited){break}
        Start-Sleep -Milliseconds 100
    }while([datetime]::UtcNow -lt $deadline)
    if(!$a.p.HasExited){$a.p.StandardInput.WriteLine('quit')}
    if(!$b.p.HasExited){$b.p.StandardInput.WriteLine('quit')}
    Finish $a.p a;Finish $b.p b
    Close-ObservedClient $a;$a=$null
    Close-ObservedClient $b;$b=$null
    Check ($aa.entity -ne $bb.entity -and $aa.player -ne $bb.player) 'identity collision'
    foreach($pair in @(@('a',$bb.entity),@('b',$aa.entity))){
        $name=$pair[0]
        $r=@(Rows $name | Where-Object {$_.event -eq 'remote' -and $_.entity -eq $pair[1]})
        Check (@($r.x | Select-Object -Unique).Count -gt 3) "$name missing remote motion"
        Check (@($r | Where-Object heading -eq 90).Count -gt 0) 'missing remote heading'
    }
    Check ($aa.join_ms -lt 5000 -and $bb.join_ms -lt 5000) 'join deadline'
    $lost=AwaitEvent a world_lost
    $ready=AwaitEvent a world_ready
    Check ($lost.bindings -eq 0 -and $ready.world -eq 2) 'reload lifecycle'
    $after=$false
    $restored=@(foreach($row in (Rows a)){if($row.event -eq 'world_ready'){$after=$true};if($after -and $row.event -eq 'remote' -and $row.entity -eq $bb.entity){$row}})
    Check ($restored.Count -gt 1) 'remote missing after reload'
    $null=AwaitEvent server cleanup 2
    $before=@(Rows server | Where-Object event -eq join).Count
    if($MsixProbe){
        $probe=Launch $MsixProbe @($port,$listen.pin,('"'+$tokenFile+'"')) 'records'
        Finish $probe records
        # Only the probe that completes admission obtains a grant.
        $last=AwaitEvent server cleanup 3
        Check ($last.entities -eq 0 -and @(Rows server | Where-Object event -eq join).Count -eq $before+1) 'probe admission leak'
        $wrong=Join-Path $run 'wrong-ticket'
        [IO.File]::WriteAllText($wrong,'invalid')
        foreach($case in @('pin','ca','admission')){
            $opts=@('--port',$port,'--transport','msix','--duration-ms','0')
            if($case -eq 'admission'){$opts+=@('--pin',$listen.pin,'--token-file',('"'+$wrong+'"'))}
            else{$opts+=@('--token-file',('"'+$tokenFile+'"'));if($case -eq 'pin'){$opts+=@('--pin',('00'*32))}}
            $failed=Launch $Client $opts $case
            Check ($failed.WaitForExit(8000)) "$case did not return";$failed.Refresh()
            Check ($failed.ExitCode -ne 0 -and @(Rows $case | Where-Object event -eq active).Count -eq 0) "$case unexpectedly active"
            $expected=if($case -eq 'admission'){'rejected-by-server \(401\)'}else{'authentication-failed'}
            Check ((Get-Content "$run/$case.err" -Raw) -match $expected) "$case returned the wrong handshake error"
        }
    }else{
        # Fixed 1.0 Hello layout: kind, major, minimum minor, maximum minor, capabilities, inventory.
        $hello=[byte[]]::new(45);$hello[0]=41;$hello[4]=1;$hello[5]=2;$hello[29]=1
        BadFrame $hello 1
        $hello[5]=1;$hello[29]=0;BadFrame $hello 2
        $hello[29]=1;$hello[37]=1;BadFrame $hello 3
        BadFrame ([byte[]](1,0,1,0)) 5
        BadFrame ([byte[]](1,0,0,0,255)) 5
        $null=AwaitEvent server reject 5
        Check (@(Rows server | Where-Object event -eq cleanup).Count -eq 2) 'invalid hello caused player cleanup'
        Check (@(Rows server | Where-Object event -eq join).Count -eq $before) 'rejected peer acquired entity'
    }
    $cleanups=@(Rows server | Where-Object event -eq cleanup).Count
    $p=Launch $Client ($clientArgs+@('--duration-ms',0,'--repeat',100)) 'reconnect'
    Finish $p reconnect
    $active=@(Rows reconnect | Where-Object event -eq active)
    Check ($active.Count -eq 100 -and @($active.session | Select-Object -Unique).Count -eq 100) 'session reuse'
    Check (@(Rows reconnect | Where-Object {$_.event -eq 'stopped' -and $_.bindings -eq 0}).Count -eq 100) 'leaked bindings'
    $last=AwaitEvent server cleanup ($cleanups+100)
    Check ($last.entities -eq 0 -and $last.grants -eq 0) 'reconnect leak'
    $clean=@(Rows server | Where-Object {$_.event -eq 'cleanup' -and $_.session -in $active.session -and $_.graceful -eq $true})
    Check ($clean.Count -eq 100) 'server did not receive Bye from every reconnect'
    $p=Launch $Client ($clientArgs+@('--duration-ms',60000)) 'abrupt'
    $null=AwaitEvent abrupt active
    $p.Kill();$p.WaitForExit()
    $last=AwaitEvent server cleanup ($cleanups+101)
    Check ($last.entities -eq 0 -and $last.grants -eq 0 -and $last.graceful -eq $false) 'abrupt disconnect leak or false Bye'
    if(!$MsixProbe){
        $idle=[Net.Sockets.TcpClient]::new('127.0.0.1',$port)
        try{
            $stream=$idle.GetStream()
            $stream.ReadTimeout=6500
            $record=ReadFrame ([IO.BinaryReader]::new($stream))
            Check ($record[0] -eq 13 -and [BitConverter]::ToUInt64($record,1) -eq 6) 'missing idle handshake timeout'
        }finally{$idle.Dispose()}
        Check (@(Rows server | Where-Object event -eq cleanup).Count -eq $cleanups+101) 'idle handshake caused player cleanup'
        SilentActivePeer
        $last=AwaitEvent server cleanup ($cleanups+102)
        Check ($last.entities -eq 0 -and $last.grants -eq 0) 'idle active peer leaked a marker'
        # 0.2.43: with 5 min for a hello (d5faec7), silent sockets cannot fill the table: beyond --max-hello-waiting one
        # goes at once. 0.2.43 r3 review: the newest of the address holding the most, not the oldest (a real joiner).
        $flood=@(1..7 | ForEach-Object {[Net.Sockets.TcpClient]::new('127.0.0.1',$port)})
        try{
            $evicted=AwaitEvent server hello_evicted 3
            Check ($evicted.limit -eq 4 -and $evicted.address -eq '127.0.0.1') 'silent sockets beyond the limit were not closed'
            foreach($i in 4..6){
                $st=$flood[$i].GetStream();$st.ReadTimeout=3000
                $r=[IO.BinaryReader]::new($st)
                Check (($r.ReadUInt32() -eq 9) -and ($r.ReadByte() -eq 13) -and ($r.ReadUInt64() -eq 6)) "silent socket $i (one of the newest) was not closed"
            }
            foreach($i in 0..3){
                Check (!$flood[$i].Client.Poll(200000,[Net.Sockets.SelectMode]::SelectRead)) "silent socket $i (one of the oldest) was closed"
            }
        }finally{foreach($f in $flood){$f.Dispose()}}
        # 0.2.43 r3 review: at most --max-prelogin-per-ip connections before login from one address; one more is closed at
        # once (loopback only with --prelogin-limit-loopback: a local proxy would put every player on one address).
        $lim=Launch $Server @('--port','0','--hz','30','--max-prelogin-per-ip','3','--prelogin-limit-loopback','1','--run-ms','12000') 'limits'
        $limPort=(AwaitEvent limits listen).port
        $same=@(1..5 | ForEach-Object {[Net.Sockets.TcpClient]::new('127.0.0.1',$limPort)})
        try{
            $limited=AwaitEvent limits prelogin_address_limit 2
            Check ($limited.limit -eq 3 -and $limited.address -eq '127.0.0.1') 'connections over the per-address limit were not closed'
            Start-Sleep -Milliseconds 300
            Check (@(Rows limits | Where-Object event -eq prelogin_address_limit).Count -eq 2) 'more than the connections over the limit were closed'
            foreach($i in 0..2){
                Check (!$same[$i].Client.Poll(200000,[Net.Sockets.SelectMode]::SelectRead)) "connection $i within the per-address limit was closed"
            }
        }finally{foreach($f in $same){$f.Dispose()}}
    }
    $health=@(Rows server | Where-Object event -eq server_stats)
    Check (@($health | Where-Object { $_.clients_playing -eq 2 -and $_.entities_active -eq 2 }).Count -gt 0) 'missing two-player diagnostics'
    if($MsixProbe){Check ($health[-1].admission_rejections_total -eq 1) 'wrong ticket rejection count'}
    $short=Launch $Server ($serverArgs+@('--run-ms',3000)) 'timed'
    $temporary=AwaitEvent timed listen
    $opts=@('--port',$temporary.port,'--duration-ms',60000)
    if($MsixProbe){$opts+=@('--transport','msix','--pin',$temporary.pin,'--token-file',('"'+$tokenFile+'"'))}
    $observer=Launch $Client $opts 'observer'
    $null=AwaitEvent observer active
    Finish $short timed
    Check ((AwaitEvent timed shutdown).entities -eq 0) 'server shutdown leaked entities'
    $final = @(Rows timed | Where-Object { $_.event -eq 'server_stats' -and $_.final })
    Check ($final.Count -eq 1 -and $final[0].connections_total -eq 1 -and $final[0].disconnections_total -eq 1 -and $final[0].entities_active -eq 0 -and $final[0].connections_active -eq 0 -and $final[0].messages_sent -gt 0 -and $final[0].messages_received -gt 0) 'shutdown statistics mismatch'
    Check ($observer.WaitForExit(8000)) 'client missed server shutdown'
    $observer.Refresh()
    # 0.2.41.1: a server that stops tells its players why (Reason::closing); without it the connection just closes.
    Check ($observer.ExitCode -ne 0 -and (Get-Content "$run/observer.err" -Raw) -match 'connection closed|The server is restarting') 'observer missed disconnect'
    Write-Output "join_ms=$($aa.join_ms),$($bb.join_ms) entities=$($aa.entity),$($bb.entity) reconnects=100 grants=$($last.grants) markers=$($last.entities) evidence=$run"
}finally{
    Close-ObservedClient $a
    Close-ObservedClient $b
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
    if($tokenFile -and (Test-Path -LiteralPath $tokenFile)){Remove-Item -LiteralPath $tokenFile}
}
