# Runs the crash_report test binary: it must fault, and leave one report behind.
param([Parameter(Mandatory)][string]$Exe)
$dir = Join-Path ([IO.Path]::GetTempPath()) ("sixm-crash-" + [guid]::NewGuid().ToString('N'))
try {
    $p = Start-Process $Exe -ArgumentList 'crash', $dir -PassThru -Wait -NoNewWindow
    if ($p.ExitCode -eq 0 -or $p.ExitCode -eq 4) { throw "the test process did not fault (exit $($p.ExitCode))" }
    & $Exe check $dir
    if ($LASTEXITCODE) { throw 'no crash report' }
} finally { Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue }
