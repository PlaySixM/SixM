param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client)
# Shared world v1 (feature/shared-world-v1): NPC combat, in-place hand-over and an adopted robbery clerk with 4 headless
# clients that negotiate the v1 bits and 1 legacy client that does not.
#   pa  joins first and owns the pedestrians around the spawn;
#   pb  attacks the nearest one after 3 s: npc-engage moves it to pb (an own record with tag 254: in place), then pb's
#       own hits wear it down (10 a hit) and pb reports ragdoll, then dead with the last damager as the killer;
#   pc  attacks the nearest one after 3.5 s: held by pb's fight, its hits go through the server to pb (npc.hit);
#   pd  adopts a robbery clerk where it stands after 2.5 s (kind 9 for every capable client);
#   legacy never hears of any of it.
# Every capable client sees the NPC dead, the body goes for everyone in the same server tick (body_stay_s), the server
# credits the kill once.
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-combat-'+[guid]::NewGuid().ToString('N'))
$data=Join-Path $root data
[void][IO.Directory]::CreateDirectory($data)
foreach($item in 'gameplay.toml','server.toml','resources','runtime-capabilities.json'){
    Copy-Item (Join-Path (Split-Path $Server) "data/$item") $data -Recurse
}
$spots=@()
for($i=0;$i -lt 8;$i++){
    $a=$i*[Math]::PI/4
    $spots+=('"{0} {1} 32"' -f [Math]::Round(120+30*[Math]::Cos($a),2),[Math]::Round(-45+30*[Math]::Sin($a),2))
}
$cfg=[IO.File]::ReadAllText("$data/gameplay.toml")
$on=[Text.RegularExpressions.Regex]::Replace($cfg,'(?m)^\[population\]\r?\nenabled = false',"[population]`nenabled = true`nseed = 9`nin_place_handover = true`nrobbery_clerks = true`nspots = [$($spots -join ', ')]")
if($on -eq $cfg){throw "The test data has no [population] enabled = false"}
$on=$on.Replace("[population]`nenabled = true","[population]`nenabled = true`nmodels = [""2D0764B63AE0CB7E"", ""2A183FEB65E84A8C""]")
# NPC fights need [combat] (its reach and budget rules judge npc-hit); a headless player faces anywhere: a 180 degree cone.
$on+="`n[population.combat]`nenabled = true`nbody_stay_s = 5`n`n[combat]`nenabled = true`nfirearm_cone_deg = 180`n"
[IO.File]::WriteAllText("$data/gameplay.toml",$on)
$children=@()
function Launch($exe,$arguments,$name,$login){
    $redirect=@{}
    if($login){
        [IO.File]::WriteAllText("$root/$name.login","synthetic:$name`r`n")
        $redirect.RedirectStandardInput="$root/$name.login"
    }
    $p=Start-Process $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$root/$name.log" -RedirectStandardError "$root/$name.err" @redirect
    $null=$p.Handle
    $script:children+=@($p)
    return $p
}
function Rows($name){ Get-Content "$root/$name.log" | Where-Object { $_ -match '^\{.*\}$' } | ForEach-Object { try { $_ | ConvertFrom-Json } catch {} } }
function WaitActive($name){
    for($i=0;$i -lt 200;$i++){ if(Rows $name | Where-Object event -eq active){return}; Start-Sleep -Milliseconds 50 }
    throw "$name never joined ($root)"
}
try {
    $s=Launch $Server "--bind 127.0.0.1 --port 0 --run-ms 22000 --world-id 19 --spawn-x 120 --spawn-y -45 --spawn-z 32 --data ""$data""" server $false
    for($i=0;$i -lt 200;$i++){
        $listen=Rows server | Where-Object event -eq listen
        if($listen){break}; Start-Sleep -Milliseconds 50
    }
    if(!$listen){throw "Missing listener ($root)"}
    if(!(Rows server | Where-Object { $_.event -eq 'population' -and $_.enabled })){throw "Population not enabled ($root)"}
    $port=$listen.port
    $common="--port $port --shared-world 1 --login-stdin 1 --population 1"
    $a=Launch $Client "$common --npc-combat 1 --duration-ms 17000" pa $true
    WaitActive pa
    Start-Sleep -Milliseconds 2000   # pa alone: it owns what spawns now
    $b=Launch $Client "$common --npc-combat 1 --npc-attack-after-ms 3000 --duration-ms 15000" pb $true
    $c=Launch $Client "$common --npc-combat 1 --npc-attack-after-ms 3800 --duration-ms 15000" pc $true
    $d=Launch $Client "$common --npc-combat 1 --npc-adopt-after-ms 2500 --duration-ms 9000" pd $true
    $l=Launch $Client "--port $port --shared-world 1 --login-stdin 1 --duration-ms 12000" legacy $true
    foreach($p in $a,$b,$c,$d,$l){ if(!$p.WaitForExit(40000) -or $p.ExitCode -ne 0){ throw "A client failed ($root)" } }
    if(!$s.WaitForExit(30000)){throw "Server did not stop ($root)"}
    $srv=@(Rows server)
    $admit=@($srv | Where-Object { $_.event -eq 'admit' -and $_.caps -like '*npc-combat*' })
    if($admit.Count -lt 4){throw "The v1 bits were granted to $($admit.Count) of 4 clients ($root)"}
    # Engage: pb takes the NPC (in place, tag 254).
    $engaged=@($srv | Where-Object { $_.event -eq 'npc_engage' -and $_.accepted })
    if(!$engaged){throw "No engage was accepted ($root)"}
    $handovers=@(Rows pb | Where-Object event -eq npc_handover)
    if(!$handovers){throw "The attacker got no tag 254 hand-over ($root)"}
    # The death, with one credited killer.
    $dead=@($srv | Where-Object { $_.event -eq 'npc_body' -and $_.state -eq 4 -and $_.accepted })
    if($dead.Count -lt 1){throw "No NPC died ($root)"}
    $target=[string]$dead[0].entity
    $credits=@($srv | Where-Object { $_.event -eq 'npc_body' -and [string]$_.entity -eq $target -and $_.credit -ne 0 })
    if($credits.Count -ne 1){throw "The kill of $target was credited $($credits.Count) times ($root)"}
    # The second attacker's hits through the server.
    # 0.2.43 final review: an open-world NPC is in the attacker's instance (it was refused as "other-instance" every time).
    $wrongPlace=@($srv | Where-Object { $_.event -eq 'npc_hit_refused' -and $_.reason -eq 'other-instance' })
    if($wrongPlace.Count){throw "$($wrongPlace.Count) NPC hits refused as other-instance in the open world ($root)"}
    $hits=@($srv | Where-Object { $_.event -eq 'npc_hit' -and $_.owner -ne 0 })
    $received=@(Rows pb | Where-Object event -eq npc_hit_received)
    $forwarded=if($hits.Count -and $received.Count){"$($hits.Count) forwarded, $($received.Count) received"}else{"none (pc picked another NPC or came late)"}
    # Every capable client saw it dead (tag 18 state 4), and lost the body in the same server tick.
    foreach($n in 'pa','pc'){
        $saw=@(Rows $n | Where-Object { ($_.event -eq 'npc_state' -or $_.event -eq 'npc') -and [string]$_.entity -eq $target -and $_.state -eq 4 })
        if(!$saw){throw "$n never saw $target dead ($root)"}
    }
    $gone=@()
    foreach($n in 'pa','pb','pc'){
        $g=@(Rows $n | Where-Object { $_.event -eq 'npc_destroyed' -and [string]$_.entity -eq $target })
        if(!$g){throw "$n never lost the body of $target ($root)"}
        $gone+=[double]$g[0].ms
    }
    $spread=($gone | Measure-Object -Maximum).Maximum-($gone | Measure-Object -Minimum).Minimum
    if($spread -gt 400){throw "The body went $spread ms apart on the clients ($root)"}
    # The adopted clerk: kind 9 on the capable clients.
    $adopt=@($srv | Where-Object { $_.event -eq 'npc_adopt' -and $_.entity -ne 0 })
    if(!$adopt){throw "The clerk was not adopted ($root)"}
    $clerk=[string]$adopt[0].entity
    $sawClerk=@('pa','pb','pc' | Where-Object { $n=$_; @(Rows $n | Where-Object { $_.event -eq 'npc' -and [string]$_.entity -eq $clerk -and $_.kind -eq 9 }).Count })
    if($sawClerk.Count -lt 2){throw "Only $($sawClerk.Count) capable clients saw the clerk ($root)"}
    # Legacy: nothing at all.
    $legacyNpc=@(Rows legacy | Where-Object { $_.event -like 'npc*' -or $_.event -like 'police*' })
    if($legacyNpc.Count){throw "The legacy client was sent NPC records ($root)"}
    if(!(Rows legacy | Where-Object event -eq active)){throw "The legacy client never joined ($root)"}
    $final=$srv | Where-Object final | Select-Object -Last 1
    if(!$final -or $final.protocol_errors_total){throw "Protocol errors or unclean shutdown ($root)"}
    $stats=@($srv | Where-Object event -eq population_stats) | Select-Object -Last 1
    Write-Output "PASS: NPC $target engaged and handed over in place, died once (credited once), body gone on 3 clients within $spread ms; second attacker: $forwarded; clerk $clerk on $($sawClerk.Count) clients; legacy untouched (deaths $($stats.deaths), bodies removed $($stats.bodies_removed)). Evidence $root"
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}
