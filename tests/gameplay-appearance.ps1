param([string]$Server,[string]$Client)
# C011: character appearance on the integrated dedicated server, through the real client and the
# example resources (server/examples/appearance.*), with the synthetic demo catalogue.
#
# Bob creates a second character with the creator (a draft preview), alice creates hers, edits it,
# shops, visits the barber, saves and wears outfits, puts on and takes off a restricted uniform,
# and edits her face in a preview she cancels; carol is refused what she may not do. Checks the
# command results, the notices each client receives (own appearance, previews, peers, privacy,
# the 4096-byte notice limit, parts) and, after a server restart, that alice's appearance is
# restored on login. Server state only: no game runtime draws anything. Prints APPEARANCE PASSED
# or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-appearance-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
$source=Split-Path $PSScriptRoot
foreach($r in 'appearance.creator','appearance.clothing_store','appearance.barber','appearance.wardrobe','appearance.uniforms'){
    Copy-Item -Recurse (Join-Path $source "server/examples/$r") "$data/resources/"
}
Copy-Item (Join-Path $source 'server/examples/appearance-catalogue.demo.json') "$data/appearance-catalogue.json"
# Additional face parameters for the female model: her documents no longer fit one notice, so the
# server must send them in parts.
$cat=[IO.File]::ReadAllText("$data/appearance-catalogue.json") | ConvertFrom-Json
foreach($i in 1..40){$cat.models.female.parameters | Add-Member -NotePropertyName ('face.detail_{0:D2}' -f $i) -NotePropertyValue ([pscustomobject]@{kind='scalar';label="Detail $i"})}
foreach($i in 41..140){$cat.models.female.parameters | Add-Member -NotePropertyName ('face.detail_extended_character_parameter_{0:D3}' -f $i) -NotePropertyValue ([pscustomobject]@{kind='scalar';label="Detail $i"})}
[IO.File]::WriteAllText("$data/appearance-catalogue.json",($cat | ConvertTo-Json -Depth 30 -Compress),(New-Object Text.UTF8Encoding($false)))
Set-Content "$data/resources/appearance.uniforms/config.toml" "officers = [`"Alice Look`"]`nentitlement = `"police`"`npreset = `"police_patrol`"`n"
$toml=Get-Content "$data/gameplay.toml" -Raw
$toml=$toml.Replace('# catalogue_file = "appearance-catalogue.json"','catalogue_file = "appearance-catalogue.json"')
$toml=$toml.Replace('max_characters = 2','max_characters = 4').Replace('starting_cash = 10000 ','starting_cash = 100000 ')
$toml=$toml.Replace('commands_per_second = 5','commands_per_second = 100').Replace('command_burst = 10','command_burst = 100')
Set-Content "$data/gameplay.toml" $toml
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
$utf8=New-Object Text.UTF8Encoding($false)
function Quote($s){'"'+$s+'"'}
function Launch($exe,$arguments,$name){
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle;$processes.Add($p);return $p
}
function Rows($name){
    $path="$run/$name.jsonl"
    if (!(Test-Path $path)) { return @() }
    $fs=[IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try { $text=[string](New-Object IO.StreamReader($fs, $utf8)).ReadToEnd() } finally { $fs.Dispose() }
    if(!$text){return @()}
    $end=$text.LastIndexOf([char]10)
    if($end -lt 0){return @()}
    @($text.Substring(0,$end).Split("`n") | ForEach-Object {$_.TrimEnd("`r")} | Where-Object {$_.StartsWith('{')} | ForEach-Object {
        $line=$_
        try{$line | ConvertFrom-Json -ErrorAction Stop}catch{throw "malformed JSON line in the $name log ($run): $line"}
    })
}
function Check($value,$why){if(!$value){throw "FAILED: $why (evidence $run)"};Write-Output "  [ ok ] $why"}
function AwaitEvent($name,$event,$count=1,$ms=15000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$rows=@(Rows $name | Where-Object event -eq $event);if($rows.Count -ge $count){return $rows[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing $event (evidence $run)"
}
function Finish($p,$name){Check ($p.WaitForExit(40000)) "$name finished";$p.Refresh();Check ($p.ExitCode -eq 0) "$name exit code 0 $(Get-Content "$run/$name.err" -ErrorAction SilentlyContinue)"}
function Notices($name){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text.StartsWith('{')})}
function Events($name){@(Notices $name | ForEach-Object {$_.text | ConvertFrom-Json})}
function Named($name,$event){@(Events $name | Where-Object {$_.name -eq $event})}
function AwaitNamed($name,$event,$test={$true},$ms=15000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$hit=@(Named $name $event | Where-Object $test);if($hit.Count){return $hit[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name missing a $event notice (evidence $run)"
}
function Results($name,$count,$ms=30000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$r=@(Rows $name | Where-Object event -eq result);if($r.Count -ge $count){return $r};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt $ms)
    throw "$name answered $($r.Count) of $count commands (evidence $run)"
}
# The parts of one appearance notice merged back into one document (docs/CHARACTER_APPEARANCE.md).
function Merge($parts){
    $doc=[ordered]@{}
    foreach($p in ($parts | Sort-Object {$_.data.part})){
        foreach($prop in $p.data.appearance.PSObject.Properties){
            if($prop.Name -in 'parameters','items','traits'){
                if(!$doc.Contains($prop.Name)){$doc[$prop.Name]=[ordered]@{}}
                foreach($e in $prop.Value.PSObject.Properties){$doc[$prop.Name][$e.Name]=$e.Value}
            }elseif(!$doc.Contains($prop.Name)){$doc[$prop.Name]=$prop.Value}
        }
    }
    foreach($k in @($doc.Keys)){if($doc[$k] -is [Collections.Specialized.OrderedDictionary]){$doc[$k]=[pscustomobject]$doc[$k]}}
    return [pscustomobject]$doc
}
# Every part of the latest revision of a document notice that passes $test.
function Latest($name,$event,$test){
    $all=@(Named $name $event | Where-Object $test)
    if(!$all.Count){return $null}
    $rev=[long]0
    foreach($n in $all){if([long]$n.data.revision -gt $rev){$rev=[long]$n.data.revision}}
    $parts=@($all | Where-Object {[long]$_.data.revision -eq $rev})
    $wanted=[long]$parts[0].data.parts
    $seen=@($parts | ForEach-Object {[long]$_.data.part} | Sort-Object -Unique)
    return [pscustomobject]@{revision=$rev; parts=$wanted; complete=($seen.Count -eq $wanted); doc=(Merge $parts); header=$parts[0].data}
}
try{
    Write-Output 'phase 1: server with the demo catalogue and the five example resources'
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','40000') 'server'
    $ready=AwaitEvent server gameplay_ready
    Check ($ready.resources -eq 10) 'five default and five example resources started'
    Check (@(Rows server | Where-Object event -eq resource_failed).Count -eq 0) 'no resource failed'
    $port=(AwaitEvent server listen).port

    Write-Output 'phase 2: bob creates a second character; alice creates, dresses and edits hers'
    $bobCommands='look-new male;look-set face.jaw_width 0.5;look-wear beard beard.stubble;look-trait age 34;look-save Bob Builder;beard none'
    $b=Launch $Client @('--port',$port,'--login','synthetic:bob','--commands',(Quote $bobCommands),'--duration-ms','26000') 'bob'
    $bobResults=Results bob 6
    Check ($bobResults[0].ok -and $bobResults[0].text -match '^editing a new male') 'look-new male: a draft preview'
    Check ($bobResults[1].ok -and $bobResults[1].text -eq 'face.jaw_width = 0.5') 'look-set: a parameter in the preview'
    Check ($bobResults[3].ok) 'look-trait: a roleplay trait'
    Check ($bobResults[4].ok -and $bobResults[4].text -match '^created Bob Builder') 'look-save: bob''s second character is created and played'
    Check ($bobResults[5].ok -and $bobResults[5].text -eq 'shave done for 0.00 (revision 2)') 'beard none: a free shave takes no payment'
    $bobSession=[string](AwaitEvent bob active).session
    $bobOwn=AwaitNamed bob 'player.appearance' {$_.data.revision -eq 1 -and $_.data.schema -eq 2}
    $bobLook=Latest bob 'player.appearance' {$_.data.schema -eq 2 -and $_.data.revision -eq 1}
    $bobShaved=Latest bob 'player.appearance' {$_.data.schema -eq 2}
    Check ($bobLook.complete -and $bobLook.doc.model -eq 'male' -and $bobLook.doc.items.beard.item -eq 'beard.stubble') 'bob receives his new appearance (model, beard)'
    Check ($bobLook.doc.traits.age -eq 34 -and $bobLook.doc.parameters.'face.jaw_width' -eq 0.5) 'his own notice carries his traits and parameters'
    Check ($bobShaved.revision -eq 2 -and $null -eq $bobShaved.doc.items.beard) 'after the shave, revision 2 has no beard'
    $draft=AwaitNamed bob 'appearance.preview' {$_.data.state -eq 'active'}
    Check ($draft.data.character_id -eq '' -and $draft.data.catalogue.Length -eq 16) 'the draft preview went to bob, with the catalogue etag'
    $null=AwaitNamed bob 'appearance.preview' {$_.data.state -eq 'ended'}
    Check $true 'the draft preview ended once the character existed'

    $aliceCommands=@('look-new female','look-wear hat hat.cap','look-view face 90','look-set body.height 0.9','look-save Alice Look',
        'clothes top','buy-clothes top.coat camel','haircut hair.short','hair-color 4 2','outfit-save weekend','buy-clothes legs.shorts',
        'outfit-wear weekend','uniform on','uniform on','uniform off','buy-clothes top.police_shirt','look-edit','look-set face.chin 0.4','look-cancel',
        'look-edit','look-wear glasses glasses.aviators','look-wear hat hat.motorcycle_helmet','look-save',
        'buy-clothes jewellery.ring','buy-clothes jewellery.chain','buy-clothes jewellery.ring') -join ';'
    $a=Launch $Client @('--port',$port,'--login','synthetic:alice','--commands',(Quote $aliceCommands),'--duration-ms','20000') 'alice'
    $r=Results alice 26
    Check ($r[0].ok -and $r[1].ok -and $r[2].text -eq 'camera: face') 'look-new, look-wear and look-view in alice''s draft'
    Check (!$r[3].ok -and $r[3].text -match '^unsupported: /parameters/body.height') 'look-set body.height 0.9 is outside the female range (unsupported)'
    Check ($r[4].ok -and $r[4].text -match '^created Alice Look') 'look-save: alice''s character is created'
    Check ($r[5].ok -and $r[5].text -match 'top\.coat 220\.00 \[camel/navy\]' -and $r[5].text -notmatch 'police') 'clothes top: prices and variants, no restricted or banned uniform'
    Check ($r[6].ok -and $r[6].text -match '^bought top\.coat for 220\.00 \(revision 2\)') 'buy-clothes top.coat: paid and worn'
    Check ($r[7].ok -and $r[7].text -match 'revision 3') 'haircut hair.short'
    Check ($r[8].ok -and $r[8].text -match 'revision 4') 'hair-color 4 2'
    Check ($r[9].ok -and $r[10].ok -and $r[10].text -match 'revision 5') 'outfit-save weekend, then shorts bought'
    Check ($r[11].ok -and $r[11].text -eq 'wearing weekend (revision 6)') 'outfit-wear weekend restores the outfit'
    Check ($r[12].ok -and $r[12].text -eq 'on duty (revision 7)') 'uniform on: the authorised officer wears the restricted uniform'
    Check (!$r[13].ok -and $r[13].text -eq 'invalid: already on duty') 'a second uniform on is refused (it would save the uniform as civilian clothes)'
    Check ($r[14].ok -and $r[14].text -eq 'off duty (revision 8)') 'uniform off: civilian clothes again'
    Check (!$r[15].ok -and $r[15].text -match '^unavailable') 'the store refuses to sell the uniform'
    Check ($r[16].ok -and $r[16].text -eq 'editing revision 8' -and $r[17].text -eq 'face.chin = 0.4' -and $r[18].text -eq 'cancelled') 'a face edit is previewed and cancelled'
    Check ($r[20].ok -and !$r[21].ok -and $r[21].text -match '^conflict:') 'the helmet cannot be worn with glasses (conflict)'
    Check ($r[22].ok -and $r[22].text -eq 'saved revision 9') 'the edit with glasses is saved'
    Check ($r[23].ok -and $r[24].ok -and $r[24].text -match 'revision 11') 'a ring and a chain bought: jewellery takes several items'
    Check (!$r[25].ok -and $r[25].text -match '^invalid: already wearing') 'the same ring is not sold twice'
    $aliceSession=[string](AwaitEvent alice active).session
    $aliceLook=Latest alice 'player.appearance' {$_.data.schema -eq 2}
    Check ($aliceLook.revision -eq 11 -and $aliceLook.complete) 'alice receives her appearance, revision 11, every part'
    Check (@($aliceLook.doc.items.jewellery).Count -eq 2) 'she wears both pieces of jewellery'
    Check ($aliceLook.doc.items.top.item -eq 'top.coat' -and $aliceLook.doc.items.glasses.item -eq 'glasses.aviators' -and $aliceLook.doc.parameters.'hair.color' -eq 4) 'with the coat, the glasses and the new hair colour'
    Check ($null -eq $aliceLook.doc.parameters.'face.chin' -or $aliceLook.doc.parameters.'face.chin' -eq 0) 'the cancelled face edit was not stored'
    Check (@($aliceLook.doc.hidden) -contains 'jewellery') 'hidden slots tell the runtime what the coat covers'
    $view=AwaitNamed alice 'appearance.preview' {$_.data.state -eq 'active' -and $_.data.view.camera -eq 'face'}
    Check ($view.data.view.heading -eq 90) 'alice''s preview carries the camera and heading'
    $null=AwaitNamed alice 'appearance.preview' {$_.data.state -eq 'ended' -and $_.data.reason -eq 'cancelled'}
    $done=AwaitNamed alice 'appearance.preview' {$_.data.state -eq 'ended' -and $_.data.reason -eq 'committed'}
    Check ($done.data.revision -eq 9) 'alice''s previews end: cancelled, then committed at revision 9'

    Write-Output 'phase 3: what the other players see'
    $seen=$null
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$seen=Latest bob 'peer.appearance' {$_.data.session -eq $aliceSession};if($seen -and $seen.revision -eq 11 -and $seen.complete){break};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt 15000)
    Check ($seen -and $seen.revision -eq 11 -and $seen.complete) 'bob receives alice''s latest appearance (revision 11, every part)'
    Check ($seen.doc.model -eq 'female' -and $seen.doc.items.glasses.item -eq 'glasses.aviators') 'as the visual document'
    Check ($seen.header.entity -and [long]$seen.header.generation -gt 0 -and $seen.header.catalogue.Length -eq 16) 'bound to alice''s replica and the catalogue'
    $back=Latest alice 'peer.appearance' {$_.data.session -eq $bobSession}
    Check ($back -and $back.doc.model -eq 'male' -and $null -eq $back.doc.traits) 'alice sees bob as a male, without his roleplay traits'
    Check (@(Named bob 'appearance.preview' | Where-Object {$_.data.character_id -ne '' }).Count -eq 0) 'bob never receives alice''s previews'
    Check (@(Named bob 'player.appearance' | Where-Object {$_.data.character_id -ne $bobOwn.data.character_id -and $_.data.schema -eq 2}).Count -eq 0) 'bob receives no one else''s player.appearance'
    $big=@(foreach($n in 'alice','bob'){Notices $n | Where-Object {$utf8.GetByteCount($_.text) -gt 4096}})
    Check ($big.Count -eq 0) 'no notice is larger than 4096 bytes'
    $split=@(Named bob 'peer.appearance' | Where-Object {[long]$_.data.parts -gt 1})
    Check ($split.Count -ge 2 -and $seen.parts -ge 2) "alice's larger documents reach bob in parts ($($seen.parts) parts at revision 11), merged above"
    Check ($aliceLook.parts -ge 2 -and $aliceLook.doc.parameters.'face.detail_40' -eq 0) 'her own notice too, with every parameter after merging'

    $carolCommands='uniform on;look-new robot;look-new female;look-wear top top.police_shirt;look-save Carol Copy'
    $c=Launch $Client @('--port',$port,'--login','synthetic:carol','--commands',(Quote $carolCommands),'--duration-ms','6000') 'carol'
    $cr=Results carol 5
    Check (!$cr[0].ok -and $cr[0].text -match '^restricted') 'carol is not an officer: no uniform'
    Check (!$cr[1].ok -and $cr[1].text -match '^unsupported') 'the planned robot model is refused'
    Check ($cr[3].ok -and !$cr[4].ok -and $cr[4].text -match '^restricted') 'a preview may show the police shirt, but creating the character with it is refused'
    Finish $c carol
    Finish $a alice
    Finish $b bob
    Finish $s server

    Write-Output 'phase 4: a server restart restores alice''s appearance on login'
    $s2=Launch $Server @('--port','0','--data',(Quote $data),'--world-id','9','--spawn-x','100','--spawn-y','200','--run-ms','12000') 'server2'
    $null=AwaitEvent server2 gameplay_ready
    $port2=(AwaitEvent server2 listen).port
    $a2=Launch $Client @('--port',$port2,'--login','synthetic:alice','--duration-ms','4000') 'alice2'
    $null=AwaitEvent alice2 active
    $again=$null
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$again=Latest alice2 'player.appearance' {$_.data.schema -eq 2};if($again -and $again.complete){break};Start-Sleep -Milliseconds 100}while($clock.ElapsedMilliseconds -lt 10000)
    Check ($again -and $again.complete -and $again.revision -eq 11) 'alice''s character is restored at revision 11'
    Check ($again.doc.items.top.item -eq 'top.coat' -and $again.doc.items.glasses.item -eq 'glasses.aviators' -and $again.doc.parameters.'hair.color' -eq 4) 'with the same clothes and hair colour'
    Finish $a2 alice2
    Finish $s2 server2
    Write-Output "APPEARANCE PASSED evidence=$run"
}finally{
    foreach($p in $processes){if(!$p.HasExited){$p.Kill();$p.WaitForExit()};$p.Dispose()}
}
