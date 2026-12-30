param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client)
# People who drive for a script (docs/developers/NPC_DRIVERS.md) end to end, on a server whose own street is off: a
# resource spawns a car with a driver near the players and sends it 100 m away through msix.npcs. One client's game runs it,
# the other sees it; the first leaves and the second drives on with the same order; the resource hears "arrived", reads
# where the car is and sends it 1 km on: it waits where nobody is near any more. A client that does not know drivers (0.2.48) is sent nothing.
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-drivers-'+[guid]::NewGuid().ToString('N'))
$data=Join-Path $root data
[void][IO.Directory]::CreateDirectory($data)
foreach($item in 'gameplay.toml','server.toml','resources','runtime-capabilities.json'){
    Copy-Item (Join-Path (Split-Path $Server) "data/$item") $data -Recurse
}
$cfg=[IO.File]::ReadAllText("$data/gameplay.toml")
$on=[Text.RegularExpressions.Regex]::Replace($cfg,'(?ms)^\[population\]\r?\nenabled = false.*?(?=^\[|\z)',"[population]`nenabled = false`ndrivers = 4`n`n")
if($on -eq $cfg){throw "The test data has no [population] enabled = false"}
$on=[Text.RegularExpressions.Regex]::Replace($on,'(?m)^\[grants\]\r?\n',"[grants]`n""test.drivers"" = [""sixm.npcs"", ""timers""]`n")
[IO.File]::WriteAllText("$data/gameplay.toml",$on)
$res=Join-Path $data 'resources/test.drivers'
[void][IO.Directory]::CreateDirectory($res)
[IO.File]::WriteAllText("$res/resource.toml",@'
[resource]
id = "test.drivers"
name = "Drivers test"
version = "1.0.0"
description = "A person who drives for a script"
scripts = ["main.lua"]
permissions = ["sixm.npcs", "timers"]
'@)
[IO.File]::WriteAllText("$res/main.lua",@'
local car
local function say(what)
  local d = msix.npcs.drivers({entity = car})[1]
  msix.log.info(string.format("driver-test %s x=%d order=%s owner=%s", what, math.floor(d.x), d.order, d.owner == "" and "0" or d.owner))
end
msix.timer.after(500, function()
  -- A wrong call says what is wrong and makes nothing.
  local made = pcall(msix.npcs.spawn, {vehicle = "65A46D35B8A9CFAD", model = "2D0764B63AE0CB7E", x = 125, y = -45, z = 32, order = "to"})
  car = msix.npcs.spawn({vehicle = "65A46D35B8A9CFAD", model = "2D0764B63AE0CB7E", x = 125, y = -45, z = 32, heading = 90,
                         order = "to", to = {x = 225, y = -45, z = 32}, speed = 10, style = "careful"})
  msix.log.info("driver-test spawned " .. car .. " refused " .. tostring(not made) .. " count " .. #msix.npcs.drivers())
end)
msix.on("npcs.driver", function(e)
  if e.entity ~= car or e.resource ~= "test.drivers" then return end
  say(e.what)
  msix.npcs.drive({entity = car, order = "to", to = {x = 1225, y = -45, z = 32}, speed = 40, style = "fast"})
end)
msix.timer.every(1000, function() if car then say("at") end end)
'@)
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
    $s=Launch $Server "--bind 127.0.0.1 --port 0 --run-ms 32000 --world-id 17 --spawn-x 120 --spawn-y -45 --spawn-z 32 --data ""$data""" server $false
    for($i=0;$i -lt 200;$i++){
        $listen=Rows server | Where-Object event -eq listen
        if($listen -or $s.HasExited){break}; Start-Sleep -Milliseconds 50
    }
    if(!$listen){throw "Missing listener: $(Get-Content "$root/server.err" -Raw) ($root)"}
    if(!(Rows server | Where-Object { $_.event -eq 'npc_drivers' -and $_.max -eq 4 })){throw "Drivers are not on ($root)"}
    if(Rows server | Where-Object { $_.event -eq 'population' -and $_.enabled }){throw "The street is on ($root)"}
    $common="--port $($listen.port) --shared-world 1 --login-stdin 1"
    $a=Launch $Client "$common --npc-drivers 1 --duration-ms 6000" pa $true
    WaitActive pa
    for($i=0;$i -lt 100 -and !(Rows pa | Where-Object { $_.event -eq 'npc' -and $_.role -eq 'owner' });$i++){ Start-Sleep -Milliseconds 50 }
    $b=Launch $Client "$common --npc-drivers 1 --duration-ms 24000" pb $true
    $l=Launch $Client "$common --population 1 --traffic 1 --duration-ms 12000" legacy $true
    foreach($p in $a,$b,$l){ if(!$p.WaitForExit(40000) -or $p.ExitCode -ne 0){ throw "A client failed ($root)" } }
    if(!$s.WaitForExit(40000)){throw "Server did not stop ($root)"}
    $log=Get-Content "$root/server.log","$root/server.err" -Raw | Out-String
    if($log -notmatch 'driver-test spawned (\d+) refused true count 1'){throw "The resource made no driver ($root)"}
    $car=$Matches[1]
    $owners=@([regex]::Matches($log,'driver-test at x=\d+ order=to owner=([1-9]\d*)') | ForEach-Object { $_.Groups[1].Value } | Select-Object -Unique)
    if($owners.Count -ne 2){throw "The car was not run by both games in turn: $($owners -join ',') ($root)"}
    if(!(Rows pa | Where-Object { $_.event -eq 'npc' -and [string]$_.entity -eq $car -and $_.role -eq 'owner' })){throw "pa did not run it first ($root)"}
    if(!(Rows pb | Where-Object { $_.event -eq 'npc' -and [string]$_.entity -eq $car -and $_.role -eq 'replica' })){throw "pb did not see it while pa ran it ($root)"}
    if(!(Rows pb | Where-Object { $_.event -eq 'npc_role' -and [string]$_.entity -eq $car -and $_.role -eq 'owner' })){throw "pb never took it over ($root)"}
    if(!(Rows pb | Where-Object { $_.event -eq 'drive_order' -and [string]$_.entity -eq $car -and $_.x -eq 225 })){throw "pb was not told where it goes ($root)"}
    $arrived=@([regex]::Matches($log,'driver-test arrived x=(\d+) order=stop'))
    if($arrived.Count -ne 1 -or [int]$arrived[0].Groups[1].Value -lt 205 -or [int]$arrived[0].Groups[1].Value -gt 230){throw "It did not arrive once at 225 ($root)"}
    # Its next place is 1 km off and the players stand still: with nobody near it waits where it was.
    $at=@([regex]::Matches($log,'driver-test at x=(\d+) order=to owner=(\d+)') | Select-Object -Last 3)
    if($at[-1].Groups[2].Value -ne '0'){throw "Somebody 200 m away still runs it ($root)"}
    if($at[0].Groups[1].Value -ne $at[-1].Groups[1].Value -or [int]$at[-1].Groups[1].Value -lt 300 -or [int]$at[-1].Groups[1].Value -gt 420){throw "It does not wait where nobody is near: x=$($at[-1].Groups[1].Value) ($root)"}
    if(@(Rows legacy | Where-Object { $_.event -like 'npc*' -or $_.event -like 'car*' -or $_.event -eq 'drive_order' }).Count){throw "The client without the bit was sent the car ($root)"}
    if(!(Rows legacy | Where-Object event -eq active)){throw "The legacy client never joined ($root)"}
    $final=Rows server | Where-Object final | Select-Object -Last 1
    if(!$final -or $final.protocol_errors_total){throw "Protocol errors or unclean shutdown ($root)"}
    Write-Output "PASS: car $car driven to a place by two games in turn (same order), arrived once, waits where nobody is near, legacy untouched. Evidence $root"
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}
