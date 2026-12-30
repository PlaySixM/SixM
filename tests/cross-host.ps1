param([string]$Server,[string]$Client)
# A014: one dedicated server, clients that name different compatibility hosts (tag 8).
# Real server and client processes with the mock adapter: no game, no host runtime.
# This checks admission, mixed-host replication (avatars and a C013 vehicle), operator
# requirements with specific reject details, an empty server that keeps running, late
# joining and a restart that keeps its TLS identity. It is a simulation: it says nothing
# about what Larp, Whiplash or VODKA can show in game. Prints CROSS-HOST PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-cross-host-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
$source=Split-Path $PSScriptRoot
Copy-Item -Recurse (Join-Path $source 'server/examples/vehicles.freeroam') "$data/resources/"
Set-Content "$data/resources/vehicles.freeroam/config.toml" "spawn_distance_m = 4.0`nboard_distance_m = 400.0`nidle_despawn_s = 600`nallowed_models = []`n"
Set-Content "$data/vehicle-catalogue.json" @'
{"models": {"sedan.basic": {"label": "Test car", "category": "car", "seats": 4, "asset": "ganado", "key": "0x65A46D35B8A9CFAD",
                  "support": "experimental", "max_speed_mps": 40}}}
'@
$toml=(Get-Content "$data/gameplay.toml" -Raw).Replace('# catalogue_file = "vehicle-catalogue.json"','catalogue_file = "vehicle-catalogue.json"')
Set-Content "$data/gameplay.toml" ($toml + "`n[menu]`nmode = `"everyone`"`n")
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Quote($s){'"'+$s+'"'}
function Launch($exe,$arguments,$name){
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle;$processes.Add($p);return $p
}
function Rows($name){
    $path="$run/$name.jsonl"
    if (!(Test-Path $path)) { return @() }
    $fs=[IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try { $text=[string](New-Object IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() }
    if(!$text){return @()}
    $end=$text.LastIndexOf([char]10)
    if($end -lt 0){return @()}
    @($text.Substring(0,$end).Split("`n") | ForEach-Object {$_.TrimEnd("`r")} | Where-Object {$_.StartsWith('{')} | ForEach-Object {
        $line=$_
        try{$line | ConvertFrom-Json -ErrorAction Stop}catch{throw "malformed JSON line in the $name log ($run): $line"}
    })
}
function Check($value,$why){if(!$value){throw "FAILED: $why (evidence $run)"};Write-Output "  [ ok ] $why"}
function AwaitEvent($name,$event,$count=1,$ms=15000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count -ge $count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function AwaitResult($name,$pattern,$ms=20000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$hit=@(Rows $name | Where-Object {$_.event -eq 'result' -and $_.text -match $pattern});if($hit.Count){return $hit[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name has no result matching '$pattern' (evidence $run)"
}
function Finish($p,$name,$code=0){Check ($p.WaitForExit(40000)) "$name finished";$p.Refresh();Check ($p.ExitCode -eq $code) "$name exit code $code $(Get-Content "$run/$name.err" -ErrorAction SilentlyContinue)"}
function Status($port,$name){$q=Launch $Client @('--port',$port,'--query','1','--timeout-ms','3000') $name;Finish $q $name;return (AwaitEvent $name status)}
try{
    Write-Output 'phase 1: a dedicated server with no players and operator requirements'
    $serverArgs=@('--port','0','--data',(Quote $data),'--world-id','9','--spawn-x','100','--spawn-y','200',
        '--allow-hosts','larp,whiplash,vodka','--require-caps','gameplay,spatial,vehicles')
    $s=Launch $Server ($serverArgs+@('--run-ms','45000')) 'server'
    $null=AwaitEvent server gameplay_ready
    $port=(AwaitEvent server listen).port
    Start-Sleep -Milliseconds 1500
    $empty=Status $port 'status-empty'
    Check ($empty.players -eq 0) 'the server runs and answers with zero players'
    Check (($empty.requires -join ',') -eq 'gameplay,spatial,vehicles') 'status lists the required capabilities for a launcher preflight'
    Check (($empty.hosts -join ',') -eq 'larp,whiplash,vodka') 'status lists the admitted compatibility hosts'
    $pin=$empty.tls_pin

    Write-Output 'phase 2: a Larp client and a Whiplash client join the same world'
    $common=@('--port',$port,'--shared-world','1','--vehicles','1')
    $a=Launch $Client ($common+@('--host-profile','larp/1.3.0','--login','synthetic:alice','--duration-ms','12000',
        '--commands',(Quote 'pause 3000;vehicle'))) 'alice'
    $b=Launch $Client ($common+@('--host-profile','whiplash/2.0-nvidia','--login','synthetic:bob','--vehicle-drive','10','--duration-ms','12000',
        '--commands',(Quote 'spawncar sedan.basic'))) 'bob'
    $aliceActive=AwaitEvent alice active
    $bobActive=AwaitEvent bob active
    $admits=@(Rows server | Where-Object event -eq admit)
    Check (@($admits | Where-Object {$_.host -eq 'larp/1.3.0'}).Count -eq 1 -and @($admits | Where-Object {$_.host -eq 'whiplash/2.0-nvidia'}).Count -eq 1) 'the server admits both hosts and logs each one'
    Check (@($admits | Where-Object {$_.caps -notmatch 'vehicles'}).Count -eq 0) 'every admitted client was granted the required capabilities'
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$seenByA=@(Rows alice | Where-Object {$_.event -eq 'remote' -and $_.entity -eq $bobActive.entity});$seenByB=@(Rows bob | Where-Object {$_.event -eq 'remote' -and $_.entity -eq $aliceActive.entity});Start-Sleep -Milliseconds 100}while(($seenByA.Count -lt 10 -or $seenByB.Count -lt 10) -and $clock.ElapsedMilliseconds -lt 10000)
    Check ($seenByA.Count -ge 10 -and $seenByB.Count -ge 10) 'each sees the other host''s avatar (same entity identities)'
    Check ((([math]::Abs($seenByA[0].x-$seenByA[-1].x)+[math]::Abs($seenByA[0].y-$seenByA[-1].y)) -gt 1)) 'the Whiplash avatar moves on the Larp client'
    $spawned=AwaitResult bob '^spawned sedan\.basic'
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$car=@(Rows alice | Where-Object {$_.event -eq 'vehicle' -and !$_.controlled});Start-Sleep -Milliseconds 100}while($car.Count -lt 5 -and $clock.ElapsedMilliseconds -lt 10000)
    Check ($car.Count -ge 5 -and [uint64]$car[0].model_key -eq [Convert]::ToUInt64('65A46D35B8A9CFAD',16)) 'the Larp client sees the vehicle the Whiplash client spawned and drives (one C013 protocol)'

    Write-Output 'phase 3: clients that do not meet the operator''s requirements get specific errors'
    $c=Launch $Client ($common+@('--host-profile','foxhound/1.0','--login','synthetic:carol','--duration-ms','3000')) 'carol'
    Finish $c carol 1
    $r=AwaitEvent carol rejected
    Check ($r.detail -eq 'host=foxhound;allowed=larp,whiplash,vodka' -and $r.text -match "'foxhound'") 'an unlisted host is refused by name'
    $d=Launch $Client @('--port',$port,'--shared-world','1','--host-profile','vodka/0.1','--login','synthetic:dave','--duration-ms','3000') 'dave'
    Finish $d dave 1
    $r=AwaitEvent dave rejected
    Check ($r.detail -eq 'missing=vehicles' -and $r.text -match 'vehicles') 'an admitted host without the required vehicles capability is told what is missing'
    Check ((Get-Content "$run/dave.err" -Raw) -match 'requires capabilities') 'the CLI error explains the requirement'
    $e=Launch $Client @('--port',$port,'--host-profile','larp','--duration-ms','3000') 'erin'
    Finish $e erin 1
    Check ((AwaitEvent erin rejected).detail -match '^missing=') 'a client without gameplay is refused, not admitted to a partial world'

    Write-Output 'phase 4: everyone leaves; the server keeps running; a player joins later'
    Finish $a alice
    Finish $b bob
    Start-Sleep -Milliseconds 1000
    $after=Status $port 'status-after'
    Check ($after.players -eq 0) 'no players after everyone left'
    $f=Launch $Client ($common+@('--host-profile','vodka/0.1','--login','synthetic:frank','--duration-ms','3000')) 'frank'
    $null=AwaitEvent frank active
    Finish $f frank
    Check (@(Rows server | Where-Object {$_.event -eq 'admit' -and $_.host -eq 'vodka/0.1'}).Count -eq 1) 'a late VODKA-profile client joins the same server'
    Finish $s server
    Check (@(Rows server | Where-Object event -eq 'reject').Count -eq 3) 'the server rejected exactly the three non-conforming clients and kept running'

    Write-Output 'phase 5: the server restarts from its data directory'
    $s2=Launch $Server ($serverArgs+@('--run-ms','15000')) 'server2'
    $null=AwaitEvent server2 gameplay_ready
    $port2=(AwaitEvent server2 listen).port
    Start-Sleep -Milliseconds 1000
    $restart=Status $port2 'status-restart'
    Check ($restart.players -eq 0 -and $restart.tls_pin -eq $pin -and $pin) 'the restarted server keeps its TLS identity'
    $g=Launch $Client @('--port',$port2,'--shared-world','1','--vehicles','1','--host-profile','larp','--login','synthetic:alice','--duration-ms','3000') 'alice2'
    $null=AwaitEvent alice2 active
    Finish $g alice2
    Finish $s2 server2
    Write-Output "CROSS-HOST PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
