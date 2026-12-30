param([string]$Server,[string]$Client)
# 0.2.43: one look per SixM car for every player (server/vehicle_looks.hpp) through the real server and four headless
# clients. alice (an older client: no vehicle-look capability) spawns a car and drives it. bob (with the capability)
# stands near it and reports the first look, since its driver cannot; his later change is refused (only a driver
# changes a car's look). carol (with the capability) watches: vehicle.state carries look_rev and vehicle.look arrives
# once, although the car keeps moving. dave (older client) gets neither. 0.2.43 fix: the radio station travels in the look
# (state slot 5AD10001, the station's hash) like any slot. Prints VEHICLE LOOKS PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-vehicle-looks-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
$source=Split-Path $PSScriptRoot
Copy-Item -Recurse (Join-Path $source 'server/examples/vehicles.freeroam') "$data/resources/"
Set-Content "$data/resources/vehicles.freeroam/config.toml" "spawn_distance_m = 4.0`nboard_distance_m = 400.0`nidle_despawn_s = 60`nmax_freeroam_vehicles = 1`nspawn_cooldown_s = 4`nallowed_models = []`n"
Set-Content "$data/vehicle-catalogue.json" @'
{"models": {
  "sedan.basic": {"label": "Test car", "category": "car", "seats": 4, "asset": "ganado", "key": "0x65A46D35B8A9CFAD",
                  "support": "experimental", "max_speed_mps": 40}}}
'@
$toml=Get-Content "$data/gameplay.toml" -Raw
$toml=$toml.Replace('command_burst = 10','command_burst = 40').Replace('commands_per_second = 5','commands_per_second = 20')
$patched=$toml.Replace('# catalogue_file = "vehicle-catalogue.json"','catalogue_file = "vehicle-catalogue.json"')
if($patched -eq $toml){throw 'vehicle-looks: gameplay.toml has no catalogue_file line'}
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
function AwaitEvent($name,$event,$ms=15000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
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
try{
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','40000') 'server'
    $null=AwaitEvent server gameplay_ready
    $port=(AwaitEvent server listen).port
    $common=@('--port',$port,'--shared-world','1','--vehicles','1')
    Write-Output 'alice (no vehicle-look capability) spawns a car and drives it'
    $a=Launch $Client ($common+@('--login','synthetic:alice','--vehicle-drive','10','--duration-ms','22000','--commands',(Quote 'spawncar sedan.basic'))) 'alice'
    $words=(AwaitResult alice '^spawned sedan\.basic').text.Split(' ')
    $vehicleId=$words[2];$generation=$words[3]
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$named=@(Named alice 'vehicle.state' | Where-Object {$_.data.vehicle_id -eq $vehicleId -and $_.data.entity});Start-Sleep -Milliseconds 100}while($named.Count -eq 0 -and $clock.ElapsedMilliseconds -lt 10000)
    Check ($named.Count -gt 0) 'vehicle.state names the car''s entity'
    $entity=$named[-1].data.entity
    Check ($null -eq $named[-1].data.look_rev) 'an older client''s vehicle.state carries no look_rev'
    $admitA=@(Rows server | Where-Object {$_.event -eq 'admit'})[0]
    Check ($admitA.caps -notmatch 'vehicle-look') 'the older client is not granted vehicle-look'

    Write-Output 'carol watches with the capability, dave without; bob reports'
    $c=Launch $Client ($common+@('--login','synthetic:carol','--vehicle-looks','1','--duration-ms','16000')) 'carol'
    $d=Launch $Client ($common+@('--login','synthetic:dave','--duration-ms','16000')) 'dave'
    $wrong=1+[uint64]$generation
    # 0.2.43 fix: a look as long as the owner's car's (paint, livery, calipers and the radio slot: over 128 characters).
    # The server's 128-character word cap refused every one of them as "command too long" in the test.
    $parts='96853611:6DEE263B,5A3D8325:C451444E,32A87BF6:0D8A2752,805D8F10:B461449C,46268FEE:4FC940E1,E2F7859B:E60939AE'
    $realLook="fdb508cb:5,$parts,5ad10001:1234abcd"
    if($realLook.Length -le 128){throw 'vehicle-looks: the long look must be over 128 characters'}
    $b=Launch $Client ($common+@('--login','synthetic:bob','--vehicle-looks','1','--duration-ms','12000','--commands',
        (Quote "pause 3000;vehicle-look $entity $generation zz;vehicle-look $entity $wrong FDB508CB:5;vehicle-look $entity $generation $realLook;pause 2500;vehicle-look $entity $generation FDB508CB:6"))) 'bob'
    $null=AwaitEvent carol active
    Check ((AwaitResult bob '^invalid: not a vehicle look') -ne $null) 'a malformed look is refused'
    Check ((AwaitResult bob '^stale') -ne $null) 'a report for another generation is stale'
    $set=AwaitResult bob '^look set'
    Check ($set.ok) 'with no driver able to report, a nearby player''s look is the first'
    $later=AwaitResult bob '^not-owner'
    Check (!$later.ok -and $later.text -match 'only the driver') 'after that only the driver changes it'
    Finish $b bob
    Finish $c carol
    Finish $d dave
    Finish $a alice
    Finish $s server
    $looks=@(Named carol 'vehicle.look' | Where-Object {$_.data.vehicle_id -eq $vehicleId})
    Check ($looks.Count -eq 1 -and $looks[0].data.look -eq "FDB508CB:00000005,$parts,5AD10001:1234ABCD" -and $looks[0].data.generation -eq $generation -and $looks[0].data.entity -eq $entity) 'carol gets the canonical look once (paint and the radio station slot), with the spawn and entity'
    $states=@(Named carol 'vehicle.state' | Where-Object {$_.data.vehicle_id -eq $vehicleId})
    Check ($states.Count -gt 5) "the car kept moving: carol got $($states.Count) vehicle.state notices"
    Check ($states[0].data.look_rev -eq '0' -and $states[-1].data.look_rev -eq $looks[0].data.rev) 'vehicle.state carries look_rev: 0, then the look''s revision'
    Check (@(Named bob 'vehicle.look' | Where-Object {$_.data.vehicle_id -eq $vehicleId}).Count -eq 1) 'bob gets it once too'
    Check (@(Named dave 'vehicle.look').Count -eq 0 -and @(Named dave 'vehicle.state' | Where-Object {$null -ne $_.data.look_rev}).Count -eq 0) 'dave (older client) gets no look and no look_rev'
    Check (@(Named dave 'vehicle.state' | Where-Object {$_.data.vehicle_id -eq $vehicleId}).Count -gt 0) 'and still sees the car'
    $logged=@(Rows server | Where-Object {$_.event -eq 'vehicle_look'})
    Check ($logged.Count -eq 1 -and $logged[0].source -eq 'first_viewer' -and $logged[0].vehicle_id -eq $vehicleId) 'the server logs the first look and its source'
    Write-Output "VEHICLE LOOKS PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
