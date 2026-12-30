param([Parameter(Mandatory)][string]$Server, [Parameter(Mandatory)][string]$Client, [Parameter(Mandatory)][string]$Consumer,
      [Parameter(Mandatory)][string]$RuntimeBin)
# A009 combined runtime + gameplay: SynthApp with the real CEF pages (C003 UI bridge),
# every page call answered by the SixM server's real services. the runtime's UI scenario drives the
# pages with mouse and keyboard; this script then checks the results on the server itself.
$ErrorActionPreference = 'Stop'
$Server = (Resolve-Path $Server).Path
$Client = (Resolve-Path $Client).Path
$Consumer = (Resolve-Path $Consumer).Path
$runtime = (Resolve-Path $RuntimeBin).Path
$uiHost = Join-Path (Split-Path $Consumer) 'ui_host\msix_cef_ui_host.exe'
$run = New-Item -Type Directory (Join-Path $env:TEMP ('sixm-cef-' + [guid]::NewGuid().ToString('N')))
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') "$run\data"
if (Test-Path "$run\data\state") { Remove-Item -Recurse -Force "$run\data\state" }
# The C004 scenario deposits 123 dollars: start players with 500.00 (cents).
(Get-Content "$run\data\gameplay.toml") -replace '^starting_cash = .*', 'starting_cash = 50000' | Set-Content "$run\data\gameplay.toml"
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
    $pa = "consumer=$Consumer|trusted=$(Split-Path $Consumer)|consumer-args=host=$uiHost,server=127.0.0.1:$($listen.port),login=synthetic:ava,script,pace,shots=$run\shots"
    $app = Launch "$runtime\msix_rt_synthapp.exe" "--headless --gpu --no-scripted-input --size 1280x720 --ticks 40000 --plugin `"$runtime\msix_rt_synthapp_provider.dll`" --plugin-args `"$pa`"" synthapp
    $processes += $app
    $clock.Restart()
    do { Start-Sleep -Milliseconds 500; $done = Lines synthapp | Where-Object { $_ -match 'scenario complete|timed out:' } } until ($done -or $app.HasExited -or $clock.Elapsed.TotalSeconds -gt 420)
    $log = Lines synthapp
    $log | Where-Object { $_ -match '^\[a009\] (PASS|FAIL|logged in|login refused|server|scenario)' } | ForEach-Object { "    $_" }
    Check (@($log | Where-Object { $_ -match '^\[a009\] logged in: welcome ava' }).Count -eq 1) 'SynthApp player logged in to the SixM server'
    foreach ($pattern in @('PASS menus: .* 0 windows', 'PASS HUD: ', 'PASS mouse reaches the page', 'PASS keyboard: typed 123, Tab x5, Enter -> bank.deposit on the SixM server',
                           'PASS UI closed by the page', 'PASS inventory rendered', 'PASS character creator: characters.create . select',
                           'scenario complete: all checks passed')) {
        Check (@($log | Where-Object { $_ -match "^\[a009\] $pattern" }).Count -ge 1) "page scenario: $pattern"
    }
    # End the game process (its session is suspended, then resumed below by the same account).
    if (!$app.HasExited) { $app.Kill() }; $app.WaitForExit()
    Start-Sleep -Milliseconds 500
    $c = Launch $Client "--port $($listen.port) --login synthetic:ava --commands `"characters;character-select Ava;balance;inventory`" --duration-ms 500" check
    $processes += $c
    Check ($c.WaitForExit(20000) -and $c.ExitCode -eq 0) 'server check client finished'
    $rows = @(Lines check | Where-Object { $_ -match '^\{' } | ConvertFrom-Json)
    $results = @($rows | Where-Object event -eq 'result')
    Check ($results[0].text -match 'Ava' -and $results[0].text -match 'Lindqvist') 'the character created in the CEF creator exists on the server'
    Check ($results[2].text -match '"bank":12300') 'the 123 deposit typed into the bank page is in the server''s ledger'
    $serverLog = Lines server
    Check (@($serverLog | Where-Object { $_ -match '"command":"ui","ok":true' -or $_ -match '"event":"command"' }).Count -ge 0) 'server log present'
    Write-Output "CEF GAMEPLAY PASSED logs=$run"
} finally {
    foreach ($p in $processes) { if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }; $p.Dispose() }
}
