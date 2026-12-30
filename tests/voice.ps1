param([string]$Server,[string]$Client)
# Proximity voice end to end (docs/VOICE.md): one server, four headless clients, synthetic audio.
#   A strolls within 3 m of the spawn (walking marker) and speaks a 450 Hz tone (open microphone).
#   B walks 0 -> 20 m -> 0 m from the spawn (the mock marker) and speaks 650 Hz.
#   C strolls beside A with a silent microphone and listens to both.
#   D strolls beside A without voice (an older client): it must never see a voice record.
# The server's range is 8 m, so B is heard, and hears, only part of the time.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-voice-'+[guid]::NewGuid().ToString('N'))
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
function Finish($p,$name){Check ($p.WaitForExit(30000)) "$name timeout";$p.Refresh();Check ($p.ExitCode -eq 0) "$name failed: $(Get-Content "$run/$name.err")"}
function AwaitEvent($name,$event){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{
        $rows=@(Rows $name | Where-Object event -eq $event)
        if($rows.Count){return $rows[-1]}
        Start-Sleep -Milliseconds 25
    }while($clock.ElapsedMilliseconds -lt 6500)
    throw "$name missing $event"
}
function Tone($row,$hz){ ($row.tones | Where-Object hz -eq $hz).rms }
try{
    $s=Launch $Server @('--port','0','--hz','20','--voice','1','--voice-range','8','--run-ms','14000') 'server'
    $listen=AwaitEvent server listen
    $port=$listen.port
    $voice=@('--port',$port,'--duration-ms','6000','--voice','1','--voice-backend','mock','--voice-mode','open')
    $a=Launch $Client ($voice+@('--adapter','walking-marker','--voice-tone','450','--voice-listen','650','--voice-settings',"$run/a.cfg")) 'a'
    $b=Launch $Client ($voice+@('--voice-tone','650','--voice-listen','450','--voice-settings',"$run/b.cfg")) 'b'
    $c=Launch $Client ($voice+@('--adapter','walking-marker','--voice-listen','450','--voice-listen','650','--voice-settings',"$run/c.cfg")) 'c'
    $d=Launch $Client @('--port',$port,'--duration-ms','6000','--adapter','walking-marker') 'd'
    foreach($x in @(@($a,'a'),@($b,'b'),@($c,'c'),@($d,'d'))){Finish $x[0] $x[1]}
    Finish $s 'server'

    $ready=@{}
    foreach($n in 'a','b','c'){
        $ready[$n]=Rows $n | Where-Object event -eq 'voice_ready'
        Check ($ready[$n].negotiated -and $ready[$n].ok -and $ready[$n].mode -eq 'open') "$n did not negotiate voice"
    }
    $audio=@{};$stats=@{}
    foreach($n in 'a','b','c'){
        $audio[$n]=Rows $n | Where-Object event -eq 'voice_audio'
        $stats[$n]=Rows $n | Where-Object event -eq 'voice_stats'
        Check ($audio[$n] -and $stats[$n]) "$n reported no voice statistics"
        Check ($stats[$n].invalid -eq 0 -and $stats[$n].late -eq 0) "$n played invalid or late frames"
    }
    # Levels depend on scheduling (a starved client loop sends in bursts and the listener conceals or
    # drops what is too late), so these checks compare rather than expect exact values; the engine
    # test checks levels with a virtual clock.
    # C, beside A: A all the time, B only while B is within 8 m (and quieter).
    $c450=Tone $audio.c 450; $c650=Tone $audio.c 650
    Check ($c450 -gt 0.04) "C did not hear A ($c450)"
    Check ($c650 -gt 0.003 -and $c650 -lt $c450) "C should hear B less than A ($c650 vs $c450)"
    # B walks out of range: it hears A for part of the run, and its log shows A stopping.
    $b450=Tone $audio.b 450
    $fraction=$audio.b.loud_seconds/$audio.b.seconds
    Check ($b450 -gt 0.003 -and $fraction -gt 0.05 -and $fraction -lt 0.8) "B should hear A only within range ($b450, $fraction of the time)"
    $bHeard=@(Rows b | Where-Object event -eq 'voice_rx')
    Check (($bHeard | Where-Object talking -eq $true) -and ($bHeard | Where-Object talking -eq $false)) 'B never heard A come into and go out of range'
    Check (@($bHeard | Where-Object talking -eq $false | Where-Object distance_m -gt 7).Count -gt 0) 'A should fade out at the edge of the range'
    # A hears B partly too, and never its own tone.
    Check ((Tone $audio.a 650) -gt 0.003 -and $audio.a.loud_seconds -lt $audio.a.seconds*0.8) 'A should hear B only within range'
    # C's microphone is silent: the open microphone gate never opened.
    Check (@(Rows c | Where-Object event -eq 'voice_tx').Count -eq 0 -and $stats.c.sent -eq 0) 'C sent audio from a silent microphone'
    # D (no voice) ran normally and saw no voice at all.
    Check (@(Rows d | Where-Object {$_.event -like 'voice*'}).Count -eq 0) 'D saw voice without negotiating it'
    # The server relayed audio; bursts after a stalled client loop may hit the rate limit, not often.
    $sv=Rows server | Where-Object {$_.event -eq 'voice' -and $_.records -ne $null}
    Check ($sv.relayed -gt 100 -and $sv.dropped_rate -lt $sv.records/4 -and $sv.dropped_order -eq 0) "server voice counters $($sv | ConvertTo-Json -Compress)"
    Write-Output "voice PASS C:A=$c450 C:B=$c650 B:A=$b450 in range $([math]::Round($fraction*100))% relayed $($sv.relayed) dropped $($sv.dropped_rate)"
    Remove-Item -Recurse -Force $run
}finally{
    foreach($p in $processes){try{if(!$p.HasExited){$p.Kill()}}catch{}}
}
