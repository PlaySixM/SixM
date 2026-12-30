param([string]$Client, [string]$LinuxServer, [string]$Distro = 'Ubuntu-24.04', [ValidateRange(0,65535)][int]$Port = 0)
# A011: a Windows client joins a Linux dedicated server (WSL2) with a SixM account join token over
# TLS. The development issuer (sixm-auth-dev) runs next to the Linux server and serves its JWKS;
# the token is handed to the Windows client in a file, as the launcher does.
# Prints AUTH INTEROP PASSED or throws.
$ErrorActionPreference = 'Stop'
$run = New-Item -Type Directory (Join-Path $env:TEMP ('sixm-auth-interop-' + [guid]::NewGuid().ToString('N')))
$processes = @()
function Linux([string]$command) {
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
function Await($name, $event, $ms = 20000) {
    $c = [Diagnostics.Stopwatch]::StartNew()
    do { $r = @(Rows $name | Where-Object event -eq $event); if ($r.Count) { return $r[-1] }; Start-Sleep -Milliseconds 100 } while ($c.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (logs in $run)"
}
function Finish($p, $name, $code = 0) { Check ($p.WaitForExit(30000) -and $p.ExitCode -eq $code) "$name finished (exit $code)" }
$winRun = $run.FullName
$linRun = '/mnt/' + $winRun.Substring(0, 1).ToLower() + $winRun.Substring(2).Replace('\', '/')
$serverId = 'sixm-a011-interop'
$dir=$null
if($LinuxServer -cnotmatch '^/[A-Za-z0-9._/-]+/sixm-server$'){throw 'Expected an absolute Linux server executable path.'}
try {
    $tool = (Linux "dirname $LinuxServer").Trim() + '/sixm-auth-dev'
    $dir = (Linux 'mktemp -d /tmp/sixm-auth-XXXXXX').Trim()
    if($dir -cnotmatch '^/tmp/sixm-auth-[A-Za-z0-9]{6}$'){throw 'Could not reserve a private test directory.'}
    Linux "$tool keygen $dir/keys --kid interop-key >/dev/null" | Out-Null
    $issuerProc = Launch 'wsl.exe' "-d $Distro -- $tool serve $dir/keys --port 0" issuer
    $issuer = "http://127.0.0.1:$((Await issuer listen).port)"
    # \x22 is a double quote: Windows PowerShell 5.1 drops literal ones from wsl.exe arguments.
    Linux ("cp -r `$(dirname $LinuxServer)/data $dir/data && rm -rf $dir/data/state && sed -i " +
        "-e 's|^server_id = .*|server_id = \x22$serverId\x22|' -e 's|^authentication = .*|authentication = \x22sixm\x22|' " +
        "-e 's|^issuer = .*|issuer = \x22$issuer\x22|' $dir/data/gameplay.toml") | Out-Null
    Write-Output 'phase 1: Linux server with SixM accounts and TLS'
    $s = Launch 'wsl.exe' "-d $Distro -- $LinuxServer --bind 127.0.0.1 --port $Port --data $dir/data --diagnostics-ms 0 --run-ms 120000" server
    Check ((Await server auth_ready).keys -eq 1) 'the Linux server fetched the issuer''s keys'
    $tls = Await server tls
    Check ($tls.mode -eq 'required') "TLS required on the Linux server ($($tls.pin))"
    $Port = [int](Await server listen).port

    Write-Output 'phase 2: Windows client'
    $q = Launch $Client "--port $Port --query 1 --tls 1" query; Finish $q 'TLS status query'
    $st = Await query status
    Check ($st.secure -and $st.peer_pin -eq $tls.pin -and $st.server_id -eq $serverId -and $st.auth -eq 'sixm' -and $st.issuer -eq $issuer) 'status over TLS: the key, server_id, auth and issuer'
    Check ($st.token_audience -eq 'pin') 'the Linux server binds join tokens to its key'
    # The token names the Linux server's TLS key (pin:sha256/...), as the launcher requests it.
    Linux "$tool sign $dir/keys --iss $issuer --aud pin:$($tls.pin) --sub sxm_interop001 --name Grace --jti interop-jti-0001 --out $linRun/grace.token" | Out-Null
    Copy-Item "$run\grace.token" "$run\grace-again.token"
    $j = Launch $Client "--port $Port --login-file `"$run\grace.token`" --tls-pin $($tls.pin) --commands balance --duration-ms 2000" grace
    Finish $j 'join'
    Check (!(Test-Path "$run\grace.token")) 'the Windows client deleted the token file'
    $l = Await grace login
    Check ($l.ok -and $l.text -match 'playing Grace') "the Windows client joined the Linux server with a SixM account ($($l.text))"
    Check ((Await grace tls).verified) 'the connection was TLS, verified by the pin'
    Check (@(Rows server | Where-Object { $_.event -eq 'login' -and $_.identity -eq 'sixm:sxm_interop001' }).Count -eq 1) 'the Linux server knows the player by the permanent id'
    $r = Launch $Client "--port $Port --login-file `"$run\grace-again.token`" --tls-pin $($tls.pin) --duration-ms 800" replay; Finish $r 'replay'
    Check ((Await replay login).text -match '^replayed:') 'the same token again is refused (replayed)'
    $p = Launch $Client "--port $Port --login synthetic:eve --duration-ms 800" plain; Finish $p 'plain join' 1
    Check ((Get-Content "$run\plain.err" -Raw) -match 'requires TLS') 'a plain join is rejected'
    Write-Output "AUTH INTEROP PASSED logs=$run"
} finally {
    if($dir -cmatch '^/tmp/sixm-auth-[A-Za-z0-9]{6}$'){
        Linux "pkill -TERM -f '^/[^ ]*/sixm-server .*--data $dir/data ' ; pkill -TERM -f '^/[^ ]*/sixm-auth-dev serve $dir/keys ' ; true" | Out-Null
    }
    foreach($ticketFile in 'grace.token','grace-again.token'){
        $path=Join-Path $run.FullName $ticketFile
        if(Test-Path -LiteralPath $path){Remove-Item -LiteralPath $path}
    }
    foreach ($p in $processes) { if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }; $p.Dispose() }
}
