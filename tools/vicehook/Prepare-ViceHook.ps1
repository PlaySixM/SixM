# Makes the ViceHook that sixm-larp-callback.asi is built with (third_party/vicehook/README.md): upstream ViceHook at the
# pinned commit with SixM's changes (third_party/vicehook/sixm-vicehook.patch) as one commit on branch sixm.
# Needs git; reads the network only to clone (or pass -Upstream <folder>).
#   powershell -NoProfile -File tools/vicehook/Prepare-ViceHook.ps1 -Destination ..\ViceHook-SixM
param(
    [Parameter(Mandatory)][string]$Destination,
    [string]$Upstream = 'https://github.com/0x000NULL/vicehook'
)
$ErrorActionPreference = 'Stop'
$commit = '10d4c35f53aa0e273ed12e2139699e6cd7b00ed9'  # ViceHook 0.3.2, 2026-12-05 (MIT)
$patch = (Resolve-Path (Join-Path $PSScriptRoot '..\..\third_party\vicehook\sixm-vicehook.patch')).Path
if (Test-Path -LiteralPath $Destination) { throw "$Destination exists: pick a new folder (or delete it first)" }
git clone --quiet --no-checkout $Upstream $Destination
if ($LASTEXITCODE) { throw 'git clone failed' }
git -C $Destination config core.autocrlf false
git -C $Destination checkout --quiet -B sixm $commit
if ($LASTEXITCODE) { throw "the pinned commit $commit is not in $Upstream" }
git -C $Destination apply --index --whitespace=nowarn $patch
if ($LASTEXITCODE) { throw 'the SixM changes do not apply to the pinned commit' }
git -C $Destination -c user.name=SixM -c user.email=sixm@localhost commit --quiet -m 'SixM changes to ViceHook 0.3.2'
if ($LASTEXITCODE) { throw 'git commit failed' }
if (-not (Select-String -LiteralPath (Join-Path $Destination 'sdk/inc/main.h') -Pattern 'remotePedHandle' -Quiet)) {
    throw 'the patched tree is not the one SixM needs'
}
[Console]::Out.WriteLine((@{event = 'vicehook_ready'; path = (Resolve-Path $Destination).Path; base = $commit} | ConvertTo-Json -Compress))
