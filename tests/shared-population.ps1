param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client)
# Shared pedestrians (0.2.43): 3 headless clients with populationCapability and 1 without. The server decides the
# pedestrians at fixed spots; the owner's client answers its spawn orders with samples (it walks them); the others get the
# same entities with the same model and outfit and the owner's poses; the first owner leaves and the same entity ids go
# to the others; the legacy client never hears of any of it.
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-population-'+[guid]::NewGuid().ToString('N'))
$data=Join-Path $root data
[void][IO.Directory]::CreateDirectory($data)
foreach($item in 'gameplay.toml','server.toml','resources','runtime-capabilities.json'){
    Copy-Item (Join-Path (Split-Path $Server) "data/$item") $data -Recurse
}
$spots=@()
for($i=0;$i -lt 16;$i++){
    $a=$i*[Math]::PI/8
    $spots+=('"{0} {1} 32"' -f [Math]::Round(120+50*[Math]::Cos($a),2),[Math]::Round(-45+50*[Math]::Sin($a),2))
}
# The test data has [population] enabled = false (server/data/gameplay.toml): switch it on, and give it its models.
$cfg=[IO.File]::ReadAllText("$data/gameplay.toml")
$on=[Text.RegularExpressions.Regex]::Replace($cfg,'(?m)^\[population\]\r?\nenabled = false',"[population]`nenabled = true`nseed = 7`nspots = [$($spots -join ', ')]")
if($on -eq $cfg){throw "The test data has no [population] enabled = false"}
$on=$on.Replace("[population]`nenabled = true","[population]`nenabled = true`nmodels = [""2D0764B63AE0CB7E"", ""2A183FEB65E84A8C"", ""1DAA0FB76A94FC2C"", ""6F4A92E77592F563"", ""DA38B803052ADE88"", ""09BA59DF13C72376"", ""2BCA866CE8670F3E"", ""A2BA3CCB97F41210""]")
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
    if(!(Rows server | Where-Object { $_.event -eq 'population' -and $_.enabled })){throw "Population not enabled ($root)"}
    $port=$listen.port
    $common="--port $port --shared-world 1 --login-stdin 1"
    $a=Launch $Client "$common --population 1 --duration-ms 7000" pa $true
    WaitActive pa
    Start-Sleep -Milliseconds 2500   # pa alone: it owns what spawns now
    $b=Launch $Client "$common --population 1 --duration-ms 11000" pb $true
    $c=Launch $Client "$common --population 1 --duration-ms 11000" pc $true
    $l=Launch $Client "$common --duration-ms 9000" legacy $true
    foreach($p in $a,$b,$c,$l){ if(!$p.WaitForExit(30000) -or $p.ExitCode -ne 0){ throw "A client failed ($root)" } }
    $finalA=@(Rows pa | Where-Object event -eq npc_final)
    $ownedA=@($finalA | Where-Object role -eq owner)
    if($ownedA.Count -lt 1){throw "The first client owned no pedestrian ($root)"}
    if(!(Rows pa | Where-Object { $_.event -eq 'npc_stats' -and $_.samples_sent -gt 0 })){throw "The owner sent no samples ($root)"}
    $finalB=@(Rows pb | Where-Object event -eq npc_final)
    $finalC=@(Rows pc | Where-Object event -eq npc_final)
    if($finalB.Count -lt 2 -or $finalC.Count -lt 2){throw "Capable clients see too few pedestrians: $($finalB.Count) / $($finalC.Count) ($root)"}
    $byB=@{}; foreach($n in $finalB){ $byB[[string]$n.entity]=$n }
    $shared=0
    foreach($n in $finalC){
        $m=$byB[[string]$n.entity]
        if(!$m){continue}
        $shared++
        if($m.model -ne $n.model -or $m.look -ne $n.look){throw "Entity $($n.entity): model/outfit differ ($($m.model)/$($m.look) vs $($n.model)/$($n.look)) ($root)"}
        if($m.role -eq 'owner' -and $n.role -eq 'owner'){throw "Entity $($n.entity) has two owners ($root)"}
        $replica=if($m.role -eq 'replica'){$m}else{$n}
        $owner=if($m.role -eq 'owner'){$m}elseif($n.role -eq 'owner'){$n}else{$null}
        if($owner -and $replica.poses -lt 1){throw "Entity $($n.entity): the replica got no pose ($root)"}
        if($owner -and [Math]::Abs($owner.x-$replica.x) -gt 3){throw "Entity $($n.entity): replica $($replica.x) far from owner $($owner.x) ($root)"}
    }
    if($shared -lt 2){throw "B and C share only $shared pedestrians ($root)"}
    # The first owner left: each of its pedestrians runs on B or C now, under the same entity id.
    foreach($n in $ownedA){
        $id=[string]$n.entity
        $now=@($finalB+$finalC | Where-Object { [string]$_.entity -eq $id -and $_.role -eq 'owner' })
        if($now.Count -ne 1){throw "Pedestrian $id of the leaving owner was not re-owned ($root)"}
        if($now[0].model -ne $n.model -or $now[0].look -ne $n.look){throw "Pedestrian $id changed identity on re-own ($root)"}
    }
    $legacyNpc=@(Rows legacy | Where-Object { $_.event -like 'npc*' })
    if($legacyNpc.Count){throw "The legacy client was sent pedestrians ($root)"}
    if(!(Rows legacy | Where-Object event -eq active)){throw "The legacy client never joined ($root)"}
    if(!$s.WaitForExit(30000)){throw "Server did not stop ($root)"}
    $stats=@(Rows server | Where-Object event -eq population_stats) | Select-Object -Last 1
    if(!$stats -or $stats.samples -lt 1){throw "Server accepted no samples ($root)"}
    $final=Rows server | Where-Object final | Select-Object -Last 1
    if(!$final -or $final.protocol_errors_total){throw "Protocol errors or unclean shutdown ($root)"}
    Write-Output "PASS: $($ownedA.Count) pedestrians re-owned after the owner left, $shared shared by B and C with the same looks, legacy untouched (samples $($stats.samples), refused $($stats.refused)). Evidence $root"
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}
