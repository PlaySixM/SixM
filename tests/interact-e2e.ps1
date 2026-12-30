param([string]$Server,[string]$Client,[string]$Game)
# 0.2.46 msix.interact end to end on a real server with the Online preset: a resource shows a prompt, the client writes it
# to the record the game module draws from, a press in the module's record comes back as interact.used with info.source
# "host". interact-tests.exe stands in for the game module (nothing is drawn here). Also: a press with old words is not
# taken, a client that did not ask (an older one) gives false and no error, the page key arrives. Prints INTERACT PASSED.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-interact-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$source=Split-Path $PSScriptRoot
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Quote($s){'"'+$s+'"'}
function Launch($exe,$arguments,$name){
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle;$processes.Add($p);return $p
}
function Text($path){
    if(!(Test-Path $path)){return ''}
    $fs=[IO.File]::Open($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
    try{return [string](New-Object IO.StreamReader($fs)).ReadToEnd()}finally{$fs.Dispose()}
}
function Rows($name){
    $text=Text "$run/$name.jsonl"
    $end=$text.LastIndexOf([char]10)
    if($end -lt 0){return @()}
    @($text.Substring(0,$end).Split("`n") | ForEach-Object {$_.TrimEnd("`r")} | Where-Object {$_.StartsWith('{')} | ForEach-Object {$_ | ConvertFrom-Json})
}
function Check($value,$why){if(!$value){throw "FAILED: $why (evidence $run)"};Write-Output "  [ ok ] $why"}
function AwaitEvent($name,$event,$ms=30000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function Ui($name,$event){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text -match ('"name":"'+[regex]::Escape($event)+'"')} | ForEach-Object {($_.text | ConvertFrom-Json).data})}
function AwaitUi($name,$event,$test,$ms=30000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$hit=@(Ui $name $event | Where-Object $test);if($hit.Count){return $hit[-1]};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing a matching $event (evidence $run)"
}


function Said($text){(Text "$run/server.jsonl").Contains($text)}
function AwaitSaid($text,$ms=30000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{if(Said $text){return $true};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt $ms)
    return $false
}
function Prepare($dir){
    Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $dir
    if(Test-Path "$dir/state"){Remove-Item -Recurse -Force "$dir/state"}
    foreach($rp in 'gameplay.banking','gameplay.jobs','gameplay.shops','gameplay.apartments'){Remove-Item -Recurse -Force "$dir/resources/$rp"}
    Copy-Item (Join-Path $source 'server/presets/online/server.toml') "$dir/server.toml" -Force
    Copy-Item (Join-Path $source 'server/presets/online/vehicle-catalogue.json') "$dir/vehicle-catalogue.json" -Force
    New-Item -ItemType Directory "$dir/resources/test.interact" | Out-Null
    Set-Content "$dir/resources/test.interact/resource.toml" "[resource]`nid = `"test.interact`"`nversion = `"1.0.0`"`nscripts = [`"main.lua`"]`npermissions = [`"sixm.interact`", `"world.read`", `"commands.register`"]`n"
    Set-Content "$dir/resources/test.interact/main.lua" @'
msix.commands.register("offer", "offer <session> <confirm>", function(args)
  local ok, p = pcall(msix.world.player_pose, {session = args[1]})
  local at = ok and type(p) == "table" and (p.pose or p) or nil
  if not at then return "no pose" end
  local label = args[2] == "confirm" and "Confirm  $85,000" or "Buy  $450"
  local shown = msix.interact.show({session = args[1], id = "lockup", x = at.x, y = at.y, z = at.z, radius = 5, title = "Supplier",
                                    options = {{id = args[2] or "buy", label = label}, {id = "talk", label = "Talk"}}})
  msix.log.info("offered shown=" .. tostring(shown) .. " supported=" .. tostring(msix.interact.supported({session = args[1]})) ..
                " key=" .. tostring(msix.interact.page_key({session = args[1], page = "test"})))
  return "offered"
end)
msix.on("interact.used", function(e, info)
  msix.log.info("used " .. tostring(info.source) .. " " .. e.resource .. " " .. e.id .. " " .. e.option)
end)
'@
    $toml=Get-Content (Join-Path $source 'server/presets/online/gameplay.toml') -Raw
    $toml=$toml.Replace('authentication = "sixm"','authentication = "synthetic"').Replace('"chat", "players"]','"chat", "players", "offer"]')
    $toml=[regex]::Replace($toml,'(?m)^\[grants\]\r?$',"[grants]`n`"test.interact`" = [`"sixm.interact`", `"world.read`", `"commands.register`"]")
    if($toml -notmatch '"offer"' -or $toml -notmatch 'test.interact'){throw 'the preset no longer has the expected commands and grants'}
    Set-Content "$dir/gameplay.toml" $toml
}
function Player($port,$login,$commands,$ms,[string[]]$extra=@()){
    $commands | Set-Content "$run/$login.commands" -Encoding Ascii
    Launch $Client (@('--port',$port,'--login',"synthetic:$login",'--shared-world','1','--commands-file',(Quote "$run/$login.commands"),'--duration-ms',"$ms")+$extra) $login
}
function Press($option,$words,$name){
    $a=@('game',"$PID",$option);if($words){$a+=(Quote $words)}
    $g=Launch $Game $a $name
    Check ($g.WaitForExit(30000) -and $g.ExitCode -eq 0) "the game sees and presses '$option': $((Text "$run/$name.jsonl").Trim())"
}

try{
    Prepare "$run/data"
    $srv=Launch $Server @('--port','0','--data',(Quote "$run/data"),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','60000') server
    $null=AwaitEvent server gameplay_ready
    Check (@(Rows server | Where-Object event -eq resource_failed).Count -eq 0) 'the server started every resource'
    $port=(AwaitEvent server listen).port
    $alice=Player $port alice @('pause 5000','offer buy','pause 8000','offer confirm','pause 4000','ui {"id":9,"method":"sixm.interact.use","params":{"n":1,"option":"buy","label":"Buy  $450"}}','pause 5000') 30000 @('--interact-pid',"$PID")
    Press 'buy' '' game-buy
    Check (AwaitSaid 'used host test.interact lockup buy') 'interact.used reached the resource, info.source "host"'
    Check (Said 'offered shown=true supported=true key=F4') 'show and supported say true, the page key is known'
    Press 'confirm' 'Buy  $450' game-late
    Check (AwaitSaid '"why":"option changed"') 'the server does not take a press on an option shown before'
    Check (!(Said 'used host test.interact lockup confirm')) 'and the client did not pass on the press with the old words: nothing is confirmed'
    $bob=Player $port bob @('pause 4000','offer buy','pause 3000') 9000
    Check (AwaitSaid 'offered shown=false supported=false key=nil') 'a client that did not ask (an older one): false, no error'
    Check ($bob.WaitForExit(30000) -and $alice.WaitForExit(40000)) 'both clients finished'
    $admits=@(Rows server | Where-Object event -eq admit)
    Check (@($admits | Where-Object {$_.caps -match '(^|,)interact(,|$)'}).Count -eq 1 -and $admits.Count -eq 2) 'the capability is granted to the client that asked, and only to it'
    Write-Output "INTERACT PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
