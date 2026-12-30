param([string]$Server,[string]$Client)
# C013: networked vehicles through the real server and three real clients with the mock
# adapter (no game runtime). alice spawns a car from vehicles.freeroam and drives it with
# full samples (orientation, velocity); bob watches it move, rides in it, takes the driver's
# seat when alice gets out and drives it himself; carol, a client without vehicle support,
# keeps working and sees bob's avatar ride with the car. When alice leaves, the car bob drives
# stays with him (0.2.41.1: freeroam cars are not bound to their spawner; an empty one goes
# after idle_despawn_s). Checks wire records (client traces), command results, notices and server
# counters. Prints VEHICLES PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-vehicles-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
$source=Split-Path $PSScriptRoot
foreach($r in 'vehicles.freeroam','vehicles.police','vehicles.dealership'){
    Copy-Item -Recurse (Join-Path $source "server/examples/$r") "$data/resources/"
}
# Anyone may get in from far away here, so the test does not depend on where the avatars walk.
# idle_despawn_s 8: the car bob is left with after alice leaves goes once it stood empty that long (phase 7).
Set-Content "$data/resources/vehicles.freeroam/config.toml" "spawn_distance_m = 4.0`nboard_distance_m = 400.0`nidle_despawn_s = 8`nmax_freeroam_vehicles = 1`nspawn_cooldown_s = 4`nallowed_models = []`n"
# The catalogue names a real game asset (C008 read its key in game); its seats are test values.
Set-Content "$data/vehicle-catalogue.json" @'
{"models": {
  "sedan.basic": {"label": "Test car", "category": "car", "seats": 4, "asset": "ganado", "key": "0x65A46D35B8A9CFAD",
                  "support": "experimental", "max_speed_mps": 40},
  "patrol.ganado": {"label": "Patrol", "category": "car", "seats": 4, "asset": "ganado", "support": "experimental",
                    "restricted": true, "tags": ["police"]}}}
'@
$toml=Get-Content "$data/gameplay.toml" -Raw
$toml=$toml.Replace('command_burst = 10','command_burst = 40').Replace('commands_per_second = 5','commands_per_second = 20')
$toml=$toml.Replace('# catalogue_file = "vehicle-catalogue.json"','catalogue_file = "vehicle-catalogue.json"')
$patched=$toml.Replace('owner_grace_s = 60','owner_grace_s = 3')
if($patched -eq $toml){throw 'vehicles: [vehicles] owner_grace_s is missing from gameplay.toml'}
Set-Content "$data/gameplay.toml" ($patched + "`n[menu]`nmode = `"everyone`"`n")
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
function Finish($p,$name){Check ($p.WaitForExit(40000)) "$name finished";$p.Refresh();Check ($p.ExitCode -eq 0) "$name exit code 0 $(Get-Content "$run/$name.err" -ErrorAction SilentlyContinue)"}
function Events($name){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text.StartsWith('{')} | ForEach-Object {$_.text | ConvertFrom-Json})}
function Named($name,$event){@(Events $name | Where-Object {$_.name -eq $event})}
function Distance($a,$b){[math]::Sqrt(($a.x-$b.x)*($a.x-$b.x)+($a.y-$b.y)*($a.y-$b.y))}
$ganado=[Convert]::ToUInt64('65A46D35B8A9CFAD',16)
try{
    Write-Output 'phase 1: server with the vehicle examples and a catalogue tied to a game asset'
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','62000') 'server'
    $ready=AwaitEvent server gameplay_ready
    Check (@(Rows server | Where-Object event -eq resource_failed).Count -eq 0) 'no resource failed'
    $port=(AwaitEvent server listen).port

    Write-Output 'phase 2: alice spawns a car and drives it; bob watches and rides; carol has no vehicle support'
    $common=@('--port',$port,'--shared-world','1')
    $a=Launch $Client ($common+@('--login','synthetic:alice','--vehicles','1','--vehicle-drive','12','--duration-ms','12000',
        '--commands',(Quote 'spawncar patrol.ganado;spawncar sedan.basic;spawncar sedan.basic;pause 8000;getout;spawncar missing.car;spawncar sedan.basic;dv;pause 3000;vehicle'))) 'alice'
    $spawned=AwaitResult alice '^spawned sedan\.basic'
    $words=$spawned.text.Split(' ')
    $vehicleId=$words[2];$generation=$words[3]
    $wrongGeneration=1+[uint64]$generation
    $b=Launch $Client ($common+@('--login','synthetic:bob','--vehicles','1','--vehicle-drive','8','--duration-ms','24000',
        '--commands',(Quote "spawncar sedan.basic;pause 2500;getin 1 $vehicleId $wrongGeneration;getin 1 $vehicleId $generation;pause 2500;vehicle;pause 4500;getout $vehicleId $wrongGeneration;getout $vehicleId $generation;getin 0 $vehicleId $generation;pause 3000;vehicle;pause 7000;vehicle"))) 'bob'
    $c=Launch $Client ($common+@('--login','synthetic:carol','--duration-ms','16000')) 'carol'
    $aliceActive=AwaitEvent alice active
    $bobActive=AwaitEvent bob active
    $carolActive=AwaitEvent carol active

    $first=@(Rows alice | Where-Object event -eq result)[0]
    Check (!$first.ok -and $first.text -match '^restricted') 'a restricted model is refused without the police entitlement'
    Check ($vehicleId.Length -eq 36 -and $generation -match '^\d+$') 'spawncar returns the vehicle and its spawn generation'

    Check (!(AwaitResult alice '^too-fast').ok) 'an immediate repeat is rate limited'
    Check (!(AwaitResult bob '^capacity').ok) 'one owner cannot consume another freeroam slot after quota'
    $model=AwaitResult alice '^model (matches|differs)'
    Check ($model.ok -and $model.text -eq 'model matches the catalogue') 'the driver''s runtime readback of the model is checked against the catalogue key'
    $readback=@(Rows server | Where-Object {$_.event -eq 'vehicle_model_readback'})
    Check ($readback.Count -ge 1 -and $readback[0].match -and $readback[0].expected -eq '0x65A46D35B8A9CFAD') 'the server logs the readback as evidence'
    $damage=AwaitResult alice '^condition \d+'
    Check ($damage.ok -and [int]($damage.text.Split(' ')[1]) -lt 1000) 'the driver''s damage readback lowers the condition'

    $aliceCar=@(Rows alice | Where-Object {$_.event -eq 'vehicle' -and $_.controlled})
    $clock=[Diagnostics.Stopwatch]::StartNew()
    while($aliceCar.Count -lt 10 -and $clock.ElapsedMilliseconds -lt 10000){Start-Sleep -Milliseconds 100;$aliceCar=@(Rows alice | Where-Object {$_.event -eq 'vehicle' -and $_.controlled})}
    Check ($aliceCar.Count -ge 10) 'alice controls her car (the control grant reached her client)'
    $entity=$aliceCar[0].entity
    Check ([uint64]$aliceCar[0].model_key -eq $ganado) 'the vehicle entity carries the game model key'
    Check ((Distance $aliceCar[0] $aliceCar[-1]) -gt 3 -or [math]::Abs($aliceCar[0].heading-$aliceCar[-1].heading) -gt 20) 'alice''s local car moves round its circuit'

    Write-Output 'phase 3: what bob sees of alice''s car'
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$seen=@(Rows bob | Where-Object {$_.event -eq 'vehicle' -and $_.entity -eq $entity -and !$_.controlled -and $_.speed -gt 10});Start-Sleep -Milliseconds 100}while($seen.Count -lt 15 -and $clock.ElapsedMilliseconds -lt 10000)
    Check ($seen.Count -ge 15) 'bob sees the same entity, driven by someone else, at speed'
    Check ([uint64]$seen[0].model_key -eq $ganado -and $seen[0].spawn -eq $generation) 'bob''s replica names the model key and spawn generation'
    $pitch=@($seen | Where-Object {[math]::Abs($_.pitch) -gt 0.2}).Count
    Check ($pitch -gt 0 -and @($seen | Where-Object {[math]::Abs($_.roll + 3) -lt 0.5}).Count -gt 0) 'orientation (pitch and roll) is replicated'
    Check (@($seen | Where-Object {$_.speed -gt 10 -and $_.speed -lt 14}).Count -eq $seen.Count) 'velocity is replicated (12 m/s)'
    $steps=@(); for($i=1;$i -lt $seen.Count;$i++){$steps+=Distance $seen[$i-1] $seen[$i]}
    $maxStep=($steps | Measure-Object -Maximum).Maximum
    Check ($maxStep -lt 4) "bob's presentation moves smoothly (largest 100 ms step $([math]::Round($maxStep,2)) m)"
    Check ((Distance $seen[0] $seen[-1]) -gt 5 -or [math]::Abs($seen[0].heading-$seen[-1].heading) -gt 30) 'the presented car travels'
    $state=@(Named bob 'vehicle.state' | Where-Object {$_.data.vehicle_id -eq $vehicleId -and $_.data.entity})
    Check ($state.Count -gt 0 -and $state[-1].data.entity -eq [string]$entity) 'vehicle.state names the replicated entity'
    Check ($state[-1].data.temporary -eq $true) 'vehicle.state marks the spawn temporary'
    Check (@($state | Where-Object {$_.data.health.engine -lt 1000}).Count -gt 0) 'vehicle.state carries the damage health'

    Write-Output 'phase 4: bob rides along, then takes over the driver''s seat'
    $seat=AwaitResult bob '^seated 1 '
    Check ($seat.text -eq "seated 1 $vehicleId") 'bob gets into alice''s car as a passenger'
    $status=AwaitResult bob '^sedan\.basic seat 1'
    Check ($status.text -match '^sedan\.basic seat 1 engine \d+ condition \d+') 'bob sits in seat 1'
    $driver=AwaitResult bob '^seated 0 '
    Check ($driver.text -eq "seated 0 $vehicleId") 'bob takes the driver''s seat after alice gets out'
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$driving=@(Rows bob | Where-Object {$_.event -eq 'vehicle' -and $_.entity -eq $entity -and $_.controlled});Start-Sleep -Milliseconds 100}while($driving.Count -lt 5 -and $clock.ElapsedMilliseconds -lt 10000)
    Check ($driving.Count -ge 5) 'control moves to bob: his client now drives the same entity'
    $out=@(Rows alice | Where-Object {$_.event -eq 'result' -and $_.text -eq 'left vehicle'})
    Check ($out.Count -eq 1) 'alice got out'
    Check (!(AwaitResult alice '^unsupported').ok) 'invalid replacement leaves the current car registered'
    Check (!(AwaitResult alice '^occupied: your previous car').ok) 'an owner cannot replace a car occupied by a passenger'
    Check (!(AwaitResult alice '^occupied: your car still has another occupant').ok) 'deleting the car cannot evict another occupant'
    $aliceAfter=AwaitResult alice '^on foot'
    Check ($aliceAfter.ok) 'alice is on foot'
    $carolState=@(Named carol 'vehicle.state' | Where-Object {$_.data.vehicle_id -eq $vehicleId})
    $clock=[Diagnostics.Stopwatch]::StartNew()
    while(!@($carolState | Where-Object {$_.data.seats[0] -eq [string]$bobActive.session}).Count -and $clock.ElapsedMilliseconds -lt 10000){
        Start-Sleep -Milliseconds 100;$carolState=@(Named carol 'vehicle.state' | Where-Object {$_.data.vehicle_id -eq $vehicleId})}
    Check (@($carolState | Where-Object {$_.data.seats[0] -eq [string]$bobActive.session -and $_.data.seat_entities[0] -eq [string]$bobActive.entity}).Count -gt 0) 'carol sees the exact entity for the new driver'
    # 0.2.41 riding together: an onlooker's game seats a passenger's replica from seat_entities, so it must name the
    # passenger's own entity in the passenger seat while the driver drives, and clear it when the passenger gets out.
    Check (@($carolState | Where-Object {$_.data.seats[0] -eq [string]$aliceActive.session -and $_.data.seats[1] -eq [string]$bobActive.session -and
        $_.data.seat_entities[0] -eq [string]$aliceActive.entity -and $_.data.seat_entities[1] -eq [string]$bobActive.entity}).Count -gt 0) 'carol sees bob as alice''s passenger (both entities)'
    $riding=[array]::IndexOf(@($carolState | ForEach-Object {$_.data.seat_entities[1] -eq [string]$bobActive.entity}),$true)
    Check ($riding -ge 0 -and @($carolState[$riding..($carolState.Count-1)] | Where-Object {$_.data.seat_entities[1] -eq $false}).Count -gt 0) 'carol sees the passenger seat freed after bob gets out'
    Check (!(AwaitResult bob '^stale: vehicle was recreated').ok) 'an old physical exit cannot release a current-generation seat'
    Check (!(AwaitResult bob '^not-found: no vehicle with a free seat').ok) 'stale boarding cannot silently select a nearby car'

    Write-Output 'phase 5: carol has no vehicle support; avatars ride with their vehicle'
    Check (@(Rows carol | Where-Object event -eq 'vehicle').Count -eq 0) 'carol, without vehicleCapability, receives no vehicle entities'
    Check ($carolState.Count -gt 0) 'carol still receives vehicle.state notices'
    $bobRemote=@(Rows carol | Where-Object {$_.event -eq 'remote' -and $_.entity -eq $bobActive.entity})
    Check (@($bobRemote | Where-Object {[math]::Abs($_.y - 200) -gt 5}).Count -gt 0) 'carol sees bob''s avatar leave the line he walks: it rides with the car'

    Write-Output 'phase 6: alice leaves; the car bob drives stays with him'
    Finish $a alice
    Finish $b bob
    $driving=@(Rows bob | Where-Object {$_.event -eq 'result' -and $_.text -match '^sedan\.basic seat 0 '})
    Check ($driving.Count -ge 2) 'bob still drives alice''s car after she left (longer than [vehicles] owner_grace_s)'
    Check (@(Rows bob | Where-Object {$_.event -eq 'result' -and $_.text -eq 'on foot'}).Count -eq 0) 'bob is never put out'
    Finish $c carol
    Check (@(Named carol 'vehicle.removed' | Where-Object {$_.data.vehicle_id -eq $vehicleId}).Count -eq 0) 'the car never left the world for carol'
    $taken=@(Named carol 'vehicle.state' | Where-Object {$_.data.vehicle_id -eq $vehicleId})[-1]
    Check ($taken.data.seats[0] -eq [string]$bobActive.session) 'bob is its driver to the end'


    Write-Output 'phase 7: the car bob left goes after idle_despawn_s; released quota and transactional replacement of an empty car'
    $d=Launch $Client ($common+@('--login','synthetic:dana','--vehicles','1','--duration-ms','17000',
        '--commands',(Quote 'pause 9500;spawncar sedan.basic;getout;pause 4500;spawncar sedan.basic;dv;spawncar sedan.basic;getin'))) 'dana'
    Finish $d dana
    $results=@(Rows dana | Where-Object event -eq result)
    $cars=@($results | Where-Object {$_.ok -and $_.text -match '^spawned sedan\.basic '})
    Check ($cars.Count -eq 2 -and $cars[0].text.Split(' ')[2] -ne $cars[1].text.Split(' ')[2]) 'released quota allows a new owner and a successful replacement has a fresh identity'
    Check (@($results | Where-Object {$_.ok -and $_.text -eq 'deleted'}).Count -eq 1) 'the owner deletes the replacement'
    Check (@($results | Where-Object {!$_.ok -and $_.text -match '^too-fast'}).Count -eq 1) 'deleting the car does not reset the cooldown'
    $deleted = $results | Where-Object {$_.ok -and $_.text -eq 'deleted'}
    $limited = $results | Where-Object {!$_.ok -and $_.text -match '^too-fast'}
    Check ($cars[1].request -lt $deleted.request -and $deleted.request -lt $limited.request) 'the second spawn succeeds before deletion and the post-deletion spawn is refused'
    Check (@($results | Where-Object {!$_.ok -and $_.text -match '^not-found: no vehicle'}).Count -eq 1) 'no old car remains available for boarding'
    Finish $s server
    $counters=@(Rows server | Where-Object event -eq 'vehicles')[-1]
    Check ($counters.accepted -gt 40) "the server accepted the drivers' samples ($($counters.accepted))"
    $refusals=@(Rows server | Where-Object event -eq 'vehicle_sample_refused')
    Check ($counters.refused_gameplay -le 3 -and @($refusals | Where-Object {$_.reason -ne 'not-owner' -and $_.reason -ne 'stale'}).Count -eq 0) "only samples in flight when a driver got out or the car went away were refused ($($counters.refused_gameplay): not-owner, stale)"
    Check ($counters.control_changes -ge 2) 'control changed hands'
    Write-Output "VEHICLES PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
