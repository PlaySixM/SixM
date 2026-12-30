# 0.2.41.1: starts a sixm-server (TLS required, 20 Hz, shared frame), runs sixm-netbench against it and prints the
# bench line and the server's last stats lines. Example (before/after):
#   tools/netbench/run-netbench.ps1 -Server old\sixm-server.exe -Bench build\Release\sixm-netbench.exe -Clients 6
param([string]$Server, [string]$Bench, [int]$Clients = 6, [int]$Seconds = 20, [string[]]$ServerArgs = @())
$ErrorActionPreference = 'Stop'
$run = Join-Path ([IO.Path]::GetTempPath()) ('sixm-netbench-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$args = @('--port', '0', '--hz', '20', '--world-id', '7', '--tls', 'required', '--tls-dir', "`"$run\tls`"",
          '--diagnostics-ms', '5000') + $ServerArgs
$p = Start-Process -FilePath $Server -ArgumentList $args -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput "$run\server.jsonl" -RedirectStandardError "$run\server.err"
try {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 50
        $listen = Get-Content "$run\server.jsonl" -ErrorAction SilentlyContinue | Where-Object { $_ -match '"event":"listen".*\}$' } | Select-Object -First 1
    } until ($listen -or $clock.ElapsedMilliseconds -gt 10000)
    if (!$listen) { throw "server did not start: $(Get-Content "$run\server.err" -Raw)" }
    $port = ($listen | ConvertFrom-Json).port
    $line = & $Bench --port $port --clients $Clients --seconds $Seconds --tls 1
    if ($LASTEXITCODE -ne 0) { throw "netbench failed" }
    $line
    Start-Sleep -Milliseconds 5200
    Get-Content "$run\server.jsonl" | Where-Object { $_ -match '"event":"(server_stats|net_stats)"' } | Select-Object -Last 8
} finally {
    if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }
    Remove-Item -Recurse -Force -LiteralPath $run -ErrorAction SilentlyContinue
}
