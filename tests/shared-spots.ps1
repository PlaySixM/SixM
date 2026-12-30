param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client)
# 0.2.43 fix (empty world, Testing server 12-17): no configured spots, nobody walks or drives. Two headless clients with
# population + traffic + spots stand still in the open world and report the street around them (as the game's spot
# scout does); the server fills it: pedestrians, NPC cars and parked cars, owned and sampled, and only then tells their
# games to drop their own pedestrians (population_handover, after enough were drawn). Before the fix the server
# spawned nothing at all there (footprints were learned under "" and looked up under "world").
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-spots-'+[guid]::NewGuid().ToString('N'))
$data=Join-Path $root data
[void][IO.Directory]::CreateDirectory($data)
foreach($item in 'gameplay.toml','server.toml','resources','runtime-capabilities.json'){
    Copy-Item (Join-Path (Split-Path $Server) "data/$item") $data -Recurse
}
$cfg=[IO.File]::ReadAllText("$data/gameplay.toml")
$section="[population]`nenabled = true`nclasses = [""pedestrians"", ""traffic"", ""parked""]`nseed = 23`nmodels = [""2D0764B63AE0CB7E"", ""2A183FEB65E84A8C"", ""1DAA0FB76A94FC2C""]`n" +
         "peds_per_area = 24`ncars_per_area = 10`nparked_per_area = 8`ncar_models = [""65A46D35B8A9CFAD"", ""1111222233334444""]`nroad_spots = []`nparked_spots = []"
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
    $s=Launch $Server "--bind 127.0.0.1 --port 0 --run-ms 22000 --world-id 17 --spawn-x 120 --spawn-y -45 --spawn-z 32 --data ""$data""" server $false
    for($i=0;$i -lt 200;$i++){
        $listen=Rows server | Where-Object event -eq listen
        if($listen){break}; Start-Sleep -Milliseconds 50
    }
    if(!$listen){throw "Missing listener ($root)"}
    if(!(Rows server | Where-Object { $_.event -eq 'population' -and $_.enabled -and $_.pedestrians -and $_.traffic -and $_.parked -and $_.spots -eq 0 })){throw "Population not enabled without spots ($root)"}
    $port=$listen.port
    $common="--port $port --shared-world 1 --login-stdin 1"
    $a=Launch $Client "$common --population 1 --traffic 1 --spots 1 --duration-ms 16000" pa $true
    $b=Launch $Client "$common --population 1 --traffic 1 --spots 1 --duration-ms 16000" pb $true
    foreach($p in $a,$b){ if(!$p.WaitForExit(40000) -or $p.ExitCode -ne 0){ throw "A client failed ($root)" } }
    $stats=@(Rows server | Where-Object event -eq population_stats)
    $best=$stats | Sort-Object { $_.npcs + $_.cars + $_.parked } | Select-Object -Last 1
    if(!$best -or $best.npcs -lt 12){throw "Too few pedestrians around players standing still: $($best.npcs) ($root)"}
    if($best.cars -lt 5){throw "Too few NPC cars: $($best.cars) ($root)"}
    if($best.parked -lt 4){throw "Too few parked cars: $($best.parked) ($root)"}
    if(($stats | Measure-Object -Property samples -Maximum).Maximum -lt 1){throw "No owner samples ($root)"}
    if(($stats | Measure-Object -Property spots_reported -Maximum).Maximum -lt 20){throw "Spot reports not learned ($root)"}
    $hand=@(Rows server | Where-Object { $_.event -eq 'population_handover' -and $_.server_peds })
    if($hand.Count -lt 2){throw "The empty-world guard never handed both players to the server's pedestrians ($root)"}
    $first=(Rows server | Where-Object { $_.event -eq 'population_handover' } | Select-Object -First 1)
    if(!$first.server_peds -or $first.near -lt 6){throw "Handover before enough pedestrians were drawn ($root)"}
    foreach($n in 'pa','pb'){
        $st=@(Rows $n | Where-Object event -eq npc_stats | Select-Object -Last 1)
        if(!$st -or $st[0].spots_sent -lt 20){throw "$n sent no spots ($root)"}
        $final=@(Rows $n | Where-Object event -eq npc_final)
        if($final.Count -lt 8){throw "$n sees too few pedestrians: $($final.Count) ($root)"}
    }
    Write-Output "PASS empty world filled from reported spots: npcs=$($best.npcs) cars=$($best.cars) parked=$($best.parked), handover after $($first.near) drawn"
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}
