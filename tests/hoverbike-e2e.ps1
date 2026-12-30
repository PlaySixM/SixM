param([string]$Server,[string]$Client)
# Skyhook end to end: the real server with [hoverbike] on and three real clients with the mock adapter (no game). alice
# gets a hoverbike from example.hoverbike and fires homing rockets at bob's, who drops flares; both see every launch and
# every end once; carol's client is on a server that has hoverbikes but does not use vehicles, and gets nothing of it.
# Then alice gets off in the air and nobody says where the bike fell: the server takes it away. A second server with the
# default settings refuses the spawn. Prints HOVERBIKE PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-hoverbike-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$source=Split-Path $PSScriptRoot
function Prepare($data,$on){
    Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
    if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
    Copy-Item -Recurse (Join-Path $source 'server/examples/example.hoverbike') "$data/resources/"
    Copy-Item -Recurse (Join-Path $source 'server/examples/vehicles.freeroam') "$data/resources/"  # its getout
    Set-Content "$data/resources/example.hoverbike/config.toml" "spawn_distance_m = 3.5`nidle_despawn_s = 120`nplayers_may_refill = true"
    Set-Content "$data/vehicle-catalogue.json" '{"models": {"pulsebike": {"label": "Skyhook", "category": "motorcycle", "seats": 2, "asset": "pulsebike", "key": "0x036FE6FD0A3959A0", "support": "experimental"}}}'
    $toml=Get-Content "$data/gameplay.toml" -Raw
    $toml=$toml.Replace('command_burst = 10','command_burst = 40').Replace('commands_per_second = 5','commands_per_second = 20')
    $toml=$toml.Replace('# catalogue_file = "vehicle-catalogue.json"','catalogue_file = "vehicle-catalogue.json"')
    $toml=[regex]::Replace($toml,'(?m)^\[grants\]\r?$',"[grants]`n`"example.hoverbike`" = [`"sixm.hoverbike`", `"world.read`", `"instances.read`", `"commands.register`"]")
    $toml=[regex]::Replace($toml,'(?m)^allowed = \[',"allowed = [`"hoverbike`", `"hoverbike-refill`", ")
    if($on){$toml+="`n[hoverbike]`nenabled = true`nmax_bikes = 2`nflare_cooldown_s = 4`nflare_s = 1`nsafe_spawn_m = 0`n"}
    Set-Content "$data/gameplay.toml" $toml
}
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
function Told($name){@(Rows $name | Where-Object {$_.event -eq 'hover_notice'} | ForEach-Object {$_.text | ConvertFrom-Json})}
function Said($name,$event){@(Told $name | Where-Object {$_.name -eq "sixm.hover.$event"} | ForEach-Object {$_.data})}
try{
    Prepare "$run/data" $true
    $s=Launch $Server @('--port','0','--data',(Quote "$run/data"),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','80000') 'server'
    $null=AwaitEvent server gameplay_ready
    Check (@(Rows server | Where-Object event -eq resource_failed).Count -eq 0) 'no resource failed'
    Check ((AwaitEvent server hoverbike).enabled) 'the server says hoverbikes are on'
    $port=(AwaitEvent server listen).port
    $common=@('--port',$port,'--shared-world','1')
    # Both stand until they ride, so both circles are the same every time; bob goes round faster, so he comes before alice's nose.
    $b=Launch $Client ($common+@('--login','synthetic:bob','--vehicles','1','--power-trial','stand','--vehicle-drive','25','--hover-trial','flares','--duration-ms','30000','--commands',(Quote 'hoverbike;pause 11000;getout;pause 16000'))) 'bob'
    $null=AwaitResult bob '^hoverbike '
    $a=Launch $Client ($common+@('--login','synthetic:alice','--vehicles','1','--power-trial','stand','--vehicle-drive','15','--hover-trial','fire','--duration-ms','40000','--commands',(Quote 'hoverbike;pause 9000;hoverbike-refill;pause 9000;getout;pause 1000;hoverbike-refill;pause 15000'))) 'alice'
    $c=Launch $Client ($common+@('--login','synthetic:carol','--duration-ms','16000')) 'carol'
    $null=AwaitResult alice '^hoverbike '
    Finish $b 'bob'; Finish $a 'alice'; Finish $c 'carol'
    $mine=@(Said alice launch); $his=@(Said bob launch)
    Check ($mine.Count -ge 4) "alice's rockets left ($($mine.Count))"
    Check (@($mine | Where-Object {$_.target -gt 0}).Count -ge 3) 'locked on bob'
    Check (@($his | Where-Object {$id=$_.id; @($mine | Where-Object {$_.id -eq $id}).Count -eq 1}).Count -eq $his.Count -and $his.Count -ge 4) 'bob is told of the same rockets'
    $ends=@(Said bob end)
    foreach($l in $his){ if(@($ends | Where-Object {$_.id -eq $l.id}).Count -gt 1){ throw "FAILED: rocket $($l.id) ended twice" } }
    Check (@($his | Where-Object {$id=$_.id; @($ends | Where-Object {$_.id -eq $id}).Count -eq 1}).Count -ge $his.Count-2) 'each ends once'
    $same=@($ends | Where-Object {$e=$_; $m=@(Said alice end | Where-Object {$_.id -eq $e.id}); $m.Count -eq 1 -and $m[0].x -eq $e.x -and $m[0].entity -eq $e.entity})
    Check ($same.Count -ge $ends.Count-1) 'at the same place on both screens'
    Check (@(Said bob flares).Count -ge 3) 'flares are told'
    # Bob only turns: of the rockets that were after him and that no flare drew away, most have to meet him.
    $fooled=@(Said bob flares | ForEach-Object {@($_.fooled)})
    $after=@($mine | Where-Object {$_.target -gt 0 -and $fooled -notcontains $_.id})
    $met=@($after | Where-Object {$id=$_.id; @($ends | Where-Object {$_.id -eq $id -and $_.entity -gt 0}).Count})
    Check ($met.Count -ge 1 -and $met.Count*2 -ge $after.Count) "homing rockets met the bike ($($met.Count) of $($after.Count), $($fooled.Count) drawn away by flares)"
    $ammo=@(Said alice ammo)
    Check ($ammo.Count -ge 5 -and $ammo[0].rockets -eq 20 -and $ammo[-1].rockets -lt 20) 'the rider is told what is left'
    Check (@(Told carol).Count -eq 0) 'a client without vehicles hears nothing'
    Check (@($ammo | Where-Object {$_.rockets -eq 20}).Count -ge 2 -and (AwaitResult alice '^refilled').ok) 'a resource fills them again'
    Check ((AwaitResult alice '^no hoverbike').ok) 'and sees who rides none'
    $his=@(Rows alice | Where-Object {$_.event -eq 'vehicle' -and !$_.controlled})
    Check ($his[-1].z -lt 1 -and @($his | Where-Object {$_.z -gt 5}).Count -gt 5) "bob's bike lies where his game says it fell"
    $flying=@(Rows bob | Where-Object {$_.event -eq 'vehicle' -and !$_.controlled -and $_.z -gt 5})
    Check ($flying.Count -gt 5) "bob sees alice's bike in the air"
    foreach($who in 'alice','bob'){
        $results=@(Rows $who | Where-Object event -eq 'result')
        $refused=@($results | Where-Object {!$_.ok -and $_.text -notmatch '^rate-limited: one damage'})
        # A report on the bike's condition that was on its way when the rider got off is refused, and rightly: one each time.
        $late=@($refused | Where-Object {$r=$_.request; $_.text -match "^not-owner: only the driver reports" -and @($results | Where-Object {$_.request -eq $r-1 -and $_.ok -and $_.text -eq 'left vehicle'}).Count -eq 1})
        Check ($refused.Count -eq $late.Count) "every command of $who was accepted"
    }
    $null=AwaitEvent server hoverbike_lost 1 20000
    Check (@(Rows server | Where-Object event -eq hoverbike_lost).Count -eq 1) 'only the hoverbike that nobody saw land is taken away'
    if(!$s.HasExited){$s.Kill();$s.WaitForExit()}

    Prepare "$run/off" $false
    $s2=Launch $Server @('--port','0','--data',(Quote "$run/off"),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','20000') 'server2'
    $null=AwaitEvent server2 gameplay_ready
    $port=(AwaitEvent server2 listen).port
    $d=Launch $Client @('--port',$port,'--shared-world','1','--login','synthetic:dave','--vehicles','1','--duration-ms','6000','--commands',(Quote 'hoverbike;pause 1000')) 'dave'
    Check ((AwaitResult dave '^off').text -match 'no hoverbikes') 'off by default: no hoverbike without [hoverbike] enabled'
    Finish $d 'dave'
    $s2.Kill();$s2.WaitForExit()

    Add-Content "$run/off/gameplay.toml" "`n[hoverbike]`nenabled = true`ntop_speed_mps = 500"
    $s3=Launch $Server @('--port','0','--data',(Quote "$run/off"),'--world-id','9','--run-ms','5000') 'server3'
    Check ($s3.WaitForExit(10000) -and $s3.ExitCode -ne 0) 'a wrong value stops the start'
    Check ((Get-Content "$run/server3.err","$run/server3.jsonl" -Raw) -match 'hoverbike\] top_speed_mps is 15-75') 'and says which'
    Write-Output "HOVERBIKE PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
