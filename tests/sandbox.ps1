param([string]$Server,[string]$Client)
# C016/C017: server-authorised sandbox actions (server/examples/sandbox.freeroam) and the server's
# modification policy in the status reply (gameplay.toml [mods]). Server state only: no game runtime is
# involved, so nothing here says the game itself shows the change. Prints SANDBOX PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-sandbox-'+[guid]::NewGuid().ToString('N'))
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
function AwaitEvent($name,$event,$ms=10000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function Vitals($name){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text -match '"name":"player.vitals"'} | ForEach-Object {($_.text | ConvertFrom-Json).data})}
# The first update matching $then that comes after one matching $first (order of arrival).
function AwaitAfter($name,$first,$then,$ms=10000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{
        $all=Vitals $name; $seen=$false
        foreach($v in $all){ if(!$seen){ if(& $first $v){$seen=$true} } elseif(& $then $v){ return $v } }
        Start-Sleep -Milliseconds 50
    }while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing the expected player.vitals sequence (evidence $run)"
}
function AwaitVitals($name,$test,$ms=10000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$hit=@(Vitals $name | Where-Object $test);if($hit.Count){return $hit[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing matching player.vitals (evidence $run)"
}
function Prepare($dir,$sandboxConfig,$mods){
    Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $dir
    if(Test-Path "$dir/state"){Remove-Item -Recurse -Force "$dir/state"}
    Copy-Item -Recurse (Join-Path $source 'server/examples/sandbox.freeroam') "$dir/resources/"
    Set-Content "$dir/resources/sandbox.freeroam/config.toml" $sandboxConfig
    New-Item -ItemType Directory "$dir/resources/test.hurt" | Out-Null
    Set-Content "$dir/resources/test.hurt/resource.toml" "[resource]`nid = `"test.hurt`"`nversion = `"1.0.0`"`nscripts = [`"main.lua`"]`npermissions = [`"vitals.manage`", `"commands.register`"]`n[dependencies]`n`"gameplay.characters`" = `"^2.0`"`n"
    Set-Content "$dir/resources/test.hurt/main.lua" @'
msix.commands.register("hurt", "hurt <session> <amount>", function(args)
  local id = msix.resources.call("gameplay.characters", "character_of", args[1])
  local v = msix.players.damage({character_id = id, amount = tonumber(args[2]), cause = "test"})
  return "health " .. v.health
end)
'@
    $toml=Get-Content "$dir/gameplay.toml" -Raw
    $toml=$toml.Replace('command_burst = 10','command_burst = 60')
    $patched=$toml.Replace('"garage", "car", "park", "lock"','"garage", "car", "park", "lock", "sandbox", "heal", "armour", "god", "regen", "cash", "hurt"')
    if($patched -eq $toml){throw 'sandbox: the player command list no longer contains the garage commands'}
    $grants="[grants]`n`"test.hurt`" = [`"vitals.manage`", `"commands.register`"]"
    if($patched -notmatch '(?m)^"sandbox\.freeroam" = '){$grants+="`n`"sandbox.freeroam`" = [`"sessions.read`", `"vitals.read`", `"vitals.manage`", `"economy.read`", `"economy.admin`", `"world.read`", `"timers`", `"commands.register`"]"}
    $toml=$patched.Replace('[grants]',$grants)
    Set-Content "$dir/gameplay.toml" ($toml+"`n"+$mods)
}
function Results($name){@(Rows $name | Where-Object event -eq result)}
function AwaitResults($name,$count,$ms=20000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$r=Results $name;if($r.Count -ge $count){return $r};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name answered $((Results $name).Count) of $count commands (evidence $run)"
}
try{
    Write-Output 'phase 1: a modded freeroam server allowing four sandbox actions to everyone'
    $config=@'
access = "everyone"
actions = ["health_restoration", "invincibility", "health_regeneration", "currency_grant"]
heal_cooldown_s = 0
health_per_tick = 10
regen_interval_ms = 500
currency = "USD"
cash_amount = 1000
cash_cap = 1500
cash_cooldown_s = 0
'@
    $mods=@'
[mods]
mode = "freeroam"
extensions = false
gameplay = ["health_restoration", "invincibility", "health_regeneration", "currency_grant", "vehicle_spawn"]
restricted = ["armour_restoration"]
note = "Sandbox actions are server commands; client mods grant nothing."
'@
    Prepare "$run/data" $config $mods
    $s=Launch $Server @('--port','0','--data',(Quote "$run/data"),'--run-ms','30000') 'server'
    $null=AwaitEvent server gameplay_ready
    Check (@(Rows server | Where-Object event -eq resource_failed).Count -eq 0) 'sandbox.freeroam and the test resource started'
    $port=(AwaitEvent server listen).port
    $q=Launch $Client @('--port',$port,'--query','1') 'query'
    Check ($q.WaitForExit(10000)) 'status query finished'
    $status=AwaitEvent query status
    Check ($status.mods.schema -eq 'sixm.mod-policy.v1' -and $status.mods.mode -eq 'freeroam' -and !$status.mods.extensions) 'status advertises the freeroam policy, no client extensions'
    Check ($status.mods.gameplay -contains 'invincibility' -and $status.mods.restricted -contains 'armour_restoration') 'status lists the offered and restricted sandbox actions'

    $commands=@('sandbox','armour','hurt 30','heal','heal','god on','hurt 40','hurt 500','god off','cash','cash','cash','regen on','hurt 30','pause 2500','regen off')
    $commands | Set-Content "$run/dana.commands" -Encoding Ascii
    $d=Launch $Client @('--port',$port,'--login','synthetic:dana','--commands-file',(Quote "$run/dana.commands"),'--duration-ms','9000') 'dana'
    $r=AwaitResults dana 15
    Check ($r[0].ok -and $r[0].text -eq 'sandbox: health_restoration, invincibility, health_regeneration, currency_grant') 'sandbox lists exactly the enabled actions'
    Check (!$r[1].ok -and $r[1].text -match '^not-available') 'armour: an action the server did not enable is refused'
    Check ($r[2].ok -and $r[2].text -eq 'health 70' -and $r[3].ok -and $r[3].text -eq 'health 100') 'heal: back to the maximum the server holds'
    Check ($r[4].ok -and $r[4].text -eq 'health already full') 'heal at full health changes nothing'
    Check ($r[5].text -eq 'god on' -and $r[6].text -eq 'health 60') 'god on; the hit itself is applied by the server'
    $null=AwaitAfter dana {param($v) $v.health -eq 60} {param($v) $v.health -eq 100 -and $v.state -eq 'alive' -and $v.deaths -eq 0}
    Check $true 'invincibility: the server restores the hit (60, then 100)'
    Check ($r[7].ok -and $r[7].text -eq 'health 0') 'a lethal hit kills on the server'
    $back=@(Vitals dana | Where-Object {$_.deaths -ge 1 -and $_.state -eq 'alive'})
    if(!$back.Count){$back=@(AwaitVitals dana {$_.deaths -ge 1 -and $_.state -eq 'alive'})}
    Check ($back[-1].health -eq 100) 'invincibility: a lethal hit is followed by an immediate respawn'
    Check ($r[8].text -eq 'god off') 'god off'
    Check ($r[9].ok -and $r[9].text -eq 'granted 1000 USD' -and $r[10].ok -and $r[10].text -eq 'granted 400 USD') 'cash: granted up to the configured cap'
    Check (!$r[11].ok -and $r[11].text -match '^capped') 'cash: refused at the cap'
    Check ($r[12].text -eq 'regen on' -and $r[13].text -eq 'health 70') 'regen on, then hurt'
    $regen=AwaitAfter dana {param($v) $v.health -eq 70 -and $v.deaths -ge 1} {param($v) $v.health -gt 70}
    Check ($regen.health -le 80) 'regeneration: health returns in steps of health_per_tick'
    $null=AwaitAfter dana {param($v) $v.health -eq 70 -and $v.deaths -ge 1} {param($v) $v.health -eq 100}
    Check $true 'regeneration: back to full over time'
    Check ($d.WaitForExit(20000)) 'dana finished'
    $s.Kill(); $s.WaitForExit()

    Write-Output 'phase 2: the default (access nobody, no [mods]): nothing is granted, nothing advertised'
    Prepare "$run/data2" "access = `"nobody`"`nactions = [`"health_restoration`", `"currency_grant`"]`n" ''
    $s2=Launch $Server @('--port','0','--data',(Quote "$run/data2"),'--run-ms','20000') 'server2'
    $null=AwaitEvent server2 gameplay_ready
    $port=(AwaitEvent server2 listen).port
    $q2=Launch $Client @('--port',$port,'--query','1') 'query2'
    Check ($q2.WaitForExit(10000)) 'status query finished'
    Check ($null -eq (AwaitEvent query2 status).mods) 'without [mods] the status advertises no policy (launchers read: standard)'
    @('sandbox','heal','cash') | Set-Content "$run/erin.commands" -Encoding Ascii
    $e=Launch $Client @('--port',$port,'--login','synthetic:erin','--commands-file',(Quote "$run/erin.commands"),'--duration-ms','3000') 'erin'
    $r=AwaitResults erin 3
    Check ($r[0].text -eq 'sandbox: none on this server' -and !$r[1].ok -and $r[1].text -match '^not-permitted' -and !$r[2].ok -and $r[2].text -match '^not-permitted') 'default: every sandbox action is refused'
    Check ($e.WaitForExit(20000)) 'erin finished'
    $tooLarge=@('[mods]','mode = "approved"')
    foreach($i in 1..12){
        $tooLarge+='[[mods.allowed]]'
        $tooLarge+=('id = "pack'+$i+'"')
        $tooLarge+='versions = ["1"]'
        $hashes=@(foreach($j in 1..6){'"'+($j.ToString('x64'))+'"'})
        $tooLarge+=('sha256 = ['+($hashes -join ',')+']')
    }
    Prepare "$run/oversized-data" $config ($tooLarge -join "`n")
    $large=Launch $Server @('--port','0','--data',(Quote "$run/oversized-data"),'--run-ms','1000') 'oversized'
    Check ($large.WaitForExit(10000) -and $large.ExitCode -ne 0 -and
        ([IO.File]::ReadAllText("$run/oversized.err")).Contains('approved mod policy exceed') -and
        @((Rows oversized) | Where-Object event -eq listen).Count -eq 0) 'an unadvertisable approval list is refused before serving players'
    foreach($case in @(
        @{name='missing-mode';body="[mods]`nextensions = true";reason='requires an explicit policy mode'},
        @{name='malformed-list';body="[mods]`nmode = `"approved`"`nrestricted = `"vehicle_spawn`"";reason='restricted must be a list of strings'}
    )){
        $name=$case.name
        Prepare "$run/$name-data" $config $case.body
        $bad=Launch $Server @('--port','0','--data',(Quote "$run/$name-data"),'--run-ms','1000') $name
        Check ($bad.WaitForExit(10000) -and $bad.ExitCode -ne 0 -and
            ([IO.File]::ReadAllText("$run/$name.err")).Contains($case.reason)) "reject malformed mod policy: $name"
    }
    Write-Output "SANDBOX PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
