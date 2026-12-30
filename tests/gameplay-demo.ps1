param([string]$Server,[string]$Client)
# A008 two-client demonstration of the integrated dedicated server (persistent sessions,
# characters, Lua resources, anti-cheat, crash recovery). Prints DEMO PASSED or throws.
$ErrorActionPreference='Stop'
. "$PSScriptRoot/observed-client.ps1"
$run=Join-Path (Get-Location) ('evidence-gameplay-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Quote($s){'"'+$s+'"'}
function Launch($exe,$arguments,$name){
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle;$processes.Add($p);return $p
}
# Complete log lines as JSON objects. Text after the last newline is a line the process is still
# writing: it is left for the next read. A complete line that starts with '{' must be valid JSON;
# one that is not is malformed output and fails the test instead of being skipped.
function Rows($name){
    # A .NET read shared with the writer: always one string, whatever the writer is doing.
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
function AwaitEvent($name,$event,$count=1,$ms=10000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count -ge $count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function Finish($p,$name){Check ($p.WaitForExit(30000)) "$name finished";$p.Refresh();Check ($p.ExitCode -eq 0) "$name exit code 0 $(Get-Content "$run/$name.err" -ErrorAction SilentlyContinue)"}
function Results($name){@(Rows $name | Where-Object {$_.event -eq 'result'})}
function Notices($name){@(Rows $name | Where-Object {$_.event -eq 'notice'} | ForEach-Object {$_.text})}
function AwaitNotice($name,$pattern,$ms=10000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{if(@(Notices $name | Where-Object {$_ -match $pattern}).Count){return};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing a notice matching $pattern (evidence $run)"
}
function Wallets($name){@(Notices $name | Where-Object {$_ -match '"name":"wallet.changed"'} | ForEach-Object {($_ | ConvertFrom-Json).data})}
try{
    Write-Output 'phase 1: server with gameplay data'
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--diagnostics-ms','500') 'server'
    $ready=AwaitEvent server gameplay_ready
    Check ($ready.resources -eq 5) 'five Lua resources started'
    $port=(AwaitEvent server listen).port

    Write-Output 'phase 2: two players log in, get characters and see each other move'
    $b=Launch $Client @('--port',$port,'--login','synthetic:bob','--commands',(Quote 'balance;duty courier'),'--duration-ms','60000') 'bob'
    $bobActive=AwaitEvent bob active
    $bobLogin=AwaitEvent bob login
    Check ($bobLogin.ok -and $bobLogin.text -match 'playing Bob') 'bob logged in and plays Bob'
    $commands="balance;deposit 5000;pay $($bobActive.session) 1500 k1;pay $($bobActive.session) 1500 k1;buy water 2;inventory;script stop all;pay $($bobActive.session) 999999999 k2;help"
    $a=Launch $Client @('--port',$port,'--login','synthetic:alice','--commands',(Quote $commands),'--duration-ms','2500') 'alice'
    Finish $a alice
    $aliceLogin=AwaitEvent alice login
    Check ($aliceLogin.ok -and $aliceLogin.text -match 'playing Alice') 'alice logged in and plays Alice (created on first login)'
    $r=Results alice
    Check ($r[0].ok -and $r[0].text -match '"cash":10000') 'starting cash 100.00'
    Check ($r[2].ok -and $r[2].text -match '"replayed":false') 'alice pays bob 15.00'
    Check ($r[3].ok -and $r[3].text -match '"replayed":true') 'the same request again is not paid twice'
    Check ($r[5].ok -and $r[5].text -match '"water":2') 'items bought and in the inventory'
    Check (!$r[6].ok -and $r[6].text -match 'unknown command') 'anti-cheat: admin command refused to a player'
    Check (!$r[7].ok -and $r[7].text -match 'insufficient-funds|amount-limit') 'anti-cheat: overspending refused'
    $remote=@(Rows alice | Where-Object {$_.event -eq 'remote' -and $_.entity -eq $bobActive.entity})
    Check ($remote.Count -gt 3) 'alice sees bob moving'
    Check (@($remote | Where-Object player_name -ieq 'bob').Count -gt 0) 'Alice receives the server-selected public name on Bob''s visible entity'
    AwaitNotice bob 'received 15.00 USD'
    $w=Wallets alice
    Check ($w.Count -ge 2 -and $w[0].cash -eq 100 -and $w[0].bank -eq 0) 'HUD: the active character''s wallet is sent at login'
    Check ($w[-1].cash -eq 47 -and $w[-1].bank -eq 35) 'HUD: the wallet is refreshed after a shop purchase'
    Check (@(Notices alice | Where-Object {$_ -match '"name":"inventory.changed"'}).Count -ge 2) 'HUD: the inventory is sent at login and after the purchase'
    Check (@(Notices bob | Where-Object {$_ -match 'received 15.00 USD'}).Count -eq 1) 'bob is notified of exactly one payment'

    Write-Output 'phase 3: anti-cheat'
    $dup=Launch $Client @('--port',$port,'--login','synthetic:bob','--duration-ms','300') 'duplicate'
    Finish $dup duplicate
    Check (!(AwaitEvent duplicate login).ok -and (AwaitEvent duplicate login).text -match 'duplicate') 'a second login of bob is refused'
    $spam=(1..25 | ForEach-Object {'balance'}) -join ';'
    $c=Launch $Client @('--port',$port,'--login','synthetic:carol','--commands',$spam,'--duration-ms','300') 'carol'
    Finish $c carol
    Check (@(Results carol | Where-Object {$_.text -match 'rate-limited'}).Count -gt 0) 'command flood is rate limited'
    $x=Launch $Client @('--port',$port,'--login','not-a-credential','--duration-ms','1500') 'intruder'
    Finish $x intruder
    Check (!(AwaitEvent intruder login).ok) 'an invalid credential is refused'
    $intruder=AwaitEvent intruder active
    Check (@(Rows server | Where-Object {$_.event -eq 'movement_refused' -and $_.session -eq "$($intruder.session)"}).Count -eq 1) 'anti-cheat: no movement without an active character'

    Write-Output 'phase 4: bob loses his connection, then the server crashes'
    Start-Sleep -Milliseconds 600
    $b.Kill();$b.WaitForExit()
    $null=AwaitEvent server cleanup 5
    Start-Sleep -Milliseconds 300
    $stats=@(Rows server | Where-Object event -eq server_stats)
    Check (@($stats | Where-Object {$_.clients_playing -ge 2}).Count -gt 0) 'two players were playing at the same time'
    $s.Kill();$s.WaitForExit()

    Write-Output 'phase 5: restart; bob resumes, alice comes back to her saved state'
    $s2=Launch $Server @('--port','0','--data',(Quote $data),'--diagnostics-ms','0','--run-ms','9000') 'server2'
    $ready2=AwaitEvent server2 gameplay_ready
    Check ($ready2.recovered_sessions -eq 1) 'bob''s suspended session was recovered after the crash'
    $port2=(AwaitEvent server2 listen).port
    $b2=Launch $Client @('--port',$port2,'--login','synthetic:bob','--commands','balance','--duration-ms','500') 'bob2'
    Finish $b2 bob2
    Check ((AwaitEvent bob2 login).text -match 'session resumed.; playing Bob') 'bob resumes the same character'
    Check ((Results bob2)[0].text -match '"bank":1500') 'bob still has the payment'
    $a2=Start-ObservedClient $Client @('--port',$port2,'--login','synthetic:alice','--commands',(Quote 'balance;inventory;characters;character-create Alina;character-select Alice')) "$run/alice2"
    $walletDeadline=[datetime]::UtcNow.AddSeconds(10)
    do{
        if(@(Wallets alice2).Count -ge 3 -or $a2.p.HasExited){break}
        Start-Sleep -Milliseconds 100
    }while([datetime]::UtcNow -lt $walletDeadline)
    if(!$a2.p.HasExited){$a2.p.StandardInput.WriteLine('quit')}
    Finish $a2.p alice2
    Close-ObservedClient $a2;$a2=$null
    $r2=Results alice2
    $w2=Wallets alice2
    Check ($r2[3].ok -and $r2[4].ok -and $w2.Count -ge 3) 'alice creates Alina, then switches back to Alice'
    Check ($w2[-2].cash -eq 100 -and $w2[-2].bank -eq 0) 'HUD: selecting a new character shows its own wallet'
    Check ($w2[-1].cash -eq 47 -and $w2[-1].bank -eq 35) 'HUD: switching back shows Alice''s wallet again'
    Check ($r2[0].text -match '"bank":3500' -and $r2[0].text -match '"cash":4700') 'alice''s money persisted'
    Check ($r2[1].text -match '"water":2') 'alice''s items persisted'
    Check ($r2[2].text -eq 'Alice') 'alice has one character'
    Finish $s2 server2
    $ac=AwaitEvent server2 anticheat
    Check ($ac.commands_refused -eq 0 -and $ac.logins -eq 2) 'second run: clean counters'
    $first=@(Rows server | Where-Object event -eq command_refused)
    Check ($first.Count -ge 1) 'refused commands are logged'
    Write-Output "DEMO PASSED evidence=$run"
}finally{
    Close-ObservedClient $a2
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
