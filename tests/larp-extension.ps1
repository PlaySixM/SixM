param([Parameter(Mandatory)][string]$Client, [Parameter(Mandatory)][string]$Extension)
$ErrorActionPreference = 'Stop'
if (![Environment]::Is64BitProcess) {
    & "$env:WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath $Client $Extension
    exit $LASTEXITCODE
}
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class NativeExtensionTest {
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, ExactSpelling=true, SetLastError=true)]
    public static extern IntPtr LoadLibraryW(string path);
    [DllImport("kernel32.dll", ExactSpelling=true, SetLastError=true)]
    public static extern bool FreeLibrary(IntPtr module);
}
"@
function Assert-Presence([bool]$Expected) {
    $output = & $Client --larp-status $PID
    $code = $LASTEXITCODE
    $expectedCode = if ($Expected) { 0 } else { 2 }
    $state = $output | ConvertFrom-Json
    if ($code -ne $expectedCode -or $state.extension_present -ne $Expected -or $state.pid -ne $PID) {
        throw "Presence mismatch (expected $Expected): $output"
    }
}
Assert-Presence $false
$held = $null
foreach ($iteration in 1..2) {
    $module = [NativeExtensionTest]::LoadLibraryW($Extension)
    if ($module -eq [IntPtr]::Zero) { throw "LoadLibraryW failed, Win32=$([Runtime.InteropServices.Marshal]::GetLastWin32Error()), x64=$([Environment]::Is64BitProcess), path=$Extension" }
    try {
        Assert-Presence $true
        if (!$held) { $held = [Threading.EventWaitHandle]::OpenExisting(('Local\SixM.Larp.Presence.v1.{0:X8}' -f $PID)) }
        if (!$held.WaitOne(0)) { throw "Watcher missed attach on iteration $iteration" }
    }
    finally { if (![NativeExtensionTest]::FreeLibrary($module)) { throw "FreeLibrary failed" } }
    if ($held.WaitOne(0)) { throw "Watcher missed detach on iteration $iteration" }
    Assert-Presence $false
}
$held.Dispose()
$sha = [Security.Cryptography.SHA256]::Create()
$stream = [IO.File]::OpenRead($Extension)
try { $hash = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','') }
finally { $stream.Dispose(); $sha.Dispose() }
$report = & $Client --larp-check $hash
if ($LASTEXITCODE -ne 0) { throw 'SDK lifecycle failed' }
$state = $report | ConvertFrom-Json
if ($state.provider -ne 'win.sixm.larp' -or !$state.started -or !$state.unloaded -or $state.world -ne 0 -or
    $state.local_observation -ne $false -or $state.remote_entities -ne $false) { throw "Unexpected result: $report" }
$status = & $Client --larp-presentation-status $hash
if ($LASTEXITCODE -ne 2) { throw 'Expected blocked presentation status' }
$gate = $status | ConvertFrom-Json
if ($gate.event -ne 'presentation_preflight' -or $gate.remote_entities -ne $false -or
    $gate.canonical_observer -ne $false -or $gate.world -ne 0) { throw 'Incorrect provider capabilities' }
& $Client --larp-presentation-status ('0' * 64)
if ($LASTEXITCODE -ne 1) { throw 'Presentation preflight accepted a wrong digest' }
& $Client --larp-check ('0' * 64)
if ($LASTEXITCODE -ne 1) { throw 'Wrong digest was not rejected' }
Write-Output "PASS: two Windows load/unload cycles, cross-process presence, SDK lifecycle, capability checks, incorrect digest rejection"
exit 0
