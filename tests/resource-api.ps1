param([string]$Server,[string]$Client)
# The generic resource API (docs/RESOURCE_API.md) end to end: UI methods served by a Lua resource,
# UI events from resources to pages, the per-resource store, names and permissions, limits, and
# persistence across a restart. Two test-only resources (tests/fixtures/resource-api) and real
# players. Prints RESOURCE API PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-resource-api-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
foreach($r in 'acme.board','acme.spy'){Copy-Item -Recurse (Join-Path $PSScriptRoot "fixtures/resource-api/$r") "$data/resources/$r"}
# The reference example from the documentation, installed as an operator would.
Copy-Item -Recurse (Join-Path $PSScriptRoot '../server/examples/example.board') "$data/resources/example.board"
$toml=[IO.File]::ReadAllText("$data/gameplay.toml")
$toml=$toml.Replace('commands_per_second = 5','commands_per_second = 500').Replace('command_burst = 10','command_burst = 1000')
$toml=$toml.Replace('"apartment-enter", "duty"','"apartment-enter", "duty", "board-probe", "board-spam", "board-store", "board-store-later", "board-fill", "board-top-up", "board-count", "board-full", "spy-probe"')
$toml=$toml.Replace('[grants]',"[grants]`n`"acme.board`" = [`"ui.methods`", `"ui.events`", `"store`", `"commands.register`"]`n`"acme.spy`" = [`"store`", `"commands.register`", `"ui.methods`"]`n`"example.board`" = [`"ui.methods`", `"ui.events`", `"store`", `"commands.register`"]")
$toml+="`n[resource_api]`nstore_max_keys = 300`nevents_per_second = 20`nevent_burst = 40`n[resource_api.namespaces]`n`"acme.board`" = [`"taxi.*`", `"phone.notify`"]`n`"acme.spy`" = [`"taxi.*`"]`n[resource_api.ui]`n`"acme.board`" = [`"board`"]`n`"example.board`" = [`"board`"]`n"
[IO.File]::WriteAllText("$data/gameplay.toml",$toml)
if($toml -notmatch 'board-probe' -or $toml -notmatch '"acme.board" = \["ui.methods"'){throw "test setup: gameplay.toml was not patched (its layout changed)"}
$utf8=[Text.Encoding]::UTF8
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Quote($s){'"'+$s+'"'}
function Launch($exe,$arguments,$name){
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle;$processes.Add($p);return $p
}
# A client reading its commands from standard input, so a call can depend on an earlier reply.
function LaunchInteractive($name,$login){
    $si=New-Object Diagnostics.ProcessStartInfo
    $si.FileName=$env:ComSpec
    $si.Arguments="/d /c `"`"$Client`" --port $port --login $login --interactive 1 > `"$run/$name.jsonl`" 2> `"$run/$name.err`"`""
    $si.UseShellExecute=$false;$si.RedirectStandardInput=$true;$si.CreateNoWindow=$true
    $p=[Diagnostics.Process]::Start($si);$p.StandardInput.AutoFlush=$true
    $processes.Add($p);return $p
}
# Complete log lines; a complete line that starts with '{' must be valid JSON.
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
function Results($name){@(Rows $name | Where-Object {$_.event -eq 'result'})}
function Events($name){@(Rows $name | Where-Object {$_.event -eq 'notice' -and $_.text.StartsWith('{')} | ForEach-Object {$_.text | ConvertFrom-Json})}
function Bytes($s){$utf8.GetByteCount($s)}
function Send($p,$name,$line){
    $before=@(Results $name).Count
    $p.StandardInput.WriteLine($line)
    return AwaitEvent $name result ($before+1)
}
# A player command run by a resource; returns its result parsed from JSON.
function Command($p,$name,$line){
    $r=Send $p $name $line
    if(!$r.ok){throw "FAILED: '$line' was refused: $($r.text) (evidence $run)"}
    return $r.text | ConvertFrom-Json
}
$script:callId=0
# A UI bridge call as a page makes it ("resource" is the page's UI id); returns the parsed reply.
function Ui($p,$name,$method,$params,$ui='board'){
    $script:callId++
    $call=[ordered]@{id=$script:callId;method=$method;resource=$ui}
    if($null -ne $params){$call.params=$params}
    $r=Send $p $name ('ui '+($call | ConvertTo-Json -Compress -Depth 6))
    if((Bytes $r.text) -gt 4096){throw "FAILED: $method reply is $(Bytes $r.text) bytes (evidence $run)"}
    $script:lastText=$r.text   # the raw reply, for checks PowerShell's JSON reader cannot make ([] against {})
    try{$reply=$r.text | ConvertFrom-Json -ErrorAction Stop}catch{throw "FAILED: $method reply is not valid JSON: $($r.text) (evidence $run)"}
    if($reply.id -ne $script:callId){throw "FAILED: $method reply for call $($reply.id), not $($script:callId)"}
    return $reply
}
function Refused($reply,$code){return (!$reply.ok -and $reply.code -eq $code)}
function AwaitNotice($name,$test,$ms=10000){
    $clock=[Diagnostics.Stopwatch]::StartNew()
    do{$e=@(Events $name | Where-Object $test);if($e.Count){return $e[-1]};Start-Sleep -Milliseconds 50}while($clock.ElapsedMilliseconds -lt $ms)
    return $null
}
try{
    Write-Output 'phase 1: a server with two community resources'
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--diagnostics-ms','500') 'server'
    $ready=AwaitEvent server gameplay_ready
    Check ($ready.resources -eq 8) 'eight Lua resources started (five shipped, two test-only, the reference example)'
    $port=(AwaitEvent server listen).port
    $alice=LaunchInteractive 'alice' 'synthetic:alice'
    $bob=LaunchInteractive 'bob' 'synthetic:bob'
    $aliceSession=(AwaitEvent alice active).session;$null=AwaitEvent alice login
    $bobSession=(AwaitEvent bob active).session;$null=AwaitEvent bob login

    Write-Output 'phase 2: UI methods served by a resource'
    $me=Ui $alice 'alice' 'acme.board.whoami' @{x=1;account_id='bob-account'}
    Check ($me.ok -and "$($me.result.session)" -eq "$aliceSession" -and $me.result.name -eq 'Alice' -and $me.result.character_id) 'the handler gets the caller from the connection (session, name, character)'
    Check ($me.result.account_id -and $me.result.account_id -ne 'bob-account' -and $me.result.params.account_id -eq 'bob-account') 'an account_id in the params is only a parameter, never the identity'
    Check ($me.result.ui -eq 'board' -and $me.result.method -eq 'acme.board.whoami' -and $me.result.params.x -eq 1) 'call.ui, call.method and call.params reach the handler'
    $bobMe=Ui $bob 'bob' 'acme.board.whoami' $null
    $bobCharacter=$bobMe.result.character_id
    $post=Ui $alice 'alice' 'acme.board.post' @{text='hello board'}
    Check ($post.ok -and $post.result.id -eq 1) 'acme.board.post returns the new post'
    $seenA=AwaitNotice alice {$_.name -eq 'acme.board.posted' -and $_.data.id -eq 1}
    $seenB=AwaitNotice bob {$_.name -eq 'acme.board.posted' -and $_.data.id -eq 1}
    Check ($seenA -and $seenB -and $seenB.resource -eq 'board' -and $seenB.data.text -eq 'hello board' -and $seenB.data.author -eq 'Alice') 'every player gets acme.board.posted, addressed to UI "board"'
    $list=Ui $bob 'bob' 'acme.board.list' $null
    Check ($list.ok -and @($list.result.posts).Count -eq 1 -and @($list.result.posts)[0].text -eq 'hello board') 'acme.board.list reads the post back from the store'
    Check (Refused (Ui $alice 'alice' 'acme.board.post' @{text=''}) 'invalid_text') 'msix.ui.error gives the page its code (invalid_text)'
    foreach($i in 2..5){$null=Ui $alice 'alice' 'acme.board.post' @{text="post $i"}}
    $sixth=Ui $alice 'alice' 'acme.board.post' @{text='one too many'}
    Check (Refused $sixth 'slow_down') 'a store counter with ttl_s limits posts: the sixth in a minute is refused (slow_down)'
    $dm=Ui $alice 'alice' 'acme.board.dm' @{character_id=$bobCharacter;text='psst'}
    Check ($dm.ok -and $dm.result.delivered -eq 1) 'acme.board.dm to bob''s character'
    $dmB=AwaitNotice bob {$_.name -eq 'acme.board.dm'}
    Check ($dmB -and $dmB.data.text -eq 'psst' -and $dmB.resource -eq 'board') 'bob gets the direct event'
    Check ($null -eq (AwaitNotice alice {$_.name -eq 'acme.board.dm'} 300)) 'alice does not'
    Check (Refused (Ui $alice 'alice' 'acme.board.dm' @{character_id='nobody';text='x'}) 'not_online') 'an event for a character who is not playing: not_online'

    Write-Output 'phase 2b: the reference example (server/examples/example.board)'
    $ex=Ui $alice 'alice' 'example.board.post' @{text='from the example'}
    Check ($ex.ok -and $ex.result.id -eq 1) 'example.board.post'
    Check ($null -ne (AwaitNotice bob {$_.name -eq 'example.board.posted' -and $_.data.text -eq 'from the example' -and $_.resource -eq 'board'})) 'bob sees example.board.posted'
    $exList=Ui $bob 'bob' 'example.board.list' @{limit=5}
    Check ($exList.ok -and @($exList.result.posts).Count -eq 1 -and @($exList.result.posts)[0].author -eq 'Alice' -and $null -eq $exList.result.next_cursor) 'example.board.list'
    Check (Refused (Ui $bob 'bob' 'example.board.delete' @{id=1}) 'not_yours') 'bob cannot delete alice''s post (not_yours)'
    Check ((Ui $alice 'alice' 'example.board.delete' @{id=1}).ok) 'alice deletes her own post'
    Check ($null -ne (AwaitNotice bob {$_.name -eq 'example.board.deleted' -and $_.data.id -eq 1})) 'bob sees example.board.deleted'
    Check (Refused (Ui $alice 'alice' 'example.board.list' @{limit=99}) 'invalid_params') 'the example checks its parameters'
    # What this server's MSix scripting offers (0.2.0: methods from commands only, no msix.json.array).
    $caps=(Ui $alice 'alice' 'acme.board.caps' $null).result
    Write-Output "  scripting: json_array=$($caps.json_array) export_methods=$($caps.export_methods)"
    $null=Ui $alice 'alice' 'example.board.list' @{limit=5}
    if($caps.json_array){
        Check ($script:lastText -match '"posts":\[\]') 'an empty board lists its posts as [] (msix.json.array)'
        $null=Ui $alice 'alice' 'acme.board.lists' $null
        Check ($script:lastText -match '"marked":\[\]' -and $script:lastText -match '"plain":\{\}' -and $script:lastText -match '"filled":\[1,2\]') 'msix.json.array() is sent as [], a plain {} stays a record'
        Check ($script:lastText -match '"stored":\[\]') 'an empty list keeps being a list through the store'
    } else {
        Check ($script:lastText -match '"posts":(\[\]|\{\})') 'an empty board lists its posts as {} without msix.json.array (scripting 0.2.0)'
    }

    Write-Output 'phase 3: failures reach the page as codes, never as details'
    $crash=Ui $alice 'alice' 'acme.board.crash' $null
    Check ((Refused $crash 'handler_failed') -and $crash.message -notmatch 'internal detail') 'a Lua error: handler_failed, without the error text'
    Check (@(Rows server | Where-Object {$_.event -eq 'resource_ui_failed' -and $_.error -match 'internal detail'}).Count -ge 1) 'the details go to the server log'
    Check (Refused (Ui $alice 'alice' 'acme.board.big' $null) 'too_large') 'a reply over one record: too_large'
    Check (Refused (Ui $alice 'alice' 'acme.board.spin' $null) 'handler_failed') 'an endless handler is stopped by the script time limit'
    $badtext=Ui $alice 'alice' 'acme.board.badtext' $null
    Check ($badtext.ok -and $badtext.result.t -eq ([string][char]0xFFFD*2)) 'bytes that are not UTF-8 reach the page as U+FFFD, so the reply stays valid JSON'
    Check (Refused (Ui $alice 'alice' 'acme.board.deep' $null) 'handler_failed') 'a reply nested too deeply (over the 32-level scripting limit): handler_failed'
    Check ((Ui $alice 'alice' 'wallet.get' $null).ok) 'the server keeps serving after it'
    # With export routes a missing export is "unavailable"; the command route's handler raises instead.
    Check (Refused (Ui $alice 'alice' 'acme.board.gone' $null) $(if($caps.export_methods){'unavailable'}else{'handler_failed'})) 'a method whose handler does not exist: refused'
    Check (Refused (Ui $alice 'alice' 'acme.board.nope' $null) 'unknown_method') 'a method nobody serves: unknown_method'
    $taxi=Ui $alice 'alice' 'taxi.book' @{where='airport'} 'taxi'
    Check ($taxi.ok -and $taxi.result.booked -eq 'airport') 'a name granted in [resource_api.namespaces] (taxi.*) is served'

    Write-Output 'phase 4: names and permissions'
    $probe=Command $alice 'alice' 'board-probe'
    Check ($probe.reserved_method -match 'reserved') 'registering bank.steal: reserved for the server'
    Check ($probe.foreign_method -match 'outside this resource') 'registering another resource''s name: refused'
    Check ($probe.bad_name -match 'invalid method name') 'an invalid name: refused'
    Check ($probe.granted_method -eq 'ok') 'registering a granted name (taxi.cancel): accepted'
    Check ($probe.reserved_event -match 'reserved') 'emitting wallet.changed: refused (no resource can fake the HUD)'
    Check ($probe.foreign_event -match 'outside this resource') 'emitting another resource''s event: refused'
    Check ($probe.granted_exact -eq 'ok') 'an exactly granted event name (phone.notify): accepted'
    Check ($probe.foreign_ui -match 'may not address UI') 'addressing a UI that is not granted (bank): refused'
    Check ($probe.offline -match 'not_online' -and $probe.both_targets -match 'exactly one' -and $probe.too_large -match 'too_large') 'offline target, two targets and an oversized event: refused'
    Check ($probe.bad_error_code -match 'code is' -and $probe.untagged -eq 'ok') 'msix.ui.error checks its code; an event without ui is allowed'
    Check ($probe.bad_utf8 -eq 'ok') 'an event with bytes that are not UTF-8 is sent with U+FFFD in their place'
    $notify=AwaitNotice alice {$_.name -eq 'phone.notify'}
    Check ($notify -and $notify.resource -eq 'board' -and $notify.data.title -eq 't') 'phone.notify arrives for UI "board"'
    $plain=AwaitNotice alice {$_.name -eq 'acme.board.plain'}
    Check ($plain -and $null -eq $plain.PSObject.Properties['resource']) 'an event without ui carries no "resource" (pages filter it by permission)'
    Check (@(Events alice | Where-Object {$_.name -eq 'wallet.changed' -and $_.data.cash -eq 999999}).Count -eq 0) 'the refused wallet.changed never arrived'
    $spy=Command $bob 'bob' 'spy-probe'
    Check ($spy.own_method -eq 'ok') 'a second resource serves its own names'
    Check ($spy.board_method -match 'outside this resource') 'it cannot register the board''s method'
    Check ($spy.shared_name_taken -match 'already served by acme.board') 'a name both may use goes to the first resource (taxi.book)'
    Check ($spy.emit_without_grant -match "requires permission 'ui.events'") 'without the operator''s ui.events grant it cannot send events'
    Check ($spy.own_value -eq 'mine' -and $spy.sees_board_counter -eq 'nil' -and $spy.sees_board_keys -eq 0) 'its store is its own: it sees none of the board''s keys'
    Check ((Ui $alice 'alice' 'acme.board.list' @{limit=1}).result.posts[0].text -eq 'hello board') 'the board''s post is untouched by the other resource'

    Write-Output 'phase 5: event budget per resource and player'
    $spam=Command $alice 'alice' "board-spam 100"
    Check ($spam.delivered + $spam.limited -eq 100 -and $spam.limited -ge 55 -and $spam.delivered -le 41) "100 events at once: $($spam.delivered) delivered, $($spam.limited) refused (rate_limited; burst 40)"
    Start-Sleep -Milliseconds 1100
    $again=Command $alice 'alice' "board-spam 5"
    Check ($again.delivered -ge 5) 'the budget refills (20 per second)'

    Write-Output 'phase 6: the store'
    $storeChecks=@()
    foreach($part in 1..6){$storeChecks+=@((Command $alice 'alice' "board-store $part").PSObject.Properties)}
    $bad=@($storeChecks | Where-Object {$_.Value -ne $true})
    Check ($bad.Count -eq 0 -and $storeChecks.Count -ge 30) "$($storeChecks.Count) store checks in Lua (types, UTF-8, if_absent, delete, incr, batches, limits, keys pages and prefixes, ttl) $(($bad | ForEach-Object {"$($_.Name)=$($_.Value)"}) -join '; ')"
    Start-Sleep -Milliseconds 2200
    $later=Command $alice 'alice' 'board-store-later'
    Check ($later.expired -and $later.kept -eq ([string][char]0x68+[char]0xE9+'llo') -and $later.counter -eq 40) 'a key with ttl_s = 1 has expired; the others are kept'
    # Fill towards store_max_keys = 300: batches of 50 with set_many, then single keys.
    $added=0;$fill=$null
    foreach($batch in 0..9){
        $fill=Command $alice 'alice' "board-fill $batch"
        $added+=$fill.added
        if($fill.error){break}
    }
    Check ($fill.error -match 'store_full' -and $fill.partial -eq 0) "set_many writes all or nothing: a batch of 50 that would pass the limit wrote $($fill.partial) keys"
    $top=$null
    foreach($round in 1..20){$top=Command $alice 'alice' "board-top-up $round";$added+=$top.added;if($top.error){break}}
    Check ($top.error -match 'store_full') "single keys up to the limit, then store_full ($added keys added in all)"
    $count=Command $alice 'alice' 'board-count'
    Check ($count -eq 300) "the resource holds exactly store_max_keys = 300 live keys ($count)"
    $full=Command $alice 'alice' 'board-full'
    Check ($full.replace_ok -and $full.deleted -and $full.after_delete -and $full.full_again) 'a full store still replaces existing keys, has room after a delete, and is full again after one new key'

    Write-Output 'phase 7: persistence across a restart'
    $alice.StandardInput.WriteLine('quit');$bob.StandardInput.WriteLine('quit')
    $null=$alice.WaitForExit(15000);$null=$bob.WaitForExit(15000)
    $s.Kill();$null=$s.WaitForExit(15000)
    $s2=Launch $Server @('--port','0','--data',(Quote $data),'--diagnostics-ms','500') 'server2'
    $null=AwaitEvent server2 gameplay_ready
    $port=(AwaitEvent server2 listen).port
    $carol=LaunchInteractive 'carol' 'synthetic:carol'
    $null=AwaitEvent carol login
    $after=Ui $carol 'carol' 'acme.board.list' @{limit=10}
    Check ($after.ok -and @($after.result.posts).Count -eq 5 -and @($after.result.posts)[0].text -eq 'hello board') 'after a restart the posts are still there and the methods are served again'
    $kept=Command $carol 'carol' 'board-store-later'
    Check ($kept.counter -eq 40) 'store values survive the restart'

    Write-Output 'phase 8: every notice and result is whole'
    foreach($n in 'alice','bob','carol'){
        foreach($row in @(Rows $n | Where-Object {$_.event -eq 'notice' -or $_.event -eq 'result'})){
            if((Bytes $row.text) -gt 4096){throw "FAILED: a $n $($row.event) is $(Bytes $row.text) bytes"}
        }
    }
    Check $true 'every notice and result is at most 4096 bytes'
    $carol.StandardInput.WriteLine('quit')
    Check ($carol.WaitForExit(15000)) 'carol left'
    Write-Output 'RESOURCE API PASSED'
}finally{
    foreach($p in $processes){if(!$p.HasExited){try{$p.Kill()}catch{}}}
}
