param([string]$Server,[string]$Client)
# C009: vitals, world state and vehicles on the integrated dedicated server, through the real
# client. Two players: alice takes out a car, locks it, is hurt, changes the weather, dies,
# is respawned by gameplay.lifecycle and parks; bob stands nearby and sees the car and the
# weather. Checks the notices each client receives and the command results. Server state only:
# no game runtime is involved. Prints CAPABILITIES PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-capabilities-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
$source=Split-Path $PSScriptRoot
# The reference resources, a test resource and test capabilities a runtime would publish.
Copy-Item -Recurse (Join-Path $source 'server/examples/gameplay.melee') "$data/resources/"
Copy-Item -Recurse (Join-Path $source 'server/examples/gameplay.lifecycle') "$data/resources/"
Copy-Item -Recurse (Join-Path $source 'server/examples/gameplay.garage') "$data/resources/"
Set-Content "$data/resources/gameplay.lifecycle/config.toml" "respawn_delay_ms = 500`nspawn_point = `"spawn.default`"`n"
New-Item -ItemType Directory "$data/resources/test.capabilities" | Out-Null
Set-Content "$data/resources/test.capabilities/resource.toml" @'
[resource]
id = "test.capabilities"
version = "1.0.0"
scripts = ["main.lua"]
permissions = ["vitals.manage", "world.manage", "instances.manage", "commands.register"]
[dependencies]
"gameplay.characters" = "^2.0"
'@
Set-Content "$data/resources/test.capabilities/main.lua" @'
local function character(session) return msix.resources.call("gameplay.characters", "character_of", session) end
msix.commands.register("hurt", "hurt <session> <amount>", function(args)
  local v = msix.players.damage({character_id = character(args[1]), amount = tonumber(args[2]), cause = "test"})
  return "health " .. v.health
end)
msix.commands.register("sky", "sky <session> <weather>", function(args)
  msix.world.set_weather({weather = args[2], transition_s = 5})
  return "weather " .. args[2]
end)
msix.commands.register("room", "room <session> <instance>", function(args)
  return "in " .. msix.instances.place({character_id = character(args[1]), instance = args[2]}).instance
end)
'@
Set-Content "$data/world-capabilities.json" '{"weathers":["clear","rain"],"density_channels":["traffic"],"clock":true}'
Set-Content "$data/vehicle-catalogue.json" '{"models":{"sedan.basic":{"label":"Sedan","category":"car","seats":4}}}'
$toml=Get-Content "$data/gameplay.toml" -Raw
$toml=$toml.Replace('command_burst = 10','command_burst = 24')
$toml=[regex]::Replace($toml,'(?m)^\[vitals\](?=\r?$)',"[vitals]`nruntime_respawn = true")
$toml=[regex]::Replace($toml,'(?m)^\[character_appearance\](?=\r?$)',"[character_appearance]`nreportable_base_models = [`"lucia`"]")
$toml=$toml.Replace('# catalogue_file = "appearance-catalogue.json"','catalogue_file = "appearance-catalogue.larp.json"')
$toml=$toml.Replace('track_driver_pose = false','track_driver_pose = true')
$toml=$toml.Replace('# capabilities_file = "world-capabilities.json"','capabilities_file = "world-capabilities.json"')
$toml=$toml.Replace('# catalogue_file = "vehicle-catalogue.json"','catalogue_file = "vehicle-catalogue.json"')
$toml=$toml.Replace('# weather = "clear"','weather = "clear"')
# 0.2.43 [world.dynamic_weather]: the server's weather cycle keeps a first weather that is one of its types, and a
# weather a resource sets (sky rain) is kept for a full interval (a minute here; the run is shorter).
$toml=$toml.TrimEnd()+"`n`n[world.dynamic_weather]`nenabled = true`nmin_minutes = 1`nmax_minutes = 1`ntransition_s = 30`ntypes = [{name = `"clear`", weight = 1, level = 0}, {name = `"rain`", weight = 1, level = 1}]`n"
# Add the test commands after the garage commands, wherever the list ends.
$patched=$toml.Replace('"garage", "car", "park", "lock"','"garage", "car", "park", "lock", "hurt", "sky", "room"')
if($patched -eq $toml){throw 'gameplay-capabilities: the player command list no longer contains the garage commands'}
$toml=$patched
$toml=$toml.Replace('[grants]',"[grants]`n`"test.capabilities`" = [`"vitals.manage`", `"world.manage`", `"instances.manage`", `"commands.register`"]")
# C016: without a [ui] section a server is freeroam (as the live alpha server's configuration is).
$withoutUi=[regex]::Replace($toml,'(?ms)^\[ui\]\r?\n.*?(?=^\[)','')
if($withoutUi -eq $toml -or $withoutUi -match '(?m)^\[ui\]'){throw 'gameplay-capabilities: could not remove the [ui] section'}
$toml=$withoutUi
Set-Content "$data/gameplay.toml" $toml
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
function AwaitEvent($name,$event,$count=1,$ms=10000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count -ge $count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function Finish($p,$name){Check ($p.WaitForExit(30000)) "$name finished";$p.Refresh();Check ($p.ExitCode -eq 0) "$name exit code 0 $(Get-Content "$run/$name.err" -ErrorAction SilentlyContinue)"}
# UI events carried by notices, in order: objects with name and data.
function Events($name){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text.StartsWith('{')} | ForEach-Object {$_.text | ConvertFrom-Json})}
function Named($name,$event){@(Events $name | Where-Object {$_.name -eq $event})}
function AwaitNamed($name,$event,$test={$true},$ms=10000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$hit=@(Named $name $event | Where-Object $test);if($hit.Count){return $hit[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing a $event notice (evidence $run)"
}
try{
    Write-Output 'phase 1: server with capability configuration and resources'
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','25000') 'server'
    $ready=AwaitEvent server gameplay_ready
    Check ($ready.resources -eq 9) 'five default, three reference and one test resource started'
    Check (@(Rows server | Where-Object event -eq resource_failed).Count -eq 0) 'no resource failed'
    $port=(AwaitEvent server listen).port

    Write-Output 'phase 2: bob stands at the spawn; alice drives, is hurt, dies, respawns and parks'
    'ui {"id":1,"method":"hud.snapshot"}' | Set-Content "$run/bob.commands" -Encoding Ascii
    # Both stand still: with walking markers they had left each other's reach whenever a busy PC let alice join late.
    $b=Launch $Client @('--port',$port,'--login','synthetic:bob','--adapter','standing-marker','--commands-file',(Quote "$run/bob.commands"),'--duration-ms','14000') 'bob'
    $bobActive=AwaitEvent bob active
    $bobWorld=AwaitNamed bob 'world.state'
    Check ($bobWorld.data.weather -eq 'clear' -and $null -ne $bobWorld.data.clock) 'bob receives the world state when his character activates'
    $bobVitals=AwaitNamed bob 'player.vitals'
    Check ($bobVitals.data.health -eq 100 -and $bobVitals.data.state -eq 'alive') 'bob receives his own vitals'
    # Carol moves into another instance before alice takes her car out: she must not see it.
    $c=Launch $Client @('--port',$port,'--login','synthetic:carol','--commands',(Quote "room arena:1;strike $($bobActive.entity)"),'--duration-ms','12000') 'carol'
    $carolActive=AwaitEvent carol active
    $room=AwaitNamed carol 'player.instance'
    Check ($room.data.instance -eq 'arena:1') 'carol is told she is in arena:1'
    $commands="strike $($bobActive.entity) 99;strike $($bobActive.entity);strike $($bobActive.entity);car sedan.basic;lock on;hurt 30;sky rain;garage;hurt 200;park;garage"
    $a=Launch $Client @('--port',$port,'--login','synthetic:alice','--adapter','standing-marker','--commands',(Quote $commands),'--duration-ms','6000') 'alice'
    $aliceActive=AwaitEvent alice active
    $results=@(Rows alice | Where-Object event -eq result)
    $clock=[Diagnostics.Stopwatch]::StartNew()
    while($results.Count -lt 11 -and $clock.ElapsedMilliseconds -lt 15000){Start-Sleep -Milliseconds 100;$results=@(Rows alice | Where-Object event -eq result)}
    Check ($results.Count -ge 11) 'alice''s eleven commands were answered'
    Check (!$results[0].ok -and $results[1].ok -and $results[1].text -eq 'strike landed' -and !$results[2].ok) 'server refuses client damage amount, accepts one in-range strike and enforces recovery'
    $hit=AwaitNamed bob 'player.damaged' {$_.data.cause -eq 'melee'}
    Check ($hit.data.health_lost -eq 10 -and $hit.data.source) 'victim sees server damage and attribution'
    $results=@($results | Select-Object -Skip 3)
    Check ($results[0].ok -and $results[0].text -eq 'driving sedan.basic') 'car: alice takes out a sedan and drives it'
    Check ($results[1].ok -and $results[1].text -eq 'locked') 'lock: the car is locked'
    Check ($results[2].ok -and $results[2].text -eq 'health 70') 'hurt 30: health 70'
    Check ($results[3].ok) 'sky rain: the weather changes'
    Check ($results[4].text -match 'sedan\.basic - spawned') 'garage lists the spawned sedan'
    Check ($results[5].ok -and $results[5].text -eq 'health 0') 'hurt 200: alice dies'
    Check ($results[6].ok -and $results[6].text -eq 'parked sedan.basic') 'park: the car is stored'
    Check ($results[7].text -match 'sedan\.basic - stored') 'garage lists the stored sedan'

    $car=AwaitNamed alice 'vehicle.state' {$_.data.seats[0] -eq [string]$aliceActive.session}
    Check ($car.data.model -eq 'sedan.basic' -and $car.data.seats[0] -eq [string]$aliceActive.session) 'alice sees her car with herself in the driver''s seat'
    $dx=$car.data.x - 100; $dy=$car.data.y - 200
    Check ([math]::Sqrt($dx*$dx + $dy*$dy) -lt 15) 'the car appeared next to alice, near the spawn'
    $lockedForAlice=AwaitNamed alice 'vehicle.state' {$_.data.locked -eq $true}
    Check $true 'alice sees the lock'
    # 0.2.43 fix: the owner may still get in; her game leaves the copy open (vehicle_client.hpp carLocked).
    Check ($lockedForAlice.data.access -eq $true) 'a locked car says access=true to its owner'
    $null=AwaitNamed alice 'player.vitals' {$_.data.health -eq 70}
    Check $true 'alice receives health 70'
    $null=AwaitNamed alice 'player.died'
    Check $true 'alice receives her death'
    $back=AwaitNamed alice 'player.respawned'
    $appearances=@(Named alice 'player.appearance' | Where-Object { $_.data.runtime_respawn -and $_.data.model_activation })
    Check ($appearances.Count -ge 2 -and [long]$appearances[-1].data.model_activation -gt [long]$appearances[0].data.model_activation) 'respawn invalidates the old runtime admission and requires a fresh character readback'
    Check ($back.data.health -eq 100 -and $back.data.location.x -eq 0) 'gameplay.lifecycle respawns alice at spawn.default'
    $null=AwaitNamed alice 'player.vitals' {$_.data.state -eq 'alive' -and $_.data.deaths -eq 1}
    Check $true 'alice receives her vitals alive again'
    $null=AwaitNamed alice 'vehicle.removed'
    Check $true 'alice sees the parked car leave the world'

    $seen=AwaitNamed bob 'vehicle.state' {$_.data.seats[0] -eq [string]$aliceActive.session}
    Check ($seen.data.vehicle_id -eq $car.data.vehicle_id) 'bob, nearby, sees alice''s car with alice driving'
    # 0.2.43 fix: bob has no key: his game locks its copy (the game refuses F, as the server would refuse getin).
    $lockedForBob=@(Named bob 'vehicle.state' | Where-Object {$_.data.vehicle_id -eq $car.data.vehicle_id -and $_.data.locked -eq $true})
    Check ($lockedForBob.Count -gt 0 -and @($lockedForBob | Where-Object {$_.data.access -ne $false}).Count -eq 0) 'the locked car says access=false to a player without a key'
    $driven=AwaitNamed bob 'vehicle.state' {$_.data.seats[0] -eq [string]$aliceActive.session -and [math]::Abs($_.data.x-100) -lt 0.1 -and [math]::Abs($_.data.y-200) -lt 0.1}
    Check ($driven.data.generation -eq $seen.data.generation) 'accepted driver position streamed on the same vehicle generation'
    $look=AwaitNamed bob 'peer.appearance' {$_.data.session -eq [string]$aliceActive.session}
    Check ($null -ne $look.data.appearance.archetype) 'bob receives alice''s appearance, keyed by her session'
    Check ($look.data.entity -eq [string]$aliceActive.entity -and [long]$look.data.generation -gt 0) 'appearance is bound to the current visible replica'
    $own=AwaitNamed alice 'peer.appearance' {$_.data.session -eq [string]$bobActive.session}
    Check ($null -ne $own.data.appearance) 'alice receives bob''s appearance'
    Check (@(Named bob 'peer.appearance' | Where-Object {$_.data.session -eq [string]$bobActive.session}).Count -eq 0) 'no one is sent their own appearance as a peer'
    $null=AwaitNamed bob 'world.state' {$_.data.weather -eq 'rain' -and $_.data.previous_weather -eq 'clear'}
    Check $true 'bob receives the weather change'
    $null=AwaitNamed bob 'vehicle.removed' {$_.data.vehicle_id -eq $car.data.vehicle_id}
    Check $true 'bob sees the car leave the world'
    Check (@(Rows carol | Where-Object {$_.event -eq 'result' -and $_.text -eq 'swing missed'}).Count -eq 1) 'a different instance cannot strike the victim at the same coordinates'
    Check (@(Named bob 'player.damaged' | Where-Object {$_.data.cause -eq 'melee'}).Count -eq 1) 'only the validated hit damages the victim'
    $bobCharacter=$bobVitals.data.character_id
    Check (@(Named bob 'player.vitals' | Where-Object {$_.data.character_id -ne $bobCharacter}).Count -eq 0) 'bob receives no one else''s vitals'
    Check (@(Named bob 'player.respawned').Count -eq 0) 'bob receives no one else''s respawn'
    Check (@(Named bob 'player.died').Count -eq 0) 'bob receives no one else''s death'
    Check (@(Named carol 'vehicle.state').Count -eq 0) 'carol, in another instance, is not shown the car'
    Check (@(Named carol 'peer.appearance' | Where-Object {$_.data.session -eq [string]$aliceActive.session}).Count -eq 0) 'arena observer cannot see later main-world player appearance'
    $null=AwaitNamed carol 'world.state' {$_.data.weather -eq 'rain'}
    Check $true 'carol still receives the shared weather'
    Check (@(Rows server | Where-Object {$_.event -eq 'weather_changed' -and $_.by -eq 'cycle'}).Count -eq 0) 'the weather cycle keeps the first weather and the weather a resource set for its interval'
    Check (@(Rows server | Where-Object {$_.event -eq 'config_warning'}).Count -eq 0) 'no configuration warning'
    # C016: the freeroam UI profile, the HUD snapshot from the vitals authority and in-session latency.
    $profile=AwaitNamed bob 'ui.profile'
    Check ($profile.data.profile -eq 'freeroam' -and $profile.data.resources -contains 'hud' -and $profile.data.resources -notcontains 'bank' -and $profile.data.resources -notcontains 'inventory') 'bob is sent the freeroam UI profile: no bank or inventory page'
    Check ($profile.data.hud_modules -contains 'vitals' -and $profile.data.hud_modules -notcontains 'economy') 'freeroam HUD modules: vitals, no economy'
    $snapshot=@(Rows bob | Where-Object {$_.event -eq 'result' -and $_.text.StartsWith('{')} | ForEach-Object {$_.text | ConvertFrom-Json} | Where-Object {$_.id -eq 1})
    Check ($snapshot.Count -eq 1 -and $snapshot[0].ok) 'bob''s HUD snapshot was answered'
    $sv=$snapshot[0].result
    Check ($sv.source -eq 'vitals' -and $sv.health -eq 100 -and $sv.max_health -eq 100 -and $sv.armor -eq 0 -and $sv.max_armor -eq 100 -and $sv.state -eq 'alive') 'hud.snapshot reads the vitals service: 100/100 health, 0/100 armour'
    Check ($sv.character_id -eq $bobVitals.data.character_id) 'hud.snapshot names the same character as player.vitals'
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rtt=@(Rows bob | Where-Object event -eq rtt);if($rtt.Count -ge 3){break};Start-Sleep -Milliseconds 200}while($clock.ElapsedMilliseconds -lt 12000)
    Check ($rtt.Count -ge 3 -and @($rtt | Where-Object {$_.ms -lt 0 -or $_.smoothed_ms -lt 0}).Count -eq 0) "bob measures round trip on his own connection ($($rtt.Count) samples, last $($rtt[-1].smoothed_ms) ms smoothed)"
    Check (@(Rows bob | Where-Object {$_.event -eq 'result' -and $_.text -match 'rate-limited'}).Count -eq 0) 'latency probes use none of the player''s command budget'
    Check (@(Rows bob | Where-Object {$_.event -eq 'sent' -and $_.text -eq 'ping'}).Count -eq 0) 'probes are not logged as player commands'
    Finish $a alice
    Finish $b bob
    Finish $c carol
    Finish $s server
    Write-Output "CAPABILITIES PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
