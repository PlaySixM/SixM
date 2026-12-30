param([string]$Server, [string]$Client, [string]$Directory)
# A009 server discovery: status query without joining, central directory (registration, private
# listing, heartbeat, graceful removal, stale expiry), graceful client leave.
$ErrorActionPreference = 'Stop'
$run = New-Item -Type Directory (Join-Path $env:TEMP ('sixm-discovery-' + [guid]::NewGuid().ToString('N')))
$processes = @()
function Launch($exe, $arguments, $name) {
    $p = Start-Process $exe -ArgumentList $arguments -WorkingDirectory $run.FullName -PassThru -WindowStyle Hidden -RedirectStandardOutput "$run\$name.log" -RedirectStandardError "$run\$name.err"
    $null = $p.Handle
    return $p
}
# Complete log lines as JSON objects. Text after the last newline is a line the process is still
# writing: it is left for the next read. A complete line that starts with '{' must be valid JSON;
# one that is not is malformed output and fails the test instead of being skipped.
function Rows($name) {
    # A .NET read shared with the writer: always one string, whatever the writer is doing.
    $path = "$run\$name.log"
    if (!(Test-Path $path)) { return @() }
    $fs = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try { $text = [string](New-Object IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() }
    if (!$text) { return @() }
    $end = $text.LastIndexOf([char]10)
    if ($end -lt 0) { return @() }
    @($text.Substring(0, $end).Split("`n") | ForEach-Object { $_.TrimEnd("`r") } | Where-Object { $_.StartsWith('{') } | ForEach-Object {
        $line = $_
        try { $line | ConvertFrom-Json -ErrorAction Stop } catch { throw "malformed JSON line in the $name log ($run): $line" }
    })
}
function Check($ok, $why) { if (!$ok) { throw "FAILED: $why (logs in $run)" }; Write-Output "  [ ok ] $why" }
function Await($name, $event, $ms = 10000) {
    $c = [Diagnostics.Stopwatch]::StartNew()
    do { $r = @(Rows $name | Where-Object event -eq $event); if ($r.Count) { return $r[-1] }; Start-Sleep -Milliseconds 50 } while ($c.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (logs in $run)"
}
try {
    Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') "$run\data"
    if (Test-Path "$run\data\state") { Remove-Item -Recurse -Force "$run\data\state" }
    [IO.File]::WriteAllText("$run\reg.token", [guid]::NewGuid().ToString('N'))
    [IO.File]::WriteAllText("$run\dev.token", [guid]::NewGuid().ToString('N'))
    $dev = (Get-Content -Raw "$run\dev.token").Trim()
    $d = Launch $Directory "--port 0 --token-file `"$run\reg.token`" --dev-token-file `"$run\dev.token`" --expire-s 10" directory
    $processes += $d
    $dirPort = (Await directory listen).port
    $cfg = Get-Content "$run\data\gameplay.toml"
    $cfg = $cfg -replace '^url = ""', "url = `"http://127.0.0.1:$dirPort`"" -replace '^token_file = ""', "token_file = `"$($run.FullName.Replace('\','/'))/reg.token`"" -replace '^heartbeat_s = .*', 'heartbeat_s = 5'
    $cfg = $cfg -replace '^tags = .*', 'tags = ["dev", "discovery-test"]'
    Set-Content "$run\data\gameplay.toml" $cfg
    $s = Launch $Server "--port 0 --data `"$run\data`" --diagnostics-ms 0" server
    $processes += $s
    $port = (Await server listen).port
    $null = Await server directory_registered

    # Status query without joining.
    $q = Launch $Client "--port $port --query 1 --timeout-ms 3000" query
    Check ($q.WaitForExit(10000) -and $q.ExitCode -eq 0) 'status query answered'
    $st = Await query status
    Check ($st.name -eq 'My test server' -and $st.capacity -eq 32 -and $st.players -eq 0 -and $st.gameplay -and $st.protocol -eq '1.2' -and $st.version -and $st.region -eq 'local' -and $st.mode -eq 'freeroam' -and ($st.tags -contains 'discovery-test') -and $st.ping_ms -ge 0) 'status: name, capacity, players, version, protocol, region, mode, tags, ping'
    Check (@(Rows server | Where-Object event -eq join).Count -eq 0) 'the query did not join the game'
    $u = Launch $Client "--host 10.255.255.1 --port $port --query 1 --timeout-ms 1500" unreachable
    $clock = [Diagnostics.Stopwatch]::StartNew()
    Check ($u.WaitForExit(6000) -and $u.ExitCode -ne 0 -and $clock.ElapsedMilliseconds -lt 5000) "unreachable server fails within the timeout ($($clock.ElapsedMilliseconds) ms)"

    # Directory: private (synthetic auth) servers are hidden from anonymous listings.
    $anon = Invoke-RestMethod "http://127.0.0.1:$dirPort/v1/servers"
    Check (@($anon.servers).Count -eq 0) 'synthetic-auth server is not in the public listing'
    $mine = Invoke-RestMethod "http://127.0.0.1:$dirPort/v1/servers" -Headers @{ Authorization = "Bearer $dev" }
    $entry = @($mine.servers)[0]
    Check ($entry.port -eq $port -and $entry.host -eq '127.0.0.1' -and $entry.visibility -eq 'private' -and $entry.capacity -eq 32) 'dev token sees the private entry with host, port and capacity'
    $denied = $false
    try { Invoke-RestMethod -Method Post "http://127.0.0.1:$dirPort/v1/servers" -Body '{"name":"rogue","port":1}' -ContentType 'application/json' } catch { $denied = $_.Exception.Response.StatusCode.value__ -eq 401 }
    Check $denied 'registration without the token is refused (401)'

    # A player joins: the heartbeat reports it. Then a graceful leave.
    $c = Launch $Client "--port $port --login synthetic:dora --duration-ms 7000" player
    $null = Await player active
    Start-Sleep -Seconds 7
    $mine = Invoke-RestMethod "http://127.0.0.1:$dirPort/v1/servers" -Headers @{ Authorization = "Bearer $dev" }
    Check (@($mine.servers)[0].players -eq 1) 'heartbeat updated the player count'
    Check ($c.WaitForExit(15000) -and $c.ExitCode -eq 0) 'player left'
    Check ((Await player leaving).reason -eq 'duration') 'leaving event before stopped'

    # Graceful server stop unregisters; a killed server expires.
    $s.Kill(); $s.WaitForExit()
    $mine = Invoke-RestMethod "http://127.0.0.1:$dirPort/v1/servers" -Headers @{ Authorization = "Bearer $dev" }
    Check (@($mine.servers).Count -eq 1) 'a crashed server stays listed until it expires'
    Start-Sleep -Seconds 12
    $mine = Invoke-RestMethod "http://127.0.0.1:$dirPort/v1/servers" -Headers @{ Authorization = "Bearer $dev" }
    Check (@($mine.servers).Count -eq 0) 'stale server removed after the expiry'
    Check (@(Rows directory | Where-Object event -eq expired).Count -eq 1) 'directory logged the expiry'
    Write-Output "DISCOVERY PASSED logs=$run"
} finally {
    foreach ($p in $processes) { if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }; $p.Dispose() }
}
