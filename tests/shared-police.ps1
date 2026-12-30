param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client)
# Shared NPC sites and police config (0.2.43): 3 headless clients with populationCapability and 1 without, at a "bank"
# site ([[population.sites]] with three fixed NPCs) and [population.police] on. The site activates when the first player
# arrives; every capable client gets the same three NPCs (same ids, models, outfits, behaviours in tag 18), one owner
# each; the legacy client gets nothing. Police need a wanted level from a game (wanted-observed), which a headless client
# cannot report: police on the wire are covered by tests/police_sites.cpp (wire), here only that the config loads.
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-police-'+[guid]::NewGuid().ToString('N'))
$data=Join-Path $root data
[void][IO.Directory]::CreateDirectory($data)
foreach($item in 'gameplay.toml','server.toml','resources','runtime-capabilities.json'){
    Copy-Item (Join-Path (Split-Path $Server) "data/$item") $data -Recurse
}
$cfg=[IO.File]::ReadAllText("$data/gameplay.toml")
$on=[Text.RegularExpressions.Regex]::Replace($cfg,'(?m)^\[population\]\r?\nenabled = false',"[population]`nenabled = true`nseed = 11")
$on=[Text.RegularExpressions.Regex]::Replace($on,'(?m)^peds_per_area = 12','peds_per_area = 0')
if($on -eq $cfg){throw "The test data has no [population] enabled = false"}
# Test data without [online] ambient_ped_models (feature/houses 3041080 on): the population's own models list.
if($cfg -notmatch '(?m)^ambient_ped_models'){ $on=$on.Replace("seed = 11","seed = 11`nmodels = [""2D0764B63AE0CB7E""]") }
$on+=@'

[population.police]
enabled = true
ped_models = ["s_m_x_vc_policedispatch_00", "s_f_x_vc_policedispatch_00"]
vehicle_models = ["no_such_car"]
arrest = true
arrest_radius_m = 4
arrest_hold_s = 2

[[population.sites]]
name = "bank_test"
x = 120.0
y = -45.0
z = 32.0
radius_m = 80
despawn_after_s = 2
[[population.sites.npcs]]
model = "s_f_x_aa_banktellermid_00"
outfit = 0
x = 125.0
y = -45.0
z = 32.0
heading = 90.0
behaviour = "stand"
[[population.sites.npcs]]
model = "s_m_x_aa_securityguardbank_00"
outfit = "random"
x = 115.0
y = -40.0
z = 32.0
behaviour = "guard"
[[population.sites.npcs]]
model = "2D0764B63AE0CB7E"
x = 120.0
y = -55.0
z = 32.0
behaviour = "wander:15"
'@
# A resource through the npcs.* Lua API (permission sixm.npcs): once the bank is active, the first NPC puts its hands
# up and an extra teller is added; every capable client must get both.
$on=[Text.RegularExpressions.Regex]::Replace($on,'(?m)^\[grants\]\r?\n',"[grants]`n""test.npcs"" = [""sixm.npcs"", ""timers""]`n")
[IO.File]::WriteAllText("$data/gameplay.toml",$on)
$res=Join-Path $data 'resources/test.npcs'
[void][IO.Directory]::CreateDirectory($res)
[IO.File]::WriteAllText("$res/resource.toml",@'
[resource]
id = "test.npcs"
name = "npcs API test"
version = "1.0.0"
description = "Shared NPC sites: set_state and spawn through msix.npcs"
scripts = ["main.lua"]
permissions = ["sixm.npcs", "timers"]
'@)
[IO.File]::WriteAllText("$res/main.lua",@'
local done = false
msix.timer.every(250, function()
  if done then return end
  for _, s in ipairs(msix.npcs.sites()) do
    if s.name == "bank_test" and s.active and #s.npcs == 3 then
      local list = msix.npcs.list({site = "bank_test"})
      if #list == 3 and list[1].owner ~= "0" then
        msix.npcs.set_state({entity = list[1].entity, state = "hands_up"})
        msix.npcs.spawn({site = "bank_test", model = "s_f_x_aa_banktellerlow_00", x = 121, y = -46, z = 32, heading = 0,
                         behaviour = "stand"})
        done = true
      end
    end
  end
end)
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
    $s=Launch $Server "--bind 127.0.0.1 --port 0 --run-ms 16000 --world-id 17 --spawn-x 120 --spawn-y -45 --spawn-z 32 --data ""$data""" server $false
    for($i=0;$i -lt 200;$i++){
        $listen=Rows server | Where-Object event -eq listen
        if($listen){break}; Start-Sleep -Milliseconds 50
        if($s.HasExited){break}
    }
    if(!$listen){throw "Missing listener: $(Get-Content "$root/server.err" -Raw) ($root)"}
    $extras=Rows server | Where-Object event -eq population_extras
    if(!$extras -or !$extras.police -or $extras.sites -ne 1){throw "Police / sites config not loaded ($root)"}
    if(!(Rows server | Where-Object { $_.event -eq 'config_warning' -and $_.text -like '*no_such_car*' })){throw "Unknown police car not reported ($root)"}
    $port=$listen.port
    $common="--port $port --shared-world 1 --login-stdin 1"
    $a=Launch $Client "$common --population 1 --duration-ms 9000" pa $true
    WaitActive pa
    $b=Launch $Client "$common --population 1 --duration-ms 8000" pb $true
    $c=Launch $Client "$common --population 1 --duration-ms 8000" pc $true
    $l=Launch $Client "$common --duration-ms 7000" legacy $true
    foreach($p in $a,$b,$c,$l){ if(!$p.WaitForExit(30000) -or $p.ExitCode -ne 0){ throw "A client failed ($root)" } }
    if(!(Rows server | Where-Object { $_.event -eq 'npc_site' -and $_.site -eq 'bank_test' -and $_.active })){throw "The site never activated ($root)"}
    $finals=@{}
    foreach($n in 'pa','pb','pc'){ $finals[$n]=@(Rows $n | Where-Object event -eq npc_final) }
    foreach($n in 'pa','pb','pc'){ if($finals[$n].Count -ne 4){throw "$n sees $($finals[$n].Count) site NPCs, not 3 + 1 added by the resource ($root)"} }
    foreach($n in 'pa','pb','pc'){
        $up=@($finals[$n] | Where-Object state -eq 1)
        if($up.Count -ne 1){throw "$n has $($up.Count) NPCs with their hands up, not 1 (msix.npcs.set_state) ($root)"}
    }
    $owners=0
    foreach($row in $finals['pa']){
        $id=[string]$row.entity
        foreach($n in 'pb','pc'){
            $o=@($finals[$n] | Where-Object { [string]$_.entity -eq $id })
            if($o.Count -ne 1 -or $o[0].model -ne $row.model -or $o[0].look -ne $row.look){throw "Site NPC $id differs on $n ($root)"}
        }
        # Clients leave at different moments (their last line is their own view): at least one of them ran it.
        if(!@(($finals['pa']+$finals['pb']+$finals['pc']) | Where-Object { [string]$_.entity -eq $id -and $_.role -eq 'owner' }).Count){
            throw "Site NPC $id had no owner ($root)"
        }
        $owners++
    }
    $behaviours=@(Rows pb | Where-Object { $_.event -eq 'npc' -and $_.kind -eq 5 } | ForEach-Object behaviour | Sort-Object -Unique)
    if(($behaviours -join ',') -ne '4,6,7'){throw "Behaviours stand/guard/wander-area not received: $($behaviours -join ',') ($root)"}
    $legacyNpc=@(Rows legacy | Where-Object { $_.event -like 'npc*' })
    if($legacyNpc.Count){throw "The legacy client was sent NPCs ($root)"}
    if(!$s.WaitForExit(30000)){throw "Server did not stop ($root)"}
    if(!(Rows server | Where-Object { $_.event -eq 'npc_site' -and $_.site -eq 'bank_test' -and -not $_.active })){throw "The site never despawned after the players left ($root)"}
    $final=Rows server | Where-Object final | Select-Object -Last 1
    if(!$final -or $final.protocol_errors_total){throw "Protocol errors or unclean shutdown ($root)"}
    Write-Output "PASS: bank site with 3 shared NPCs + 1 added and 1 hands up through msix.npcs (same ids/models/outfits on 3 clients, an owner each, behaviours 4/6/7), despawned after the players left, legacy untouched, police config loaded. Evidence $root"
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}
