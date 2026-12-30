param([Parameter(Mandatory)][string]$Server, [Parameter(Mandatory)][string]$Consumer,
      [Parameter(Mandatory)][string]$RuntimeBin, [switch]$Interruptions)
$ErrorActionPreference = 'Stop'
$Server = (Resolve-Path $Server).Path
$Consumer = (Resolve-Path $Consumer).Path
$runtime = (Resolve-Path $RuntimeBin).Path
$provider = (Resolve-Path "$runtime/msix_rt_synthapp_provider.dll").Path
$hash = [Security.Cryptography.SHA256]::Create()
$stream = [IO.File]::OpenRead($Consumer)
try { $pin = [BitConverter]::ToString($hash.ComputeHash($stream)).Replace('-','') }
finally { $stream.Dispose(); $hash.Dispose() }
$dir = New-Item -Type Directory (Join-Path $env:TEMP ("sixm-synth-" + [guid]::NewGuid()))
$processes = @()
function Launch($exe,$arguments,$name) {
    $p = Start-Process $exe -ArgumentList $arguments -WorkingDirectory $dir.FullName -PassThru -WindowStyle Hidden -RedirectStandardOutput "$dir/$name.log" -RedirectStandardError "$dir/$name.err"
    $null = $p.Handle
    return $p
}
function Check($ok,$message) { if (!$ok) { throw "$message (logs in $dir)" } }
try {
    if ($Interruptions) {
        $config = "consumer=$Consumer|trusted=$(Split-Path $Consumer)|sha256=$pin|test-control|consumer-args=interruptions"
        $p = Launch "$runtime/msix_rt_synthapp.exe" "--headless --ticks 12 --reload-every 4 --test-mode --plugin ""$provider"" --plugin-args ""$config""" interruptions
        $processes += $p
        Check ($p.WaitForExit(10000) -and $p.ExitCode -eq 0) 'interruption test process failed'
        $lines = @(Get-Content "$dir/interruptions.log")
        Check ($lines -contains 'sixm interrupted lifecycle passed') 'interruption checks failed'
        Check ($lines -contains 'sixm stopped live=0 failed=0 violations=0') 'shutdown after interruption'
        return
    }
    $s = Launch $Server '--port 0 --hz 30 --diagnostics-ms 100 --run-ms 7000' server
    $processes += $s
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $listen = Get-Content "$dir/server.log" | Where-Object { $_ -match '"event":"listen".*\}$' } | ConvertFrom-Json
        if (!$listen) { Start-Sleep -Milliseconds 30 }
    } until ($listen -or $clock.ElapsedMilliseconds -ge 3000)
    Check $listen 'server startup failed'
    foreach ($name in 'a','b') {
        $ticks = if ($name -eq 'a') { 330 } else { 220 }
        $config = "$($listen.port)"
        $extra = ''
        if ($name -eq 'a') { $config += ',cull'; $extra = '--reload-every 150' }
        $argsText = "consumer=$Consumer|trusted=$(Split-Path $Consumer)|sha256=$pin|test-control|consumer-args=$config"
        $processes += Launch "$runtime/msix_rt_synthapp.exe" "--headless --ticks $ticks $extra --test-mode --plugin ""$provider"" --plugin-args ""$argsText""" $name
    }
    foreach ($p in $processes) {
        Check ($p.WaitForExit(14000) -and $p.ExitCode -eq 0) 'process failed'
    }
    $logs = @{}
    $ids = @{}
    foreach ($name in 'a','b') {
        $logs[$name] = @(Get-Content "$dir/$name.log")
        $active = $logs[$name] | Where-Object { $_ -match '^\{"event":"active"' } | ConvertFrom-Json
        Check ($active -and $logs[$name] -contains 'sixm stopped live=0 failed=0 violations=0') "$name lifecycle"
        $ids[$name] = $active.entity
    }
    Check ($ids.a -ne $ids.b) 'duplicate identities'
    Check ($logs.a -contains 'sixm reservation cancellation passed') 'spawn cancellation and queued retirement'
    foreach ($name in 'a','b') {
        $other = if ($name -eq 'a') { $ids.b } else { $ids.a }
        $poses = @($logs[$name] | Where-Object { $_ -match "^sixm remote $other " })
        Check (@($poses | ForEach-Object { ($_ -split ' ')[4..5] -join ' ' } | Select-Object -Unique).Count -ge 3) "$name missing peer movement"
        Check (!($logs[$name] -match "^sixm remote $($ids[$name]) ")) "$name duplicated local player"
        Check (@($logs[$name] -match '^sixm local ').Count -gt 1) "$name missing local observations"
    }
    Check (($logs.a -contains 'sixm entity_lost') -and ($logs.a -contains 'sixm entity_recreated')) 'host cull/rebind'
    Check (($logs.a -contains 'sixm world_lost') -and ($logs.a -match "^sixm remote $($ids.b) 2 ")) 'missing reconstruction after reload'
    $stats = Get-Content "$dir/server.log" | ConvertFrom-Json | Where-Object { $_.event -eq 'server_stats' -and $_.final }
    Check ($stats -and $stats.connections_total -eq 2 -and $stats.disconnections_total -eq 2 -and $stats.entities_active -eq 0 -and $stats.protocol_errors_total -eq 0) 'server cleanup'
    "Two SynthApp clients passed: entities $($ids.a), $($ids.b); cull and reload recovered; live entities 0. Logs: $dir"
} finally {
    foreach ($p in $processes) { if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }; $p.Dispose() }
}
