<#
Builds the Skyhook's four props from our own meshes and pictures and a small stock prop of THIS PC's installed game, and
leaves them where the SixM game module picks them up at the next start of the game (within 15 minutes).

    .\prepare.ps1 -Game "C:\path\to\game" [-Look own|matte|chart] [-Late]
    .\prepare.ps1 -Remove

-Look own    our picture on the game's half-gloss surface (the look wanted)
-Look matte  our picture on the donor's own dull surface: fewer unknowns
-Look chart  no picture of ours: flat colours of the donor's own colour chart, the fewest unknowns
-Late        for a game that already runs: claimed within a second

The files built hold parts of the player's own game (the donor prop is their container). They stay on this PC: never put
them in a package, a repository or a download.
#>
param([string]$Game, [ValidateSet('own', 'matte', 'chart')][string]$Look = 'own', [switch]$Late, [switch]$Remove,
      [string]$Compiler = (Join-Path $PSScriptRoot 'sixm-compile.exe'), [string]$Files = (Join-Path $PSScriptRoot 'files'), [string]$Out)
$ErrorActionPreference = 'Stop'
$stream = Join-Path $env:LOCALAPPDATA 'SixM\Launcher\stream'
if ($Remove) {
    foreach ($n in 'prelaunch', 'late') { $d = Join-Path $stream $n; if (Test-Path "$d\session.txt") { Remove-Item -Recurse -Force $d; "removed $d" } }
    return
}
if (-not $Game -or -not (Test-Path -LiteralPath $Game)) { throw 'Give the game folder with -Game.' }
if (-not (Test-Path -LiteralPath $Compiler)) { throw "sixm-compile.exe not found: $Compiler" }
if (-not $Out) { $Out = Join-Path $stream $(if ($Late) { 'late' } else { 'prelaunch' }) }
if (Test-Path (Join-Path $Out 'session.txt')) { Remove-Item -Recurse -Force $Out }
[void](New-Item -ItemType Directory -Force $Out)
$temp = Join-Path ([IO.Path]::GetTempPath()) ('skyhook-' + [guid]::NewGuid().ToString('N'))
[void](New-Item -ItemType Directory $temp)
function Invoke-Compiler([string[]]$Arguments) {
    $said = & $Compiler @Arguments
    if ($LASTEXITCODE -ne 0 -or "$said" -notlike 'ok *') { throw "sixm-compile: $said" }
    "$said"
}
try {
    # keys of the stock camera prop and its archetype file, as client/stream_donors.hpp has them
    $body = (Invoke-Compiler @('donor', '--game', $Game, '--path', 'levels.rpf/6f5d38752f6ac28f/450f449e3d93f610', '--out', "$temp\body.bin")).Split(' ')[-1]
    $types = (Invoke-Compiler @('donor', '--game', $Game, '--path', 'levels.rpf/bd496102968ac38e/dcdc332dbdb1bf13', '--out', "$temp\types.bin")).Split(' ')[-1]
    Add-Type -AssemblyName System.Drawing
    foreach ($prop in 'shell', 'works', 'blade_l', 'blade_r') {
        $mesh = Join-Path $Files $(if ($Look -eq 'chart') { "chart\skyhook_$prop.sxm" } else { "skyhook_$prop.sxm" })
        $call = @('prop', '--sxm', $mesh, '--donor-dr', "$temp\body.bin", '--dr-flags', $body, '--donor-model', 'prop_am_camera_action_01a', '--out-dir', $Out,
                  '--name', "sixm_skyhook_$prop", '--donor-typ', "$temp\types.bin", '--typ-flags', $types, '--fit', '300')
        if ($Look -eq 'chart') { $call += '--chart', '3' }
        else {
            $picture = [Drawing.Bitmap]::new((Join-Path $Files "skyhook_$prop.png"))
            $w = $picture.Width; $h = $picture.Height
            $lock = $picture.LockBits([Drawing.Rectangle]::new(0, 0, $w, $h), 'ReadOnly', 'Format32bppArgb')
            $bytes = [byte[]]::new($w * $h * 4)
            [Runtime.InteropServices.Marshal]::Copy($lock.Scan0, $bytes, 0, $bytes.Length)
            $picture.UnlockBits($lock); $picture.Dispose()
            # BGRA to RGBA without a slow loop: the same picture drawn through a colour matrix is slower still
            Add-Type -TypeDefinition 'public static class SkyhookSwap { public static void Run(byte[] b) { for (int i = 0; i + 3 < b.Length; i += 4) { byte t = b[i]; b[i] = b[i + 2]; b[i + 2] = t; } } }' -ErrorAction SilentlyContinue
            [SkyhookSwap]::Run($bytes)
            [IO.File]::WriteAllBytes("$temp\$prop.rgba", $bytes)
            $call += '--plain', '3', '--colour', "${w}x${h}:$temp\$prop.rgba"
            if ($Look -eq 'own') { $call += '--surface', 'F6468C467A836102' }
        }
        Invoke-Compiler $call
    }
    $list = @('sixm.stream-session.v1') + (Get-ChildItem $Out -File | Where-Object Extension -in '.zdr', '.ztyp' | Sort-Object Name |
        ForEach-Object { (Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLower() + ' 0 ' + $_.Name })
    [IO.File]::WriteAllText((Join-Path $Out 'session.txt'), ($list -join "`n") + "`n")
    "ready: $Out"
} finally { Remove-Item -Recurse -Force $temp }
