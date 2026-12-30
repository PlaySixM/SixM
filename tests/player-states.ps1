# Player states (0.2.44, shared/player_state.hpp): mixed old and new headless clients on one spatial server.
# A dies 1.5 s in, B carries the player with the lowest entity (A, helpless: the pair agrees), C cycles crouch, scenario,
# ragdoll, getting up and normal; L is a 0.2.43 client that never asks for player states; D joins 6 s late. Every new
# viewer sees the others' states (tag 19 relayed and checked), D gets A's death on enter (late join) with its age, L is
# never sent the tag, and the server reports no protocol error.
param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client)
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-states-'+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($root)
$children=@()
function Launch($exe,$arguments,$name){
    $p=Start-Process $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$root/$name.log" -RedirectStandardError "$root/$name.err"
    $null=$p.Handle
    $script:children+=@($p)
    return $p
}
function Rows($name){ Get-Content "$root/$name.log" | Where-Object { $_ -match '^\{.*\}$' } | ConvertFrom-Json }
function Check($ok,$what){ if(!$ok){ throw "$what (evidence $root)" } }
try {
    $s=Launch $Server "--bind 127.0.0.1 --port 0 --hz 30 --run-ms 17000 --diagnostics-ms 2000 --world-id 17 --spawn-x 120 --spawn-y -45 --spawn-z 32" server
    for($i=0;$i -lt 100;$i++){ $listen=Rows server | Where-Object event -eq listen; if($listen){break}; Start-Sleep -Milliseconds 50 }
    Check $listen 'missing listener'
    $port=$listen.port
    $common="--port $port --shared-world 1 --smooth-sync 1 --adapter walking-marker"
    $a=Launch $Client "$common --duration-ms 13000 --player-states 1 --state-trial dead" A
    Start-Sleep -Milliseconds 300
    $b=Launch $Client "$common --duration-ms 13000 --player-states 1 --state-trial hold" B
    $c=Launch $Client "$common --duration-ms 13000 --player-states 1 --state-trial cycle" C
    $l=Launch $Client "$common --duration-ms 13000" L
    Start-Sleep -Milliseconds 6000
    $d=Launch $Client "$common --duration-ms 6000 --player-states 1" D
    foreach($p in $children){ Check ($p.WaitForExit(30000) -and $p.ExitCode -eq 0) "a process failed: $($p.Id)" }
    $act=@{}
    foreach($n in 'A','B','C','L','D'){ $act[$n]=Rows $n | Where-Object event -eq active; Check $act[$n] "$n never joined" }
    $bit=4194304
    foreach($n in 'A','B','C','D'){
        $stop=Rows $n | Where-Object event -eq stopped
        Check (($stop.caps -band $bit) -eq $bit) "$n was not granted player states"
        Check ($stop.states_presented -gt 0) "$n presented no state"
    }
    $lstop=Rows L | Where-Object event -eq stopped
    Check (($lstop.caps -band $bit) -eq 0 -and $lstop.states_presented -eq 0) 'the legacy client was sent player states'
    Check (@(Rows L | Where-Object event -eq remote_state).Count -eq 0) 'the legacy client logged remote states'
    # The others' states as each new viewer sees them.
    $ea=$act['A'].entity; $eb=$act['B'].entity; $ec=$act['C'].entity
    foreach($viewer in 'B','C','D'){
        $dead=@(Rows $viewer | Where-Object { $_.event -eq 'remote_state' -and $_.player -eq $ea -and $_.posture -eq 'dead' })
        Check ($dead.Count -ge 1) "$viewer does not see A dead"
    }
    foreach($viewer in 'A','B','D'){
        $seen=@(Rows $viewer | Where-Object { $_.event -eq 'remote_state' -and $_.player -eq $ec } | ForEach-Object posture | Select-Object -Unique)
        # D is there for 6 s of C's 7.5 s cycle: it sees most of it.
        $wants=if($viewer -eq 'D'){@('scenario')}else{@('crouch','scenario','ragdoll','getting_up')}
        foreach($want in $wants){ Check ($seen -contains $want) "$viewer does not see C $want (saw $($seen -join ','))" }
        Check ($seen.Count -ge 3) "$viewer sees too few of C's postures ($($seen -join ','))"
        $sc=@(Rows $viewer | Where-Object { $_.event -eq 'remote_state' -and $_.player -eq $ec -and $_.posture -eq 'scenario' })
        Check ($sc[0].arg -eq 2712847316) "$viewer got the wrong scenario hash ($($sc[0].arg))"
    }
    # B carries A (the lowest entity): the link reaches C and D, and A is helpless (dead), so the pair agrees.
    Check ($ea -lt $eb -and $ea -lt $ec) 'A has the lowest entity'
    foreach($viewer in 'C','D'){
        $hold=@(Rows $viewer | Where-Object { $_.event -eq 'remote_state' -and $_.player -eq $eb -and $_.role -eq 1 -and $_.link -eq $ea -and $_.kind -eq 1 })
        Check ($hold.Count -ge 1) "$viewer does not see B carry A"
    }
    # Late join: D's first record of A is its enter, already dead, with the age of the death.
    $first=@(Rows D | Where-Object { $_.event -eq 'remote_state' -and $_.player -eq $ea })[0]
    Check ($first.enter -eq $true -and $first.posture -eq 'dead' -and $first.elapsed_ms -gt 3000) "D did not get A's death on enter ($($first | ConvertTo-Json -Compress))"
    $dstop=Rows D | Where-Object event -eq stopped
    Check ($dstop.state_rebases -ge 2) 'D took the entered states as baselines'
    # The server: states accepted, the carry link accepted, no protocol errors, the legacy client never refused.
    $srv=@(Rows server)
    $states=@($srv | Where-Object event -eq player_state)
    Check (@($states | Where-Object { $_.posture -eq 'dead' -and $_.accepted }).Count -ge 1) 'the server took no death'
    Check (@($states | Where-Object { $_.role -eq 1 -and $_.link -eq $ea -and $_.accepted }).Count -ge 1) 'the server took no carry'
    $admits=@($srv | Where-Object event -eq admit)
    Check (@($admits | Where-Object { $_.caps -like '*player-states*' }).Count -eq 4) 'four player-state admissions'
    $final=$srv | Where-Object final | Select-Object -Last 1
    Check ($final -and $final.protocol_errors_total -eq 0) 'protocol errors'
    Write-Output ("PASS: 5 clients (4 with player states, 1 legacy); {0} state changes accepted; late joiner got A dead after {1} ms. Evidence $root" -f $states.Count,$first.elapsed_ms)
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}
