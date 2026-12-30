# Smooth sync (DESIGN-SMOOTH-SYNC 3B/3D/3E/3F): mixed old and new headless clients on one spatial server at 30 Hz.
# Two clients ask for player samples, pose batches and adaptive rates (--smooth-sync 1), one spatial client does not
# (a 0.2.43 client) and one is planar (no shared frame). Everyone sees everyone else move; only the new clients get
# batches and velocities; the server's peer_stats and net_stats lines report bytes, poses and tick percentiles.
param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client)
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-smooth-'+[guid]::NewGuid().ToString('N'))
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
    $a=Launch $Client "--port $port --duration-ms 12000 --shared-world 1 --smooth-sync 1" newA
    $b=Launch $Client "--port $port --duration-ms 12000 --shared-world 1 --smooth-sync 1" newB
    $c=Launch $Client "--port $port --duration-ms 12000 --shared-world 1 --smooth-sync 0" legacy
    $d=Launch $Client "--port $port --duration-ms 12000" planar
    foreach($p in $children){ Check ($p.WaitForExit(30000) -and $p.ExitCode -eq 0) "a process failed: $($p.Id)" }
    $act=@{}
    foreach($n in 'newA','newB','legacy','planar'){ $act[$n]=Rows $n | Where-Object event -eq active; Check $act[$n] "$n never joined" }
    $smooth=8192+16384+1048576
    foreach($n in 'newA','newB'){
        $stop=Rows $n | Where-Object event -eq stopped
        Check (($stop.caps -band $smooth) -eq $smooth) "$n was not granted smooth sync"
        Check ($stop.pose_batches -gt 100) "$n received no pose batches"
    }
    foreach($n in 'legacy','planar'){
        $stop=Rows $n | Where-Object event -eq stopped
        Check (($stop.caps -band $smooth) -eq 0 -and $stop.pose_batches -eq 0) "$n was sent smooth sync it did not ask for"
    }
    # Everyone sees everyone else moving.
    foreach($viewer in 'newA','newB','legacy','planar'){
        foreach($other in 'newA','newB','legacy','planar'){
            if($viewer -eq $other){continue}
            $r=@(Rows $viewer | Where-Object { $_.event -eq 'remote' -and $_.entity -eq $act[$other].entity })
            Check (@($r.x | Select-Object -Unique).Count -gt 10) "$viewer does not see $other move"
        }
    }
    # The new viewers draw the others on the velocity curve (replica_stats smooth_pct), the legacy one does not.
    $aStats=@(Rows newA | Where-Object event -eq replica_stats)
    Check ($aStats.Count -ge 1) 'newA wrote no replica_stats'
    $aRemote=@($aStats[-1].remotes | Where-Object { $_.entity -eq $act['newB'].entity })
    Check ($aRemote.Count -eq 1 -and $aRemote[0].smooth_pct -gt 90) 'newA does not draw newB on the velocity curve'
    $cStats=@(Rows legacy | Where-Object event -eq replica_stats)
    Check ($cStats.Count -ge 1 -and @($cStats[-1].remotes | Where-Object { $_.smooth_pct -gt 0 }).Count -eq 0) 'the legacy client drew on velocities'
    # The server: no samples refused, batches for the new viewers only, tick percentiles reported, clean shutdown.
    $srvRows=@(Rows server)
    Check (@($srvRows | Where-Object event -eq input_rejected).Count -eq 0) 'the server refused movement'
    $admits=@($srvRows | Where-Object event -eq admit)
    $smoothAdmits=@($admits | Where-Object { $_.caps -like '*player-samples,pose-batch,adaptive-rates*' }).Count
    Check ($smoothAdmits -eq 2) "two smooth admissions ($smoothAdmits of $($admits.Count))"
    # Each connection's first full window can start before its client sends (joining): the later ones count.
    $peers=@($srvRows | Where-Object { $_.event -eq 'peer_stats' -and $_.players_in_view -ge 4 } | Group-Object session | ForEach-Object { $_.Group | Select-Object -Skip 1 })
    $newPeers=@($peers | Where-Object smooth -eq 'sba')
    $oldPeers=@($peers | Where-Object smooth -eq '')
    Check ($newPeers.Count -gt 0 -and $oldPeers.Count -gt 0) 'peer_stats for both kinds of viewer'
    Check (@($newPeers | Where-Object { $_.batches_per_s -le 0 }).Count -eq 0 -and @($oldPeers | Where-Object { $_.batches_per_s -gt 0 }).Count -eq 0) 'batches only to new viewers'
    Check (@($newPeers | Where-Object { $_.samples_in_per_s -lt 20 -or $_.intents_in_per_s -gt 0 }).Count -eq 0) 'new clients send ~30 player samples a second'
    Check (@($oldPeers | Where-Object { $_.samples_in_per_s -gt 0 -or $_.intents_in_per_s -lt 15 }).Count -eq 0) 'old clients send intents'
    $net=@($srvRows | Where-Object { $_.event -eq 'net_stats' -and $_.ticks -gt 0 })
    Check ($net.Count -gt 0 -and $net[-1].tick_p99_us -ge $net[-1].tick_p50_us) 'tick percentiles'
    $final=$srvRows | Where-Object final | Select-Object -Last 1
    Check ($final -and $final.protocol_errors_total -eq 0) 'protocol errors'
    $newBytes=($newPeers | Measure-Object bytes_per_s -Average).Average
    $oldBytes=($oldPeers | Measure-Object bytes_per_s -Average).Average
    $newPoses=($newPeers | Measure-Object batch_entries_per_s -Average).Average
    $oldPoses=($oldPeers | Measure-Object poses_per_s -Average).Average
    $p99=($net | Measure-Object tick_p99_us -Maximum).Maximum
    Write-Output ("PASS: 4 clients (2 new, 1 legacy spatial, 1 planar); per viewer new {0:N0} B/s for {1:N1} poses/s, old {2:N0} B/s for {3:N1} poses/s; tick p99 max {4} us. Evidence $root" -f $newBytes,$newPoses,$oldBytes,$oldPoses,$p99)
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}
