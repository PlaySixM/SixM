$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$repo = Split-Path $PSScriptRoot
$root = Join-Path ([IO.Path]::GetTempPath()) ('sixm-online-content-' + [guid]::NewGuid().ToString('N'))
$kit = Join-Path $root kit
$profile = Join-Path $root profile
$game = Join-Path $root game
$save = Join-Path $root save
$store = Join-Path $profile SixMOnlineContent
$utf8 = [Text.UTF8Encoding]::new($false)
function Put($path,$text) { [IO.File]::WriteAllText($path,$text,$utf8) }
function Check($ok,$message) { if (!$ok) { throw $message } }
function Pin($path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash }
function Release($version,$value) {
    Put "$kit/online-content/pause-labels.en.json" ('{"title":"' + $value + '"}')
    $e = [ordered]@{path='pause-labels.en.json';size=(Get-Item "$kit/online-content/pause-labels.en.json").Length;sha256=(Pin "$kit/online-content/pause-labels.en.json")}
    $desc = [ordered]@{schema='sixm.online-content.v1';version=$version;game_sha256=(Pin "$game/game_scarlett_master.exe");host_sha256=(Pin "$profile/Larp/bin/larp.exe");files=@($e)}
    Put "$kit/online-content.json" ($desc | ConvertTo-Json -Depth 4)
    Pin "$kit/online-content.json"
}
function Prepare($pin) { (& "$kit/Prepare-OnlineContent.ps1" -ProfileRoot $profile -GameDirectory $game -ManifestSha256 $pin) | ConvertFrom-Json }
function Refused($script,$message) { $threw=$false;try { & $script | Out-Null } catch { $threw=$true };Check $threw $message }
foreach ($dir in "$kit/online-content","$profile/Larp/bin",$game,$save) { [void][IO.Directory]::CreateDirectory($dir) }
Copy-Item -LiteralPath "$repo/tools/larp-check/Prepare-OnlineContent.ps1" -Destination $kit
Put "$game/game_scarlett_master.exe" 'game fixture'
Put "$profile/Larp/bin/larp.exe" 'host fixture'
Put "$save/slot1" 'save fixture'
Put "$profile/Larp/game-dir.txt" $game
Put "$profile/sixm-host-profile.json" (@{schema=1;game=$game;save_host=$save;archive_sha256=('0'*64)} | ConvertTo-Json)
$gameHash = Pin "$game/game_scarlett_master.exe"
$saveHash = Pin "$save/slot1"
try {
    $pin1 = Release '1.0.0' 'Session'
    $first = Prepare $pin1
    $again = Prepare $pin1
    Check ($first.event -eq 'online_content_prepared' -and $first.generation -ceq $again.generation) 'Repeated join must reuse verified content'
    [IO.File]::Copy("$kit/online-content.json","$kit/online-content-previous.json")
    $null = Release '1.1.0' 'Current Session'
    $manifest = Get-Content "$kit/online-content.json" -Raw | ConvertFrom-Json
    $manifest | Add-Member previous_sha256 $pin1
    Put "$kit/online-content.json" ($manifest | ConvertTo-Json -Depth 4)
    $pin2 = Pin "$kit/online-content.json"
    function Manage($action) {
        (& "$kit/Prepare-OnlineContent.ps1" -ProfileRoot $profile -GameDirectory $game -ManifestSha256 $pin2 -Action $action) | ConvertFrom-Json
    }
    $second = Prepare $pin2
    Check ($first.generation -cne $second.generation) 'Upgrade must publish a new generation'
    $prior = Get-Content -LiteralPath "$store/previous.json" -Raw | ConvertFrom-Json
    Check ($prior.generation -ceq $first.generation) 'Missing rollback selection'
    $held = Manage 'Rollback'
    Check ($held.generation -ceq $first.generation -and (Prepare $pin2).version -ceq '1.0.0') 'Rollback did not select and retain the approved predecessor on join'
    $latest = Manage 'Repair'
    Check ($latest.version -ceq '1.1.0') 'An explicit repair must select the newest applicable release'
    Put "$store/$($latest.generation)/pause-labels.en.json" '{"altered":true}'
    $repaired = Prepare $pin2
    Check ($second.generation -cne $repaired.generation -and (Pin "$store/$($repaired.generation)/pause-labels.en.json") -eq (Pin "$kit/online-content/pause-labels.en.json")) 'Repair failed'
    $activeHash = Pin "$store/active.json"
    Put "$kit/online-content-previous.json" '{}'
    Refused { Manage 'Rollback' } 'Tampered rollback descriptor accepted'
    Check ((Pin "$store/active.json") -ceq $activeHash) 'Invalid rollback changed the active generation'
    $null = Release '1.0.0' 'Session'
    [IO.File]::Copy("$kit/online-content.json","$kit/online-content-previous.json",$true)
    $null = Release '1.1.0' 'Current Session'
    Put "$kit/online-content.json" ($manifest | ConvertTo-Json -Depth 4)
    $foreign = Join-Path "$store/generations" ('9'*32)
    [void][IO.Directory]::CreateDirectory($foreign)
    Put "$foreign/mine.txt" 'preserve'
    $removed = Manage 'Remove'
    Check ($removed.event -ceq 'online_content_removed' -and [IO.File]::Exists("$foreign/mine.txt") -and ![IO.File]::Exists("$store/active.json")) 'Explicit removal did not preserve unrelated content'
    Refused { Prepare $pin2 } 'Join silently restored removed content'
    $null = Manage 'Repair'
    $null = Release '1.0.0' 'Session'
    $first = Prepare $pin1
    $null = Release '1.1.0' 'Current Session'
    Put "$kit/online-content.json" ($manifest | ConvertTo-Json -Depth 4)
    $null = Prepare $pin2
    $activeHash = Pin "$store/active.json"
    $broken = Release '1.2.0' 'Unavailable'
    Put "$kit/online-content/pause-labels.en.json" '{"tampered":true}'
    Refused { Prepare $broken } 'Corrupt update accepted'
    Refused { Prepare $pin1 } 'Unpinned descriptor accepted'
    Check ((Pin "$store/active.json") -ceq $activeHash) 'Failed update changed active selection'
    $rollbackPin = Release '1.0.0' 'Session'
    [IO.File]::Delete("$kit/online-content/pause-labels.en.json")
    $restored = Prepare $rollbackPin
    Check ($restored.manifest_sha256 -ceq $pin1 -and $restored.generation -ceq $first.generation) 'Prior release did not roll back offline using its verified backup'
    $desc = Get-Content -Raw -LiteralPath "$kit/online-content.json" | ConvertFrom-Json
    $desc.files[0].path = '../escaped.json'
    Put "$kit/online-content.json" ($desc | ConvertTo-Json -Depth 4)
    Refused { Prepare (Pin "$kit/online-content.json") } 'Traversal accepted'
    $desc.files[0].path = 'data.json'
    $desc.files[0] | Add-Member -NotePropertyName url -NotePropertyValue 'https://example.invalid/data.json'
    Put "$kit/online-content.json" ($desc | ConvertTo-Json -Depth 4)
    Refused { Prepare (Pin "$kit/online-content.json") } 'Foreign content origin accepted'
    if ($PSVersionTable.PSEdition -eq 'Desktop') {
        # The release uses Windows PowerShell. Exercise its real HTTPS path with only a loopback listener.
        Add-Type -Path "$PSScriptRoot/online-content-https-fixture.cs"
        $fixture = [OnlineContentHttpsFixture]::new()
        try {
            $null = Release '1.3.0' 'Current Session'
            $desc = Get-Content -Raw -LiteralPath "$kit/online-content.json" | ConvertFrom-Json
            $desc.files[0] | Add-Member -NotePropertyName url -NotePropertyValue 'https://sixm.win/test-content.json'
            Put "$kit/online-content.json" ($desc | ConvertTo-Json -Depth 4)
            $remotePin = Pin "$kit/online-content.json"
            $activeHash = Pin "$store/active.json"
            Put "$kit/online-content/pause-labels.en.json" 'corrupt release cache'
            foreach ($mode in 'redirect','wrong') {
                $fixture.Mode = $mode
                Refused { Prepare $remotePin } "Accepted HTTP test response $mode"
                Check ((Pin "$store/active.json") -ceq $activeHash) 'A failed download changed active content'
            }
            $fixture.Mode = 'ok'
            $downloaded = Prepare $remotePin
            Check ($downloaded.version -ceq '1.3.0' -and $fixture.Requests -eq 3 -and (Pin "$store/$($downloaded.generation)/pause-labels.en.json") -ceq $desc.files[0].sha256) 'Verified HTTPS repair failed'
            $cached = Prepare $remotePin
            Check ($fixture.Requests -eq 3 -and $cached.generation -ceq $downloaded.generation) 'Valid profile content should be reused offline'
            Write-Output 'Loopback TLS passed verified download, corrupt bundle recovery, redirect refusal, wrong digest, rollback preservation and offline reuse.'
        } finally { $fixture.Dispose() }
    }
    $null = Release '1.0.0' 'Session'
    $activeHash = Pin "$store/active.json"
    $desc = Get-Content -Raw -LiteralPath "$kit/online-content.json" | ConvertFrom-Json
    $desc.game_sha256 = 'f' * 64
    Put "$kit/online-content.json" ($desc | ConvertTo-Json -Depth 4)
    Refused { Prepare (Pin "$kit/online-content.json") } 'Incompatible game accepted'
    Check ((Pin "$store/active.json") -ceq $activeHash) 'Incompatible game changed active content'
    $null = Release '1.0.0' 'Session'
    $from = Join-Path $profile 'SixMOnlineContent.keep'
    [IO.Directory]::Move($store,$from)
    try {
        $null = New-Item -ItemType Junction -Path $store -Target $save
        try { Refused { Prepare $pin1 } 'A redirected content directory was accepted' }
        finally { [IO.Directory]::Delete($store) }
    } finally { [IO.Directory]::Move($from,$store) }
    Check (@([IO.Directory]::EnumerateFileSystemEntries($save)).Count -eq 1) 'Manager wrote into the save source via a junction'
    Put "$profile/Larp/bin/larp.exe" 'other host build'
    Refused { Prepare $pin1 } 'Incompatible host accepted'
    Check ((Pin "$save/slot1") -ceq $saveHash -and (Pin "$game/game_scarlett_master.exe") -ceq $gameHash) 'Source files changed'
    Write-Output 'Online content preparation passed install, reuse, upgrade, rollback, repair, failed update, path and build checks.'
} finally {
    $absolute = [IO.Path]::GetFullPath($root)
    if ((Split-Path $absolute -Parent) -ieq ([IO.Path]::GetTempPath().TrimEnd('\')) -and (Split-Path $absolute -Leaf) -match '^sixm-online-content-[0-9a-f]{32}$') {
        Remove-Item -LiteralPath $absolute -Recurse -Force
    }
}
