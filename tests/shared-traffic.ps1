param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client)
# Shared traffic and parked cars (0.2.43 stages 5-6): 3 headless clients with population + traffic capabilities and 1
# without. The server decides NPC cars (model, paint, driver model + outfit, cruise) on a ring of road spots and parked
# cars on a ring of kerb spots; the owner's client drives its cars (drive_wander at the cruise speed); the others get the
# same cars with the same paint and drivers and the owner's poses with velocity and attitude; parked cars are the same
# everywhere; the first owner leaves and its cars go to the others under the same ids; the legacy client hears nothing.
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-traffic-'+[guid]::NewGuid().ToString('N'))
$data=Join-Path $root data
[void][IO.Directory]::CreateDirectory($data)
foreach($item in 'gameplay.toml','server.toml','resources','runtime-capabilities.json'){
    Copy-Item (Join-Path (Split-Path $Server) "data/$item") $data -Recurse
}
$roads=@(); $kerbs=@()
for($i=0;$i -lt 24;$i++){
    $a=$i*[Math]::PI/12
    $roads+=('"{0} {1} 32 {2}"' -f [Math]::Round(120+100*[Math]::Cos($a),2),[Math]::Round(-45+100*[Math]::Sin($a),2),($i*15))
    $kerbs+=('"{0} {1} 32 {2}"' -f [Math]::Round(120+80*[Math]::Cos($a),2),[Math]::Round(-45+80*[Math]::Sin($a),2),($i*15))
}
$cfg=[IO.File]::ReadAllText("$data/gameplay.toml")
$section="[population]`nenabled = true`nclasses = [""traffic"", ""parked""]`nseed = 11`nmodels = [""2D0764B63AE0CB7E"", ""2A183FEB65E84A8C"", ""1DAA0FB76A94FC2C""]`nowner_radius_m = 150`ncars_per_area = 6`nparked_per_area = 6`n" +
         "cruise_min_mps = 2`ncruise_max_mps = 3`ncar_models = [""65A46D35B8A9CFAD"", ""1111222233334444""]`n" +
         "car_looks = [""FDB508CB:00000005"", ""FDB508CB:00000009,96853611:00000002""]`n" +
         "road_spots = [$($roads -join ', ')]`nparked_spots = [$($kerbs -join ', ')]"
$on=[Text.RegularExpressions.Regex]::Replace($cfg,'(?ms)^\[population\]\r?\nenabled = false.*?(?=^\[|\z)',"$section`n`n")
if($on -eq $cfg){throw "The test data has no [population] enabled = false"}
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
    $s=Launch $Server "--bind 127.0.0.1 --port 0 --run-ms 20000 --world-id 17 --spawn-x 120 --spawn-y -45 --spawn-z 32 --data ""$data""" server $false
    for($i=0;$i -lt 200;$i++){
        $listen=Rows server | Where-Object event -eq listen
        if($listen){break}; Start-Sleep -Milliseconds 50
    }
    if(!$listen){throw "Missing listener ($root)"}
    if(!(Rows server | Where-Object { $_.event -eq 'population' -and $_.enabled -and $_.traffic -and $_.parked })){throw "Traffic not enabled ($root)"}
    $port=$listen.port
    $common="--port $port --shared-world 1 --login-stdin 1"
    $a=Launch $Client "$common --population 1 --traffic 1 --duration-ms 7000" pa $true
    WaitActive pa
    Start-Sleep -Milliseconds 2500   # pa alone: it drives what spawns now
    $b=Launch $Client "$common --population 1 --traffic 1 --duration-ms 11000" pb $true
    $c=Launch $Client "$common --population 1 --traffic 1 --duration-ms 11000" pc $true
    $l=Launch $Client "$common --population 1 --duration-ms 9000" legacy $true
    foreach($p in $a,$b,$c,$l){ if(!$p.WaitForExit(30000) -or $p.ExitCode -ne 0){ throw "A client failed ($root)" } }
    $finalA=@(Rows pa | Where-Object event -eq car_final)
    $ownedA=@($finalA | Where-Object { $_.role -eq 'owner' -and $_.kind -eq 6 })
    if($ownedA.Count -lt 1){throw "The first client drove no car ($root)"}
    if(@($ownedA | Where-Object intent -ne 2).Count){throw "An owned NPC car without drive_wander ($root)"}
    $finalB=@(Rows pb | Where-Object event -eq car_final)
    $finalC=@(Rows pc | Where-Object event -eq car_final)
    if(@($finalB | Where-Object kind -eq 6).Count -lt 3 -or @($finalB | Where-Object kind -eq 7).Count -lt 3){throw "B sees too few cars ($root)"}
    $byB=@{}; foreach($n in $finalB){ $byB[[string]$n.entity]=$n }
    $shared=0; $parked=0; $attitude=0
    foreach($n in $finalC){
        $m=$byB[[string]$n.entity]
        if(!$m){continue}
        $shared++
        if($n.kind -eq 7){$parked++}
        foreach($f in 'kind','model','paint','driver','outfit'){
            if($m.$f -ne $n.$f){throw "Car $($n.entity): $f differs ($($m.$f) vs $($n.$f)) ($root)"}
        }
        if(!$n.paint){throw "Car $($n.entity) has no server paint ($root)"}
        if($n.kind -eq 6 -and $n.driver -eq '0000000000000000'){throw "NPC car $($n.entity) has no driver ($root)"}
        if($n.kind -eq 7 -and $n.driver -ne '0000000000000000'){throw "Parked car $($n.entity) has a driver ($root)"}
        if($m.role -eq 'owner' -and $n.role -eq 'owner'){throw "Car $($n.entity) has two owners ($root)"}
        $replica=if($m.role -eq 'replica'){$m}else{$n}
        $owner=if($m.role -eq 'owner'){$m}elseif($n.role -eq 'owner'){$n}else{$null}
        if($owner -and $n.kind -eq 6){
            if($replica.poses -lt 1){throw "Car $($n.entity): the replica got no pose ($root)"}
            if([Math]::Abs($owner.x-$replica.x) -gt 4){throw "Car $($n.entity): replica $($replica.x) far from owner $($owner.x) ($root)"}
            if([Math]::Abs($replica.pitch-1.5) -lt 0.01){$attitude++}
        }
    }
    if($shared -lt 6 -or $parked -lt 3){throw "B and C share only $shared cars ($parked parked) ($root)"}
    if($attitude -lt 1){throw "No replica got the owner's attitude ($root)"}
    # The first owner left: each of its NPC cars is driven by B or C now, same id, same car.
    foreach($n in $ownedA){
        $id=[string]$n.entity
        $now=@($finalB+$finalC | Where-Object { [string]$_.entity -eq $id -and $_.role -eq 'owner' })
        if($now.Count -ne 1){throw "Car $id of the leaving owner was not handed over ($root)"}
        if($now[0].model -ne $n.model -or $now[0].paint -ne $n.paint -or $now[0].driver -ne $n.driver -or $now[0].outfit -ne $n.outfit){throw "Car $id changed on hand-over ($root)"}
    }
    $legacyCars=@(Rows legacy | Where-Object { $_.event -like 'car*' })
    if($legacyCars.Count){throw "The client without traffic was sent cars ($root)"}
    if(!(Rows legacy | Where-Object event -eq active)){throw "The legacy client never joined ($root)"}
    if(!$s.WaitForExit(30000)){throw "Server did not stop ($root)"}
    $stats=@(Rows server | Where-Object event -eq population_stats) | Select-Object -Last 1
    if(!$stats -or $stats.samples -lt 1){throw "Server accepted no samples ($root)"}
    $final=Rows server | Where-Object final | Select-Object -Last 1
    if(!$final -or $final.protocol_errors_total){throw "Protocol errors or unclean shutdown ($root)"}
    Write-Output "PASS: $($ownedA.Count) cars handed over after the owner left, $shared cars ($parked parked) identical on B and C (model, paint, driver, outfit), legacy untouched (samples $($stats.samples), refused $($stats.refused)). Evidence $root"
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}
