param([string]$Server,[string]$Client)
# 0.2.41 seat capacity: a real server
# with vehicles.freeroam and real headless clients (mock adapter, no game). The catalogue's "seats" is the capacity:
#   - a 4-seat car takes a driver and 3 passengers; every client sees every occupant (session and entity) in the right
#     seat; a 5th player is refused, by getin (any seat, a named seat) and by msix.vehicles.enter itself;
#   - a seat freed by getting out is reusable;
#   - a 2-seat car: two players race for the one passenger seat, exactly one gets it; seat 2 does not exist;
#   - a 1-seat bike takes no passenger; a model outside the catalogue is not spawned;
#   - a catalogue model without "seats", or with 0 or 17, is refused when the server loads it.
# seats.probe is a minimal community resource seating a player through msix.vehicles.enter directly (the developer
# API path), so the limits are checked below the vehicles.freeroam script as well. Prints VEHICLE SEATS PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-vehicle-seats-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$source=Split-Path $PSScriptRoot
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
function AwaitEvent($name,$event,$ms=15000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function Results($name){@(Rows $name | Where-Object event -eq 'result')}
function AwaitResults($name,$count,$ms=25000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$r=Results $name;if($r.Count -ge $count){return $r};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name has $($r.Count) of $count results (evidence $run)"
}
function AwaitResult($name,$pattern,$ms=25000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$hit=@(Results $name | Where-Object {$_.text -match $pattern});if($hit.Count){return $hit[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name has no result matching '$pattern' (evidence $run)"
}
function States($name,$vehicle){
    @(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text.StartsWith('{')} | ForEach-Object {$_.text | ConvertFrom-Json} |
        Where-Object {$_.name -eq 'vehicle.state' -and $_.data.vehicle_id -eq $vehicle})
}
# Whether $name was sent a vehicle.state in which the seats hold exactly these players (sessions and entities), in order.
function SeesSeats($name,$vehicle,$players,$ms=10000){
    $want=@($players | ForEach-Object {if($_){[string]$_.session}else{$false}})
    $wantEntities=@($players | ForEach-Object {if($_){[string]$_.entity}else{$false}})
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{
        foreach($s in States $name $vehicle){
            $seats=@($s.data.seats);$entities=@($s.data.seat_entities)
            if($seats.Count -ne $want.Count -or $entities.Count -ne $want.Count){continue}
            $same=$true
            for($i=0;$i -lt $want.Count;$i++){if($seats[$i] -ne $want[$i] -or $entities[$i] -ne $wantEntities[$i]){$same=$false;break}}
            if($same){return $true}
        }
        Start-Sleep -Milliseconds 100
    }while($clock.ElapsedMilliseconds -lt $ms)
    return $false
}
function Prepare($dir,$catalogue){
    Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $dir
    if(Test-Path "$dir/state"){Remove-Item -Recurse -Force "$dir/state"}
    Copy-Item -Recurse (Join-Path $source 'server/examples/vehicles.freeroam') "$dir/resources/"
    Set-Content "$dir/resources/vehicles.freeroam/config.toml" "spawn_distance_m = 4.0`nboard_distance_m = 400.0`nidle_despawn_s = 600`nmax_freeroam_vehicles = 8`nspawn_cooldown_s = 1`nvehicle_clearance_m = 4`nallowed_models = []`n"
    New-Item -ItemType Directory "$dir/resources/seats.probe" | Out-Null
    Set-Content "$dir/resources/seats.probe/resource.toml" @'
[resource]
id = "seats.probe"
name = "Seat probe (test)"
version = "1.0.0"
description = "Seats the caller through msix.vehicles.enter, the API a community resource uses."
scripts = ["main.lua"]
permissions = ["vehicles.read", "vehicles.manage", "commands.register"]

[dependencies]
"gameplay.characters" = "^2.0"
'@
    Set-Content "$dir/resources/seats.probe/main.lua" @'
msix.commands.register("seatprobe", "seatprobe <session> <vehicle_id> <seat>", function(args)
  local id = msix.resources.call("gameplay.characters", "character_of", args[1])
  if not id then error("no-character: the session has no active character", 0) end
  local v = msix.vehicles.get({vehicle_id = args[2]})
  msix.vehicles.enter({vehicle_id = v.vehicle_id, generation = v.generation, character_id = id, seat = tonumber(args[3])})
  return "probe seated " .. args[3]
end)
'@
    Set-Content "$dir/vehicle-catalogue.json" $catalogue
    $toml=Get-Content "$dir/gameplay.toml" -Raw
    $toml=$toml.Replace('command_burst = 10','command_burst = 40').Replace('commands_per_second = 5','commands_per_second = 20')
    $toml=$toml.Replace('# catalogue_file = "vehicle-catalogue.json"','catalogue_file = "vehicle-catalogue.json"')
    $toml=$toml.Replace('"getin", "getout", "vehicle",','"getin", "getout", "vehicle", "seatprobe",')
    $toml=$toml.Replace('"vehicles.dealership" = [','"seats.probe" = ["vehicles.read", "vehicles.manage", "commands.register"]'+"`n"+'"vehicles.dealership" = [')
    if($toml -notmatch '"seatprobe"' -or $toml -notmatch '"seats.probe" = ' -or $toml -notmatch '(?m)^catalogue_file = "vehicle-catalogue.json"'){throw 'vehicle-seats: gameplay.toml changed; update the test'}
    Set-Content "$dir/gameplay.toml" ($toml + "`n[menu]`nmode = `"everyone`"`n[menu.features]`nspecial_vehicles = true`n")
}
# Real game asset (C008 read its key in game); the seat counts are the test's.
$catalogue=@'
{"models": {
  "pulsebike": {"label": "Pulsebike", "category": "motorcycle", "seats": 2, "asset": "pulsebike", "support": "experimental"},
  "four.car": {"label": "Four", "category": "car", "seats": 4, "asset": "ganado", "key": "0x65A46D35B8A9CFAD", "support": "experimental"},
  "two.car":  {"label": "Two",  "category": "car", "seats": 2, "asset": "ganado", "key": "0x65A46D35B8A9CFAD", "support": "experimental"},
  "one.bike": {"label": "One",  "category": "bike", "seats": 1, "asset": "ganado", "key": "0x65A46D35B8A9CFAD", "support": "experimental"}}}
'@
try{
    Write-Output 'phase 1: server with vehicles.freeroam, seats.probe and 4-, 2- and 1-seat models'
    $data=Join-Path $run 'data'
    Prepare $data $catalogue
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','120000') 'server'
    $null=AwaitEvent server gameplay_ready 20000
    Check (@(Rows server | Where-Object event -eq resource_failed).Count -eq 0) 'no resource failed'
    $port=(AwaitEvent server listen).port
    $common=@('--port',$port,'--shared-world','1','--vehicles','1')
    function Player($name,$commands,$ms){Launch $Client ($common+@('--login',"synthetic:$name",'--duration-ms',$ms,'--commands',(Quote $commands))) $name}
    function Driver($name,$commands,$ms){Launch $Client ($common+@('--login',"synthetic:$name",'--vehicle-drive','3','--duration-ms',$ms,'--commands',(Quote $commands))) $name}

    Write-Output 'phase 2: a 4-seat car takes a driver and three passengers'
    $null=Driver alice 'spawncar four.car;pause 26000;vehicle' 30000
    $spawn=AwaitResult alice '^spawned four\.car '
    $car=$spawn.text.Split(' ')[2];$gen=$spawn.text.Split(' ')[3]
    $alice=AwaitEvent alice active
    $null=Player bob "getin 1 $car $gen;pause 20000;vehicle" 24000
    $null=Player carol "getin 2 $car $gen;pause 7000;getout;pause 12000;vehicle" 23000
    $null=Player dave "getin 3 $car $gen;pause 18000;vehicle" 22000
    Check ((AwaitResult bob '^seated').text -eq "seated 1 $car") 'bob sits in seat 1'
    Check ((AwaitResult carol '^seated').text -eq "seated 2 $car") 'carol sits in seat 2'
    Check ((AwaitResult dave '^seated').text -eq "seated 3 $car") 'dave sits in seat 3'
    $bob=AwaitEvent bob active;$carol=AwaitEvent carol active;$dave=AwaitEvent dave active
    $full=@($alice,$bob,$carol,$dave)
    foreach($n in 'alice','bob','carol','dave'){Check (SeesSeats $n $car $full) "$n sees all four occupants (session and entity) in seats 0-3"}

    Write-Output 'phase 3: a fifth player is refused; the seat carol frees is reusable'
    $null=Player eve "getin;getin 2 $car $gen;getin 4 $car $gen;seatprobe $car 2;seatprobe $car 4;seatprobe $car 0;pause 9000;getin 2 $car $gen;pause 3000;vehicle" 20000
    $eve=AwaitEvent eve active
    $r=AwaitResults eve 6
    Check (!$r[0].ok -and $r[0].text -match '^not-found') "a full car: getin (any seat) is refused ($($r[0].text))"
    Check (!$r[1].ok -and $r[1].text -match '^not-found') "a full car: getin of a taken seat is refused ($($r[1].text))"
    Check (!$r[2].ok -and $r[2].text -match '^not-found') "a full car: seat 4 of a 4-seat car does not exist for getin ($($r[2].text))"
    Check (!$r[3].ok -and $r[3].text -match 'occupied|taken') "msix.vehicles.enter refuses a taken seat ($($r[3].text))"
    Check (!$r[4].ok -and $r[4].text -match 'seat must be 0-3') "msix.vehicles.enter refuses seat 4 of a 4-seat car ($($r[4].text))"
    Check (!$r[5].ok -and $r[5].text -match 'occupied|taken') "msix.vehicles.enter refuses the driver's seat ($($r[5].text))"
    Check (SeesSeats eve $car $full) 'eve, the refused fifth player, sees the four occupants'
    Check ((AwaitResult carol '^left vehicle').ok) 'carol gets out'
    Check (SeesSeats alice $car @($alice,$bob,$null,$dave)) 'the driver sees seat 2 empty'
    Check ((AwaitResult eve '^seated').text -eq "seated 2 $car") 'eve takes the freed seat 2'
    $swapped=@($alice,$bob,$eve,$dave)
    foreach($n in 'alice','bob','dave','eve','carol'){Check (SeesSeats $n $car $swapped) "$n sees eve in seat 2"}
    Check ((AwaitResult eve '^four\.car seat').text -match '^four\.car seat 2 ') 'eve''s own status: four.car seat 2'
    Check ((AwaitResult carol '^on foot').ok) 'carol is on foot'

    Write-Output 'phase 4: a 2-seat car: two players race for the one passenger seat'
    $null=Driver frank 'spawncar two.car;pause 16000;vehicle' 20000
    $spawn=AwaitResult frank '^spawned two\.car '
    $two=$spawn.text.Split(' ')[2];$twoGen=$spawn.text.Split(' ')[3]
    $frank=AwaitEvent frank active
    $race="getin 1 $two $twoGen;getin 2 $two $twoGen;seatprobe $two 2;pause 6000;vehicle"
    $null=Player gina $race 12000
    $null=Player hank $race 12000
    $g=AwaitResults gina 4;$h=AwaitResults hank 4
    $winners=@(@($g[0],$h[0]) | Where-Object {$_.ok -and $_.text -eq "seated 1 $two"})
    $losers=@(@($g[0],$h[0]) | Where-Object {!$_.ok -and $_.text -match '^not-found'})
    Check ($winners.Count -eq 1 -and $losers.Count -eq 1) "exactly one of two racing players gets the passenger seat ($($g[0].text) / $($h[0].text))"
    foreach($x in @($g[1],$h[1])){Check (!$x.ok -and $x.text -match '^not-found') "seat 2 of a 2-seat car does not exist for getin ($($x.text))"}
    foreach($x in @($g[2],$h[2])){Check (!$x.ok -and $x.text -match 'seat must be 0-1|already|occupied') "msix.vehicles.enter refuses seat 2 of a 2-seat car ($($x.text))"}
    Check (@(@($g[2],$h[2]) | Where-Object {$_.text -match 'seat must be 0-1'}).Count -ge 1) 'the seat range is reported as 0-1'
    $ginaActive=AwaitEvent gina active;$hankActive=AwaitEvent hank active
    $winner=if($g[0].ok){$ginaActive}else{$hankActive}
    foreach($n in 'frank','gina','hank'){Check (SeesSeats $n $two @($frank,$winner)) "$n sees the driver and the one winner"}
    $statuses=@(@($g[3],$h[3]) | ForEach-Object {$_.text} | Sort-Object)
    Check ($statuses[0] -eq 'on foot' -and $statuses[1] -match '^two\.car seat 1 ') "the winner rides, the other stays on foot ($($statuses -join ' / '))"

    Write-Output 'phase 5: a 1-seat bike takes no passenger; a model outside the catalogue is not spawned'
    $null=Driver ivan 'spawncar not.listed;spawncar one.bike;pause 8000;vehicle' 24000
    $spawn=AwaitResult ivan '^spawned one\.bike '
    $bike=$spawn.text.Split(' ')[2];$bikeGen=$spawn.text.Split(' ')[3]
    $ivan=AwaitEvent ivan active
    Check (!(Results ivan)[0].ok -and (Results ivan)[0].text -match '^unsupported') "a model not in the catalogue is refused ($((Results ivan)[0].text))"
    $null=Player jill "getin 1 $bike $bikeGen;seatprobe $bike 1;pause 2500;vehicle" 8000
    $j=AwaitResults jill 3
    Check (!$j[0].ok -and $j[0].text -match '^not-found') "a 1-seat bike: getin as passenger is refused ($($j[0].text))"
    Check (!$j[1].ok -and $j[1].text -match 'seat must be 0-0') "a 1-seat bike: msix.vehicles.enter refuses seat 1 ($($j[1].text))"
    Check ($j[2].text -eq 'on foot') 'jill stays on foot'
    Check (SeesSeats jill $bike @($ivan)) 'jill sees the bike with its one seat (the rider)'
    Check ((AwaitResult ivan '^one\.bike seat').text -match '^one\.bike seat 0 ') 'ivan rides the bike'
    $null=Driver pilot 'ui {\"id\":3,\"method\":\"online.freeroam.flight\"};pause 1200;vehicle' 5000
    # The automatic model check can reply between the UI spawn and seat query.
    $order=AwaitResult pilot 'spawned pulsebike '
    $reply=$order.text | ConvertFrom-Json
    $generation=$reply.result.result.Split(' ')[3]
    $seated=AwaitResult pilot '^pulsebike seat 0 '
    Check ($order.ok -and $reply.ok -and $generation -and $seated.ok) 'F8 flight request creates a network bike with the caller in seat 0'
    $driven=@(Rows pilot | Where-Object { $_.event -eq 'vehicle' -and $_.spawn -eq $generation -and $_.controlled -and $_.bound })
    Check ($driven.Count -gt 0 -and $driven[-1].flight_mps -eq 45) 'the correct bike receives its flight grant on the driver'
    $other=@(Rows ivan | Where-Object { $_.event -eq 'vehicle' -and $_.spawn -eq $generation })
    Check ($other.Count -gt 0 -and $other[-1].flight_mps -eq 0 -and !$other[-1].controlled) 'another player sees the same flight bike without control'
    $s.Kill();$s.WaitForExit()

    Write-Output 'phase 6: a catalogue model without seats, or with 0 or 17, is refused at load'
    foreach($case in @(@('missing','"bad.car": {"label": "Bad", "category": "car", "asset": "ganado", "support": "experimental"}'),
                       @('zero','"bad.car": {"label": "Bad", "category": "car", "seats": 0, "asset": "ganado", "support": "experimental"}'),
                       @('seventeen','"bad.car": {"label": "Bad", "category": "car", "seats": 17, "asset": "ganado", "support": "experimental"}'))){
        $dir=Join-Path $run "data-$($case[0])"
        Prepare $dir ('{"models": {'+$case[1]+'}}')
        $bad=Launch $Server @('--port','0','--data',(Quote $dir),'--world-id','9','--run-ms','6000') "server-$($case[0])"
        $null=$bad.WaitForExit(20000)
        $rows=@(Rows "server-$($case[0])")
        $err=Get-Content "$run/server-$($case[0]).err" -Raw -ErrorAction SilentlyContinue
        $said=(($rows | ForEach-Object {$_ | ConvertTo-Json -Compress -Depth 5}) -join "`n")+"`n"+$err
        Check (@($rows | Where-Object event -eq gameplay_ready).Count -eq 0 -and $said -match 'seats is an integer 1-16') "seats $($case[0]): the server refuses the catalogue (seats is an integer 1-16)"
    }
    Write-Output "VEHICLE SEATS PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
