param([string]$Server,[string]$Client,[switch]$CurrentSessionOnly,[switch]$Load16,[int]$LoadPlayers=16,[int]$LoadStaggerMs=0,[switch]$Freeroam,[switch]$PlayerList,[switch]$Social,[switch]$Combat,[switch]$Missions,[switch]$Pool,[switch]$CharacterJoin)
# SixM Online: online.progression, online.activities and online.races on a real server with
# stand-in clients. Server state only: the test resource test.pose replaces the server poses of
# the racers (races config test_pose_resource), because a stand-in client cannot steer; no game
# runtime is involved. Prints ONLINE PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-online-'+[guid]::NewGuid().ToString('N'))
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
    if(!(Test-Path $path)){return @()}
    $fs=[IO.File]::Open($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
    try{$text=[string](New-Object IO.StreamReader($fs)).ReadToEnd()}finally{$fs.Dispose()}
    $end=$text.LastIndexOf([char]10)
    if($end -lt 0){return @()}
    @($text.Substring(0,$end).Split("`n") | ForEach-Object {$_.TrimEnd("`r")} | Where-Object {$_.StartsWith('{')} | ForEach-Object {$_ | ConvertFrom-Json})
}
function Check($value,$why){if(!$value){throw "FAILED: $why (evidence $run)"};Write-Output "  [ ok ] $why"}
function AwaitEvent($name,$event,$ms=15000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
# UI events (notices) the server sent this client: the data of each, in order.
function Ui($name,$event){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text -match ('"name":"'+[regex]::Escape($event)+'"')} | ForEach-Object {($_.text | ConvertFrom-Json).data})}
function UiRaw($name,$event){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text -match ('"name":"'+[regex]::Escape($event)+'"')} | ForEach-Object {$_.text | ConvertFrom-Json})}
function AwaitUi($name,$event,$test,$ms=20000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$hit=@(Ui $name $event | Where-Object $test);if($hit.Count){return $hit[-1]};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing a matching $event (evidence $run)"
}
function Results($name){@(Rows $name | Where-Object event -eq result)}
function AwaitResults($name,$count,$ms=40000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$r=@(Results $name);if($r.Count -ge $count){return ,$r};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name answered $(@(Results $name).Count) of $count commands (evidence $run)"
}
function Reply($row){($row.text | ConvertFrom-Json).result}
function Logs($name,$pattern){@(Rows $name | Where-Object {$_.event -eq 'resource_log' -and $_.message -match $pattern})}

$testPose=@'
-- tp: an instant jump; walk: moves there in a straight line at the given speed (m/s).
local at, goal = {}, {}
local function put(s, p) at[s] = p; msix.emit("online.test.pose", {session = s, x = p.x, y = p.y, z = p.z}) end
local function xyz(args)
  local x, y, z = tonumber(args[2]), tonumber(args[3]), tonumber(args[4])
  if not (x and y and z) then error("invalid: x y z", 0) end
  return {x = x, y = y, z = z}
end
msix.commands.register("tp", "tp <session> <x> <y> <z>", function(args)
  goal[args[1]] = nil; put(args[1], xyz(args)); return "at " .. args[2] .. " " .. args[3]
end)
msix.commands.register("walk", "walk <session> <x> <y> <z> <mps>", function(args)
  local g = xyz(args); g.mps = tonumber(args[5]) or 5
  if not at[args[1]] then put(args[1], g) else goal[args[1]] = g end
  return "walking"
end)
msix.timer.every(50, function()
  for s, g in pairs(goal) do
    local p = at[s]
    local dx, dy, dz = g.x - p.x, g.y - p.y, g.z - p.z
    local d, step = math.sqrt(dx * dx + dy * dy + dz * dz), g.mps * 0.05
    if d <= step then goal[s] = nil; put(s, {x = g.x, y = g.y, z = g.z})
    else put(s, {x = p.x + dx * step / d, y = p.y + dy * step / d, z = p.z + dz * step / d}) end
  end
end)
'@
$testOnline=@'
local trial
msix.resources.call("online.activities", "register_type", {id = "test.trial", description = "test", mode = "foot",
  min_players = 1, max_players = 4, lobby_ms = 300, countdown_s = 1})
local function char(session) return msix.resources.call("gameplay.characters", "character_of", session) end
local function call(...) return msix.resources.call("online.activities", ...) end
msix.commands.register("t-send", "t-send <session> <name>", function(args)
  local ok, err = pcall(msix.ui.send, {session = args[1], name = args[2], data = {text = "test"}})
  return ok and ("sent " .. tostring(err)) or ("refused " .. tostring(err))
end)
msix.commands.register("t-send-nobody", "t-send-nobody <session>", function(args)
  local ok, err = pcall(msix.ui.send, {session = "no-such-session", name = "online.notify", data = {text = "x"}})
  return ok and "sent" or ("refused " .. tostring(err))
end)
msix.commands.register("t-trial", "t-trial <session>", function(args)
  local rp = args[2] == "interrupted" and 37 or 50
  trial = call("create", "test.trial", {name = "Test trial", key = "trial", rewards = {cash = {100}, rp = {rp}, dnf_rp = 5}})
  call("join", trial, args[1])
  return "trial " .. trial
end)
msix.commands.register("t-open", "t-open <session>", function(args)
  local iid = call("create", "test.trial", {name = "Unstarted", key = "trial"})
  call("join", iid, args[1])
  local ok, err = pcall(call, "finish", iid, char(args[1]), {time_ms = 1})
  call("leave", args[1], "left")
  return ok and "finished" or ("refused " .. tostring(err))
end)
msix.commands.register("t-finish", "t-finish <session>", function(args)
  local r = call("finish", trial, char(args[1]), {time_ms = 1234})
  return string.format("position %d cash %d rp %d duplicate %s", r.position, r.cash, r.rp, tostring(r.duplicate))
end)
msix.commands.register("t-finish-stranger", "t-finish-stranger <session>", function(args)
  local ok, err = pcall(call, "finish", trial, "00000000-0000-0000-0000-000000000000", {time_ms = 1})
  return ok and "finished" or ("refused " .. tostring(err))
end)
msix.commands.register("t-complete", "t-complete <session>", function(args)
  local r = call("complete", trial, "finished")
  return "completed " .. r.reason .. " " .. #r.results
end)
msix.on("online.rank_up", function(e, info)
  msix.log.info("RANKUP", info.source, e.character_id, e.previous_rank, e.rank)
end)
'@
$testRaces=@'
races = [
  {id = "t1", name = "Test Dash", mode = "foot", laps = 1, max_players = 6, min_players = 1,
   start = {x = 1000.0, y = 0.0, z = 0.0, radius = 8.0},
   checkpoints = [{x = 1020.0, y = 0.0, z = 0.0, radius = 4.0}, {x = 1040.0, y = 0.0, z = 0.0, radius = 4.0},
                  {x = 1060.0, y = 0.0, z = 0.0, radius = 4.0}, {x = 1080.0, y = 0.0, z = 0.0, radius = 4.0}],
   cash = [1000, 600, 300], rp = [500, 300, 200], dnf_rp = 40},
  {id = "v1", name = "Test Loop", mode = "vehicle", laps = 1, max_players = 4, min_players = 1,
   start = {x = -2000.0, y = 0.0, z = 0.0, radius = 10.0},
   checkpoints = [{x = -1800.0, y = 0.0, z = 0.0, radius = 10.0}, {x = -1600.0, y = 0.0, z = 0.0, radius = 10.0}],
   cash = [2000], rp = [100], dnf_rp = 10},
]
'@
$testMissions=@'
missions = [
  {id = "t-sweep", name = "Test Sweep", description = "Two packages, then back together.", min_players = 1, max_players = 2,
   max_runs = 2, time_limit_s = 120, min_time_s = 0, cooldown_s = 600, daily_runs = 5,
   start = {x = 3000.0, y = 0.0, z = 0.0, radius = 8.0},
   reward = {cash = 3000, rp = 400, full_team = 2, min_team = 1},
   stages = [{kind = "collect", text = "Collect the ~y~packages~s~",
              points = [{x = 3040.0, y = 0.0, z = 0.0, radius = 5.0}, {x = 3040.0, y = 30.0, z = 0.0, radius = 5.0}]},
             {kind = "reach", text = "Back to the ~y~drop-off~s~", point = {x = 3000.0, y = 0.0, z = 0.0, radius = 8.0}, need = "all"}]},
]
'@

# A data directory from the online preset: the built server's data (gameplay.characters,
# runtime capabilities), the preset's tomls, the online resources and the test resources.
function Prepare($dir,[string]$realm='official',[switch]$Sandbox,[switch]$TestResources,[switch]$Vehicles,[switch]$Ambient){
    Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $dir
    if(Test-Path "$dir/state"){Remove-Item -Recurse -Force "$dir/state"}
    foreach($rp in 'gameplay.banking','gameplay.jobs','gameplay.shops','gameplay.apartments'){Remove-Item -Recurse -Force "$dir/resources/$rp"}
    foreach($r in 'gameplay.lifecycle','online.progression','online.activities','online.races','online.missions','online.sessions','online.homes','online.garage','online.creator','online.minigolf','online.pool','online.street','online.jobs.taxi','online.social','vehicles.freeroam','online.freeroam','online.chat'){Copy-Item -Recurse (Join-Path $source "server/examples/$r") "$dir/resources/"}
    Copy-Item (Join-Path $source 'server/presets/online/server.toml') "$dir/server.toml" -Force
    Copy-Item (Join-Path $source 'server/presets/online/vehicle-catalogue.json') "$dir/vehicle-catalogue.json" -Force
    $toml=Get-Content (Join-Path $source 'server/presets/online/gameplay.toml') -Raw
    $toml=$toml.Replace('authentication = "sixm"','authentication = "synthetic"').Replace('command_burst = 10','command_burst = 60').Replace('commands_per_second = 5','commands_per_second = 20')
    if($realm -ne 'official'){$toml=$toml.Replace('realm = "official"','realm = ""')}
    if($Ambient){
        $toml=$toml.Replace('ambient_enabled = false','ambient_enabled = true').Replace('ambient_ped_models = []','ambient_ped_models = ["6B13B6B43F959856"]').Replace('ambient_vehicle_models = []','ambient_vehicle_models = ["0323EA959DAF6D5C"]')
    }
    if($realm -ne 'official' -and $toml -match 'realm = "official"'){throw 'online: could not remove the realm'}
    $commands=''; $grants=''
    if($TestResources){
        # Interrupt the disposable 37 RP trial and 100 RP vehicle race after the attribute write.
        # The retry must reconcile the persisted grant and recover the original reward.
        $progressPath = "$dir/resources/online.progression/main.lua"
        $script = [IO.File]::ReadAllText($progressPath)
        $write = 'msix.characters.set_attribute({character_id = id, name = "rp", value = g.after})'
        if(!$script.Contains($write)){throw 'RP interruption fixture could not locate the write'}
        $script = $script.Replace($write, $write + "`n    " + 'if g.after - g.before == 37 or g.reason == "activity race.vehicle" then error("fixture: interrupted after RP write", 0) end')
        [IO.File]::WriteAllText($progressPath, $script)
        foreach($t in @(@{id='test.pose';perms='"commands.register", "timers"';deps='';lua=$testPose},
                        @{id='test.online';perms='"commands.register", "sixm.ui.send"';deps="`"online.activities`" = `"^1.0`"`n`"gameplay.characters`" = `"^2.0`"`n";lua=$testOnline})){
            New-Item -ItemType Directory "$dir/resources/$($t.id)" | Out-Null
            Set-Content "$dir/resources/$($t.id)/resource.toml" "[resource]`nid = `"$($t.id)`"`nversion = `"1.0.0`"`nscripts = [`"main.lua`"]`npermissions = [$($t.perms)]`n[dependencies]`n$($t.deps)"
            Set-Content "$dir/resources/$($t.id)/main.lua" $t.lua
            $grants+="`"$($t.id)`" = [$($t.perms)]`n"
        }
        $commands=', "tp", "walk", "t-send", "t-send-nobody", "t-trial", "t-open", "t-finish", "t-finish-stranger", "t-complete"'
        $override="[resource_config.`"online.races`"]`nvehicles_enabled = $(if($Vehicles){'true'}else{'false'})`ntest_pose_resource = `"test.pose`"`nmin_racers = 1`nseparate_cars = false`nlobby_ms = 4000`ncountdown_s = 3`ndnf_timeout_s = 25`nstart_grid = false`n$testRaces`n" +
                  "[resource_config.`"online.activities`"]`ntype_resources = [`"online.races`", `"online.missions`", `"online.minigolf`", `"online.pool`", `"online.street`", `"online.jobs.taxi`", `"test.online`"]`n" +
                  "[resource_config.`"online.missions`"]`ntest_pose_resource = `"test.pose`"`nlobby_ms = 8000`ncountdown_s = 1`n$testMissions`n"
        $toml=[regex]::Replace($toml,'\[resource_config\."online\.races"\]\r?\nvehicles_enabled = (true|false)\r?\n',$override)
        if($toml -notmatch 'test_pose_resource'){throw 'online: the preset no longer has the online.races override'}
    }
    if($Sandbox){
        Copy-Item -Recurse (Join-Path $source 'server/examples/sandbox.freeroam') "$dir/resources/"
        Set-Content "$dir/resources/sandbox.freeroam/config.toml" "access = `"everyone`"`nactions = [`"currency_grant`"]`ncash_amount = 1000`ncash_cap = 10000`ncash_cooldown_s = 0`n"
        $grants+="`"sandbox.freeroam`" = [`"sessions.read`", `"vitals.read`", `"vitals.manage`", `"economy.read`", `"economy.admin`", `"world.read`", `"timers`", `"commands.register`"]`n"
        $commands+=', "cash"'
    }
    $toml=$toml.Replace('"chat", "players"]','"chat", "players"'+$commands+']')
    if($commands -and $toml -notmatch [regex]::Escape($commands.TrimStart(',').Trim())){throw 'online: could not add the test commands'}
    $toml=$toml.Replace("[grants]`n","[grants]`n$grants").Replace("[grants]`r`n","[grants]`r`n$grants")
    Set-Content "$dir/gameplay.toml" ($toml + "`n[menu]`nmode = `"everyone`"`n")  # the car spawner for all: the preset gives players none (0.2.48)
}
function StartServer($dir,$name,$ms=90000){
    $s=Launch $Server @('--port','0','--data',(Quote $dir),'--run-ms',"$ms") $name
    $null=AwaitEvent $name gameplay_ready
    Check (@(Rows $name | Where-Object event -eq resource_failed).Count -eq 0) "$name started every resource"
    return @{process=$s;port=(AwaitEvent $name listen).port}
}
function Player($port,$login,$name,$commands,$ms,[string]$adapter=''){
    $commands | Set-Content "$run/$name.commands" -Encoding Ascii
    $arguments=@('--port',$port,'--login',"synthetic:$login",'--commands-file',(Quote "$run/$name.commands"),'--duration-ms',"$ms")
    if($adapter){$arguments+=@('--adapter',$adapter)}
    Launch $Client $arguments $name
}
# A stand-in client driven line by line on stdin (its replies are "result" rows in $run/<name>.jsonl).
function Interactive($port,$login,$name,$ms,[string]$adapter=''){
    $psi = New-Object Diagnostics.ProcessStartInfo 'cmd.exe'
    $extra = if($adapter){" --adapter $adapter"}else{''}
    $psi.Arguments = '/c ""' + $Client + '" --port ' + $port + ' --login synthetic:' + $login + ' --interactive 1 --duration-ms ' + $ms + $extra + ' > "' + "$run/$name.jsonl" + '" 2> "' + "$run/$name.err" + '""'
    $psi.UseShellExecute = $false; $psi.RedirectStandardInput = $true; $psi.CreateNoWindow = $true
    return [Diagnostics.Process]::Start($psi)
}
function SayAs($proc,$name,$line,$ms=10000){
    $n = @(Results $name).Count
    $proc.StandardInput.WriteLine($line); $proc.StandardInput.Flush()
    $r = AwaitResults $name ($n + 1) $ms
    return $r[$n]
}
function AwaitRemote($name,$player,$ms=20000){
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $seen = @(Rows $name | Where-Object { $_.event -eq 'remote' -and $_.player_name -eq $player })
        if ($seen.Count -and $seen[-1].generation -gt 0) { return $seen[-1] }
        Start-Sleep -Milliseconds 100
    } while ($clock.ElapsedMilliseconds -lt $ms)
    throw "$name never sees $player (evidence $run)"
}
$ui=@{session='ui {"id":1,"method":"online.session"}';profile='ui {"id":2,"method":"online.profile"}';list='ui {"id":3,"method":"online.activities.list"}'}

try{
    if ($Combat) {
        # Crime and combat on the official preset (server/combat.cpp): shared wanted level, player hits the server
        # decides, death with the killer's name, respawn with protection, items, regeneration and the armour fix.
        # alice is driven line by line (stdin) because her hits name bob's entity and generation as she sees them.
        Prepare "$run/data"
        $dir = "$run/data"
        Set-Content "$dir/resources/gameplay.lifecycle/config.toml" "respawn_delay_ms = 1500`nspawn_point = `"spawn.default`"`n"
        New-Item -ItemType Directory "$dir/resources/test.combat" | Out-Null
        Set-Content "$dir/resources/test.combat/resource.toml" "[resource]`nid = `"test.combat`"`nversion = `"1.0.0`"`nscripts = [`"main.lua`"]`npermissions = [`"vitals.manage`", `"instances.manage`", `"commands.register`", `"vehicles.read`", `"vehicles.manage`", `"world.read`", `"instances.read`", `"sixm.wanted`"]`n[dependencies]`n`"gameplay.characters`" = `"^2.0`"`n"
        Set-Content "$dir/resources/test.combat/main.lua" @'
local function character(session) return msix.resources.call("gameplay.characters", "character_of", session) end
msix.commands.register("hurt", "hurt <session> <amount>", function(args)
  return "health " .. msix.players.damage({character_id = character(args[1]), amount = tonumber(args[2]), cause = "test"}).health
end)
-- A bank alarm's stars (online.robberies): msix.combat.raise_wanted.
msix.commands.register("alarm", "alarm <session> <level>", function(args)
  return "alarm " .. tostring(msix.combat.raise_wanted({session = args[1], level = tonumber(args[2]), label = "a test alarm"}))
end)
msix.commands.register("room", "room <session> <instance>", function(args)
  return "in " .. msix.instances.place({character_id = character(args[1]), instance = args[2]}).instance
end)
-- A car for the caller with the nearest player it is shown in the passenger seat; "walk": everyone out of it.
local ride
msix.commands.register("ride", "ride <session> [walk]", function(args)
  local me = character(args[1])
  if args[2] == "walk" then
    for _, v in ipairs(msix.vehicles.spawned()) do
      if ride and v.vehicle_id == ride then
        for _, c in ipairs(v.seats) do if c then msix.vehicles.leave({character_id = c, reason = "exited"}) end end
      end
    end
    return "walking"
  end
  local p = msix.world.player_pose({session = args[1]})
  local peer = (msix.world.visible_players({session = args[1]}) or {})[1]
  if not p or not peer then error("not-found: nobody to ride with", 0) end
  local instance = msix.instances.of({character_id = me}).instance
  local v = msix.vehicles.spawn_driven({character_id = me, model = "ganado",
    location = {x = p.x, y = p.y, z = p.z, heading = p.heading, world = instance}})
  msix.vehicles.enter({vehicle_id = v.vehicle_id, generation = v.generation, character_id = character(peer.session), seat = 1})
  ride = v.vehicle_id
  return "riding " .. v.vehicle_id
end)
'@
        $toml = Get-Content "$dir/gameplay.toml" -Raw
        $toml = $toml.Replace('"voice-state", "chat", "players"]', '"voice-state", "chat", "players", "hurt", "room", "ride", "alarm"]')
        $toml = $toml.Replace("[grants]`r`n", "[grants]`r`n`"test.combat`" = [`"vitals.manage`", `"instances.manage`", `"commands.register`", `"vehicles.read`", `"vehicles.manage`", `"world.read`", `"instances.read`", `"sixm.wanted`"]`r`n").Replace("[grants]`n", "[grants]`n`"test.combat`" = [`"vitals.manage`", `"instances.manage`", `"commands.register`", `"vehicles.read`", `"vehicles.manage`", `"world.read`", `"instances.read`", `"sixm.wanted`"]`n")
        $toml = $toml.Replace('regen_delay_s = 8', 'regen_delay_s = 2').Replace('item_combat_lock_s = 10', 'item_combat_lock_s = 2')
        # The stand-in players walk in their own directions: the facing check is covered by combat-hit-validation.
        $toml = $toml.Replace('firearm_cone_deg = 100', 'firearm_cone_deg = 180')
        # A second, far respawn point: the nearer one (the marina, at the spawn) must win.
        $far = "[[combat.respawn_points]]`nname = `"far`"`nx = 5000.0`ny = 5000.0`nz = 0.0`n`n"
        $i = $toml.IndexOf('[[combat.items]]')
        if ($i -lt 0 -or $toml -notmatch 'test.combat' -or $toml -notmatch '"voice-state", "chat", "players", "hurt", "room", "ride", "alarm"' -or $toml -notmatch 'regen_delay_s = 2' -or $toml -notmatch 'item_combat_lock_s = 2' -or $toml -notmatch 'firearm_cone_deg = 180') { throw 'combat: the preset no longer has the expected [combat] block' }
        $toml = $toml.Insert($i, $far)
        Set-Content "$dir/gameplay.toml" $toml
        $srv = StartServer $dir server 110000
        $null = Player $srv.port bob bob @('pause 3000', 'where', 'combat-client 1', 'pause 75000') 80000
        $null = Player $srv.port carol carol @('room arena:1', 'pause 40000') 45000
        # A bank alarm (online.robberies) in a room of her own: a resource raises gail's stars.
        $null = Player $srv.port gail gail @('pause 2000', 'room heist:1', 'combat-client 1', 'alarm 3', 'alarm 1', 'pause 4000') 15000
        # Fists (fix 0.2.40): erin punches finn. Both walk the short marker line (x 0 to 3 m), so they are within reach.
        $null = Player $srv.port finn finn @('pause 2000', 'combat-client 1', 'pause 80000') 85000 'walking-marker'
        $erin = Interactive $srv.port erin erin 90000 'walking-marker'
        $alice = Interactive $srv.port alice alice 95000
        try {
            function Say($line, $ms = 10000) {
                $n = @(Results alice).Count
                $alice.StandardInput.WriteLine($line); $alice.StandardInput.Flush()
                $r = AwaitResults alice ($n + 1) $ms
                return $r[$n]
            }
            $bobRemote = $null
            $clock = [Diagnostics.Stopwatch]::StartNew()
            while (!$bobRemote -and $clock.ElapsedMilliseconds -lt 20000) {
                $bobRemote = @(Rows alice | Where-Object { $_.event -eq 'remote' -and $_.player_name -eq 'bob' })[-1]
                Start-Sleep -Milliseconds 100
            }
            Check ($bobRemote -and $bobRemote.generation -gt 0) "alice sees bob (entity $($bobRemote.entity), generation $($bobRemote.generation))"
            $e = $bobRemote.entity; $g = $bobRemote.generation
            $where = (AwaitResults bob 1)[0]
            Check ($where.ok -and $where.text -match '^x = ') "where answers the player's own server position ($($where.text))"

            $r = Say 'wanted-observed 2'
            Check (!$r.ok -and $r.text -match 'unsupported') 'a client that has not declared combat support sends no combat reports (S5)'
            $r = Say "combat-hit $e $g 0 1 f"
            Check (!$r.ok -and $r.text -match 'unsupported') 'nor hits'
            $r = Say 'combat-client 1'
            Check ($r.ok) 'alice declares combat support (her game shows the server''s health)'
            $null = AwaitResults bob 2
            $r = Say 'wanted-observed 2'
            Check ($r.ok -and $r.text -eq 'wanted 2') 'alice reports 2 stars from her game'
            # NPC loot (0.2.42): her game's wallet, its NPC kill count and its ped epoch ("cash-observed <dollars> <kills>
            # <epoch>"); a rise right after an NPC kill of hers is credited to her SixM cash within the [combat.loot] limits.
            function Cash($line, $wait = 1000) { Start-Sleep -Milliseconds $wait; return Say "cash-observed $line" }
            $r = Cash '500 3 0' 0
            Check ($r.ok -and $r.text -eq 'baseline') 'the first wallet report only sets the baseline'
            $r = Cash '520 3 0' 0
            Check (!$r.ok -and $r.text -eq 'too frequent') 'at most one wallet report a second'
            $r = Cash '620 3 0'
            Check ($r.ok -and $r.text -match '^ignored: no NPC kill') 'a rise with no NPC kill (an ATM, a saved game, a trainer) is not credited'
            $r = Cash '620 4 0'
            Check ($r.ok -and $r.text -eq 'no loot') 'her game reports an NPC kill of hers'
            $r = Cash '740 4 0'
            Check ($r.ok -and $r.text -eq 'loot +120') 'cash picked up right after the kill is credited'
            $null = AwaitUi alice 'wallet.changed' { $true }
            $r = Cash '860 4 0'
            Check ($r.ok -and $r.text -match '^ignored: no NPC kill') 'one pickup per kill ([combat.loot] pickups_per_kill)'
            $null = Cash '860 5 0'
            $r = Cash '10860 5 0'
            Check ($r.ok -and $r.text -match '^ignored: more than one pickup') 'a rise larger than one pickup (trainer money) is not credited'
            $r = Cash '100 5 0'
            Check ($r.ok -and $r.text -eq 'no loot') 'spending moves the baseline and credits nothing'
            # A new body (creator, appearance, story character switch, reload): a new baseline, and the wallet coming back
            # from the 0 the creator's body reads is not loot even right after a kill.
            $r = Cash '0 6 1'
            Check ($r.ok -and $r.text -eq 'baseline') 'another ped epoch (a body change) starts a new baseline'
            $null = Cash '0 7 1'
            $r = Cash '100 7 1'
            Check ($r.ok -and $r.text -match '^ignored: the wallet read 0') 'the wallet coming back from 0 is not loot'
            $r = Cash '200'
            Check ($r.ok -and $r.text -match '^ignored: this game does not report') 'a game without kill data (an old game module) is never credited'
            # Its client declaring itself again (after death, loading, a new game): the next wallet is a baseline.
            $r = Say 'combat-client 1'
            $r = Cash '300 8 1'
            Check ($r.ok -and $r.text -eq 'baseline') 'after the client declares itself again the wallet is a baseline'
            $resets = @(Rows server | Where-Object { $_.event -eq 'npc_loot_reset' })
            Check (@($resets | Where-Object why -eq 'body').Count -ge 1 -and @($resets | Where-Object why -eq 'client').Count -ge 1) "each new baseline is logged (npc_loot_reset: $(@($resets | ForEach-Object why) -join ', '))"
            $logged = @(Rows server | Where-Object { $_.event -eq 'npc_loot' })
            Check (@($logged | Where-Object outcome -eq 'credited').Count -eq 1 -and @($logged | Where-Object outcome -eq 'no-kill').Count -ge 2 -and @($logged | Where-Object outcome -eq 'from-zero').Count -eq 1) "every loot decision is logged (npc_loot: $(@($logged | ForEach-Object outcome) -join ', '))"
            Start-Sleep -Milliseconds 800
            Check (@(Ui bob 'player.wanted' | Where-Object { $_.level -gt 0 }).Count -eq 0) 'bob, standing next to alice, is not given her stars (B2)'
            # spawn_driven reads the whole vehicle catalogue: on a busy PC it can run past the script time limit once.
            for ($try = 0; $try -lt 3; ++$try) { $r = Say 'ride'; if ($r.ok -or $r.text -notmatch 'time limit') { break } }
            Check ($r.ok -and $r.text -match '^riding ') 'alice drives a car with bob in the passenger seat'
            $w = AwaitUi bob 'player.wanted' { $_.level -eq 2 }
            Check ($w.source -eq 'shared' -and $w.origin -eq 'alice') 'bob, in alice''s car, shares her 2 stars (server-decided)'
            $r = Say 'ride walk'
            Start-Sleep -Milliseconds 800
            Check (@(Ui carol 'player.wanted' | Where-Object { $_.level -gt 0 }).Count -eq 0) 'carol, in another instance at the same spot, stays clean'

            $r = Say "combat-hit $e $g 0 3 f"
            Check ($r.ok -and $r.text -eq 'hit 3') 'three firearm hits on bob are accepted'
            $d = AwaitUi bob 'player.damaged' { $_.cause -eq 'weapon' }
            Check ($d.health_lost -eq 75 -and $d.source) 'bob loses the server''s 3 x 25 health, attributed'
            $r = Say "combat-hit $e $($g + 1000) 0 1 f"
            Check (!$r.ok -and $r.text -match 'stale') 'a hit on a generation alice is not shown is refused'
            $r = Say "combat-hit $e $g 0 9 f"
            Check (!$r.ok -and $r.text -eq 'invalid-hits') 'more than eight hits in one report are refused'
            # 0.2.43: 200 health ([vitals] max_health, 2026-12-18), 25 a firearm hit: eight hits from full health.
            $r = Say "combat-hit $e $g 0 5 f"
            Check ($r.ok -and $r.text -eq 'killed') 'five more hits kill bob (eight in all from 200 health)'
            $died = AwaitUi bob 'player.died' { $true }
            Check ($died.killer -eq 'alice' -and $died.cause -eq 'weapon') 'bob is told alice killed him'
            $cleared = AwaitUi bob 'player.wanted' { $_.level -eq 0 }
            Check ($cleared.source -eq 'cleared' -and $cleared.reason -eq 'death') 'death clears bob''s stars'
            $kill = AwaitUi alice 'player.hit' { $_.killed -eq $true }
            Check ($kill.victim -eq 'bob') 'alice is told she killed bob'
            $target = AwaitEvent server combat_respawn_target 15000
            # 0.2.41 (owner): in SixM Online a death brings the player back to their apartment's door (respawn_home_first),
            # whichever starter apartment they got: the door or a clear point up to 5 m beside it.
            $homes = @(@(1960.39, 1568.80), @(1998.29, 1580.99))  # 0.2.43: the Y Hotel's south and east doors
            $atHome = @($homes | Where-Object { [math]::Sqrt([math]::Pow($target.x - $_[0], 2) + [math]::Pow($target.y - $_[1], 2)) -lt 6 }).Count -gt 0
            Check ($atHome -and $target.died_known) 'bob comes back at his apartment door after dying (respawn_home_first)'
            $back = AwaitUi bob 'player.respawned' { $true }
            Check ($back.protected_ms -eq 5000) 'bob respawns (gameplay.lifecycle) with 5 s of protection'
            $r = Say "combat-hit $e $g 0 1 f"
            Check (!$r.ok -and $r.text -eq 'victim-protected') 'a freshly respawned player cannot be hit'
            # Teleport protection (2026-12-15): a respawn moves the player, so 15 s with no damage of any kind.
            $tp = AwaitUi bob 'player.protected' { $_.ms -gt 0 }
            Check ($tp.ms -eq 15000 -and $tp.reason -eq 'teleport') "bob is told he is protected for 15 s after the respawn's teleport ($($tp.ms) ms)"
            $tpLog = AwaitEvent server teleport_protection 5000
            Check ($tpLog.why -eq 'respawn') 'the server logs the teleport protection of the respawn'
            Start-Sleep -Milliseconds 5500
            $r = Say "combat-hit $e $g 0 1 f"
            Check (!$r.ok -and $r.text -eq 'victim-protected') 'past the 5 s of spawn protection the teleport protection still holds'

            $r = Say 'wanted-observed 0'
            Check ($r.ok -and $r.text -eq 'wanted 0') 'alice loses the cops'
            $mine = AwaitUi alice 'player.wanted' { $_.level -eq 0 }
            Check ($mine.reason -eq 'escaped') 'alice is told her stars are gone'
            $r = Say 'hurt 180'
            Check ($r.ok -and $r.text -eq 'health 20') 'alice is hurt from her 200 to 20'
            $r = Say 'use-item snack'
            Check (!$r.ok -and $r.text -eq 'in-combat') 'no item right after taking damage (item_combat_lock_s)'
            Start-Sleep -Milliseconds 2200
            $r = Say 'use-item snack'
            Check ($r.ok -and $r.text -eq 'snack used, 4 left') 'a snack heals from this life''s stock'
            $r = Say 'use-item snack'
            Check (!$r.ok -and $r.text -eq 'cooldown') 'snacks have a cooldown'
            $r = Say 'use-item cake'
            Check (!$r.ok -and $r.text -eq 'unknown-item') 'unknown items are refused'
            $regen = AwaitUi alice 'player.vitals' { $_.health -gt 90 -and $_.health -le 100 } 20000
            Check ($regen.health -gt 90 -and $regen.health -le 100) "the server regenerates alice's health after the delay, up to half of 200 (now $($regen.health))"
            $r = Say 'use-item armour'
            Check ($r.ok) 'armour from this life''s stock'

            # Melee between two players (fix 0.2.40): erin's punches on finn, within 2.5 m, as her game reports them.
            $finn = AwaitRemote erin finn
            $r = SayAs $erin erin 'combat-client 1'
            Check ($r.ok) 'erin takes part in combat'
            $punches = @()
            for ($i = 0; $i -lt 60 -and @($punches | Where-Object { $_.ok }).Count -lt 2; ++$i) {
                $punches += SayAs $erin erin "combat-hit $($finn.entity) $($finn.generation) 0 1 m"
                Start-Sleep -Milliseconds 350
            }
            $landed = @($punches | Where-Object { $_.ok })
            Check ($landed.Count -ge 2 -and $landed[0].text -eq 'hit 1') "erin's punches on finn land ($($landed.Count) of $($punches.Count) reports; the rest: $(@($punches | Where-Object { !$_.ok } | ForEach-Object text | Sort-Object -Unique) -join ', '))"
            $other = @($punches | Where-Object { !$_.ok -and $_.text -notin @('out-of-range', 'behind', 'too-fast') })
            Check ($other.Count -eq 0) "a punch is refused only for reach, facing or the swing recovery ($(@($other | ForEach-Object text) -join ', '))"
            $swing = @(Rows server | Where-Object { $_.event -eq 'combat_hit' -and $_.kind -eq 'm' })
            Check ($swing.Count -ge 2 -and @($swing | Where-Object { $_.distance_m -gt 3.5 }).Count -eq 0) "the server took the punches within reach (at $(@($swing | ForEach-Object { [math]::Round($_.distance_m, 2) }) -join ', ') m)"
            $hurt = AwaitUi finn 'player.damaged' { $_.cause -eq 'melee' }
            Check ($hurt.health_lost -eq 20 -and $hurt.source) 'finn loses the server''s 20 health per punch (10 punches from 200), attributed to erin'
            # 0.2.43: finn's game plays his side of the punch (a flinch towards erin's replica): the server names erin's
            # entity as finn is shown it. No damage rides on it.
            $struck = AwaitUi finn 'player.struck' { $_.kind -eq 'melee' }
            $erinAtFinn = AwaitRemote finn erin
            Check ($struck.entity -eq $erinAtFinn.entity) "finn is told of the punch, from erin's entity as he sees her ($($struck.entity), $($erinAtFinn.entity))"

            # NPC loot and death: a kill just before dying allows nothing after it.
            $r = Cash '300 9 1'
            Check ($r.ok -and $r.text -eq 'no loot') 'alice kills an NPC just before she dies'
            $r = Say 'vitals-observed 0'
            Check ($r.ok -and $r.text -eq 'died') 'the game''s own death is a death even with armour'
            $null = AwaitUi alice 'player.died' { $_.killer -eq '' }
            Check $true 'alice is told she died (no killer)'
            # Teleport protection after her respawn: the game's own damage is not taken and the game gets full health back.
            $null = AwaitUi alice 'player.protected' { $_.ms -eq 15000 } 15000
            Start-Sleep -Milliseconds 600
            $before = @(Ui alice 'player.vitals').Count
            $r = Say 'vitals-observed 300'
            Check ($r.ok -and $r.text -eq 'protected') "a fall right after the teleport costs no health ($($r.text))"
            $clock = [Diagnostics.Stopwatch]::StartNew()
            do { $v = @(Ui alice 'player.vitals'); if ($v.Count -gt $before) { break }; Start-Sleep -Milliseconds 100 } while ($clock.ElapsedMilliseconds -lt 5000)
            Check ($v.Count -gt $before -and $v[-1].health -eq 200) "and alice's game is given her full 200 health back ($($v[-1].health))"
            # Attacking ends one's own protection. Right after her respawn, while her 15 s protection surely holds (it used to
            # come after the loot steps below, which can take 15 s on a busy machine: then her protection had ended by
            # itself and the check failed). Bob respawned before her, so his protection ends first: shot until it lands.
            $clock = [Diagnostics.Stopwatch]::StartNew()
            do { $r = Say "combat-hit $e $g 0 1 f"; if ($r.ok) { break }; Start-Sleep -Milliseconds 400 } while ($r.text -eq 'victim-protected' -and $clock.ElapsedMilliseconds -lt 13000)
            Check ($r.ok -and $r.text -eq 'hit 1') "alice shoots bob (his own protection is over) ($($r.text))"
            $end = AwaitUi alice 'player.protected' { $_.ms -eq 0 } 5000
            Check ($end.reason -eq 'attacked') 'shooting ends alice''s protection'
            $r = Cash '250 9 1'
            Check ($r.ok -and $r.text -eq 'baseline') 'after her death and respawn the wallet is a new baseline'
            $r = Cash '350 9 1'
            Check ($r.ok -and $r.text -match '^ignored: no NPC kill') 'her own dropped cash picked up after the respawn is not loot (the kill before death allows nothing)'
            $resets = @(Rows server | Where-Object { $_.event -eq 'npc_loot_reset' } | ForEach-Object why)
            Check ($resets -contains 'death') "death resets the wallet baseline (npc_loot_reset: $($resets -join ', '))"
            # The loot float (0.2.42 fix, test 2026-12-16): a story wallet at the game's $20,000 cap never rose, so
            # no pickup was ever seen. The game module lowers it to $100 and reports its own count (the wallet plus what it
            # took out), so the lowering itself reports nothing; a raw drop only moves the baseline. The story cash is
            # never credited, and the pickup after a kill is.
            $r = Cash '20000 9 1'
            Check ($r.ok -and $r.text -match '^ignored: no NPC kill') 'a full story wallet (the game''s cap) is never credited'
            $r = Cash '100 9 1'
            Check ($r.ok -and $r.text -eq 'no loot') 'lowering it to the float is never credited'
            $null = Cash '100 10 1'
            $before = @(Ui alice 'wallet.changed')[-1].cash
            $r = Cash '160 10 1'
            Check ($r.ok -and $r.text -eq 'loot +60') 'the pickup after a kill raises the low wallet and is credited'
            $w = AwaitUi alice 'wallet.changed' { $_.cash -eq $before + 60 } 5000
            Check ($w) "her SixM cash goes up by the pickup (wallet.changed $before -> $($w.cash)), which the HUD shows"
            # [economy] game_wallet = "sync" (0.2.43, the Online preset): the game's own spends come out of her SixM cash,
            # each dollar once, never below 0; the first report of a game run is its baseline.
            $cash0 = @(Ui alice 'wallet.changed')[-1].cash
            $r = Say 'wallet-spend 5eed 0'
            Check ($r.ok -and $r.text -eq 'baseline') 'sync: the first spend report of a game run is its baseline'
            Start-Sleep -Milliseconds 250
            $r = Say 'wallet-spend 5eed 40'
            Check ($r.ok -and $r.text -eq 'charged 40') 'sync: a $40 spend in the game is charged to her SixM cash'
            $s1 = AwaitUi alice 'wallet.changed' { $_.cash -eq $cash0 - 40 } 5000
            Check ($s1) "sync: her SixM cash falls by the spend ($cash0 -> $($s1.cash))"
            Start-Sleep -Milliseconds 250
            $r = Say 'wallet-spend 5eed 40'
            Check ($r.ok -and $r.text -eq 'unchanged') 'sync: the same total again (a resend) is never charged twice'
            Start-Sleep -Milliseconds 250
            $over = 40 + ($cash0 - 40) + 5000
            $r = Say "wallet-spend 5eed $over"
            Check ($r.ok -and $r.text -eq "charged $($cash0 - 40)") 'sync: a spend above her cash takes only what there is'
            $s2 = AwaitUi alice 'wallet.changed' { $_.cash -eq 0 } 5000
            Check ($s2) 'sync: her cash is $0, never below, and the real cash is pushed back to her game'
            Start-Sleep -Milliseconds 250
            $r = Say 'wallet-spend 5eed zz'
            Check (!$r.ok) 'sync: a malformed spend report is refused'
            $alice.StandardInput.WriteLine('quit'); $alice.StandardInput.Flush()
            Check ($alice.WaitForExit(15000)) 'alice leaves'
            $erin.StandardInput.WriteLine('quit'); $erin.StandardInput.Flush()
            $null = $erin.WaitForExit(15000)
        } finally {
            if (!$alice.HasExited) { & taskkill /T /F /PID $alice.Id | Out-Null }
            if (!$erin.HasExited) { & taskkill /T /F /PID $erin.Id | Out-Null }
        }
        $c = AwaitUi alice 'player.combat' { $true }
        Check ($c.regen -eq $true) 'on the online profile the server regenerates (the game''s recharge goes off)'
        Check ($c.loot -eq $true) 'and credits NPC loot: the game keeps its wallet at the loot float (0.2.42 fix)'
        Check ($c.players_takedowns -eq $false -and $c.players_push -eq $false) 'SixM Online: only punches and kicks between players, nobody pushed over (players_takedowns / players_push false)'
        $places = AwaitUi alice 'world.places' { $true }
        Check ($places.open -eq $true) 'SixM Online opens the same places for every player ([world] open_places)'
        $rg = AwaitResults gail 4
        Check ($rg[2].ok -and $rg[2].text -eq 'alarm true') "a resource raises a player's wanted level (msix.combat.raise_wanted: $($rg[2].text))"
        Check ($rg[3].ok -and $rg[3].text -eq 'alarm true') 'a lower raise keeps the higher level'
        $w = AwaitUi gail 'player.wanted' { $_.level -eq 3 }
        Check ($w.source -eq 'shared' -and $w.origin -eq 'a test alarm') "her game is given the stars as a shared level with the label ($($w.source), $($w.origin))"
        Check (@(Ui gail 'player.wanted' | Where-Object { $_.level -ne 3 }).Count -eq 0) 'and never lowered'
        # S1: a server whose games do not show its health (no [ui] profile "online", like the hosting template): nobody
        # takes part, the game keeps its own recharge, and the server neither regenerates nor heals with items.
        Prepare "$run/plain"
        $plain = Get-Content "$run/plain/gameplay.toml" -Raw
        if ($plain -notmatch '(?m)^profile = "online"') { throw 'combat: the preset no longer sets the online profile' }
        Set-Content "$run/plain/gameplay.toml" ($plain -replace '(?m)^profile = "online"', 'profile = "freeroam"')
        $plainSrv = StartServer "$run/plain" plain 30000
        $null = Player $plainSrv.port dave dave @('pause 3000', 'combat-client 1', 'use-item snack', 'pause 2000') 9000
        $r = AwaitResults dave 2
        Check (!$r[0].ok -and $r[0].text -match 'not shown') "S1: without the online profile a client cannot take part in combat ($($r[0].text))"
        Check (!$r[1].ok -and $r[1].text -match 'unsupported') 'S1: nor heal with items'
        $c = AwaitUi dave 'player.combat' { $true }
        Check ($c.regen -eq $false) 'S1: the game keeps its own recharge (no server regeneration)'
        Check ($c.loot -eq $false) 'S1: no loot float where no client can report its wallet'
        # NPC loot limits are the character's npc-loot grants in the economy ledger: a server restart does not reset them,
        # and a reconnect starts with a baseline in which earlier kills allow nothing (audit 0.2.42).
        Prepare "$run/loot"
        $lt = Get-Content "$run/loot/gameplay.toml" -Raw
        if ($lt -notmatch 'max_per_hour = 10000') { throw 'combat: the preset no longer has [combat.loot] max_per_hour = 10000' }
        Set-Content "$run/loot/gameplay.toml" $lt.Replace('max_per_hour = 10000', 'max_per_hour = 150')
        function Join($proc, $name) {
            for ($i = 0; $i -lt 100; ++$i) { $r = SayAs $proc $name 'combat-client 1'; if ($r.ok) { return $r }; Start-Sleep -Milliseconds 200 }
            return $r
        }
        $lootSrv = StartServer "$run/loot" lootsrv 60000
        $gina = Interactive $lootSrv.port gina gina 50000
        try {
            function G($line, $wait = 1000) { Start-Sleep -Milliseconds $wait; return SayAs $gina gina "cash-observed $line" }
            $r = Join $gina gina
            Check ($r.ok) "gina takes part in combat ($($r.text))"
            $r = G '500 0 0' 0
            Check ($r.ok -and $r.text -eq 'baseline') 'gina''s first wallet is a baseline'
            $null = G '500 1 0'
            $r = G '600 1 0'
            Check ($r.ok -and $r.text -eq 'loot +100') 'her first pickup after a kill is credited'
            $null = G '600 2 0'
            $r = G '700 2 0'
            Check ($r.ok -and $r.text -eq 'loot +50') 'max_per_hour 150: only what is left of the hour'
            $null = G '700 3 0'
            $r = G '800 3 0'
            Check ($r.ok -and $r.text -eq 'loot limit reached') 'then nothing this hour'
            $gina.StandardInput.WriteLine('quit'); $gina.StandardInput.Flush()
            $null = $gina.WaitForExit(15000)
        } finally {
            if (!$gina.HasExited) { & taskkill /T /F /PID $gina.Id | Out-Null }
        }
        $lootSrv.process.Kill(); $lootSrv.process.WaitForExit()
        $lootSrv = StartServer "$run/loot" lootsrv2 40000
        $gina = Interactive $lootSrv.port gina gina2 30000
        try {
            function G($line, $wait = 1000) { Start-Sleep -Milliseconds $wait; return SayAs $gina gina2 "cash-observed $line" }
            $r = Join $gina gina2
            Check ($r.ok) 'gina reconnects to the restarted server'
            $r = G '800 3 0' 0
            Check ($r.ok -and $r.text -eq 'baseline') 'after a reconnect the wallet is a baseline'
            $r = G '900 3 0'
            Check ($r.ok -and $r.text -match '^ignored: no NPC kill') 'kills from before the reconnect allow nothing'
            $null = G '900 4 0'
            $r = G '1000 4 0'
            Check ($r.ok -and $r.text -eq 'loot limit reached') 'the hour''s limit holds across a server restart (the ledger''s npc-loot grants)'
            $gina.StandardInput.WriteLine('quit'); $gina.StandardInput.Flush()
            $null = $gina.WaitForExit(15000)
        } finally {
            if (!$gina.HasExited) { & taskkill /T /F /PID $gina.Id | Out-Null }
        }
        $capped = @(Rows lootsrv2 | Where-Object { $_.event -eq 'npc_loot' -and $_.outcome -eq 'capped' })
        Check ($capped.Count -eq 1) 'the restarted server logs the capped pickup (npc_loot capped)'
        $lootSrv.process.Kill(); $lootSrv.process.WaitForExit()
        # 0.2.49: a player with exactly $0 keeps what an NPC drops; once there is SixM cash a rise from 0 is that cash paid in.
        $lootSrv = StartServer "$run/loot" lootsrv3 60000
        $hugo = Interactive $lootSrv.port hugo hugo 50000
        try {
            function Hugo($line, $wait = 1000) { Start-Sleep -Milliseconds $wait; return SayAs $hugo hugo "cash-observed $line" }
            $r = Join $hugo hugo
            Check ($r.ok) 'hugo takes part in combat, without a dollar'
            $null = Hugo '0 0 0' 0
            $null = Hugo '0 1 0'
            $r = Hugo '40 1 0'
            Check ($r.text -match '^ignored: the wallet read 0') 'a wallet at 0 for two seconds may still be loading: no loot'
            $null = Hugo '0 1 0'
            $null = Hugo '0 2 0' 10500
            $r = Hugo '45 2 0'
            Check ($r.ok -and $r.text -eq 'loot +45') "the pickup after a kill with an empty pocket is credited ($($r.text))"
            $null = Hugo '0 2 0'
            $null = Hugo '0 3 0' 10500
            $r = Hugo '50 3 0'
            Check ($r.ok -and $r.text -match '^ignored: the wallet read 0') "with SixM cash a rise from 0 is not loot ($($r.text))"
            $hugo.StandardInput.WriteLine('quit'); $hugo.StandardInput.Flush()
            $null = $hugo.WaitForExit(15000)
        } finally {
            if (!$hugo.HasExited) { & taskkill /T /F /PID $hugo.Id | Out-Null }
        }
        $lootSrv.process.Kill(); $lootSrv.process.WaitForExit()
        Write-Output "ONLINE COMBAT PASSED evidence=$run"
        return
    }
    if ($Freeroam) {
        # Personal freeroam actions on the official preset: each acts on the caller and their own car only.
        Prepare "$run/data"
        $srv = StartServer "$run/data" server 40000
        $null = Player $srv.port alice alice @('pause 3000','heal-self','heal-self','spawncar ganado','repair-car','lock-car','unlock-car','chat hello everyone','players','pause 10500','spawncar buzzard','pause 1000','vehicle','getout','dv','pause 2000') 30000
        $null = Player $srv.port bob bob @('pause 6000','dv','repair-car','spawncar ganado','spawncar ganado','pause 2000') 20000
        Start-Sleep -Seconds 28
        $a = (Get-Content "$run/alice.jsonl" -Raw); $b = (Get-Content "$run/bob.jsonl" -Raw)
        Check ($a -match 'healed: ') 'heal restores your own health'
        Check ($a -match 'too-fast: wait before you heal') 'heal has a cooldown'
        Check ($a -match 'spawned ganado') 'spawncar spawns the approved Ganado'
        Check ($a -match 'repaired' -and $a -match '"locked' -and $a -match 'unlocked') 'repair, lock and unlock your own car'
        Check ($b -match 'not-found: you have no spawned car') 'another player cannot delete or repair your car'
        Check ($b -match 'too-fast: wait \d+ s before spawning') 'spawn cooldown stops rapid spawning (and says how long)'
        Check ($a -match 'spawned buzzard') 'any vehicle: a helicopter spawns too'
        Check ($b -match 'online.chat' -and $b -match 'hello everyone') 'lobby chat reaches the other player'
        Check ($a -match 'alice' -and $a -match 'bob' -and $a -match '"text":"[^"]*alice[^"]*bob' ) 'player list names everyone on the server'
        $fleet = @(Rows server | Where-Object { $_.event -eq 'vehicle_spawned' -or $_.event -eq 'vehicle' })
        Check (($a -split 'spawned ').Count -eq 3 -and $a -notmatch 'capacity: freeroam spawn limit') 'a new spawn replaces your previous vehicle (one each)'
        Write-Output 'ONLINE FREEROAM PASSED'
        return
    }
    if ($Load16) {
        # 16 stand-in players on the official Online preset for 30 s: capacity, tick rate, bandwidth and that every
        # client receives every other player (server side; what the game draws is a separate, in-game check).
        Prepare "$run/data"
        $srv = StartServer "$run/data" server 60000
        # 0.2.43 world-sync: -LoadPlayers 64 measures the Online preset's 64 (max_players); ctest runs 16.
        $names = 1..$LoadPlayers | ForEach-Object { 'p' + $_ }
        # -LoadStaggerMs: players join one after another (a live server's joins), all playing together for 30 s.
        $spread = [int]($LoadStaggerMs * $LoadPlayers)
        $i = 0
        foreach ($n in $names) {
            $null = Player $srv.port $n $n @("pause $(30000 + $spread - $i * $LoadStaggerMs)") (34000 + $spread)
            if ($LoadStaggerMs) { Start-Sleep -Milliseconds $LoadStaggerMs }
            ++$i
        }
        Start-Sleep -Milliseconds (36000 + [math]::Max(0, $spread - $i * $LoadStaggerMs))
        $stats = @(Rows server | Where-Object { $_.event -eq 'server_stats' -and $_.clients_playing -ge $LoadPlayers })
        Check ($stats.Count -ge 2) "server held $LoadPlayers playing clients"
        $last = $stats[-1]
        Check ($last.tick_hz -ge 19) "server tick rate with $LoadPlayers players: $([math]::Round($last.tick_hz,2)) Hz, mean $([math]::Round($last.tick_mean_us)) us per tick"
        $seen = foreach ($n in $names) { @(Rows $n | Where-Object event -eq remote | ForEach-Object entity | Sort-Object -Unique).Count }
        $others = [math]::Min($LoadPlayers - 1, 31)  # interest: 31 players nearest each viewer
        Check (($seen | Measure-Object -Minimum).Minimum -ge $others) "every client received $others other players (min $(($seen | Measure-Object -Minimum).Minimum))"
        $first = $stats[0]; $secs = ($last.uptime_ms - $first.uptime_ms) / 1000
        if ($secs -gt 0) { Write-Output ("  [info] server sent {0:N1} KB/s in total, {1:N1} KB/s per player; memory {2:N1} MB" -f (($last.bytes_sent - $first.bytes_sent)/1024/$secs), (($last.bytes_sent - $first.bytes_sent)/1024/$secs/$LoadPlayers), ($last.working_set_bytes/1MB)) }
        Write-Output 'ONLINE LOAD16 PASSED'
        return
    }
    if ($PlayerList) {
        # The Z player list (online.chat player-list via UI online.players.list): every player's name, the
        # round trip their own client reports ("ping <ms>" once the pong says ping_report) and voice state.
        Prepare "$run/data"
        $srv = StartServer "$run/data" server 40000
        $list = 'ui {"id":61,"method":"online.players.list"}'
        $null = Player $srv.port bob bob @('voice-state off','pause 14000') 16000
        $null = Player $srv.port alice alice @('pause 6500','voice-state talking','voice-state shout',$list,'pause 3500',$list,'players') 16000
        $r = AwaitResults alice 5
        Check ($r[0].ok -and $r[0].text -eq 'talking' -and !$r[1].ok -and $r[1].text -match 'invalid') 'voice-state sets your own state and refuses unknown ones'
        Check ((($r[2].text | ConvertFrom-Json).id -eq 61) -and $r[2].ok) 'online.players.list answers its request'
        $first = Reply $r[2]
        Check ($first.server -and $first.capacity -eq 64 -and $first.players.Count -eq 2) 'the list carries the server name, capacity and both players'
        $a = @($first.players | Where-Object name -eq 'alice')[0]; $b = @($first.players | Where-Object name -eq 'bob')[0]
        Check ($first.players[0].name -eq 'alice' -and $a.me -eq $true -and $b.me -eq $false) 'sorted by name; only your own row is marked as you'
        Check ($a.ping_ms -is [long] -or $a.ping_ms -is [int]) "alice's ping comes from her own client report ($($a.ping_ms) ms)"
        Check (($b.ping_ms -is [long] -or $b.ping_ms -is [int]) -and $b.ping_ms -ge 0 -and $b.ping_ms -lt 2000) "bob's ping is shown to alice ($($b.ping_ms) ms)"
        Check ($a.voice -eq 'talking' -and $b.voice -eq 'off') 'voice state: talking and off'
        $second = Reply $r[3]
        Check (@($second.players | Where-Object name -eq 'alice')[0].voice -eq 'on') 'talking lapses to on after 3 s without a repeat'
        Check ($r[4].ok -and $r[4].text -match 'alice' -and $r[4].text -match 'bob') 'the plain players command still lists names'
        Write-Output "PLAYER LIST PASSED evidence=$run"
        return
    }
    if ($Social) {
        # Name tags and emotes (online.social) on the official preset: the server's name tag setting reaches each game,
        # an emote reaches the player and the player next to them, the rate limit and the stop. Server state and the
        # events the clients receive; playing the scenario is the game module's (in-game check).
        Prepare "$run/data"
        # The slow stand-ins pace back and forth at 1.5 m/s by about 3 m: allowed here (a game player stands still).
        Add-Content "$run/data/gameplay.toml" "`n[resource_config.`"online.social`"]`nwalk_off_m = 5`nmax_speed_mps = 3`n"
        $srv = StartServer "$run/data" server 40000
        $dance = 'ui {"id":71,"method":"online.social.emote","params":{"emote":"dance"}}'
        $stop = 'ui {"id":72,"method":"online.social.stop"}'
        # Slow stand-ins (walking-marker, 1.5 m/s: under this test's max_speed_mps); carl runs at the normal 10 m/s and is refused.
        function Stander($port,$login,$name,$commands,$ms){
            $commands | Set-Content "$run/$name.commands" -Encoding Ascii
            Launch $Client @('--port',$port,'--login',"synthetic:$login",'--adapter','walking-marker','--commands-file',(Quote "$run/$name.commands"),'--duration-ms',"$ms") $name
        }
        $null = Stander $srv.port bob bob @('pause 14000') 16000
        $null = Stander $srv.port alice alice @('pause 6000',$dance,$dance,'emote smoke','pause 1700','emote moonwalk',$stop,'emotes','nametags') 14000
        $null = Player $srv.port carl carl @('pause 6000','emote dance') 9000
        $r = AwaitResults alice 7
        Check ($r[0].ok -and (Reply $r[0]).emote -eq 'dance' -and (Reply $r[0]).nearby -eq 2) 'online.social.emote plays the dance, for the two players nearby'
        Check (!$r[1].ok -and $r[1].text -match 'too-fast' -and !$r[2].ok -and $r[2].text -match 'too-fast') 'a second request at once is rate limited (method and command)'
        Check (!$r[3].ok -and $r[3].text -match 'unknown') 'an emote the server does not have is refused'
        Check ($r[4].ok -and (Reply $r[4]).stopped -eq $true) 'online.social.stop ends it'
        Check ($r[5].ok -and $r[5].text -match 'dance_techno' -and $r[5].text -match 'drink') 'emotes lists the server''s emotes'
        $mine = AwaitUi alice 'online.emote' {$_.emote -eq 'dance'}
        $theirs = AwaitUi bob 'online.emote' {$_.emote -eq 'dance'}
        Check ($mine.self -eq $true -and $theirs.self -eq $false -and $mine.entity -and $mine.entity -eq $theirs.entity -and $mine.serial -eq $theirs.serial) 'alice plays it on herself; bob sees it on alice''s entity'
        Check ($theirs.scenario -match '^[0-9A-F]{8}$' -and $theirs.duration_ms -eq 0) 'the scenario hash and "until stopped" go to the games'
        $end = AwaitUi bob 'online.emote.stop' {$_.serial -eq $theirs.serial}
        Check ($end.entity -eq $theirs.entity -and $end.self -eq $false) 'bob is told it ended'
        $tags = AwaitUi bob 'online.nametags' {$true}
        Check ($tags.enabled -eq $true -and $tags.distance -eq 50) 'the server''s name tag setting reached bob''s game on entry'
        Check (@(Ui alice 'online.nametags').Count -ge 2) 'nametags sends it again'
        $c = AwaitResults carl 1
        Check (!$c[0].ok -and $c[0].text -match 'stand still') 'a player who walks is refused'
        Write-Output "SOCIAL PASSED evidence=$run"
        return
    }
    if ($Pool) {
        # Pool (online.pool) on the official preset with the real online.activities ledger: alice's game reports a table
        # where the stand-ins pace (x 0..20 m: the radii are widened) (discovery), bob takes the second seat, then both clients send every shot and report (the server
        # takes the shooter's and refuses the other's), so the match runs the same whoever breaks: a miss, the solids
        # and the 8. The winner gets $250 and 40 RP, the loser $50 and 10 RP, once each, from online.activities.
        Prepare "$run/data"
        Add-Content -LiteralPath "$run/data/gameplay.toml" -Value "`n[resource_config.`"online.pool`"]`nmin_shots_for_reward = 3`nmin_match_s = 0`njoin_radius_m = 30.0`nleave_radius_m = 60.0`n"
        $srv = StartServer "$run/data" server 60000
        $pos = (0..15 | ForEach-Object { '{0:0.0},{1:0.0}' -f (-0.8 + ($_ % 8) * 0.2), (-0.3 + [math]::Floor($_ / 8) * 0.3) }) -join ','
        $join = 'ui {"id":61,"method":"online.pool.join","params":{"x":10.0,"y":0.0,"z":0.0,"heading":90.0,"model":"prop_am_pool_table_01a"}}'
        function Shot($n,$pocketed,$first){
            @("ui {""id"":62,""method"":""online.pool.strike"",""params"":{""serial"":$n,""angle"":30,""power"":0.6}}",'pause 900',
              "ui {""id"":63,""method"":""online.pool.result"",""params"":{""serial"":$n,""pocketed"":[$pocketed],""first_hit"":$first,""pos"":[$pos]}}",'pause 900')
        }
        $shots = @(Shot 1 '' 1) + @(Shot 2 '1,2,3,4,5,6,7' 1) + @(Shot 3 '8' 8)
        $null = Player $srv.port alice alice (@('pause 1500',$join,'pause 2500') + $shots + @('pause 2500',$ui.profile,'ui {"id":64,"method":"online.pool.get"}')) 30000
        $null = Player $srv.port bob bob (@('pause 2500',$join,'pause 1500') + $shots + @('pause 2500',$ui.profile)) 30000
        $ra = AwaitResults alice 9 45000
        $rb = AwaitResults bob 8 45000
        Check ($ra[0].ok -and (Reply $ra[0]).state -eq 'waiting') "online.pool.join: alice's game finds a table where she stands; she waits ($($ra[0].text))"
        Check ($rb[0].ok -and (Reply $rb[0]).state -eq 'playing') "bob takes the second seat: the match starts ($($rb[0].text))"
        foreach ($i in 1..6) {
            $one = @($ra[$i], $rb[$i] | Where-Object ok).Count
            Check ($one -eq 1) "step $i (strike or report) is taken from the shooter only"
        }
        $endA = AwaitUi alice 'online.pool.match' {$_.state -eq 'ended'} 20000
        Check ($endA.reason -eq 'eight' -and $endA.winner -in 1,2) "the match ends on the 8 ($($endA.text))"
        $winner = if ($endA.winner -eq $endA.you) {'alice'} else {'bob'}
        $loser = if ($winner -eq 'alice') {'bob'} else {'alice'}
        Check (@(Ui $winner 'online.notify' | Where-Object {$_.text -eq '~g~+$250~s~  ~b~+40 RP~s~'}).Count -eq 1) "online.activities pays the winner ($winner) once: `$250 and 40 RP"
        Check (@(Ui $loser 'online.notify' | Where-Object {$_.text -eq '~g~+$50~s~  ~b~+10 RP~s~'}).Count -eq 1) "and the loser ($loser) once: `$50 and 10 RP"
        $pw = Reply $(if ($winner -eq 'alice') {$ra[7]} else {$rb[7]})
        Check ($pw.cash -eq 250 -and $pw.rp -eq 40) "the winner's profile: `$250 and 40 RP"
        $match = @(Ui bob 'online.pool.match' | Where-Object {$_.state -eq 'playing' -and $_.phase -eq 'aiming' -and -not $_.rack})[0]
        Check ($match -and @($match.pos).Count -eq 32 -and $match.table.key -eq '85D0327384C390FC') 'online.pool.match carries the layout and the table model to both games'
        Check (@(Ui alice 'online.blips' | Where-Object {$_.layer -eq 'pool' -and @($_.blips).Count -ge 1}).Count -ge 1) 'the found table is on the map (online.blips layer pool)'
        Check ((Reply $ra[8]).tables[0].model -eq 'prop_am_pool_table_01a') 'online.pool.get lists the table'
        Write-Output "ONLINE POOL PASSED evidence=$run"
        return
    }
    if ($Missions) {
        # Co-op missions (online.missions) on the official preset with the real online.activities ledger: a lobby, the
        # ready step through chat commands and the F8 UI methods, two packages and the drop-off, server-paid rewards to
        # both players, cleanup, then the cooldown on a second run. Poses come from test.pose (stand-in clients).
        Prepare "$run/data" -TestResources
        $srv = StartServer "$run/data" server 60000
        $list = 'ui {"id":51,"method":"online.missions.list"}'
        $null = Player $srv.port alice alice @('pause 1500','tp 3000 0 0','mission start t-sweep',$list,'pause 2500','mission ready','pause 3500',
            'walk 3040 0 0 8','pause 6000','walk 3040 30 0 8','pause 5000','walk 3000 0 0 8','pause 9000',$ui.profile,
            'mission start t-sweep','pause 1500','mission leave') 36000
        $null = Player $srv.port bob bob @('pause 1500','tp 3001 0 0','pause 1200','ui {"id":52,"method":"online.missions.start","params":{"mission_id":"t-sweep"}}',
            'pause 1800','ui {"id":53,"method":"online.missions.ready"}','pause 3500','walk 3036 0 0 8','pause 5000','walk 3000 0 0 8',
            'pause 14000',$ui.profile) 34000
        # Results in order (pauses have none): alice tp, start, list, ready, 3 walks, profile, start, leave;
        # bob tp, start, ready, 2 walks, profile.
        $ra = AwaitResults alice 10 45000
        $rb = AwaitResults bob 6 45000
        Check ($ra[1].ok -and $ra[1].text -match 'Test Sweep lobby: 1/2') 'mission start opens a lobby (1/2 players)'
        $page = Reply $ra[2]
        $row = @($page.missions | Where-Object id -eq 't-sweep')[0]
        # bob may already have walked into the start area and joined: then the lobby is full (2/2).
        Check ($row.state -in @('lobby','full') -and $row.joined -and $row.max_players -eq 2 -and $page.current.id -eq 't-sweep') 'UI online.missions.list: the F8 page sees the lobby you are in'
        Check ($rb[1].ok -and (Reply $rb[1]).current.players -eq 2) 'UI online.missions.start joins the open lobby (2/2)'
        Check ($rb[2].ok -and (Reply $rb[2]).text -match 'Ready') 'UI online.missions.ready marks you ready'
        $passA = AwaitUi alice 'online.notify' {$_.text -match 'MISSION PASSED'} 30000
        $passB = AwaitUi bob 'online.notify' {$_.text -match 'MISSION PASSED'} 30000
        Check ($passA -and $passB) 'both players pass the mission'
        $endA = @(Ui alice 'online.mission.ended')[0]
        Check ($endA.result -eq 'passed' -and $endA.team -eq 2 -and $endA.cash -eq 3000 -and $endA.rp -eq 400) 'online.mission.ended: passed, team of two, the full reward'
        Check (@(Ui alice 'online.notify' | Where-Object text -match 'collected a package').Count -eq 2) 'each package is collected once'
        Check (@(Ui bob 'online.notify' | Where-Object {$_.text -eq '~g~+$3,000~s~  ~b~+400 RP~s~'}).Count -eq 1) 'online.activities pays bob once ($3000, 400 RP)'
        $pa = Reply $ra[7]
        Check ($pa.cash -eq 3000 -and $pa.rp -eq 400) "alice's profile: `$3000 and 400 RP from the mission"
        $pb = Reply $rb[5]
        Check ($pb.cash -eq 3000 -and $pb.rp -eq 400) "bob's profile: `$3000 and 400 RP from the mission"
        $objectives = @(Ui alice 'online.objective')
        Check ($objectives.Count -ge 3 -and $objectives[-1].text -eq '') 'objective lines while running; cleared at the end'
        $layers = @(Ui alice 'online.blips' | Where-Object layer -eq 'mission')
        Check ($layers.Count -ge 2 -and @($layers[0].blips).Count -eq 2 -and @($layers[-1].blips | Where-Object kind -ne 'none').Count -eq 0) 'objective blips while running; cleared at the end'
        Check (@(Ui alice 'online.blips' | Where-Object layer -eq 'missions').Count -ge 1) 'mission start blips after login'
        Check ($ra[8].ok -and @(Ui alice 'online.notify' | Where-Object text -match 'No reward this time: cooldown').Count -eq 1) 'a second run: the cooldown is announced in the lobby'
        Check ($ra[9].ok -and $ra[9].text -match 'left') 'mission leave'
        Check (@(Logs server 'mission	t-sweep.*passed: cash	3000').Count -eq 2) 'the server logs each payout'
        Write-Output "ONLINE MISSIONS PASSED evidence=$run"
        return
    }
    if ($CharacterJoin) {
        Prepare "$run/data"
        $srv = StartServer "$run/data" server
        $seen=@()
        foreach($login in 'alex12','alex34','123456','alex34'){
            $name="join-$($seen.Count)"
            $p=Player $srv.port $login $name @('pause 200','characters','pause 300') 1800
            $null=AwaitEvent $name active
            $rows=AwaitResults $name 1 6000
            Check ($rows[0].ok -and ![string]::IsNullOrWhiteSpace($rows[0].text)) 'client can read its character'
            $seen+=$rows[0].text
            if(!$p.WaitForExit(5000)){throw 'join client did not exit'}
        }
        Check ($seen[0] -ne $seen[1] -and $seen[1] -ceq $seen[3]) 'colliding usernames get distinct characters, reconnect keeps the same one'
        Check (@(Rows server | Where-Object { $_.event -eq 'login' -and $_.character }).Count -eq 4) 'the official server selected a character for every login'
        $limit=[DateTime]::UtcNow.AddSeconds(4)
        do {
            $ends=@(Rows server | Where-Object { $_.event -eq 'cleanup' -and $_.session -gt 0 })
            if ($ends.Count -eq 4) {break}
            Start-Sleep -Milliseconds 60
        } while ([DateTime]::UtcNow -lt $limit)
        Check ($ends.Count -eq 4) 'four character sessions cleaned up'
        foreach ($end in $ends) {
            Check ($end.graceful -and $end.cause -ceq 'client_bye' -and $end.end -ceq 'quit' -and $end.reject_reason -eq 0) 'clean disconnect identified'
            Check ($end.connected_ms -gt 0 -and $null -ne $end.last_rx_age_ms -and $end.last_rx_age_ms -le $end.connected_ms) 'receive age bounded by connection duration'
        }
        # A local fixture exiting without a bye must not be labelled a clean
        # quit, a client crash, or a server kick. TCP/TLS teardown varies by OS.
        $abrupt=Player $srv.port alex12 abrupt @('pause 20000') 22000
        $sid=(AwaitEvent abrupt active).session
        Check ($sid -gt 0) 'abrupt fixture has a session'
        $abrupt.Kill()
        $abrupt.WaitForExit()
        $limit=[DateTime]::UtcNow.AddSeconds(5)
        do {
            $lost=@(Rows server | Where-Object { $_.event -eq 'cleanup' -and $_.session -eq $sid })
            if ($lost.Count) {break}
            Start-Sleep -Milliseconds 60
        } while ([DateTime]::UtcNow -lt $limit)
        Check ($lost.Count -eq 1 -and !$lost[0].graceful -and $lost[0].end -ceq 'stopped' -and $lost[0].reject_reason -eq 0 -and
               $lost[0].cause -in 'transport_ended','receive_error','flush_error','tick_flush_error') 'abrupt disconnect identified without guessing crash or kick'
        Write-Output "CHARACTER JOIN PASSED evidence=$run"
        return
    }
    if ($CurrentSessionOnly) {
        Prepare "$run/data"
        $srv = StartServer "$run/data" server
        $current = 'ui {"id":41,"method":"online.sessions.current"}'
        $observer = Player $srv.port alice alice @('pause 20000') 22000
        $observerId = (AwaitEvent alice active).session
        $spoof = 'ui {"id":44,"method":"online.sessions.current","params":{"session":"' + $observerId + '"}}'
        $reader = Player $srv.port bob bob @('pause 650', $ui.session, $current, 'session-solo', $spoof) 6000
        $responses = AwaitResults bob 4
        $listing = Reply $responses[0]
        $public = Reply $responses[1]
        $solo = Reply $responses[3]
        Check (($responses[1].text | ConvertFrom-Json).id -eq 41 -and $responses[1].ok) 'Current Session acknowledgement matches its request'
        Check ($public.server -and $public.server -ceq $listing.server -and $public.capacity -eq $listing.capacity -and $public.realm -ceq $listing.realm) 'snapshot carries the connected server listing'
        Check ($public.players -eq 2 -and $public.room.mode -ceq 'public' -and $public.room.players -eq 2) 'two connected players in the public room'
        Check (($responses[3].text | ConvertFrom-Json).id -eq 44 -and $solo.players -eq 2 -and $solo.room.players -eq 1 -and $solo.room.mode -ceq 'solo') 'server count stays two and a forged session parameter cannot select another room'
        Write-Output "CURRENT SESSION PASSED evidence=$run"
        return
    }
    Write-Output 'phase 1: official realm, a multiplayer foot trial with stand-in clients'
    Prepare "$run/data" -TestResources -Vehicles
    $srv=StartServer "$run/data" server 120000
    $port=$srv.port
    Check (@(Logs server 'progression on').Count -ge 1) 'online.progression: official realm, progression on'
    # Everyone runs at 10 m/s (a foot trial allows 15). Alice runs straight and wins; Bob skips
    # checkpoint 2, comes back for it and is second; Carol teleports to the finish (refused) and
    # leaves; Dave disconnects mid-race.
    $alice=Player $port alice alice @($ui.session,$ui.profile,'t-send online.test_ok','t-send hud.fake','t-send-nobody','pause 1500','tp 1000 0 0','race join t1','pause 8500',
        'walk 1080 0 0 10','pause 10500',$ui.profile) 32000
    $bob=Player $port bob bob @('online-profile','pause 1500','tp 1001 0 0','race join t1','pause 8500',
        'walk 1020 0 0 10','pause 2200','walk 1040 15 0 10','pause 2700','walk 1060 0 0 10','pause 2700','walk 1040 0 0 10','pause 2200',
        'walk 1060 0 0 10','pause 2200','walk 1080 0 0 10','pause 3000',$ui.profile) 38000
    $carol=Player $port carol carol @('online-profile','pause 1500','tp 999 0 0','race join t1','pause 8800','tp 1080 0 0','pause 1500','race respawn','pause 300','race leave','pause 500',$ui.profile) 20000
    $late=Player $port late late @('tp 1060 0 0','pause 1600','race join t1','pause 8600','tp 1000 0 0','pause 700','race leave') 14000
    $dave=Player $port dave dave @('online-profile','pause 1500','tp 1000 1 0','race join t1','pause 8800','walk 1020 1 0 10','pause 2500','t-send online.world_ambient') 15500

    $r=AwaitResults alice 6
    $sess=Reply $r[0]
    Check ($sess.realm -eq 'official' -and $sess.profile -eq 'online' -and $sess.capacity -eq 64) 'UI online.session: server, realm and the online profile'
    $p0=Reply $r[1]
    Check ($p0.progression -and $p0.rank -eq 1 -and $p0.rp -eq 0 -and $p0.schema -eq 1 -and $p0.cash -eq 0) 'UI online.profile: a new character has a schema 1 profile at rank 1, 0 RP'
    Check ($r[2].text -match '^sent true') 'msix.ui.send: an online.* event is sent'
    Check ($r[3].text -match '^refused .*online') 'msix.ui.send refuses a name outside online.'
    Check ($r[4].text -match '^refused .*not-found') 'msix.ui.send refuses an unknown session'
    $raw=@(UiRaw alice 'online.test_ok')
    Check ($raw.Count -eq 1 -and $raw[0].script -eq $true -and $raw[0].data.text -eq 'test') 'the online event reaches the player as a script UI event'
    $login=@(Ui alice 'online.rank.changed' | Where-Object reason -eq 'login')
    Check ($login.Count -ge 1 -and $login[0].rank -eq 1 -and $login[0].gained -eq 0 -and $login[0].next_rank_rp -eq 400) 'online.rank.changed after login (reason login, gained 0)'
    $obj=@(Ui alice 'online.objective')
    Check ($obj.Count -ge 1 -and $obj[0].text -eq '' -and $null -eq $obj[0].x) 'after login: no objective and no GPS destination (no race until the player chooses one)'
    Check (@(Ui alice 'online.notify' | Where-Object {$_.text -match 'race marker on the map'}).Count -eq 1) 'after login: one hint pointing to the native race markers'

    $lobby=AwaitUi alice 'online.race.lobby' {$_.race_id -eq 't1'}
    Check ($lobby.mode -eq 'foot' -and $lobby.max_players -eq 6)'race join joins the trial lobby (online.race.lobby, mode foot; 0.2.43: a start area alone never joins)'
    $null=AwaitUi alice 'online.race.countdown' {$_.seconds -eq 0}
    $cd=@(Ui alice 'online.race.countdown' | ForEach-Object seconds)
    Check (($cd -join ',') -eq '3,2,1,0') 'countdown 3, 2, 1, 0'
    $first=AwaitUi alice 'online.race.checkpoint' {$_.index -eq 1}
    Check ($first.total -eq 4 -and $first.next.x -eq 1020 -and $first.after.x -eq 1040 -and $first.laps -eq 1) 'online.race.checkpoint at the start: next and after'

    $fin=AwaitUi alice 'online.race.finished' {$true} 30000
    Check ($fin.position -eq 1 -and $fin.cash -eq 1000 -and $fin.rp -eq 500 -and $fin.time_ms -gt 4000) 'Alice finishes first: $1000 and 500 RP'
    $last=@(UiRaw alice 'online.race.checkpoint')[-1]
    Check ($null -eq $last.data.next -and $last.data.PSObject.Properties.Name -contains 'next' -and $last.data.index -eq 4) 'the last checkpoint event has next = null'
    $bfin=AwaitUi bob 'online.race.finished' {$true} 30000
    Check ($bfin.position -eq 2 -and $bfin.cash -eq 600 -and $bfin.rp -eq 300) 'Bob finishes second: $600 and 300 RP'
    $bcp=@(Ui bob 'online.race.checkpoint' | ForEach-Object index)
    Check (($bcp -join ',') -eq '1,2,3,4,4') "skipped checkpoint 2 does not count; the order is kept (Bob's indices $($bcp -join ','))"
    $pos=@(Ui alice 'online.race.position')
    Check ($pos.Count -ge 4 -and ($pos | Where-Object {$_.position -ge 1 -and $_.racers -ge 2}).Count -eq $pos.Count) 'online.race.position about twice a second'
    $ended=AwaitUi alice 'online.race.ended' {$_.race_id -eq 't1'}
    Check ($ended.reason -eq 'finished') 'online.race.ended finished'
    $final=@(Ui alice 'online.race.results' | Where-Object final)
    Check ($final.Count -eq 1 -and $final[0].rows.Count -ge 2 -and $final[0].rows[0].position -eq 1 -and $final[0].rows[0].time_ms -eq $fin.time_ms -and $final[0].rows[1].position -eq 2) 'online.race.results: the final table, winner first with the finish time'
    $null=AwaitUi bob 'online.race.ended' {$_.reason -eq 'finished'}

    $lateRoute=@(Ui late 'online.objective' | Where-Object text -match 'Return to the .*start')
    Check ($lateRoute.Count -eq 1 -and $lateRoute[0].x -eq 1000 -and @(Ui late 'online.race.checkpoint').Count -eq 1) 'joining away from the start waits for an observed return before publishing checkpoint one'
    $ccp=@(Ui carol 'online.race.checkpoint' | ForEach-Object index)
    Check (($ccp -join ',') -eq '1') "teleport-speed jump refused: no checkpoint counted for Carol ($($ccp -join ','))"
    Check (@(Logs server 'pose refused').Count -ge 1) 'the refused pose is logged'
    Check (@(Ui carol 'online.notify' | Where-Object text -match 'too fast').Count -eq 1) 'Carol gets one warning notification'
    $cend=AwaitUi carol 'online.race.ended' {$true}
    Check ($cend.reason -eq 'left') 'leaving mid-race: online.race.ended left'
    $cr=AwaitResults carol 7
    $crs=@(Ui carol 'online.race.respawn')
    Check ($cr[2].ok -and $cr[4].ok -and $crs.Count -eq 1 -and $crs[0].x -eq 1000 -and $crs[0].y -eq 0 -and $crs[0].heading -eq 90) 'race respawn: back to the start line, facing checkpoint 1 (online.race.respawn)'
    Check ($cr[5].ok -and (Reply $cr[6]).rp -eq 0 -and (Reply $cr[6]).cash -eq 0) 'Carol left: no reward'
    $dcp=@(Ui dave 'online.race.checkpoint' | ForEach-Object index)
    Check (($dcp -join ',') -eq '1,2') "Dave reached checkpoint 1 before disconnecting ($($dcp -join ','))"
    $clock=[Diagnostics.Stopwatch]::StartNew()
    while(!@(Logs server 'left:\tdisconnected').Count -and $clock.ElapsedMilliseconds -lt 20000){Start-Sleep -Milliseconds 200}
    Check (@(Logs server 'left:\tdisconnected').Count -ge 1) 'Dave disconnecting mid-race leaves the activity cleanly'

    $r=AwaitResults alice 9
    $pa=Reply $r[8]
    Check ($pa.rank -eq 2 -and $pa.rp -eq 500 -and $pa.cash -eq 1000 -and $pa.stats.races_finished -eq 1 -and $pa.stats.races_won -eq 1 -and $pa.stats.races_started -eq 1 -and $pa.best_ms.t1 -gt 0) 'Alice: rank 2, 500 RP, $1000, stats and best time'
    $rc=@(Ui alice 'online.rank.changed' | Where-Object reason -eq 'activity race.foot')
    Check ($rc.Count -eq 1 -and $rc[0].rank -eq 2 -and $rc[0].gained -eq 500 -and $rc[0].rank_rp -eq 400) 'online.rank.changed after the grant (rank 2, gained 500)'
    Check (@(Logs server 'RANKUP\tonline.progression').Count -eq 1) 'the online.rank_up resource event reaches other resources'
    Check (@(Logs server 'rp grant.*reason:\tactivity race.foot\tsource:\tonline.activities').Count -ge 2) 'each RP grant records its reason and source'
    $notes=@(Ui alice 'online.notify' | ForEach-Object text)
    Check ($notes -contains 'Welcome to ~b~SixM Online~s~' -and $notes -contains '~g~+$1,000~s~  ~b~+500 RP~s~' -and $notes -contains '~b~Rank up~s~  rank 2') 'online.notify: joined, reward, rank up (colour-coded)'
    $r=AwaitResults bob 10
    $pb=Reply $r[9]
    Check ($pb.rank -eq 1 -and $pb.rp -eq 300 -and $pb.cash -eq 600 -and $pb.stats.races_won -eq 0) 'Bob: 300 RP, $600'
    foreach($c in $alice,$bob,$carol,$dave){Check ($c.WaitForExit(40000)) 'client finished'}
    Check (@(Results dave | Where-Object {$_.text -match '^refused .*restricted: ambient snapshots'}).Count -eq 1) 'generic UI resources cannot publish elected-host snapshots'

    Write-Output 'phase 2: rewards are idempotent; invalid completions are refused; the profile persists across reconnects'
    $a2=Player $port alice alice2 @($ui.profile,'t-trial','pause 2500','t-finish-stranger','t-finish','t-finish','t-complete','t-complete','t-open',$ui.profile) 9000
    $r=AwaitResults alice2 9
    $p=Reply $r[0]
    Check ($p.rp -eq 500 -and $p.rank -eq 2 -and $p.stats.races_won -eq 1 -and $p.last_session_at -ge $pa.last_session_at) 'profile and RP persist across a reconnect'
    Check ($r[2].text -match '^refused .*not a participant') 'a completion for a non-participant is refused'
    Check ($r[3].ok -and $r[3].text -eq 'position 1 cash 100 rp 50 duplicate false') 'an activity finish pays once'
    Check ($r[4].ok -and $r[4].text -eq 'position 1 cash 0 rp 0 duplicate true') 'a repeated finish pays nothing (ledger)'
    Check ($r[5].text -match '^completed finished 1' -and $r[6].text -match '^completed finished 1') 'a repeated completion returns the same result'
    Check ($r[7].text -match '^refused .*not running') 'a completion before the activity runs is refused'
    Check ((Reply $r[8]).cash -eq 1100 -and (Reply $r[8]).rp -eq 550) 'balances: paid exactly once'
    Check ($a2.WaitForExit(20000)) 'alice2 finished'
    $a3=Player $port alice alice3 @('t-finish','t-complete',$ui.profile,$ui.list,'ui {"id":9,"method":"online.activities.join","params":{"instance_id":"nope"}}') 5000
    $r=AwaitResults alice3 5
    Check ($r[0].ok -and $r[0].text -match 'duplicate true') 'reconnect, then finish again: nothing paid'
    Check ((Reply $r[2]).cash -eq 1100 -and (Reply $r[2]).rp -eq 550) 'reconnect, then complete: balances unchanged'
    $list=(Reply $r[3]).instances
    Check (@($list | Where-Object key -eq 't1').Count -eq 1 -and @($list | Where-Object key -eq 'v1').Count -eq 1) 'UI online.activities.list offers the open trial and vehicle race'
    Check (!$r[4].ok -and $r[4].text -match 'not_found') 'UI online.activities.join of an unknown instance is refused'
    Check ($a3.WaitForExit(20000)) 'alice3 finished'

    Write-Output 'phase 3: per-mode speed: a vehicle race accepts car speeds a foot trial refuses'
    $recover=Player $port recover recover @('t-trial interrupted','pause 2500','t-finish','t-finish','t-finish','t-complete',$ui.profile) 6500
    $e=Player $port erin erin @('tp -2000 0 0','race join v1','pause 7800','walk -1600 0 0 60','pause 8000',$ui.profile) 22000
    $efin=AwaitUi erin 'online.race.finished' {$true} 30000
    Check ($efin.position -eq 1 -and $efin.cash -eq 2000) 'a vehicle race at 60 m/s is accepted (vehicle mode)'
    $elob=@(Ui erin 'online.race.lobby')[0]
    Check ($elob.mode -eq 'vehicle') 'online.race.lobby carries mode vehicle'
    Check ($e.WaitForExit(30000)) 'erin finished'
    Check ($efin.rp -eq 100 -and @(Ui erin 'online.race.finished').Count -eq 1 -and @(Logs server 'finish of.*fixture: interrupted after RP write').Count -ge 1) 'race retries an interrupted crossing and delivers one finish receipt'
    $r=AwaitResults recover 6
    Check (!$r[1].ok -and $r[1].text -match 'fixture: interrupted after RP write') 'RP attribute persisted before the injected interruption'
    Check ($r[2].ok -and $r[2].text -eq 'position 1 cash 100 rp 37 duplicate false') 'same finisher resumes the pending award with its original place and amounts'
    Check ($r[3].ok -and $r[3].text -eq 'position 1 cash 0 rp 0 duplicate true') 'interrupted reward is sealed against replay'
    Check ($r[4].ok -and $r[4].text -eq 'completed finished 1' -and (Reply $r[5]).cash -eq 100 -and (Reply $r[5]).rp -eq 37 -and (Reply $r[5]).activities.'test.trial' -eq 1) 'replayed finish pays once, records one finish and finalises the instance'
    $interrupted=Player $port resumed beforeRestart @('t-trial interrupted','pause 2500','t-finish') 15000
    $r=AwaitResults beforeRestart 2
    Check (!$r[1].ok -and $r[1].text -match 'fixture: interrupted after RP write') 'a second reward is pending when the server is stopped'
    $srv.process.Kill(); $srv.process.WaitForExit()
    $restarted=StartServer "$run/data" server-restarted 20000
    $resumed=Player $restarted.port resumed afterRestart @($ui.profile) 3000
    $r=AwaitResults afterRestart 1
    $p=Reply $r[0]
    Check ($p.cash -eq 100 -and $p.rp -eq 37 -and $p.activities.'test.trial' -eq 1) 'after a process restart and login, the pending finish is recorded and both balances remain exact'
    $restarted.process.Kill(); $restarted.process.WaitForExit()

    Write-Output 'phase 4: an official realm refuses to start with sandbox.freeroam installed'
    Prepare "$run/data-sandbox" -Sandbox
    $s=Launch $Server @('--port','0','--data',(Quote "$run/data-sandbox"),'--run-ms','15000') 'server-sandbox'
    Check ($s.WaitForExit(20000)) 'the server stopped by itself'
    $refused=@(Rows server-sandbox | Where-Object event -eq online_realm_refused)
    Check ($s.ExitCode -eq 1 -and $refused.Count -eq 1 -and $refused[0].error -match 'refuses resource sandbox.freeroam') 'official realm refused: sandbox.freeroam named in the log'
    Check (@(Rows server-sandbox | Where-Object event -eq gameplay_ready).Count -eq 0) 'no official world was opened'

    Write-Output 'phase 5: the same resources on a community server: sandbox allowed, no progression'
    Prepare "$run/data-community" -realm community -Sandbox
    $srv=StartServer "$run/data-community" server-community 30000
    $f=Player $srv.port frank frank @('cash','online-profile',$ui.session) 4000
    $r=AwaitResults frank 3
    Check ($r[0].ok -and $r[0].text -eq 'granted 1000 USD') 'sandbox cash still works on a community server'
    Check ((Reply $r[2]).realm -eq '' -and $r[1].ok) 'community server: no realm'
    Check (@(Ui frank 'online.rank.changed').Count -eq 0) 'community server: no rank events'
    Check ($f.WaitForExit(20000)) 'frank finished'
    $srv.process.Kill(); $srv.process.WaitForExit()

    Write-Output 'phase 6: the online preset as shipped (synthetic logins only)'
    Prepare "$run/data-preset"
    $srv=StartServer "$run/data-preset" server-preset 110000
    $g=Player $srv.port gina gina @('race list','activities','sandbox','world-ambient 0/0') 4000
    $r=AwaitResults gina 4
    $profile=@(Rows gina | Where-Object {$_.event -eq 'notice' -and $_.text -match '"name":"ui.profile"'} | ForEach-Object {($_.text | ConvertFrom-Json).data})
    Check ($profile.Count -eq 1 -and $profile[0].profile -eq 'online' -and $profile[0].hud_modules.Count -eq 0 -and ($profile[0].resources -join ',') -eq 'hud,notifications,chat,players') 'official Online offers session status, notifications and lobby chat; no F6 menu (Online is native) and no F8 overlay page (F8 is the in-game SixM Menu)'
    Check ($r[0].text -like 'marina-dash (on foot, Marina Dash, 0.3 km): *' -and (@('marina-loop','north-sprint','west-straight','marina-northside','southern-highway') | Where-Object { $r[0].text -notmatch "(^|; )$_ \(vehicle, " }).Count -eq 0) 'the preset offers the six races (0.2.42: vehicle races too), each with its length and description'
    Check (!$r[2].ok -and $r[2].text -match 'unknown command') 'no sandbox actions on the official preset'
    Check (!$r[3].ok -and $r[3].text -match 'disabled') 'ambient mirroring is off in the shipped preset'
    Check ($g.WaitForExit(20000)) 'gina finished'

    Write-Output 'phase 7: sessions on one server: invite-only, invitation, accept, solo'
    $bob=Player $srv.port bob bob @('pause 6000','ui {"id":1,"method":"online.sessions.get"}','ui {"id":2,"method":"online.sessions.solo"}','ui {"id":3,"method":"online.sessions.accept"}','pause 1500','ui {"id":4,"method":"online.sessions.accept"}','pause 5000','ui {"id":5,"method":"online.sessions.get"}') 19000
    $bobSession=[string](AwaitEvent bob active).session
    $alice=Player $srv.port alice alice @('ui {"id":1,"method":"online.sessions.invite_only"}','pause 1200',('ui {"id":2,"method":"online.sessions.invite","params":{"session":"'+$bobSession+'"}}'),'pause 7800','ui {"id":3,"method":"online.sessions.get"}','pause 1200','ui {"id":4,"method":"online.sessions.solo"}','ui {"id":5,"method":"online.sessions.invite","params":{"session":"'+$bobSession+'"}}') 16000
    $ra=AwaitResults alice 5
    $rb=AwaitResults bob 5
    Check ((Reply $ra[0]).mode -eq 'invite_only') 'alice starts an invite-only session'
    Check ($ra[1].ok -and @(Ui bob 'online.notify' | Where-Object {$_.text -match 'invited you'}).Count -eq 1) 'bob is told about the invitation'
    Check ((Reply $rb[0]).invites.Count -eq 1 -and !$rb[2].ok -and $rb[3].ok -and (Reply $rb[3]).mode -eq 'invite_only' -and !((Reply $rb[3]).invites | Where-Object host)) 'rate-limited accept retains the invitation until placement succeeds'
    Check ((Reply $rb[4]).mode -eq 'public') 'the guest returns to public when the host leaves the party'
    Check (@((Reply $ra[2]).players).Count -eq 1) 'alice sees one player with her'
    Check ((Reply $ra[3]).mode -eq 'solo' -and !$ra[4].ok) 'alice goes solo; a solo player cannot invite'
    Check ($alice.WaitForExit(30000) -and $bob.WaitForExit(30000)) 'alice and bob finished'

    # Use two independent clients and the actual server catalogue. A solo racer may use
    # the same course but must never join the public race by guessing its instance ID.
    $public=Player $srv.port publicr publicr @('pause 1200','ui {"id":1,"method":"online.activities.list"}') 8000
    $catalogue=Reply (AwaitResults publicr 1)[0]
    $publicRace=@($catalogue.instances | Where-Object key -eq 'marina-dash')[0].instance_id
    Check (!!$publicRace) 'public player has a marina race lobby'
    $private=Player $srv.port solor solor @('session-solo','pause 1500',("activity-join "+$publicRace),'ui {"id":1,"method":"online.activities.list"}','race join marina-dash','pause 1300','session-public','ui {"id":2,"method":"online.activities.list"}') 7500
    $rr=AwaitResults solor 6
    $soloLobbies=(Reply $rr[2]).instances
    Check (!$rr[1].ok -and $rr[1].text -match 'another session' -and $soloLobbies.instance_id -notcontains $publicRace -and $rr[3].ok) 'solo racer sees and joins only the solo course'
    # Either the activity tick removes the racer or the race tick closes its empty solo scope first.
    $null=AwaitUi solor 'online.race.ended' {$_.race_id -eq 'marina-dash' -and $_.reason -in @('left','cancelled')}
    $returned = @((Reply $rr[5]).instances | Where-Object key -eq 'marina-dash')
    Check ($returned.Count -eq 1 -and $returned[0].instance_id -eq $publicRace -and !$returned[0].joined) 'the returned player sees the public course without membership in the closed solo race'
    Check ($rr[4].ok -and $private.WaitForExit(15000) -and $public.WaitForExit(15000)) 'switching worlds removes the racer from the old lobby'

    # Drop the host transport while the guest is still connected. Suspension forgets
    # the host's instance immediately, so the guest must return to the public world.
    $guest=Player $srv.port guest guest @('pause 3200','session-accept','pause 4000','online-session') 9500
    $guestSession=[string](AwaitEvent guest active).session
    $party=Player $srv.port hostloss hostloss @('session-invite-only','pause 1200',("session-invite "+$guestSession)) 15000
    $joined=AwaitResults guest 1
    Check ($joined[0].ok -and $joined[0].text -match 'invite_only') 'guest entered before the host transport loss'
    $party.Kill()
    $party.WaitForExit()
    $finished=AwaitResults guest 2
    Check ($finished[1].ok -and $finished[1].text -match 'public' -and @(Ui guest 'online.notify' | Where-Object text -match 'host left').Count -eq 1) 'an interrupted host returns its guest to public exactly once'
    Check ($guest.WaitForExit(15000)) 'guest finished after suspension'

    Write-Output 'phase 8: homes: a starter apartment, moving, home spawn off and on, a route home'
    $carl=Player $srv.port carl carl @('ui {"id":1,"method":"online.home.get"}','ui {"id":2,"method":"online.home.move","params":{"home_id":"banner-hotel"}}','ui {"id":3,"method":"online.home.spawn","params":{"enabled":false}}','ui {"id":4,"method":"online.home.spawn","params":{"enabled":true}}','ui {"id":5,"method":"online.home.route"}','ui {"id":6,"method":"online.home.move","params":{"home_id":"nowhere"}}') 8000
    $rc=AwaitResults carl 6
    $h=Reply $rc[0]
    # Two free Y Hotel doors and the paid Starlet Motel room have measured interiors.
    Check ($h.home.id -in 'rico-huxley','banner-hotel' -and $h.spawn_at_home -and (@(@($h.apartments | Where-Object {$_.available}).id | Sort-Object) -join ',') -eq 'banner-hotel,rico-huxley,starlet-motel' -and @($h.apartments).Count -eq 8 -and @($h.apartments | Where-Object {$_.area -and $_.tier -and $_.price_text -match '^(Free|\$[0-9,]+)$'}).Count -eq 8) 'the list names every apartment (area, tier, price: Free or a dollar amount). The two free starters and Starlet are available, and a new character starts at a free home'
    Check ((Reply $rc[1]).home.id -eq 'banner-hotel') 'carl moves to the Y Hotel east doors home (banner-hotel)'
    Check (!(Reply $rc[2]).spawn_at_home -and (Reply $rc[3]).spawn_at_home) 'home spawn off and on again'
    $route=@(Ui carl 'online.objective' | Where-Object {$_.text -match 'your ~y~home~s~'})
    Check ($route.Count -eq 1 -and $route[0].source -eq 'home' -and [math]::Abs($route[0].x - 1998.29) -lt 0.01) 'a route home: the objective carries the home entrance for the GPS'
    Check (!$rc[5].ok) 'an unknown apartment is refused'
    Check (@(Ui carl 'online.notify' | Where-Object {$_.text -match '^Your apartment: '}).Count -eq 1) 'carl is told which apartment is his'
    Check ($carl.WaitForExit(20000)) 'carl finished'

    Write-Output 'phase 8b: the character creator: no look yet, choose a person, back to the story character, refusals'
    $dana=Player $srv.port dana dana @('ui {"id":1,"method":"online.creator.get"}','ui {"id":2,"method":"online.creator.set","params":{"model":"a_f_y_aa_streetwear_casual_mixed_mid_00","fat":-35,"muscle":250}}','pause 2500','ui {"id":3,"method":"online.creator.set","params":{"model":"a_c_dog_00"}}','ui {"id":4,"method":"online.creator.reset"}','ui {"id":5,"method":"online.creator.get"}') 9000
    $rd=AwaitResults dana 5
    $g=Reply $rd[0]
    Check (!$g.saved -and $g.people -eq 1018 -and $g.male -eq 613 -and $g.female -eq 405 -and $g.look.model -eq '' -and $g.changed_ms -eq 0) 'a new character has no look yet and 1,018 people to choose from'
    $s=Reply $rd[1]
    Check ($s.saved -and $s.look.model -eq 'a_f_y_aa_streetwear_casual_mixed_mid_00' -and $s.look.body -eq 'female' -and $s.look.model_key -match '^[0-9A-F]{16}$') 'dana becomes a person of the catalogue'
    $nowMs=[DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
    Check ($s.changed_ms -gt ($nowMs - 120000) -and $s.changed_ms -le ($nowMs + 1000)) 'the look carries when it changed (Unix ms), so an older local look file does not undo it'
    Check (@(Ui dana 'online.look' | Where-Object {$_.model -eq 'a_f_y_aa_streetwear_casual_mixed_mid_00' -and $_.model_key -eq $s.look.model_key}).Count -eq 1) 'her game is told the person and its model key'
    Check ($s.look.shape.fat -eq -35 -and $s.look.shape.muscle -eq 100) 'her body shape is kept with the look, muscle clamped to 100'
    Check (@(Ui dana 'online.look' | Where-Object {$_.shape.fat -eq -35 -and $_.shape.muscle -eq 100}).Count -eq 1) 'and her game is told it'
    Check (!$rd[2].ok) 'a model outside the catalogue is refused'
    Check ((Reply $rd[3]).story -and (Reply $rd[4]).saved -and (Reply $rd[4]).look.model -eq '') 'back to the story character, kept'
    Check ($dana.WaitForExit(20000)) 'dana finished'

    Write-Output 'phase 8c: a game may show one of the creator''s people only as the look its character saved (runtime-model)'
    Prepare "$run/data-looks"
    $srv=StartServer "$run/data-looks" server-looks 40000
    $A='ag_tss_player02_f_00'; $B='a_m_y_aa_streetwear_casual_mixed_mid_00'
    # One player on a fresh server: its character's first activation is 1.
    $fay=Player $srv.port fay fay @('pause 1500',"runtime-model 1 $A",('ui {"id":1,"method":"online.creator.set","params":{"model":"'+$A+'"}}'),'pause 500',
        "runtime-model 1 $B","runtime-model 1 $A",'pause 1700','runtime-model 1 lucia','pause 2600','ui {"id":2,"method":"online.creator.reset"}','pause 500',
        "runtime-model 1 $A",'pause 1700','runtime-model 1 jason') 14000
    $rf8=AwaitResults fay 8
    Check (!$rf8[0].ok -and $rf8[1].ok) 'without a saved look, the game cannot show one of the creator''s people'
    Check (!$rf8[2].ok -and $rf8[3].ok) 'with a saved look, only that person: another of the creator''s people is refused'
    Check ($rf8[4].ok) 'the story character stays accepted'
    Check ($rf8[5].ok -and !$rf8[6].ok -and $rf8[7].ok) 'back to the story character: the person is refused again, the story character accepted'
    Check ($fay.WaitForExit(20000)) 'fay finished'

    Write-Output 'phase 9: shared world: one world host per area relays its pedestrians and traffic'
    Prepare "$run/data-ambient" -Ambient
    $srv=StartServer "$run/data-ambient" server-ambient 30000
    $ped='p1A.6B13B6B43F959856,5.00,1.00,0.00,90.0,1.2'
    $car='v2B.323EA959DAF6D5C,7.00,3.00,0.00,0.0,8.0'
    $amb="world-ambient 1/1 $ped $car"
    $wanted='world-ambient 1/1w2 v3C.323EA959DAF6D5C.6B13B6B43F959856,10.00,0.00,0.00,180.0,22.0'
    $fiona=Player $srv.port fiona fiona @('pause 2000',$amb,'pause 4000',$amb,'pause 3500',$amb,'pause 1200') 13500
    # Measure continuity directly after the valid sample. After a full second a vehicle
    # legitimately has a 100 m allowance, so two unrelated rejected requests must follow it.
    $gus=Player $srv.port gus gus @('pause 3000',$amb,'pause 1500',$wanted,'pause 350',$wanted.Replace('10.00','110.00'),'pause 350',($wanted.Replace('v3C','v4D')+' '+$ped),
        'pause 350','world-ambient 1/1w2 x1.2,1,2,3,4,5','pause 350',"world-ambient 1/1 $ped $ped",'pause 350',$amb.Replace('5.00','900.00'),
        'pause 350',$amb.Replace('323EA959DAF6D5C','FF'),'pause 350',"world-ambient 2/2 $ped",'pause 350',"world-ambient 1/1 $car $($car.Replace('v2B','v2C'))") 11000
    $rf=AwaitResults fiona 3
    $rg=AwaitResults gus 10
    Check ($rf[0].ok -and (($rf[0].text -replace '"','') -match 'host')) 'the first player in the area becomes its world host'
    Check ($rg[0].ok -and (($rg[0].text -replace '"','') -match 'mirror')) 'a player who sees the host mirrors it'
    $seen=@(Ui gus 'online.world_ambient')
    Check ($seen.Count -ge 1 -and @($seen[0].items).Count -eq 2 -and $seen[0].items[0] -like 'p1A.*') "the host's pedestrians and traffic reach the mirror"
    Check ($rg[1].ok -and (($rg[1].text -replace '"','') -match 'host')) 'a wanted player takes over as host of its area (police follow the criminal)'
    Check ($rf[1].ok -and (($rf[1].text -replace '"','') -match 'mirror')) 'the old host then mirrors the wanted player'
    $fromGus=@(Ui fiona 'online.world_ambient' | Where-Object {$_.items -like 'v3C.*'})
    Check ($fromGus.Count -ge 1 -and $fromGus[0].items[0] -like 'v3C.323EA959DAF6D5C.6B13B6B43F959856,*') "the wanted host's car arrives with its driver"
    Check (!$rg[2].ok -and $rg[2].text -match 'continuity') 'a retained identity cannot jump 100 metres'
    Check (!$rg[3].ok -and $rg[3].text -match 'creation budget') 'rotating every handle cannot initiate new creations at the snapshot rate'
    Check (!$rg[4].ok) 'a malformed ambient entity is refused'
    foreach($i in 5..9){Check (!$rg[$i].ok -and $rg[$i].text -match 'invalid') "invalid observation $i refused (duplicate, radius, catalogue, multipart, vehicle budget)"}
    Check ($rf[2].ok -and $rf[2].text -eq 'host') 'a stale host loses its lease even while its connection is open'
    Check ($fromGus[0].generation -and $seen[0].generation -and $fromGus[0].generation -ne $seen[0].generation) 'a takeover uses a fresh host generation'
    Check (@(Ui fiona 'online.world_ambient' | Where-Object {$_.generation -eq $fromGus[0].generation -and @($_.items).Count -eq 0}).Count -ge 1) 'loss of the elected host withdraws its published population'
    Check ($fiona.WaitForExit(20000) -and $gus.WaitForExit(20000)) 'fiona and gus finished'
    # A previously assigned home whose street door is withdrawn (0.2.42 in-game test: a Bam1 Condos owner had no door
    # anywhere): its owner is moved once to an apartment that has one, and told.
    $legacy="$run/data-legacy-home"
    Prepare $legacy
    $homesFile="$legacy/resources/online.homes/config.toml"
    $current=[IO.File]::ReadAllText($homesFile)
    # The old server: every street door known, Bam1 Condos not withdrawn, no prices yet (before 0.2.43) and no inside
    # measured, so every apartment with a door could be chosen there (0.2.43: Bam1 has no interior of its own building).
    [IO.File]::WriteAllText($homesFile,$current.Replace('exterior_spawn = false','exterior_spawn = true').Replace('offered = false','offered = true').Replace('measured = true','measured = false').Replace('price = 210000','price = 0'))
    $old=StartServer $legacy server-legacy-home 9000
    $p=Player $old.port owner1 legacy1 @('ui {"id":1,"method":"online.home.move","params":{"home_id":"bam1-condos"}}') 2000
    $before=AwaitResults legacy1 1
    Check ((Reply $before[0]).home.id -eq 'bam1-condos') 'legacy owner has Bam1 Condos'
    Check ($old.process.WaitForExit(20000)) 'legacy server stopped before changing catalogue'
    [IO.File]::WriteAllText($homesFile,$current)
    $new=StartServer $legacy server-qualified-home 15000
    $p=Player $new.port owner1 legacy2 @('ui {"id":1,"method":"online.home.get"}','ui {"id":2,"method":"online.home.spawn","params":{"enabled":true}}','ui {"id":3,"method":"online.home.move","params":{"home_id":"banner-hotel"}}','ui {"id":4,"method":"online.home.spawn","params":{"enabled":true}}') 3000
    $after=AwaitResults legacy2 4
    $saved=Reply $after[0]
    Check ($saved.home.id -in 'rico-huxley','banner-hotel' -and $saved.home.moved_from -eq 'Bam1 Condos' -and $saved.home.exterior_spawn_available -and $saved.spawn_at_home -and $after[1].ok) 'an apartment whose street door was withdrawn: its owner is moved to a starter apartment with a door'
    Check (@(Ui legacy2 'online.notify' | Where-Object {$_.text -match '^Your apartment moved to .*: the old one has no way in yet'}).Count -eq 1) 'and told once'
    $moved=Reply $after[2]
    Check ($moved.home.id -eq 'banner-hotel' -and $moved.spawn_at_home -and $moved.home.exterior_spawn_available -and (Reply $after[3]).spawn_at_home) 'moving to another apartment still works'
    Write-Output "ONLINE PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){try{$p.Kill()}catch{};$p.WaitForExit()};$p.Dispose()}
}
