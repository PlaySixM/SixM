param([string]$Server)
$ErrorActionPreference = 'Stop'
$log = [IO.Path]::GetTempFileName()
function Check($ok, $message) { if (!$ok) { throw $message } }
function Events { Get-Content $log | Where-Object { $_ -match '^\{.*\}$' } | ConvertFrom-Json }
function ConnectPeer { [Net.Sockets.TcpClient]::new('127.0.0.1', $port) }
try {
    $p = Start-Process $Server -ArgumentList '--port 0 --hz 30 --run-ms 3500 --diagnostics-ms 100' -WindowStyle Hidden -PassThru -RedirectStandardOutput $log
    $null = $p.Handle
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $listen = Events | Where-Object event -eq listen
        if (!$listen) { Start-Sleep -Milliseconds 20 }
    } until ($listen -or $timer.ElapsedMilliseconds -gt 2000)
    Check $listen 'missing listen event'
    $port = $listen.port
    $peer = ConnectPeer
    try {
        # One unknown application record, followed by the 9-byte rejection.
        $stream = $peer.GetStream()
        $stream.ReadTimeout = 1500
        $stream.Write([byte[]](1,0,0,0,255),0,5)
        $reader = [IO.BinaryReader]::new($stream)
        Check ($reader.ReadUInt32() -eq 9 -and $reader.ReadByte() -eq 13 -and $reader.ReadUInt64() -eq 5) 'expected malformed rejection'
    } finally { $peer.Dispose() }
    $idle = ConnectPeer
    try {
        # Release the pending peer after the diagnostic snapshot we need has been emitted.
        $wait=[Diagnostics.Stopwatch]::StartNew()
        do {
            $pending=Events | Where-Object { $_.event -eq 'server_stats' -and $_.connections_total -eq 2 -and $_.connections_active -eq 1 }
            if (!$pending){Start-Sleep -Milliseconds 25}
        } until ($pending -or $wait.ElapsedMilliseconds -gt 2000)
    } finally { $idle.Dispose() }
    Check ($p.WaitForExit(6000) -and $p.ExitCode -eq 0) 'server exit'
    $stats = @(Events | Where-Object event -eq server_stats)
    $last = $stats[-1]
    Check ($last.final -and $last.schema -eq 1 -and $last.uptime_ms -ge 3500) 'final snapshot'
    Check ($last.messages_received -eq 1 -and $last.bytes_received -eq 1 -and $last.messages_sent -eq 1 -and $last.bytes_sent -eq 9) 'payload accounting'
    Check ($last.rejections_total -eq 1 -and $last.protocol_errors_total -eq 1 -and $last.admission_rejections_total -eq 0) 'rejection accounting'
    Check ($last.connections_total -eq 2 -and $last.disconnections_total -eq 2 -and $last.entities_active -eq 0) 'disconnect cleanup'
    Check (@($stats | Where-Object { $_.connections_total -eq 2 -and $_.connections_active -eq 1 -and $_.clients_playing -eq 0 }).Count -gt 0) 'pending connection gauge'
    Check (@($stats | Where-Object { !$_.final -and $_.connections_total -eq 2 -and $_.connections_active -eq 0 }).Count -gt 0) 'missing cleanup before shutdown'
    $previous = 0
    $fields = ('event schema final uptime_ms connections_active clients_playing entities_active connections_total ' +
        'disconnections_total rejections_total admission_rejections_total protocol_errors_total tick_total ' +
        'tick_target_hz tick_hz tick_mean_us messages_sent bytes_sent messages_received bytes_received working_set_bytes').Split(' ')
    foreach ($row in $stats) {
        Check (!(Compare-Object $fields $row.PSObject.Properties.Name)) 'unexpected snapshot fields'
        Check (@($row.PSObject.Properties | Where-Object { $_.Name -ne 'event' -and $_.Value -is [string] }).Count -eq 0) 'unexpected text in snapshot'
        Check ($row.connections_total - $row.disconnections_total -eq $row.connections_active) 'unbalanced counts'
        Check ($row.uptime_ms -ge $previous -and $row.working_set_bytes -gt 0 -and $row.tick_target_hz -eq 30) 'time or memory field'
        $previous = $row.uptime_ms
    }
    Check (@($stats | Where-Object { $_.tick_total -gt 0 -and $_.tick_hz -gt 0 -and $_.tick_mean_us -gt 0 }).Count -gt 0) 'missing tick measurements'
    $off = & $Server --port 0 --run-ms 200 --diagnostics-ms 0
    Check ($LASTEXITCODE -eq 0 -and !($off -match 'server_stats')) 'disabled logging'
} finally {
    if ($p) { if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }; $p.Dispose() }
    Remove-Item -LiteralPath $log
}
