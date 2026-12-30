param([Parameter(Mandatory)][string]$Server,[Parameter(Mandatory)][string]$Client,
      [string]$LegacyClient=$Client)
$ErrorActionPreference='Stop'
$root=Join-Path $env:TEMP ('sixm-world-'+[guid]::NewGuid().ToString('N'))
$data=Join-Path $root data
[void][IO.Directory]::CreateDirectory($data)
foreach($item in 'gameplay.toml','server.toml','resources','runtime-capabilities.json'){
    Copy-Item (Join-Path (Split-Path $Server) "data/$item") $data -Recurse
}
$cfg="$data/gameplay.toml"
$content=[IO.File]::ReadAllText($cfg).Replace('[grants]',"[grants]"+[Environment]::NewLine+'"probe.world" = ["commands.register", "world.read", "sessions.read", "characters.read", "characters.manage"]')
$content=$content.Replace('[grants]',"[grants]"+[Environment]::NewLine+'"probe.denied" = ["commands.register"]')
[IO.File]::WriteAllText($cfg,$content.Replace('allowed = ["characters"','allowed = ["world-probe", "world-denied", "characters"'))
$probe=Join-Path $data 'resources/probe.world'
[void][IO.Directory]::CreateDirectory($probe)
@'
[resource]
id = "probe.world"
name = "Offline coordinate probe"
version = "1.0.0"
scripts = ["main.lua"]
permissions = ["commands.register", "world.read", "sessions.read", "characters.read", "characters.manage"]
'@ | Set-Content "$probe/resource.toml" -Encoding Ascii
@'
msix.commands.register("world-probe", "world-probe <session>", function(args)
    local p = msix.world.player_pose({session=args[1]})
    assert(msix.world.player_pose({session="absent"}) == nil)
    assert(type(p.generation) == "string" and p.generation ~= "0" and p.world == "17")
    assert(p.x >= 120 and p.y == -45 and p.z == 32)
    assert(type(p.speed_mps) == "number" and p.speed_mps >= 0 and p.moving == (p.speed_mps > 0))
    assert(not pcall(msix.world.player_pose, {session=42}))
    local peers = msix.world.visible_players({session=args[1]})
    assert(msix.world.visible_players({session="absent"}) == nil)
    assert(#peers == 1 and peers[1].session ~= args[1] and peers[1].entity ~= p.entity)
    assert(type(peers[1].player) == "string" and peers[1].visibility_generation ~= "0")
    local other = msix.world.player_pose({session=peers[1].session})
    for _,field in ipairs({"x","y","z","heading","speed_mps"}) do
        assert(type(peers[1][field]) == "number" and peers[1][field] == other[field])
    end
    local id = msix.session.character({session=args[1]})
    local attrs = msix.characters.attributes({character_id=id})
    assert(attrs.health == 100 and attrs.armor == 0)
    assert(msix.characters.add_attribute({character_id=id,name="health",delta=-15}) == 85)
    msix.characters.set_attribute({character_id=id,name="armor",value=25})
    assert(not pcall(msix.characters.add_attribute,{character_id=id,name="health",delta=-100}))
    return "observed entity " .. p.entity .. " peer " .. peers[1].entity
end)
'@ | Set-Content "$probe/main.lua" -Encoding Ascii
$denied=Join-Path $data 'resources/probe.denied'
[void][IO.Directory]::CreateDirectory($denied)
(Get-Content "$probe/resource.toml" -Raw).Replace('probe.world','probe.denied').Replace(', "world.read", "sessions.read", "characters.read", "characters.manage"','') | Set-Content "$denied/resource.toml" -Encoding Ascii
@'
msix.commands.register("world-denied", "world-denied <session>", function(args)
    local ok = pcall(function() return msix.world.player_pose({session=args[1]}) end)
    assert(not ok)
    assert(not pcall(function() return msix.world.visible_players({session=args[1]}) end))
    return "pose access denied"
end)
'@ | Set-Content "$denied/main.lua" -Encoding Ascii
$children=@()
function Launch($exe,$arguments,$name){
    $redirect=@{}
    if($name -in 'spatial','rejoin'){
        # Public fixture only. Production launchers use a child pipe. The rejoin's record starts with a UTF-8 byte-order
        # mark, as the join controller's pipe did under console code page 65001 up to 0.2.42.5; the client skips it (0.2.42.6).
        [IO.File]::WriteAllText("$root/login.fixture","synthetic:alice`r`n",[Text.UTF8Encoding]::new($name -eq 'rejoin'))
        $redirect.RedirectStandardInput="$root/login.fixture"
    }
    $p=Start-Process $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$root/$name.log" -RedirectStandardError "$root/$name.err" @redirect
    $null=$p.Handle
    $script:children+=@($p)
    return $p
}
function Rows($name){ Get-Content "$root/$name.log" | Where-Object { $_ -match '^\{.*\}$' } | ConvertFrom-Json }
try {
    $s=Launch $Server "--bind 127.0.0.1 --port 0 --run-ms 12000 --world-id 17 --spawn-x 120 --spawn-y -45 --spawn-z 32 --data ""$data""" server
    for($i=0;$i -lt 100;$i++){
        $listen=Rows server | Where-Object event -eq listen
        if($listen){break}; Start-Sleep -Milliseconds 50
    }
    if(!$listen){throw 'Missing listener'}
    $port=$listen.port
    $b=Launch $LegacyClient "--port $port --duration-ms 5000" legacy
    for($i=0;$i -lt 100;$i++){
        $legacyActive=Rows legacy | Where-Object event -eq active
        if($legacyActive){break}; Start-Sleep -Milliseconds 50
    }
    if(!$legacyActive){throw 'Planar peer never joined'}
    $hud='ui {"id":1,"method":"hud.snapshot"}'
    @('world-probe','world-denied',$hud) | Set-Content "$root/probe.commands" -Encoding Ascii
    $a=Launch $Client "--port $port --duration-ms 2500 --shared-world 1 --login-stdin 1 --commands-file `"$root/probe.commands`"" spatial
    if(!$a.WaitForExit(8000) -or $a.ExitCode -ne 0){throw "Actor failed in $root"}
    $hud | Set-Content "$root/rejoin.commands" -Encoding Ascii
    $rejoin=Launch $Client "--port $port --duration-ms 500 --login-stdin 1 --commands-file `"$root/rejoin.commands`"" rejoin
    foreach($p in $children){if(!$p.WaitForExit(16000) -or $p.ExitCode -ne 0){throw "Process failed in $root"}}
    $later=@(Rows rejoin | Where-Object event -eq result)
    if($later.Count -ne 1 -or !$later[0].ok){throw 'Missing HUD after reconnect'}
    $saved=($later[0].text | ConvertFrom-Json).result
    if($saved.health -ne 85 -or $saved.armor -ne 25){throw 'Character attributes did not survive rejoin'}
    if(Select-String -Quiet -SimpleMatch 'synthetic:alice' -Path "$root/*.log","$root/*.err"){throw 'Login fixture appeared in diagnostics'}
    $rows=@(Rows spatial)
    $active=$rows | Where-Object event -eq active
    $result=$rows | Where-Object event -eq result
    if(@($result).Count -ne 3 -or !$result[0].ok -or $result[0].text -ne "observed entity $($active.entity) peer $($legacyActive.entity)"){throw 'Lua authoritative pose or interest mismatch'}
    if(!$result[1].ok -or $result[1].text -ne 'pose access denied'){throw 'Lua resource permission isolation failed'}
    $hudReply=$result[2].text | ConvertFrom-Json
    if(!$hudReply.ok -or $hudReply.result.health -ne 85 -or $hudReply.result.armor -ne 25){throw 'HUD did not reflect bounded server-side character attributes'}
    $poses=@($rows | Where-Object event -eq remote)
    if($poses.Count -lt 2 -or @($poses | Where-Object { $_.z -ne 32 -or $_.frame -ne 17 -or $_.y -ne -45 }).Count){throw 'XYZ frame mismatch'}
    $planar=@(Rows legacy | Where-Object { $_.event -eq 'remote' -and $_.entity -eq $active.entity })
    if($planar.Count -lt 2 -or @($planar | Where-Object {$_.frame -or $_.z}).Count){throw 'Legacy projection mismatch'}
    $stats=Rows server | Where-Object final | Select-Object -Last 1
    if(!$stats -or $stats.entities_active -or $stats.protocol_errors_total){throw 'Unclean shutdown'}
    Write-Output "PASS: negotiated frame, Lua position, planar peer and cleanup. Evidence $root"
} finally {foreach($p in $children){if(!$p.HasExited){$p.Kill();$p.WaitForExit()}}}

