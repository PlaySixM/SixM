# Makes the Kerosene fork that SixMMenu.asi is built from (third_party/kerosene/README.md): upstream Kerosene at the
# pinned commit, then SixM's patch series (third_party/kerosene/sixm-menu.patch) as commits on branch sixm-menu.
# Point CMake's SIXM_MENU_SOURCE at the result. Needs git; reads the network only to clone (or pass -Upstream <folder>).
#   powershell -NoProfile -File tools/menu/Prepare-KeroseneFork.ps1 -Destination ..\Kerosene-SixM
param(
    [Parameter(Mandatory)][string]$Destination,
    [string]$Upstream = 'https://github.com/ACDevkit/Kerosene'
)
$ErrorActionPreference = 'Stop'
$commit = 'fa6cc9adc9f4b1e6673873126b0fb9be2789e404'  # Kerosene 0.12.0-alpha, 2026-12-14 (MIT)
$patch = (Resolve-Path (Join-Path $PSScriptRoot '..\..\third_party\kerosene\sixm-menu.patch')).Path
if (Test-Path -LiteralPath $Destination) { throw "$Destination exists: pick a new folder (or delete it first)" }
git clone --quiet --no-checkout $Upstream $Destination
if ($LASTEXITCODE) { throw 'git clone failed' }
git -C $Destination -c core.autocrlf=false checkout --quiet -B sixm-menu $commit
if ($LASTEXITCODE) { throw "the pinned commit $commit is not in $Upstream" }
git -C $Destination -c core.autocrlf=false -c user.name=SixM -c user.email=sixm@localhost am --quiet --committer-date-is-author-date $patch
if ($LASTEXITCODE) { git -C $Destination am --abort; throw 'the SixM patch series does not apply to the pinned commit' }
$version = Get-Content -LiteralPath (Join-Path $Destination 'src/version.h') -Raw
if ($version -notmatch 'SIXM_MENU_BASE') { throw 'the patched tree is not the SixM fork' }
[Console]::Out.WriteLine((@{event = 'kerosene_fork_ready'; path = (Resolve-Path $Destination).Path; base = $commit} | ConvertTo-Json -Compress))
