param([Parameter(Mandatory)][string]$Server, [Parameter(Mandatory)][string]$Client, [Parameter(Mandatory)][string]$RuntimeBin)
# C010 in-game UI over a windowed game host. A SixM server, a game window (SynthApp, windowed, no plug-in:
# it only stands in for the game's window and process), and sixm-client --login ... --ui-overlay <game pid>:
# the real CEF pages in their AppContainers, composited by the runtime's overlay window over the
# game window, every page call through the client's own session. The client's scripted check drives the real
# Win32 path (window messages to the overlay, the host input link as the game extension writes it); this
# script then closes the game and checks the shutdown and the server's ledger. Needs a hardware GPU and an
# interactive desktop with DWM; the windows appear briefly at the top-left of the primary monitor.
$ErrorActionPreference = 'Stop'
$Server = (Resolve-Path $Server).Path
$Client = (Resolve-Path $Client).Path
$runtime = (Resolve-Path $RuntimeBin).Path
$run = New-Item -Type Directory (Join-Path $env:TEMP ('sixm-c010-' + [guid]::NewGuid().ToString('N')))
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') "$run\data"
if (Test-Path "$run\data\state") { Remove-Item -Recurse -Force "$run\data\state" }
(Get-Content "$run\data\gameplay.toml") -replace '^starting_cash = .*', 'starting_cash = 50000' | Set-Content "$run\data\gameplay.toml"
$processes = @()
function Launch($exe, $arguments, $name) {
    $p = Start-Process $exe -ArgumentList $arguments -WorkingDirectory $run.FullName -PassThru -RedirectStandardOutput "$run\$name.log" -RedirectStandardError "$run\$name.err"
    $null = $p.Handle
    return $p
}
function Lines($name) { @(Get-Content "$run\$name.log" -ErrorAction SilentlyContinue) }
function UiLines { @(Lines client | Where-Object { $_ -match '^\{"event":"ui"' } | ForEach-Object { try { ($_ | ConvertFrom-Json).text } catch {} }) }
function Check($ok, $why) { if (!$ok) { throw "FAILED: $why (logs in $run)" }; Write-Output "  [ ok ] $why" }
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class C010FixtureWindow {
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll")] static extern bool IsIconic(IntPtr window);
    [DllImport("user32.dll")] static extern bool ShowWindowAsync(IntPtr window, int command);
    public static bool RestoreIfMinimized(IntPtr window, uint process) {
        uint owner;
        if (window == IntPtr.Zero || GetWindowThreadProcessId(window, out owner) == 0 || owner != process)
            throw new InvalidOperationException("The scripted fixture no longer owns its original window.");
        if (!IsIconic(window)) return false;
        // SW_SHOWNOACTIVATE restores the original size without taking keyboard focus.
        if (!ShowWindowAsync(window, 4))
            throw new InvalidOperationException("Windows refused to restore the scripted fixture.");
        return true;
    }
}
'@
$restoreRequests = 0
function Save-ProducerLogs([int]$ClientId) {
    $packages=Join-Path $env:LOCALAPPDATA 'Packages'
    $destination=Join-Path $run.FullName 'evidence'
    [void][IO.Directory]::CreateDirectory($destination)
    foreach($domain in 'menus','hud','dealership','property'){
        $temp=Join-Path $packages "sixm.synthapp.ui.$domain.client$ClientId/AC/Temp"
        foreach($file in (Get-ChildItem -LiteralPath $temp -File -Filter 'msix_cef_ui_host_*.log' -ErrorAction SilentlyContinue)){
            Get-Content -LiteralPath $file.FullName -Tail 160 |
                Set-Content -Encoding UTF8 -LiteralPath (Join-Path $destination "$domain-$($file.Name)")
        }
    }
}
try {
    $s = Launch $Server "--port 0 --data `"$run\data`" --diagnostics-ms 0" server
    $processes += $s
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do { $listen = Lines server | Where-Object { $_ -match '"event":"listen"' } | ConvertFrom-Json; if (!$listen) { Start-Sleep -Milliseconds 50 } } until ($listen -or $clock.ElapsedMilliseconds -gt 15000)
    Check $listen 'server started with gameplay'

    $game = Launch "$runtime\msix_rt_synthapp.exe" '--gpu --no-scripted-input --size 1280x720 --ticks 2000000' game
    $processes += $game
    $clock.Restart()
    do { Start-Sleep -Milliseconds 200; $game.Refresh() } until ($game.MainWindowHandle -ne 0 -or $game.HasExited -or $clock.Elapsed.TotalSeconds -gt 20)
    Check ($game.MainWindowHandle -ne 0) "game window up (process $($game.Id))"
    $gameWindow = $game.MainWindowHandle
    $clock.Restart()
    while ([C010FixtureWindow]::RestoreIfMinimized($gameWindow, $game.Id)) {
        ++$restoreRequests
        if ($game.HasExited -or $clock.Elapsed.TotalSeconds -ge 5) { throw 'SynthApp could not restore its test window.' }
        Start-Sleep -Milliseconds 200
    }

    $c = Launch $Client "--port $($listen.port) --login synthetic:ava --ui-overlay $($game.Id) --ui-script 1 --ui-idle-ms 3000 --ui-evidence `"$run\evidence`"" client
    $processes += $c
    $clock.Restart()
    do {
        Start-Sleep -Milliseconds 500
        $done = UiLines | Where-Object { $_ -match '^ui scenario complete|^FAIL timed out' }
        if (!$done -and !$c.HasExited -and !$game.HasExited -and [C010FixtureWindow]::RestoreIfMinimized($gameWindow, $game.Id)) {
            ++$restoreRequests
        }
    } until ($done -or $c.HasExited -or $clock.Elapsed.TotalSeconds -gt 420)
    UiLines | Where-Object { $_ -match '^(PASS|FAIL|UI timeout|overlay over|ui scenario|world)' } | ForEach-Object { "    $_" }
    Check (@(UiLines | Where-Object { $_ -match '^ui scenario complete: all checks passed' }).Count -eq 1) 'scripted UI check complete'

    # The player quits the game: the UI must end by itself and the client leave the server cleanly.
    $game.CloseMainWindow() | Out-Null
    if (!$game.WaitForExit(10000)) { $game.Kill() }
    Check ($c.WaitForExit(30000)) 'client finished after the game exited'
    UiLines | Where-Object { $_ -match '^(PASS|FAIL) game exited|^ui ended' } | ForEach-Object { "    $_" }
    $ui = UiLines
    foreach ($pattern in @('HUD on screen: ', 'world lost: HUD hidden', 'world reloaded: HUD shown again',
                           'menu open: overlay takes mouse and keyboard', 'mouse through the overlay window reaches the page',
                           'keyboard through the overlay: typed 45, Tab x5, Enter -> bank.deposit on the SixM server; wallet.changed',
                           'menu closed by Esc', 'recovery: menus UI host restarted', 'world reload: the open inventory closed',
                           'game exited: UI ended cleanly, 0 UI host processes left',
                           'only the HUD''s UI host runs at start', 'multiple resources: bank (menus host), dealership (its own UI host',
                           'display scale ', 'permissions: each resource may call only what its installed manifest grants',
                           'server events: a targeted wallet.changed reached only the HUD', 'controller: RB (Tab) reached the focused interface',
                           'controller: B closed both menus; focus and input returned to the game', 'idle HUD: ',
                           'memory: the menus and dealership UI hosts stopped', 'a stopped UI host starts again on the next open')) {
        Check (@($ui | Where-Object { $_ -match "^PASS $([regex]::Escape($pattern))" }).Count -ge 1) "UI: $pattern"
    }
    Check (@($ui | Where-Object { $_ -match '^FAIL' }).Count -eq 0) 'UI: no failed check'
    Check ($c.ExitCode -eq 0) 'client exit code 0'
    Check (@(Lines client | Where-Object { $_ -match '"event":"leaving","reason":"game exited"' }).Count -eq 1) 'client left the server because the game exited'
    $cleanup = @(Lines server | Where-Object { $_ -match '^\{"event":"cleanup"' } | ConvertFrom-Json)
    Check ($cleanup.Count -eq 1 -and $cleanup[0].graceful -eq $true -and $cleanup[0].entities -eq 0 -and $cleanup[0].grants -eq 0) 'server received Bye and released the fixture session and entities'
    Check (@(Lines server | Where-Object { $_ -match '^\{"event":"reject"' }).Count -eq 0) 'the server accepted the fixture session through shutdown'
    # The profile is the AppContainer registration (a folder left by an earlier killed run is not one).
    $mappings = 'HKCU:\Software\Classes\Local Settings\Software\Microsoft\Windows\CurrentVersion\AppContainer\Mappings'
    $profiles = @(Get-ChildItem $mappings | Where-Object { (Get-ItemProperty $_.PSPath).Moniker -like "sixm.synthapp.ui.*.client$($c.Id)" })
    Check ($profiles.Count -eq 0) 'AppContainer profiles of the UI hosts removed'

    # The server's own ledger, read by a separate client.
    $k = Launch $Client "--port $($listen.port) --login synthetic:ava --commands `"balance`" --duration-ms 500" check
    $processes += $k
    Check ($k.WaitForExit(20000) -and $k.ExitCode -eq 0) 'server check client finished'
    $balance = @(Lines check | Where-Object { $_ -match '^\{' } | ConvertFrom-Json | Where-Object event -eq 'result')[0].text
    "    ava> $balance"
    Check ($balance -match '"bank":4500') 'the 45 deposit typed through the overlay is in the server''s ledger'
    Write-Output "C010 IN-GAME UI PASSED logs=$run"
} catch {
    if ($c) {
        try { Save-ProducerLogs $c.Id } catch { Write-Warning "Unable to preserve UI host logs: $_" }
    }
    throw
} finally {
    Write-Output "  SynthApp test window restore requests: $restoreRequests"
    # A failed assertion still needs the ordinary target-close lifecycle. Let the client
    # release its CEF processes and AppContainer profiles before terminating test children.
    if ($game -and !$game.HasExited) {
        [void]$game.CloseMainWindow()
        if (!$game.WaitForExit(5000)) { $game.Kill(); $game.WaitForExit() }
    }
    if ($c -and !$c.HasExited) { [void]$c.WaitForExit(10000) }
    foreach ($p in $processes) { if (!$p.HasExited) { $p.Kill(); $p.WaitForExit() }; $p.Dispose() }
}
