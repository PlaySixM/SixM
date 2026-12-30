param([string]$Server, [string]$Client, [string]$AuthDev, [string]$Directory)
# A011 end to end: SixM account join tokens over TLS. A development issuer (sixm-auth-dev) serves
# its JWKS over HTTP like the account service; the server fetches it, runs with
# authentication = "sixm" and TLS required; the client joins with --login-file and --tls-pin.
# Prints AUTH E2E PASSED or throws.
$ErrorActionPreference = 'Stop'
$run = New-Item -Type Directory (Join-Path $env:TEMP ('sixm-auth-' + [guid]::NewGuid().ToString('N')))
$processes = @()
function Launch($exe, $arguments, $name) {
    $p = Start-Process $exe -ArgumentList $arguments -PassThru -WindowStyle Hidden -RedirectStandardOutput "$run\$name.log" -RedirectStandardError "$run\$name.err"
    $null = $p.Handle
    $script:processes += $p
    return $p
}
# Complete log lines as JSON objects; the line still being written is left for the next read.
function Rows($name) {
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
function Await($name, $event, $ms = 15000) {
    $c = [Diagnostics.Stopwatch]::StartNew()
    do { $r = @(Rows $name | Where-Object event -eq $event); if ($r.Count) { return $r[-1] }; Start-Sleep -Milliseconds 50 } while ($c.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (logs in $run)"
}
function Finish($p, $name, $code = 0) { Check ($p.WaitForExit(30000) -and $p.ExitCode -eq $code) "$name finished (exit $code)" }
function Err($name) { (Get-Content "$run\$name.err" -Raw -ErrorAction SilentlyContinue) }
$serverId = 'sixm-a011-e2e'
function Token($name, [hashtable]$o = @{}) {
    # Writes "sixm:<token>" to <run>\<name>.token (the launcher's hand-over file).
    # A011 follow-up: the audience is the server's TLS key, "pin:sha256/...".
    $a = @('sign', "`"$run\keys`"", '--iss', $issuer, '--aud', $(if ($o.aud) { $o.aud } else { "pin:$pin" }),
        '--sub', $(if ($o.sub) { $o.sub } else { 'sxm_e2eplayer1' }), '--name', $(if ($o.name) { "`"$($o.name)`"" } else { 'Ada' }),
        '--out', "`"$run\$name.token`"")
    foreach ($k in 'iat', 'ttl', 'kid', 'tamper', 'jti') { if ($o[$k]) { $a += @("--$k", $o[$k]) } }
    $p = Start-Process $AuthDev -ArgumentList $a -PassThru -Wait -WindowStyle Hidden
    if ($p.ExitCode -ne 0) { throw "token $name not signed" }
    return "$run\$name.token"
}
function Join($name, $tokenFile, $extra = @(), $commands = 'balance;characters', $durationMs = 1500) {
    $a = @('--port', $port, '--login-file', "`"$tokenFile`"", '--commands', "`"$commands`"", '--duration-ms', $durationMs) + $extra
    return Launch $Client $a $name
}
try {
    Write-Output 'phase 1: issuer, server with SixM accounts, TLS'
    & $AuthDev keygen "$run\keys" --kid key-one | Out-Null
    $issuerProc = Launch $AuthDev "serve `"$run\keys`" --port 0" issuer
    $issuer = "http://127.0.0.1:$((Await issuer listen).port)"
    Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') "$run\data"
    if (Test-Path "$run\data\state") { Remove-Item -Recurse -Force "$run\data\state" }
    $cfg = Get-Content "$run\data\gameplay.toml"
    $cfg = $cfg -replace '^server_id = .*', "server_id = `"$serverId`"" -replace '^authentication = .*', 'authentication = "sixm"' -replace '^issuer = .*', "issuer = `"$issuer`""
    Set-Content "$run\data\gameplay.toml" $cfg
    $s = Launch $Server "--port 0 --world-id 17 --data `"$run\data`" --diagnostics-ms 0" server
    $ar = Await server auth_ready
    Check ($ar.keys -eq 1 -and $ar.issuer -eq $issuer) 'the server fetched the issuer''s JWKS over HTTP'
    $tls = Await server tls
    Check ($tls.mode -eq 'required' -and $tls.pin -match '^sha256/.{44}$') "TLS required with a self-signed key ($($tls.pin))"
    $pin = $tls.pin
    $port = (Await server listen).port
    Check (Test-Path "$run\data\state\tls\server.key") 'the TLS key is kept in the data folder'

    Write-Output 'phase 2: status (plain and TLS)'
    $q = Launch $Client "--port $port --query 1" query
    Finish $q 'plain status query'
    $st = Await query status
    Check ($st.server_id -eq $serverId -and $st.auth -eq 'sixm' -and $st.issuer -eq $issuer -and $st.tls -eq 'required' -and $st.tls_pin -eq $pin -and !$st.secure) 'status: server_id, auth, issuer, tls, tls_pin (plain query still answered)'
    Check ($st.token_audience -eq 'pin') 'status: join tokens are bound to the server key (token_audience pin)'
    $q2 = Launch $Client "--port $port --query 1 --tls-pin $pin" query2
    Finish $q2 'pinned status query'
    $st2 = Await query2 status
    Check ($st2.secure -and $st2.peer_pin -eq $pin) 'a TLS query reports the key it saw (peer_pin)'

    Write-Output 'phase 3: a SixM account joins'
    $t1 = Token ada
    $observer = Launch $Client "--port $port --tls-pin $pin --duration-ms 4000" unauthenticated
    $guest = Await unauthenticated active
    $a = Join ada $t1 @('--tls-pin', $pin)
    Finish $a ada
    Finish $observer unauthenticated
    Check (@(Rows unauthenticated | Where-Object event -eq remote).Count -eq 0) 'TLS peer without account cannot observe players'
    Check (@(Rows ada | Where-Object {$_.event -eq "remote" -and $_.entity -eq $guest.entity}).Count -eq 0) 'unadmitted peer has no visible character'
    Check (!(Test-Path $t1)) 'the client deleted the token file'
    $login = Await ada login
    Check ($login.ok -and $login.text -match 'playing Ada') "logged in as the account's player ($($login.text))"
    Check (@(Rows ada | Where-Object { $_.event -eq 'sent' -and $_.text -eq '[redacted]' }).Count -eq 1) 'the client never prints the token'
    $t = Await ada tls
    Check ($t.secure -and $t.verified -and $t.peer_pin -eq $pin) 'the connection was TLS, verified by the pin'
    $srvLogin = @(Rows server | Where-Object { $_.event -eq 'login' } | Select-Object -Last 1)[0]
    Check ($srvLogin.identity -eq 'sixm:sxm_e2eplayer1') 'the server knows the player by the permanent id'
    $logText = (Get-Content "$run\server.log" -Raw) + (Get-Content "$run\ada.log" -Raw)
    $tokenText = (Get-Content (Token leakcheck) -Raw).Trim().Substring(5)
    Check (!$logText.Contains($tokenText.Split('.')[2])) 'no token signature appears in the logs'

    $privateArgs=@('--tls-pin',$pin,'--shared-world','1')
    $one=Join private1 (Token private1) $privateArgs 'balance' 5000
    $null=Await private1 login
    $two=Join private2 (Token private2 @{sub='sxm_e2eplayer2';name='Bea'}) $privateArgs 'balance' 2000
    Finish $two private2
    Finish $one private1
    foreach($side in @(@('private1','Bea'),@('private2','Ada'))){
        $poses=@(Rows $side[0] | Where-Object {$_.event -eq 'remote' -and $_.player_name -eq $side[1]})
        Check (@($poses.x | Select-Object -Unique).Count -gt 1) "$($side[0]) observes moving authenticated peer $($side[1])"
    }
    Write-Output 'phase 4: refusals'
    $t2 = Token replay @{ jti = 'replay-jti-0001' }
    Copy-Item $t2 "$run\replay2.token"
    $r1 = Join replay1 $t2 @('--tls-pin', $pin); Finish $r1 replay1
    $r2 = Join replay2 "$run\replay2.token" @('--tls-pin', $pin); Finish $r2 replay2
    Check ((Await replay2 login).text -match '^replayed:') 'the same token a second time is refused: replayed'
    $cases = @(
        @{ n = 'expired'; o = @{ iat = [string]([DateTimeOffset]::UtcNow.ToUnixTimeSeconds() - 900) }; c = '^expired:' },
        @{ n = 'otherserver'; o = @{ aud = 'someone-else' }; c = '^wrong_audience:' },
        @{ n = 'serverid'; o = @{ aud = $serverId }; c = '^wrong_audience:' },
        @{ n = 'tampered'; o = @{ tamper = '1' }; c = '^bad_signature:' },
        @{ n = 'future'; o = @{ iat = [string]([DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + 600) }; c = '^not_yet_valid:' }
    )
    foreach ($k in $cases) {
        $p = Join $k.n (Token $k.n $k.o) @('--tls-pin', $pin); Finish $p $k.n
        Check ((Await $k.n login).text -match $k.c) "$($k.n): $((Await $k.n login).text)"
    }
    # A wrong pin: the client stops after the handshake; nothing (no token) is sent.
    $before = @(Rows server | Where-Object { $_.event -match '^login' }).Count
    $w = Join wrongpin (Token wrongpin) @('--tls-pin', 'sha256/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA='); Finish $w wrongpin 1
    Check ((Err wrongpin) -match 'does not match the pin') 'a different server key stops the client before it sends anything'
    Start-Sleep -Milliseconds 300
    Check (@(Rows server | Where-Object { $_.event -match '^login' }).Count -eq $before) 'the server received no login from it'
    # No pin: the client refuses to send a token on an unverified channel.
    $np = Join nopin (Token nopin) @('--tls', '1'); Finish $np nopin 1
    Check ((Err nopin) -match 'needs a verified TLS connection') 'without a pin the client refuses to send the token'
    # A plain connection cannot join a TLS-required server.
    $pl = Launch $Client "--port $port --login synthetic:eve --duration-ms 800" plain; Finish $pl plain 1
    Check ((Err plain) -match 'requires TLS') 'a plain join is rejected (TLS required)'
    # Development logins are disabled with authentication = "sixm".
    $sy = Launch $Client "--port $port --login synthetic:eve --tls-pin $pin --duration-ms 800" synth; Finish $sy synth
    Check ((Await synth login).text -match '^not_accepted:') 'synthetic logins are refused in production mode'
    # The command line never carries a token.
    $cl = Launch $Client "--port $port --login sixm:abc.def.ghi --tls-pin $pin" cmdline; Finish $cl cmdline 1
    Check ((Err cmdline) -match 'login-file') 'a token on the command line is refused'

    Write-Output 'phase 4b: a token given to another server cannot be used here (audit B008-1)'
    # Server M copies this server's public server_id into its own status; the player's token is
    # bound to M's key, so M cannot replay it here.
    Copy-Item -Recurse "$run\data" "$run\data-m"
    Remove-Item -Recurse -Force "$run\data-m\state"
    $m = Launch $Server "--port 0 --data `"$run\data-m`" --diagnostics-ms 0" serverm
    $pinM = (Await serverm tls).pin
    $portM = (Await serverm listen).port
    $qm = Launch $Client "--port $portM --query 1 --tls 1" querym; Finish $qm 'status of server M'
    Check ((Await querym status).server_id -eq $serverId -and $pinM -ne $pin) 'server M claims the same server_id but has its own key'
    $tm = Token stolen @{ aud = "pin:$pinM" }
    $vm = Join stolen $tm @('--tls-pin', $pin); Finish $vm stolen
    Check ((Await stolen login).text -match '^wrong_audience:') 'a token issued for server M is refused here'
    $m.Kill(); $m.WaitForExit()

    Write-Output 'phase 5: key rotation and the permanent identity'
    & $AuthDev keygen "$run\keys" --kid key-two | Out-Null
    $k1 = Join rotate1 (Token rotate1 @{ kid = 'key-two' }) @('--tls-pin', $pin); Finish $k1 rotate1
    Check ((Await rotate1 login).text -match '^unknown_key:') 'a new signing key is unknown at first (retryable)'
    Start-Sleep -Seconds 3
    $k2 = Join rotate2 (Token rotate2 @{ kid = 'key-two'; name = 'Ada Lovelace' }) @('--tls-pin', $pin); Finish $k2 rotate2
    $l2 = Await rotate2 login
    Check ($l2.ok -and $l2.text -match 'playing Ada') "after the background refresh the new key works; the renamed account keeps its character ($($l2.text))"
    Check (@(Rows issuer | Where-Object { $_.event -eq 'request' }).Count -ge 2) 'the server refetched the JWKS on the unknown key'

    Write-Output 'phase 6: restart: the same key, and used tokens stay used'
    $tp = Token persist @{ jti = 'persist-jti-0001' }
    Copy-Item $tp "$run\persist-again.token"
    $u1 = Join persist $tp @('--tls-pin', $pin); Finish $u1 persist
    Check ((Await persist login).ok) 'a token is used before the restart'
    $s.Kill(); $s.WaitForExit()
    $s2 = Launch $Server "--port 0 --data `"$run\data`" --diagnostics-ms 0" server2
    Check ((Await server2 tls).pin -eq $pin) 'the same pin after a restart (players keep trusting the server)'
    $port = (Await server2 listen).port
    $u2 = Join persistagain "$run\persist-again.token" @('--tls-pin', $pin); Finish $u2 persistagain
    Check ((Await persistagain login).text -match '^replayed:') 'the same token after the restart is refused: replayed (persistent consumption)'
    $u3 = Join fresh (Token fresh) @('--tls-pin', $pin); Finish $u3 fresh
    Check ((Await fresh login).ok) 'a new token works after the restart'
    Write-Output "AUTH E2E PASSED logs=$run"
} finally {
    foreach ($p in $processes) { if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }; $p.Dispose() }
}
