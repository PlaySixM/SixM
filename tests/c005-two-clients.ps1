param([Parameter(Mandatory)][string]$Server, [Parameter(Mandatory)][string]$Client, [Parameter(Mandatory)][string]$Consumer,
      [Parameter(Mandatory)][string]$RuntimeBin, [switch]$Windowed)
# C005 combined multiplayer + gameplay: two SynthApp clients (ava, ben) on one SixM dedicated server.
# Each runs the combined consumer (A011 remote-player presentation + A009 server-backed CEF pages) with the
# scripted scenario: characters, bank, inventory, UI recovery, then the C005 steps (see the other player
# move, buy and drop an item through the inventory page, disconnect, reconnect, money unchanged). This script
# then cross-checks the two logs (each saw the other's entities from both of its sessions) and the server.
$ErrorActionPreference = 'Stop'
$Server = (Resolve-Path $Server).Path
$Client = (Resolve-Path $Client).Path
$Consumer = (Resolve-Path $Consumer).Path
$runtime = (Resolve-Path $RuntimeBin).Path
$uiHost = Join-Path (Split-Path $Consumer) 'ui_host\msix_cef_ui_host.exe'
$run = New-Item -Type Directory (Join-Path $env:TEMP ('sixm-c005-' + [guid]::NewGuid().ToString('N')))
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') "$run\data"
if (Test-Path "$run\data\state") { Remove-Item -Recurse -Force "$run\data\state" }
# The scenario deposits 123 dollars and buys water: start players with 500.00 (cents).
(Get-Content "$run\data\gameplay.toml") -replace '^starting_cash = .*', 'starting_cash = 50000' | Set-Content "$run\data\gameplay.toml"
$players = [ordered]@{ ava = @('Ava', 'Lindqvist'); ben = @('Ben', 'Okafor') }
$processes = @()
function Launch($exe, $arguments, $name) {
    $p = Start-Process $exe -ArgumentList $arguments -WorkingDirectory $run.FullName -PassThru -WindowStyle Hidden -RedirectStandardOutput "$run\$name.log" -RedirectStandardError "$run\$name.err"
    $null = $p.Handle
    return $p
}
function Lines($name) { @(Get-Content "$run\$name.log" -ErrorAction SilentlyContinue) }
function Check($ok, $why) { if (!$ok) { throw "FAILED: $why (logs in $run)" }; Write-Output "  [ ok ] $why" }
try {
    $s = Launch $Server "--port 0 --data `"$run\data`" --diagnostics-ms 0" server
    $processes += $s
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do { $listen = Lines server | Where-Object { $_ -match '"event":"listen"' } | ConvertFrom-Json; if (!$listen) { Start-Sleep -Milliseconds 50 } } until ($listen -or $clock.ElapsedMilliseconds -gt 15000)
    Check $listen 'server started with gameplay'
    $apps = @{}
    foreach ($name in $players.Keys) {
        $first, $last = $players[$name]
        $pa = "consumer=$Consumer|trusted=$(Split-Path $Consumer)|consumer-args=host=$uiHost,server=127.0.0.1:$($listen.port),login=synthetic:$name,first=$first,last=$last,script,pace,c005,shots=$run\shots-$name"
        $mode = if ($Windowed) { '' } else { '--headless ' }
        $apps[$name] = Launch "$runtime\msix_rt_synthapp.exe" "$mode--gpu --no-scripted-input --size 1280x720 --ticks 200000 --plugin `"$runtime\msix_rt_synthapp_provider.dll`" --plugin-args `"$pa`"" $name
        $processes += $apps[$name]
    }
    $clock.Restart()
    do {
        Start-Sleep -Milliseconds 1000
        $finished = @($players.Keys | Where-Object { (Lines $_) -match '^\[a009\] (C005 left the server|FAIL timed out:)' -or $apps[$_].HasExited })
    } until ($finished.Count -eq $players.Count -or $clock.Elapsed.TotalSeconds -gt 840)
    $logs = @{}; $sessions = @{}
    foreach ($name in $players.Keys) {
        $logs[$name] = Lines $name
        Write-Output "  -- $name"
        $logs[$name] | Where-Object { $_ -match '^\[a009\] (PASS|FAIL|logged in|login refused|player|disconnected|reconnect|store|scenario|C005)' } | ForEach-Object { "    $_" }
        # One "active" line per session: entity ids before and after the reconnect.
        $sessions[$name] = @($logs[$name] | Where-Object { $_ -match '^\{"event":"active"' } | ConvertFrom-Json)
    }
    foreach ($name in $players.Keys) {
        $log = $logs[$name]
        $first = $players[$name][0]
        Check (@($log -match "^\[a009\] logged in: welcome $name").Count -eq 2) "${name}: logged in, then logged in again after the reconnect"
        foreach ($pattern in @('PASS menus: .* 0 windows', 'PASS HUD: ', 'PASS mouse reaches the page', 'PASS keyboard: typed 123, Tab x5, Enter -> bank.deposit on the SixM server',
                               'PASS UI closed by the page', 'PASS inventory rendered', 'PASS character creator: characters.create . select', 'PASS recovery: ',
                               'PASS multiplayer: player \d+ seen moving', 'PASS store: bought 2 water', 'PASS inventory: selected the item and pressed Drop',
                               'PASS disconnect: clean leave', 'PASS reconnect: ', 'PASS after the reconnect the other player is presented again',
                               'PASS bank after the reconnect', 'scenario complete: all checks passed', 'C005 left the server cleanly')) {
            Check (@($log -match "^\[a009\] $pattern").Count -ge 1) "${name}: $pattern"
        }
        Check (@($log -match '^\[a009\] FAIL').Count -eq 0) "${name}: no failed check"
        Check ($sessions[$name].Count -eq 2 -and $sessions[$name][0].entity -ne $sessions[$name][1].entity) "${name}: two server sessions (entities $($sessions[$name].entity -join ', '))"
    }
    # Each client presented the other player from both of that player's sessions, moving, and never itself.
    foreach ($name in $players.Keys) {
        $other = @($players.Keys | Where-Object { $_ -ne $name })[0]
        foreach ($s in $sessions[$other]) {
            $poses = @($logs[$name] | Where-Object { $_ -match "^sixm remote $($s.entity) " } | ForEach-Object { ($_ -split ' ')[4..5] -join ' ' } | Select-Object -Unique)
            Check ($poses.Count -ge 3) "${name} saw ${other}'s entity $($s.entity) move through $($poses.Count) positions"
        }
        foreach ($s in $sessions[$name]) {
            Check (!($logs[$name] -match "^sixm remote $($s.entity) ")) "${name} never presented its own entity $($s.entity)"
        }
    }
    # The server's own state, read by a separate client once the players have left.
    foreach ($p in $apps.Values) { if (!$p.HasExited) { $p.Kill() }; $p.WaitForExit() }
    foreach ($name in $players.Keys) {
        $first, $last = $players[$name]
        $c = Launch $Client "--port $($listen.port) --login synthetic:$name --commands `"characters;inventory;balance`" --duration-ms 500" "check-$name"
        $processes += $c
        Check ($c.WaitForExit(20000) -and $c.ExitCode -eq 0) "server check client for $name finished"
        $results = @(Lines "check-$name" | Where-Object { $_ -match '^\{' } | ConvertFrom-Json | Where-Object event -eq 'result')
        $results | ForEach-Object { "    $name> $($_.text)" }
        Check ($results[0].text -match "$first $last") "${name}: the character created in the CEF creator ($first $last) is on the server"
        Check ($results[1].text -match 'water' -and $results[1].text -notmatch 'water[^0-9]*2') "${name}: the server inventory has the water left after the page's Drop"
    }
    $serverLog = Lines server
    Check (@($serverLog -match '"event":"login"').Count -ge 4) 'server: four logins (two per player)'
    Check (@($serverLog -match '"event":"protocol_error"').Count -eq 0) 'server: no protocol errors'
    Write-Output "C005 TWO CLIENTS PASSED logs=$run"
} finally {
    foreach ($p in $processes) { if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }; $p.Dispose() }
}
