param([string]$Client, [string]$LinuxServer, [string]$Distro = 'Ubuntu-24.04', [int]$Port = 0)
# A010: Windows clients against the Linux dedicated server (run in WSL2). The Linux server
# binds loopback on a server-selected port. The test only signals its own temporary server.
# Checks the status query, two Windows players (login, money, items, the CEF pages' "ui"
# gateway, seeing each other move), persistence across a restart, and graceful leave.
# Prints INTEROP PASSED or throws.
$ErrorActionPreference = 'Stop'
$run = New-Item -Type Directory (Join-Path $env:TEMP ('sixm-interop-' + [guid]::NewGuid().ToString('N')))
$processes = @()
function Linux([string]$command) {
    # wsl.exe writes start-up warnings (for example about .wslconfig keys) to stderr when the WSL VM
    # starts; under 'Stop' Windows PowerShell 5.1 would turn them into a terminating error.
    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & wsl.exe -d $Distro -- bash -c $command 2>$null } finally { $ErrorActionPreference = $saved }
}
function Launch($exe, $arguments, $name) {
    $p = Start-Process $exe -ArgumentList $arguments -PassThru -WindowStyle Hidden -RedirectStandardOutput "$run\$name.log" -RedirectStandardError "$run\$name.err"
    $null = $p.Handle
    $script:processes += $p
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
function Await($name, $event, $count = 1, $ms = 15000) {
    $c = [Diagnostics.Stopwatch]::StartNew()
    do { $r = @(Rows $name | Where-Object event -eq $event); if ($r.Count -ge $count) { return $r[-1] }; Start-Sleep -Milliseconds 50 } while ($c.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (logs in $run)"
}
function Finish($p, $name) { Check ($p.WaitForExit(30000) -and $p.ExitCode -eq 0) "$name finished (exit 0)" }
function Results($name) { @(Rows $name | Where-Object event -eq result) }
function StartLinuxServer($name, $runMs) {
    # The server's stdout comes back through wsl.exe; its data directory lives on the Linux disk.
    Launch 'wsl.exe' "-d $Distro -- $LinuxServer --bind 127.0.0.1 --port $Port --data $linuxData --diagnostics-ms 0 --run-ms $runMs" $name
}
try {
    $linuxData = (Linux 'mktemp -d /tmp/sixm-interop-XXXXXX').Trim() + '/data'
    $serverDir = (Linux "dirname $LinuxServer").Trim()
    Linux "cp -r $serverDir/data $linuxData && rm -rf $linuxData/state && sed -i 's/^starting_cash = .*/starting_cash = 50000/' $linuxData/gameplay.toml" | Out-Null


    Write-Output 'phase 1: Linux server, Windows status query'
    $s = StartLinuxServer server 60000
    $ready = Await server gameplay_ready
    Check ($ready.resources -eq 5) 'Linux server started five Lua resources'
    $Port = (Await server listen).port
    $q = Launch $Client "--port $Port --query 1 --timeout-ms 3000" query
    Check ($q.WaitForExit(10000) -and $q.ExitCode -eq 0) 'Windows status query answered by the Linux server'
    $st = Await query status
    Check ($st.protocol -eq '1.2' -and $st.gameplay -and $st.capacity -eq 32 -and $st.players -eq 0) 'status fields (protocol 1.2, gameplay, capacity, players)'

    Write-Output 'phase 2: two Windows players on the Linux server'
    $b = Launch $Client "--port $Port --login synthetic:bob --duration-ms 30000" bob
    $bob = Await bob active
    Check ((Await bob login).text -match 'playing Bob') 'bob logged in on the Linux server'
    $ui1 = '{"t":"call","id":7,"kind":"app","method":"bank.deposit","resource":"menus","params":{"amount":123}}'
    $ui2 = '{"t":"call","id":8,"kind":"app","method":"wallet.get","resource":"hud","params":{}}'
    $ui3 = '{"t":"call","id":9,"kind":"app","method":"characters.list","resource":"menus","params":{}}'
    $commands = "balance;ui $ui1;buy water 2;inventory;pay $($bob.session) 1500 k1;ui $ui2;ui $ui3;script stop all"
    $a = Launch $Client "--port $Port --login synthetic:alice --commands `"$($commands.Replace('"','\"'))`" --duration-ms 3000" alice
    Finish $a alice
    $r = Results alice
    Check ($r[0].ok -and $r[0].text -match '"cash":50000') 'starting cash 500.00 from the Linux data'
    $dep = $r[1].text | ConvertFrom-Json
    Check ($dep.ok -and $dep.id -eq 7) 'CEF gateway: bank.deposit 123 accepted'
    Check ($r[2].ok -and $r[3].text -match '"water":2') 'items bought (Lua resource, SQLite)'
    Check ($r[4].ok -and $r[4].text -match '"replayed":false') 'payment of 15.00 to bob from the bank'
    $wallet = $r[5].text | ConvertFrom-Json
    Check ($wallet.ok -and $wallet.result.bank -eq 108) 'CEF gateway: wallet.get shows 123 deposited minus 15 paid'
    $chars = $r[6].text | ConvertFrom-Json
    Check ($chars.ok -and @($chars.result.characters).Count -eq 1 -and $chars.result.characters[0].name -eq 'Alice') 'CEF gateway: characters.list'
    Check (!$r[7].ok) 'anti-cheat: admin command refused'
    Check (@(Rows alice | Where-Object { $_.event -eq 'remote' -and $_.entity -eq $bob.entity }).Count -gt 3) 'alice sees bob moving (replication over the network)'
    Check ((Await alice leaving).reason -eq 'duration') 'alice left gracefully'
    Finish $b bob
    Check (@(Rows bob | Where-Object { $_.event -eq 'notice' -and $_.text -match 'received 15.00 USD' }).Count -eq 1) 'bob notified of the payment'

    Write-Output 'phase 3: graceful Linux shutdown (SIGTERM) and restart with the saved state'
    Linux "pkill -TERM -f '^/.*sixm-server .*--data $linuxData '" | Out-Null
    Check ($s.WaitForExit(15000)) 'Linux server stopped on SIGTERM'
    Check (@(Rows server | Where-Object event -eq anticheat).Count -eq 1) 'graceful shutdown summary written'
    $s2 = StartLinuxServer server2 15000
    $null = Await server2 listen
    $a2 = Launch $Client "--port $Port --login synthetic:alice --commands `"balance;inventory`" --duration-ms 800" alice2
    Finish $a2 alice2
    $r2 = Results alice2
    Check ($r2[0].text -match '"bank":10800' -and $r2[1].text -match '"water":2') 'money and items persisted on the Linux server'
    Write-Output "INTEROP PASSED logs=$run"
} finally {
    Linux "pkill -f '^/.*sixm-server .*--data $linuxData ' ; true" | Out-Null
    foreach ($p in $processes) { if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }; $p.Dispose() }
}
