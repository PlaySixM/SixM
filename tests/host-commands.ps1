param([string]$Server,[string]$Client)
# Server operators and their in-game commands (server/operators.hpp, docs/hosting/INGAME_COMMANDS.md) on a real
# server with stand-in clients: server state only, no game runtime. The community preset with development logins.
#   phase 1: operators set from the console (local) and as the website team; /help per role; refusals for players
#            and for roles without the permission; /kick, /ban (admission refused) and /unban; /mute and /unmute
#            through the voice relay; /announce as a server notice; /time, /density, /voicerange, /weather (the SixM
#            Online preset's weather cycle: held, then auto), /resource restart, /players, /serverinfo; role tags in the chat and the Z list; '/'
#            lines never broadcast; every attempt logged with who did it, and in the audit log.
#   phase 2: a restart keeps operators.toml and the MSix roles follow it; operator remove from the console.
# Prints HOST COMMANDS PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-hostcmds-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$source=Split-Path $PSScriptRoot
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Quote($s){'"'+$s+'"'}
function Launch($exe,$arguments,$name,$stdin){
    $extra=@{}
    if($stdin){$extra.RedirectStandardInput=$stdin}
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err" @extra
    $null=$p.Handle;$processes.Add($p);return $p
}
function Rows($name){
    $path="$run/$name.jsonl"
    if(!(Test-Path $path)){return @()}
    $fs=[IO.File]::Open($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
    try{$text=[string](New-Object IO.StreamReader($fs)).ReadToEnd()}finally{$fs.Dispose()}
    $end=$text.LastIndexOf([char]10)
    if($end -lt 0){return @()}
    @($text.Substring(0,$end).Split("`n") | ForEach-Object {$_.TrimEnd("`r")} | Where-Object {$_.StartsWith('{')} | ForEach-Object {$_ | ConvertFrom-Json})
}
function Check($value,$why){if(!$value){throw "FAILED: $why (evidence $run)"};Write-Output "  [ ok ] $why"}
function AwaitEvent($name,$event,$ms=20000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function Ui($name,$event){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text -match ('"name":"'+[regex]::Escape($event)+'"')} | ForEach-Object {($_.text | ConvertFrom-Json).data})}
function Results($name){@(Rows $name | Where-Object event -eq result)}
function AwaitResults($name,$count,$ms=40000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$r=@(Results $name);if($r.Count -ge $count){return ,$r};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name answered $(@(Results $name).Count) of $count commands (evidence $run)"
}
function Console($name){@(Rows $name | Where-Object event -eq console)}

function Prepare($dir){
    Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $dir
    if(Test-Path "$dir/state"){Remove-Item -Recurse -Force "$dir/state"}
    foreach($rp in 'gameplay.banking','gameplay.jobs','gameplay.shops','gameplay.apartments'){Remove-Item -Recurse -Force "$dir/resources/$rp"}
    foreach($r in 'gameplay.lifecycle','online.progression','online.activities','online.races','online.missions','online.pool','online.street','online.jobs.taxi','online.sessions','online.homes','online.garage','online.creator','online.minigolf','online.social','vehicles.freeroam','online.freeroam','online.chat'){Copy-Item -Recurse (Join-Path $source "server/examples/$r") "$dir/resources/"}
    Copy-Item (Join-Path $source 'server/presets/online/server.toml') "$dir/server.toml" -Force
    Copy-Item (Join-Path $source 'server/presets/online/vehicle-catalogue.json') "$dir/vehicle-catalogue.json" -Force
    $toml=Get-Content (Join-Path $source 'server/presets/online/gameplay.toml') -Raw
    $toml=$toml.Replace('authentication = "sixm"','authentication = "synthetic"').Replace('command_burst = 10','command_burst = 60').Replace('commands_per_second = 5','commands_per_second = 20').Replace('realm = "official"','realm = "community"')
    if($toml -notmatch 'realm = "community"'){throw 'host-commands: could not set the community realm'}
    Set-Content "$dir/gameplay.toml" $toml
}
function StartServer($dir,$name,$console,$ms){
    $console | Set-Content "$run/$name.console" -Encoding Ascii
    $s=Launch $Server @('--port','0','--data',(Quote $dir),'--run-ms',"$ms",'--console','1','--voice','1','--diagnostics-ms','0') $name "$run/$name.console"
    $null=AwaitEvent $name gameplay_ready 60000
    Check (@(Rows $name | Where-Object event -eq resource_failed).Count -eq 0) "$name started every resource"
    return @{process=$s;port=(AwaitEvent $name listen).port}
}
$voiceArgs=@('--voice','1','--voice-backend','mock','--voice-mode','open')
function Player($port,$login,$name,$commands,$ms,[switch]$Voice){
    $commands | Set-Content "$run/$name.commands" -Encoding Ascii
    $argv=@('--port',$port,'--login',"synthetic:$login",'--commands-file',(Quote "$run/$name.commands"),'--duration-ms',"$ms")
    if($Voice){$argv+=$voiceArgs+@('--voice-settings',"$run/$name.cfg")}
    Launch $Client $argv $name
}
function Say($id,$text){'ui {"id":'+$id+',"method":"online.chat.send","params":{"text":"'+$text+'"}}'}
function Text($row){ if($row.text.StartsWith('{')){ $j=$row.text | ConvertFrom-Json; if($j.ok){return [string]$j.result.result}; return [string]$j.message }; return [string]$row.text }

try{
    Write-Output 'phase 1: operators and in-game commands'
    Prepare "$run/data"
    $srv=StartServer "$run/data" server @('operator set synthetic:alice moderator','operator set synthetic:carol developer',
        'operator set synthetic:dave admin website','operator set synthetic:alice viewer website','operator set synthetic:zed overlord','operator list') 60000
    $out=@(Console server)
    Check ($out.Count -ge 6 -and $out[0].ok -and $out[1].ok -and $out[2].ok) 'console: operator set (local) and operator set ... website'
    Check ($out[3].ok -and $out[3].output -match 'website team does not change it') 'console: the website team does not change a local operator'
    Check (!$out[4].ok -and $out[4].output -match 'unknown role') 'console: unknown roles are refused'
    Check ($out[5].output -match 'synthetic:alice  moderator  local' -and $out[5].output -match 'synthetic:carol  developer  local' -and $out[5].output -match 'synthetic:dave  admin  website') 'console: operator list with roles and sources'
    $file=Get-Content "$run/data/operators.toml" -Raw
    Check ($file -match 'id = "synthetic:alice"' -and $file -match 'role = "developer"' -and $file -match 'set_by = "console:local"') 'operators.toml written with role, source and who set it'

    $bob=Player $srv.port bob bob @('pause 4000','chat /help','chat /kick alice',(Say 81 '/ban alice'),'pause 30000') 40000 -Voice
    $erin=Player $srv.port erin erin @('pause 30000') 32000
    $alice=Player $srv.port alice alice @('pause 5000','chat /help','chat /time 10',(Say 71 '/players'),'chat /mute bob','chat /unmute bob',
        'chat /announce Server restart in 5 minutes','chat hello from the staff','ui {"id":72,"method":"online.players.list"}','pause 1500',
        'chat /kick bob Testing kicks','chat /ban erin 30 griefing','chat /bans','pause 7000','chat /unban erin','chat /tp erin','pause 9000') 40000
    $carol=Player $srv.port carol carol @('pause 6000','chat /time 21:30','chat /density 0.4','chat /voicerange 30','chat /weather rain',
        'chat /kick bob','chat /serverinfo','chat /resource restart online.homes','chat /weather auto','pause 9000') 30000

    $b=AwaitResults bob 3
    Check ($b[0].ok -and (Text $b[0]) -match '/help' -and (Text $b[0]) -notmatch '/kick') '/help for a player lists /help only'
    Check (!$b[1].ok -and (Text $b[1]) -eq '/kick is for server staff.') 'a player cannot /kick'
    Check (!$b[2].ok -and (Text $b[2]) -match 'server staff') 'and the UI chat path refuses /ban the same way'

    $a=AwaitResults alice 11
    Check ($a[0].ok -and (Text $a[0]) -match '/kick' -and (Text $a[0]) -match '/players' -and (Text $a[0]) -notmatch '/time') '/help for a moderator'
    Check (!$a[1].ok -and (Text $a[1]) -match 'configure permission' -and (Text $a[1]) -match 'moderator') 'a moderator cannot /time'
    Check ($a[2].ok -and (Text $a[2]) -match 'synthetic:carol  developer' -and (Text $a[2]) -match 'bob  synthetic:bob') '/players through the UI chat: names, ids and roles'
    Check (@(Ui alice 'online.chat' | Where-Object {$_.kind -eq 'reply' -and $_.text -match 'players'}).Count -ge 1) 'the reply shows in the sender''s chat'
    $mutes=@(Rows server | Where-Object event -eq voice_mute)
    Check ($a[3].ok -and $a[4].ok -and $mutes.Count -ge 2 -and $mutes[0].muted -eq $true -and $mutes[1].muted -eq $false) '/mute and /unmute through the voice relay'
    Check ($a[5].ok) '/announce'
    $notice=@(Ui bob 'online.chat' | Where-Object {$_.kind -eq 'notice'})
    Check ($notice.Count -ge 1 -and $notice[0].from -eq 'SERVER' -and $notice[0].text -eq 'Server restart in 5 minutes') 'the announcement reaches players as a server notice'
    Check (@(Rows bob | Where-Object {$_.event -eq 'notice' -and $_.text -eq '[server] Server restart in 5 minutes'}).Count -eq 1) 'and as a plain notice for older clients'
    $said=@(Ui bob 'online.chat' | Where-Object {$_.text -eq 'hello from the staff'})
    Check ($said.Count -eq 1 -and $said[0].from -eq 'alice' -and $said[0].role -eq 'moderator') 'a moderator''s chat message carries the role tag'
    Check (@(Ui bob 'online.chat' | Where-Object {$_.text -match '^/'}).Count -eq 0) 'no / line is ever broadcast'
    $list=($a[7].text | ConvertFrom-Json).result
    $ar=@($list.players | Where-Object name -eq 'alice')[0]; $cr=@($list.players | Where-Object name -eq 'carol')[0]; $er=@($list.players | Where-Object name -eq 'erin')[0]
    Check ($ar.role -eq 'moderator' -and $cr.role -eq 'developer' -and $null -eq $er.role) 'the Z player list carries operator roles'
    Check ($a[8].ok -and (Text $a[8]) -eq 'Kicked bob.') '/kick bob'
    $kick=@(Rows server | Where-Object {$_.event -eq 'kick'})
    Check ($kick.Count -ge 1 -and $kick[0].reason -match 'Testing kicks') 'bob is disconnected with the reason'
    Check ($a[9].ok -and (Text $a[9]) -match 'Banned erin for 30 minutes') '/ban erin 30'
    Check ($a[10].ok -and (Text $a[10]) -match 'synthetic:erin') '/bans lists the ban'
    $erin2=Player $srv.port erin erin2 @('pause 500') 3000
    $login=AwaitEvent erin2 login
    Check (!$login.ok -and $login.text -match 'ban') 'the banned player cannot join again (the server''s ban list)'
    $a=AwaitResults alice 13
    Check ($a[11].ok -and (Text $a[11]) -eq 'Unbanned erin.') '/unban erin'
    Check (!$a[12].ok -and (Text $a[12]) -match 'not available yet') '/tp is not available yet'
    $erin3=Player $srv.port erin erin3 @('pause 500') 3000
    Check ((AwaitEvent erin3 login).ok) 'after /unban the player joins again'

    $c=AwaitResults carol 8
    Check ($c[0].ok -and $c[1].ok -and $c[2].ok) '/time 21:30, /density 0.4 and /voicerange 30 as a developer'
    Check (@(Rows server | Where-Object {$_.event -eq 'voice_range' -and $_.range_m -eq 30}).Count -eq 1) 'the voice relay range is 30 m'
    $world=@(Ui carol 'world.state' | Where-Object {$_.clock.hour -eq 21 -and $_.clock.minute -ge 30})
    Check ($world.Count -ge 1 -and @(Ui carol 'world.state')[-1].density.traffic -eq 0.4) 'players receive the new world time and density'
    # 0.2.43: the SixM Online preset publishes the game's weathers and runs the server's weather cycle.
    Check ($c[3].ok -and (Text $c[3]) -eq 'Weather is now rain.') '/weather rain as a developer'
    Check (@(Ui carol 'world.state' | Where-Object {$_.weather -eq 'rain'}).Count -ge 1) 'players receive the new weather'
    Check (@(Rows server | Where-Object {$_.event -eq 'weather_changed' -and $_.by -eq 'operator' -and $_.weather -eq 'rain' -and $_.held}).Count -eq 1) 'the operator''s weather is held against the cycle'
    Check (!$c[4].ok -and (Text $c[4]) -match 'moderate permission') 'a developer cannot /kick'
    Check ($c[5].ok -and (Text $c[5]) -match 'World time 21:3' -and (Text $c[5]) -match 'weather rain \(held' -and (Text $c[5]) -match 'Proximity voice 30 m') '/serverinfo'
    Check ($c[6].ok -and (Text $c[6]) -eq 'Restarted online.homes.') '/resource restart online.homes'
    Check ($c[7].ok -and (Text $c[7]) -eq 'The weather follows the server''s cycle again.') '/weather auto hands the weather back to the cycle'

    $logged=@(Rows server | Where-Object event -eq operator_command)
    Check (@($logged | Where-Object {$_.actor -eq 'synthetic:alice' -and $_.command -eq 'kick' -and $_.outcome -eq 'ok' -and $_.role -eq 'moderator' -and $_.target -match 'bob'}).Count -eq 1) 'the kick is logged with who did it'
    Check (@($logged | Where-Object {$_.actor -eq 'synthetic:bob' -and $_.command -eq 'kick' -and $_.outcome -eq 'denied'}).Count -eq 1) 'refused attempts are logged too'
    $srv.process.WaitForExit(90000) | Out-Null
    $auditFile=@(Get-ChildItem $run -Recurse -Filter 'audit*.log')
    Check ($auditFile.Count -ge 1) "the audit log is written ($($auditFile[0].FullName))"
    $audit=Get-Content $auditFile[0].FullName -Raw
    Check ($audit -match 'synthetic:alice' -and $audit -match 'operator /kick' -and $audit -match 'command kick' -and $audit -match 'command ban add') 'the audit log names the operator for each action'

    Write-Output 'phase 2: restart'
    $srv2=StartServer "$run/data" server2 @('role show synthetic:carol','operator remove synthetic:alice','operator remove synthetic:dave website','operator list','role show synthetic:alice') 25000
    $out=@(Console server2)
    Check ($out[0].ok -and $out[0].output -match 'sixm-developer') 'after a restart the MSix role follows operators.toml'
    Check ($out[1].ok -and $out[2].ok -and $out[3].output -notmatch 'alice' -and $out[3].output -notmatch 'dave') 'operator remove (local and website)'
    Check ($out[4].output -notmatch 'sixm-') 'a removed operator holds no operator role'
    $null=Player $srv2.port alice alice2 @('pause 3500','chat /kick carol') 8000
    $null=Player $srv2.port carol carol2 @('pause 3500','chat /time 8') 8000
    Check (!(AwaitResults alice2 1)[0].ok -and (Text (AwaitResults alice2 1)[0]) -match 'server staff') 'alice is no longer staff'
    Check ((AwaitResults carol2 1)[0].ok) 'carol is still a developer after the restart'
    Write-Output "HOST COMMANDS PASSED evidence=$run"
} finally {
    foreach($p in $processes){if(!$p.HasExited){try{$p.Kill()}catch{}}}
}
