param([string]$Server,[string]$Client)
# 0.2.43 shared robbery world state through the real server and five headless clients (server/robbery_world_service.hpp,
# robberyWorldCapability). alice, bob and carol (with the capability) rob one place at once: alice and bob smash two
# cases in the same moment, bob and carol grab the same loot (first wins, the other gets "already"). dave is an older
# client: never granted the bit, sent nothing, his report refused. erin walks in later and gets the whole state at once.
# alice leaves mid-robbery: the place goes to another player. Revisions only rise on every screen, nothing is sent twice.
# Prints ROBBERY WORLD PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-robbery-world-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
$toml=Get-Content "$data/gameplay.toml" -Raw
# The default command bucket (5 a second, burst 10) stays: robbery reports have their own limit (bob sends a burst).
# A wide reach for the test models: headless players stand where the server spawns them.
$toml+=@'

[robbery_world]
enabled = true

[[robbery_world.fixtures]]
kind = "case"
model = "0x00000000000000AA"
reach_m = 8

[[robbery_world.fixtures]]
kind = "loot"
model = "0x00000000000000BB"
reach_m = 8
'@
Set-Content "$data/gameplay.toml" $toml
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
function Results($name){@(Rows $name | Where-Object {$_.event -eq 'result'})}
function Finish($p,$name){Check ($p.WaitForExit(40000)) "$name finished";$p.Refresh();Check ($p.ExitCode -eq 0) "$name exit code 0 $(Get-Content "$run/$name.err" -ErrorAction SilentlyContinue)"}
function Events($name){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text.StartsWith('{')} | ForEach-Object {$_.text | ConvertFrom-Json})}
function Named($name,$event){@(Events $name | Where-Object {$_.name -eq $event})}
function Fixtures($notice){if(!$notice.data.fixtures){return @()};@($notice.data.fixtures.Split(';'))}
try{
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','40000') 'server'
    $null=AwaitEvent server gameplay_ready
    $port=(AwaitEvent server listen).port
    $common=@('--port',$port,'--shared-world','1')
    $case1='robbery-fixture 1a2b3c4d case 00000000000000aa 100.00 200.00 0.00 0.00 01'
    $case2='robbery-fixture 1a2b3c4d case 00000000000000aa 102.00 200.00 0.00 0.00 01'
    $ring='robbery-fixture 1a2b3c4d loot 00000000000000bb 101.00 201.00 0.00 0.00 02'
    Write-Output 'alice, bob and carol rob one place at once; dave (older client) is there too'
    $a=Launch $Client ($common+@('--login','synthetic:alice','--robbery-world','1','--duration-ms','9000','--commands',(Quote "pause 4000;$case1"))) 'alice'
    $burst=@(0..13 | ForEach-Object { "robbery-fixture 1a2b3c4d loot 00000000000000bb $(103 + ($_ % 5)) $(202 + [math]::Floor($_ / 5)) 0.00 0.00 02" }) -join ';'
    $b=Launch $Client ($common+@('--login','synthetic:bob','--robbery-world','1','--duration-ms','20000','--commands',(Quote "pause 4000;$case2;$ring;$burst"))) 'bob'
    $c=Launch $Client ($common+@('--login','synthetic:carol','--robbery-world','1','--duration-ms','20000','--commands',(Quote "pause 4000;$ring"))) 'carol'
    $d=Launch $Client ($common+@('--login','synthetic:dave','--duration-ms','20000','--commands',(Quote "pause 4500;$case1"))) 'dave'
    Start-Sleep -Milliseconds 7000
    Write-Output 'erin walks in later'
    $e=Launch $Client ($common+@('--login','synthetic:erin','--robbery-world','1','--duration-ms','9000')) 'erin'
    Finish $a alice
    Finish $e erin
    Finish $b bob
    Finish $c carol
    Finish $d dave
    $s.Kill();$s.WaitForExit()
    $admits=@(Rows server | Where-Object {$_.event -eq 'admit'})
    Check ($admits.Count -eq 5) 'five players admitted'
    Check (@($admits | Where-Object {$_.caps -match 'robbery-world'}).Count -eq 4) 'four granted robbery-world, the older client not'
    Check (@(Results alice | Where-Object {$_.text -eq 'ok'}).Count -eq 1) 'alice''s case accepted'
    Check (@(Results bob | Where-Object {$_.text -eq 'ok'}).Count -ge 1) 'bob''s case accepted in the same moment'
    Check (@(Results bob | Where-Object {$_.text -match 'rate-limited|too_fast'}).Count -eq 0) 'a burst of 16 reports is never rate limited (own limit, not the command bucket)'
    Check (@(Rows server | Where-Object {$_.event -eq 'robbery_fixture' -and $_.verdict -eq 'accepted' -and $_.session -eq (@(Rows server | Where-Object {$_.event -eq 'robbery_fixture' -and $_.x -eq 102})[0].session)}).Count -ge 15) 'all of bob''s burst reached the place'
    $ringResults=@(Results bob | Where-Object {$_.text -eq 'ok' -or $_.text -eq 'already'}) + @(Results carol | Where-Object {$_.text -eq 'ok' -or $_.text -eq 'already'})
    Check (@($ringResults | Where-Object {$_.text -eq 'already'}).Count -eq 1) 'bob and carol on the same loot: one ok, the other already'
    Check (@(Results dave | Where-Object {$_.text -match '^unsupported'}).Count -eq 1) 'dave''s report is refused (no capability)'
    Check (@(Events dave | Where-Object {$_.name -like 'robbery.*'}).Count -eq 0) 'dave is sent nothing of it'
    foreach($n in @('bob','carol')){
        $sites=@(Named $n 'robbery.site' | Where-Object {!$_.data.gone})
        Check ($sites.Count -ge 1) "$n gets the place"
        $revs=@($sites | ForEach-Object {[uint64]$_.data.rev})
        $rising=$true;for($i=1;$i -lt $revs.Count;$i++){if($revs[$i] -lt $revs[$i-1]){$rising=$false}}
        Check $rising "$n's revisions never go back"
        Check ((Fixtures $sites[-1]).Count -eq 17) "$n ends with both cases and all the loot"
        Check (@(Named $n 'robbery.world').Count -ge 1) "$n gets the catalogue"
    }
    $first=@(Named erin 'robbery.site' | Where-Object {!$_.data.gone})
    Check ($first.Count -ge 1 -and (Fixtures $first[0]).Count -eq 17) 'erin walking in gets the whole state at once'
    $bobFinal=(Fixtures (@(Named bob 'robbery.site' | Where-Object {!$_.data.gone})[-1])) | ForEach-Object {($_ -split ',')[0..6] -join ','}
    $carolFinal=(Fixtures (@(Named carol 'robbery.site' | Where-Object {!$_.data.gone})[-1])) | ForEach-Object {($_ -split ',')[0..6] -join ','}
    Check (($bobFinal -join ';') -eq ($carolFinal -join ';')) 'bob and carol see the same place'
    $owners=@(Rows server | Where-Object {$_.event -eq 'robbery_world_owner'})
    Check ($owners.Count -ge 2 -and $owners[0].reason -eq 'first') 'the first robber keeps the place'
    Check (@($owners | Where-Object {$_.reason -eq 'left' -or $_.reason -eq 'away'}).Count -ge 1) 'when they leave it is handed on'
    Write-Output "ROBBERY WORLD PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
