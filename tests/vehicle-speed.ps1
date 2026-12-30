param([string]$Server,[string]$Client)
# 0.2.41.6 (tester).
# Through the real server with mock-adapter clients: alice flies a jet
# whose catalogue entry is "military" with a 40 m/s max_speed_mps (the P-996 LAZER's case: a ground limit on an
# aircraft) at 250 m/s round a 125 m circuit, then her game moves it 1500 m at once (a teleport). bob stands at the
# spawn and watches. Nothing is refused for speed, the teleport is taken as a relocation and bob gets it as one, bob
# sees the jet at every distance (air streaming radius from the catalogue's "air" metadata) with smooth steps, and
# alice's avatar stays in bob's view while her jet does (riders follow their vehicle). Prints VEHICLE SPEED PASSED.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-vehicle-speed-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
$source=Split-Path $PSScriptRoot
Copy-Item -Recurse (Join-Path $source "server/examples/vehicles.freeroam") "$data/resources/"
Set-Content "$data/resources/vehicles.freeroam/config.toml" "spawn_distance_m = 4.0`nboard_distance_m = 400.0`nidle_despawn_s = 60`nmax_freeroam_vehicles = 4`nspawn_cooldown_s = 4`nallowed_models = []`n"
Set-Content "$data/vehicle-catalogue.json" @'
{"models": {
  "lazer.test": {"label": "Jet", "category": "military", "seats": 1, "asset": "lazer", "support": "experimental",
                 "max_speed_mps": 40, "metadata": {"air": true}}}}
'@
$toml=Get-Content "$data/gameplay.toml" -Raw
$patched=$toml.Replace('# catalogue_file = "vehicle-catalogue.json"','catalogue_file = "vehicle-catalogue.json"')
if($patched -eq $toml){throw 'vehicle-speed: gameplay.toml has no catalogue_file line to enable'}
Set-Content "$data/gameplay.toml" ($patched + "`n[menu]`nmode = `"everyone`"`n")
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
function AwaitEvent($name,$event,$count=1,$ms=15000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count -ge $count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function AwaitResult($name,$pattern,$ms=20000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$hit=@(Rows $name | Where-Object {$_.event -eq 'result' -and $_.text -match $pattern});if($hit.Count){return $hit[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name has no result matching '$pattern' (evidence $run)"
}
function Finish($p,$name){Check ($p.WaitForExit(40000)) "$name finished";$p.Refresh();Check ($p.ExitCode -eq 0) "$name exit code 0 $(Get-Content "$run/$name.err" -ErrorAction SilentlyContinue)"}
function Events($name){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text.StartsWith('{')} | ForEach-Object {$_.text | ConvertFrom-Json})}
function Named($name,$event){@(Events $name | Where-Object {$_.name -eq $event})}
function Distance($a,$b){[math]::Sqrt(($a.x-$b.x)*($a.x-$b.x)+($a.y-$b.y)*($a.y-$b.y))}
try{
    Write-Output 'phase 1: server with vehicles.freeroam and a jet catalogued with a ground speed limit'
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','30000') 'server'
    $null=AwaitEvent server gameplay_ready
    Check (@(Rows server | Where-Object event -eq resource_failed).Count -eq 0) 'no resource failed'
    $port=(AwaitEvent server listen).port

    Write-Output 'phase 2: alice flies the jet at 250 m/s and teleports 1500 m; bob watches from the spawn'
    $common=@('--port',$port,'--shared-world','1')
    $b=Launch $Client ($common+@('--login','synthetic:bob','--vehicles','1','--duration-ms','16000')) 'bob'
    $bobActive=AwaitEvent bob active
    $a=Launch $Client ($common+@('--login','synthetic:alice','--vehicles','1','--vehicle-drive','250','--vehicle-jump','1500','--duration-ms','12000',
        '--commands',(Quote 'spawncar lazer.test;pause 10000;vehicle'))) 'alice'
    $aliceActive=AwaitEvent alice active
    $spawned=AwaitResult alice '^spawned lazer\.test'
    $vehicleId=$spawned.text.Split(' ')[2]
    Finish $a alice
    Finish $b bob
    Finish $s server

    Write-Output 'phase 3: the server took every sample, the teleport as a relocation'
    $refused=@(Rows server | Where-Object {$_.event -eq 'vehicle_sample_refused'})
    Check (@($refused | Where-Object {$_.reason -eq 'too-fast'}).Count -eq 0) "no sample refused for speed ($(@($refused).Count) refusals: $(@($refused | ForEach-Object reason) -join ',')"
    $counters=@(Rows server | Where-Object event -eq 'vehicles')[-1]
    Check ($counters.accepted -gt 100) "the server accepted the jet's samples ($($counters.accepted))"
    Check ($counters.refused_gameplay -le 2) "at most the samples in flight at the end were refused ($($counters.refused_gameplay))"
    $relocated=@(Rows server | Where-Object {$_.event -eq 'vehicle_relocated' -and $_.vehicle_id -eq $vehicleId})
    Check ($relocated.Count -ge 1 -and @($relocated | Where-Object {$_.jump_m -gt 1200}).Count -ge 1) "the 1500 m teleport is a relocation ($(@($relocated | ForEach-Object jump_m) -join ', ') m)"
    Check (@(Rows server | Where-Object {$_.event -eq 'vehicle_spawned' -and $_.vehicle_id -eq $vehicleId -and $_.model -eq 'lazer.test'}).Count -eq 1) 'the spawn is logged with its model'

    Write-Output 'phase 4: what bob saw'
    $seen=@(Rows bob | Where-Object {$_.event -eq 'vehicle' -and !$_.controlled})
    $entity=@($seen | Where-Object {$_.speed -gt 200})[0].entity
    Check ($null -ne $entity) 'bob sees the jet at speed (over 200 m/s)'
    $jet=@($seen | Where-Object entity -eq $entity)
    $far=@($jet | Where-Object {[math]::Sqrt(($_.x-100)*($_.x-100)+($_.y-200)*($_.y-200)) -gt 1000})
    Check ($far.Count -ge 5) "bob still sees the jet beyond 1 km after the teleport (air streaming radius; $($far.Count) rows)"
    $steps=@(); for($i=1;$i -lt $jet.Count;$i++){$steps+=Distance $jet[$i-1] $jet[$i]}
    $driving=@($steps | Where-Object {$_ -lt 1000})
    $big=@($driving | Where-Object {$_ -gt 100})
    Check ($driving.Count -ge 40 -and $big.Count -eq 0) "bob's jet moves smoothly at 250 m/s: no step over 100 m per 100 ms apart from the teleport ($($driving.Count) steps, largest $([math]::Round((($driving | Measure-Object -Maximum).Maximum),1)) m)"
    Check (@($steps | Where-Object {$_ -ge 1000}).Count -le 1) 'the teleport is one jump, not a drive across'
    $pilot=@(Rows bob | Where-Object {$_.event -eq 'remote' -and $_.entity -eq $aliceActive.entity})
    $pilotFar=@($pilot | Where-Object {[math]::Sqrt(($_.x-100)*($_.x-100)+($_.y-200)*($_.y-200)) -gt 150})
    Check ($pilotFar.Count -ge 5) "alice's avatar stays in bob's view while her jet is far away ($($pilotFar.Count) rows over 150 m)"
    Write-Output "VEHICLE SPEED PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
