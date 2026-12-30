param([string]$Server,[string]$Client)
# 0.2.43 starter weapons on a real server with the Online preset's [spawn] starter_weapons and stand-in clients: the
# capability is granted only to a client that asks, the notice player.starter_weapons comes on joining and again after a
# respawn (a new serial), a client that did not ask (an older one) gets nothing, a server without [spawn] (every server
# but SixM Online's) gives nothing, and a bad [spawn] stops the server with a reason. The game side (the SixM Menu's gives) is tests/starter_weapons_tests.cpp. Prints STARTER WEAPONS PASSED.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-starter-weapons-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$source=Split-Path $PSScriptRoot
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Quote($s){'"'+$s+'"'}
function Launch($exe,$arguments,$name){
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle;$processes.Add($p);return $p
}
function Text($path){
    if(!(Test-Path $path)){return ''}
    $fs=[IO.File]::Open($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
    try{return [string](New-Object IO.StreamReader($fs)).ReadToEnd()}finally{$fs.Dispose()}
}
function Rows($name){
    $text=Text "$run/$name.jsonl"
    $end=$text.LastIndexOf([char]10)
    if($end -lt 0){return @()}
    @($text.Substring(0,$end).Split("`n") | ForEach-Object {$_.TrimEnd("`r")} | Where-Object {$_.StartsWith('{')} | ForEach-Object {$_ | ConvertFrom-Json})
}
function Check($value,$why){if(!$value){throw "FAILED: $why (evidence $run)"};Write-Output "  [ ok ] $why"}
function AwaitEvent($name,$event,$ms=30000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function Ui($name,$event){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text -match ('"name":"'+[regex]::Escape($event)+'"')} | ForEach-Object {($_.text | ConvertFrom-Json).data})}
function AwaitUi($name,$event,$test,$ms=30000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$hit=@(Ui $name $event | Where-Object $test);if($hit.Count){return $hit[-1]};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing a matching $event (evidence $run)"
}

# A data directory from the Online preset (as tests/online.ps1): the built server's data, the preset's tomls with
# synthetic logins, gameplay.lifecycle for quick respawns and a test resource with a "kill" command.
function Prepare($dir,[string]$spawn=''){
    Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $dir
    if(Test-Path "$dir/state"){Remove-Item -Recurse -Force "$dir/state"}
    foreach($rp in 'gameplay.banking','gameplay.jobs','gameplay.shops','gameplay.apartments'){Remove-Item -Recurse -Force "$dir/resources/$rp"}
    Copy-Item -Recurse (Join-Path $source 'server/examples/gameplay.lifecycle') "$dir/resources/"
    Set-Content "$dir/resources/gameplay.lifecycle/config.toml" "respawn_delay_ms = 1500`nspawn_point = `"spawn.default`"`n"
    Copy-Item (Join-Path $source 'server/presets/online/server.toml') "$dir/server.toml" -Force
    Copy-Item (Join-Path $source 'server/presets/online/vehicle-catalogue.json') "$dir/vehicle-catalogue.json" -Force
    New-Item -ItemType Directory "$dir/resources/test.starter" | Out-Null
    Set-Content "$dir/resources/test.starter/resource.toml" "[resource]`nid = `"test.starter`"`nversion = `"1.0.0`"`nscripts = [`"main.lua`"]`npermissions = [`"vitals.manage`", `"commands.register`"]`n[dependencies]`n`"gameplay.characters`" = `"^2.0`"`n"
    Set-Content "$dir/resources/test.starter/main.lua" @'
msix.commands.register("kill", "kill <session>", function(args)
  local c = msix.resources.call("gameplay.characters", "character_of", args[1])
  return "health " .. msix.players.damage({character_id = c, amount = 100000, cause = "test"}).health
end)
'@
    $toml=Get-Content (Join-Path $source 'server/presets/online/gameplay.toml') -Raw
    if($toml -notmatch '\[spawn\]\r?\nstarter_weapons = \[\{weapon = "0x5875B5DC", ammo = 120, components = \[\]\}\]'){throw 'the Online preset no longer gives the starter pistol (without components: final review #7)'}
    $toml=$toml.Replace('authentication = "sixm"','authentication = "synthetic"').Replace('"chat", "players"]','"chat", "players", "kill"]')
    $toml=$toml.Replace("[grants]`r`n","[grants]`r`n`"test.starter`" = [`"vitals.manage`", `"commands.register`"]`r`n").Replace("[grants]`n","[grants]`n`"test.starter`" = [`"vitals.manage`", `"commands.register`"]`n")
    if($spawn){$toml=[regex]::Replace($toml,'(?m)^\[spawn\]\r?\nstarter_weapons = .*$',$spawn)}
    if($toml -notmatch '"kill"' -or $toml -notmatch 'test.starter'){throw 'the preset no longer has the expected commands and grants'}
    Set-Content "$dir/gameplay.toml" $toml
}
function Player($port,$login,$name,$commands,$ms,[string[]]$extra=@()){
    $commands | Set-Content "$run/$name.commands" -Encoding Ascii
    Launch $Client (@('--port',$port,'--login',"synthetic:$login",'--commands-file',(Quote "$run/$name.commands"),'--duration-ms',"$ms")+$extra) $name
}

try{
    Prepare "$run/data"
    $srv=Launch $Server @('--port','0','--data',(Quote "$run/data"),'--run-ms','60000') server
    $null=AwaitEvent server gameplay_ready
    Check (@(Rows server | Where-Object event -eq resource_failed).Count -eq 0) 'the server started every resource with the Online preset''s [spawn]'
    $port=(AwaitEvent server listen).port
    $alice=Player $port alice alice @('pause 4000','kill','pause 12000') 20000 @('--starter-weapons','1')
    $bob=Player $port bob bob @('pause 4000','kill','pause 12000') 20000
    $join=AwaitUi alice 'player.starter_weapons' {$_.reason -eq 'join'}
    $w=@($join.weapons)
    Check ($join.serial -eq 1 -and $w.Count -eq 1 -and $w[0].hash -eq 1484109276 -and $w[0].ammo -eq 120 -and $w[0].weapon -eq '0x5875B5DC' -and
           @($w[0].components).Count -eq 0) 'alice joins: serial 1, the Klose K17 (0x5875B5DC) with 120 rounds and no components (experimental, off in the preset)'
    $null=AwaitUi alice 'player.respawned' {$true}
    $again=AwaitUi alice 'player.starter_weapons' {$_.reason -eq 'respawn'}
    Check ($again.serial -eq 2 -and @($again.weapons).Count -eq 1) 'after her death and respawn: serial 2, the same list (the game gives it only if it was taken)'
    $null=AwaitUi bob 'player.respawned' {$true}
    Check (@(Ui bob 'player.starter_weapons').Count -eq 0) 'bob''s client did not ask (an older client): no notice, no error'
    $admits=@(Rows server | Where-Object event -eq admit)
    Check (@($admits | Where-Object {$_.caps -match '(^|,)starter-weapons(,|$)'}).Count -eq 1 -and $admits.Count -eq 2) 'the capability is granted to the client that asked, and only to it'
    Check ($alice.WaitForExit(30000) -and $bob.WaitForExit(30000)) 'both clients finished'
    Check (@(Ui alice 'player.starter_weapons').Count -eq 2) 'exactly one notice per occasion'

    # Every other server: no [spawn], nothing given (the client still hears an empty list, so its game knows).
    Prepare "$run/off" '# no [spawn]'
    if((Get-Content "$run/off/gameplay.toml" -Raw) -match 'starter_weapons ='){throw 'off: [spawn] still there'}
    $off=Launch $Server @('--port','0','--data',(Quote "$run/off"),'--run-ms','30000') server-off
    $null=AwaitEvent server-off gameplay_ready
    $carol=Player (AwaitEvent server-off listen).port carol carol @('pause 3000') 6000 @('--starter-weapons','1')
    $none=AwaitUi carol 'player.starter_weapons' {$_.reason -eq 'join'}
    Check ($none.serial -eq 1 -and @($none.weapons).Count -eq 0) 'a server without [spawn] (off by default): an empty list, nothing given'
    Check ($carol.WaitForExit(20000)) 'carol finished'

    # A bad [spawn] stops the server with the reason.
    Prepare "$run/bad" "[spawn]`nstarter_weapons = [{weapon = `"pistol!`", ammo = 120}]"
    $bad=Launch $Server @('--port','0','--data',(Quote "$run/bad"),'--run-ms','15000') bad
    Check ($bad.WaitForExit(30000)) 'the server with a bad [spawn] stops'
    $said=(Text "$run/bad.jsonl")+(Text "$run/bad.err")
    Check ($said -match [regex]::Escape('[spawn] starter_weapons[1]: weapon \"pistol!\" is not a weapon hash') -or $said -match [regex]::Escape('[spawn] starter_weapons[1]: weapon "pistol!" is not a weapon hash')) 'and says which line is wrong'
    # Components without the experimental switch (final review #7): refused with the reason.
    Prepare "$run/exp" "[spawn]`nstarter_weapons = [{weapon = `"0x5875B5DC`", ammo = 120, components = [`"0x3A7594D0`"]}]"
    $exp=Launch $Server @('--port','0','--data',(Quote "$run/exp"),'--run-ms','15000') exp
    Check ($exp.WaitForExit(30000)) 'the server with components but no starter_weapons_components_experimental stops'
    $said=(Text "$run/exp.jsonl")+(Text "$run/exp.err")
    Check ($said -match 'components are experimental') 'and says the switch is missing'
    Write-Output "STARTER WEAPONS PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
