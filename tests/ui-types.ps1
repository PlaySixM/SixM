param([Parameter(Mandatory)][string]$SdkDir)
# C010: type-checks sdk/ui/sixm-game.d.ts against msix_ui SDK declarations with B's own
# TypeScript compiler: correct use compiles; wrong parameter types, missing parameters and unknown event
# members must not (each is marked @ts-expect-error in sdk/ui/check/usage.ts).
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$tsc = Join-Path $SdkDir 'node_modules\typescript\bin\tsc'
if (!(Test-Path $tsc)) { throw "no TypeScript compiler in $SdkDir (npm install there first)" }
$dir = New-Item -Type Directory (Join-Path $env:TEMP ('sixm-ui-types-' + [guid]::NewGuid().ToString('N')))
try {
    Copy-Item (Join-Path $SdkDir 'msix-ui.d.ts'), (Join-Path $root 'sdk\ui\sixm-game.d.ts'), (Join-Path $root 'sdk\ui\check\usage.ts'), (Join-Path $root 'sdk\ui\check\tsconfig.json') $dir
    # --noEmit and no --incremental: nothing is written anywhere, least of all in the UI library's SDK folder.
    & node $tsc --noEmit -p (Join-Path $dir 'tsconfig.json')
    if ($LASTEXITCODE -ne 0) { throw "type check failed" }
    "UI TYPES PASSED"
} finally { Remove-Item -Recurse -Force $dir }
