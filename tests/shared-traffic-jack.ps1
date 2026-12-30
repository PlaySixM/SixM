param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client)
# Shared traffic, carjacking (0.2.43): A drives the server's NPC cars; B jacks one (claim at the start of the enter, tag 17
# entering|jacking then seated on its intents); C sees B's states on B's poses, the car's driver jacked, and the car's
# ownership moves to B. Also: no car_looks, so each car's paint is the first owner's read, the same on every screen.
# (Header of tests/shared-traffic.ps1: The server decides NPC cars (model, paint, driver model + outfit, cruise) on a ring of road spots and parked
# cars on a ring of kerb spots; the owner's client drives its cars (drive_wander at the cruise speed); the others get the
# same cars with the same paint and drivers and the owner's poses with velocity and attitude; parked cars are the same
# everywhere; the first owner leaves and its cars go to the others under the same ids; the legacy client hears nothing.
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-jack-'+[guid]::NewGuid().ToString('N'))
$data=Join-Path $root data
[void][IO.Directory]::CreateDirectory($data)
foreach($item in 'gameplay.toml','server.toml','resources','runtime-capabilities.json'){
    Copy-Item (Join-Path (Split-Path $Server) "data/$item") $data -Recurse
}
$roads=@(); $kerbs=@()
for($i=0;$i -lt 24;$i++){
    $a=$i*[Math]::PI/12
    $roads+=('"{0} {1} 32 {2}"' -f [Math]::Round(120+24*[Math]::Cos($a),2),[Math]::Round(-45+24*[Math]::Sin($a),2),($i*15))
    $kerbs+=('"{0} {1} 32 {2}"' -f [Math]::Round(120+80*[Math]::Cos($a),2),[Math]::Round(-45+80*[Math]::Sin($a),2),($i*15))
}
$cfg=[IO.File]::ReadAllText("$data/gameplay.toml")
$section="[population]`nenabled = true`nclasses = [""traffic""]`nseed = 11`nmodels = [""2D0764B63AE0CB7E"", ""2A183FEB65E84A8C"", ""1DAA0FB76A94FC2C""]`nowner_radius_m = 150`ncars_per_area = 4`ncar_spawn_min_m = 20`n" +
         "cruise_min_mps = 2`ncruise_max_mps = 2`ncar_models = [""65A46D35B8A9CFAD"", ""1111222233334444""]`n" +
         "road_spots = [$($roads -join ', ')]"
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
    $s=Launch $Server "--bind 127.0.0.1 --port 0 --run-ms 20000 --world-id 17 --spawn-x 120 --spawn-y -45 --spawn-z 32 --data ""$data""" server $false
    for($i=0;$i -lt 200;$i++){
        $listen=Rows server | Where-Object event -eq listen
        if($listen){break}; Start-Sleep -Milliseconds 50
    }
    if(!$listen){throw "Missing listener ($root)"}
    if(!(Rows server | Where-Object { $_.event -eq 'population' -and $_.traffic })){throw "Traffic not enabled ($root)"}
    $port=$listen.port
    $common="--port $port --shared-world 1 --login-stdin 1 --population 1 --traffic 1"
    $a=Launch $Client "$common --duration-ms 12000" pa $true
    WaitActive pa
    Start-Sleep -Milliseconds 2500   # A alone: it drives what spawns now and reads their paint
    $c=Launch $Client "$common --duration-ms 10000" pc $true
    $b=Launch $Client "$common --duration-ms 9000 --claim-after-ms 2000" pb $true
    foreach($p in $a,$b,$c){ if(!$p.WaitForExit(30000) -or $p.ExitCode -ne 0){ throw "A client failed ($root)" } }
    $sent=Rows pb | Where-Object event -eq car_claim_sent | Select-Object -First 1
    if(!$sent){throw "B claimed no car ($root)"}
    $car=[string]$sent.entity
    if(!(Rows pb | Where-Object { $_.event -eq 'car_seated' -and [string]$_.entity -eq $car })){throw "B never sat in the car ($root)"}
    if(!(Rows server | Where-Object { $_.event -eq 'car_claim' -and [string]$_.entity -eq $car -and $_.accepted })){throw "The server refused B's claim ($root)"}
    $bSession=(Rows server | Where-Object { $_.event -eq 'car_claim' -and [string]$_.entity -eq $car } | Select-Object -First 1).session
    if(!(Rows server | Where-Object { $_.event -eq 'npc_owner' -and [string]$_.entity -eq $car -and $_.session -eq $bSession -and $_.role -eq 1 })){throw "Ownership did not move to B ($root)"}
    $states=@(Rows pc | Where-Object { $_.event -eq 'remote_entering' -and [string]$_.car -eq $car })
    if(!($states | Where-Object flags -eq 3)){throw "C never saw B jacking ($root)"}
    if(!($states | Where-Object flags -eq 8)){throw "C never saw B seated ($root)"}
    $first=[array]::IndexOf(@($states.flags),3); $seated=[array]::IndexOf(@($states.flags),8)
    if($seated -lt $first){throw "C saw seated before jacking ($root)"}
    if(!(Rows pc | Where-Object { $_.event -eq 'car_update' -and [string]$_.entity -eq $car -and $_.jacked })){throw "C never saw the driver jacked ($root)"}
    # Paint: no car_looks; every car's paint is its first owner's (A's) read, the same on A, B and C.
    $finalC=@(Rows pc | Where-Object event -eq car_final)
    $finalA=@(Rows pa | Where-Object event -eq car_final)
    $byA=@{}; foreach($n in $finalA){ $byA[[string]$n.entity]=$n }
    $same=0
    foreach($n in $finalC){
        if(!$n.paint){throw "Car $($n.entity) has no paint on C ($root)"}
        $m=$byA[[string]$n.entity]
        if($m){ if($m.paint -ne $n.paint){throw "Car $($n.entity): paint differs A $($m.paint) / C $($n.paint) ($root)"}; $same++ }
    }
    if($same -lt 2){throw "A and C share only $same painted cars ($root)"}
    $looks=@(Rows server | Where-Object event -eq car_look)
    if(!($looks | Where-Object accepted)){throw "No paint report accepted ($root)"}
    if(!$s.WaitForExit(30000)){throw "Server did not stop ($root)"}
    $final=Rows server | Where-Object final | Select-Object -Last 1
    if(!$final -or $final.protocol_errors_total){throw "Protocol errors or unclean shutdown ($root)"}
    Write-Output "PASS: B jacked car $car (claim at the start, ownership to B), C saw jacking -> seated and the driver jacked; $same cars with A's paint on C ($(@($looks | Where-Object accepted).Count) reports kept, $(@($looks | Where-Object { -not $_.accepted }).Count) refused). Evidence $root"
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}
