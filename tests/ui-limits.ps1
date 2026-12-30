param([string]$Server,[string]$Client)
# UI replies and events always fit one protocol record (4096 bytes) whole: large inventories,
# character lists and payee lists come in pages with cursors, inventory.changed carries the first page,
# and nothing is ever cut. Prints UI LIMITS PASSED or throws.
$ErrorActionPreference='Stop'
$run=Join-Path (Get-Location) ('evidence-ui-limits-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$data=Join-Path $run 'data'
Copy-Item -Recurse (Join-Path (Split-Path $Server) 'data') $data
if(Test-Path "$data/state"){Remove-Item -Recurse -Force "$data/state"}
# The test-only resource, its grants and commands, more characters and a looser command rate.
Copy-Item -Recurse (Join-Path $PSScriptRoot 'fixtures/ui-limits/test.bulk') "$data/resources/test.bulk"
$toml=[IO.File]::ReadAllText("$data/gameplay.toml")
$toml=$toml.Replace('max_characters = 2','max_characters = 12').Replace('commands_per_second = 5','commands_per_second = 500').Replace('command_burst = 10','command_burst = 1000')
$toml=$toml.Replace('allowed = [','allowed = ["bulk-items", "bulk-big", ')
$toml=$toml.Replace('[grants]',"[grants]`n`"test.bulk`" = [`"gameplay.define`", `"inventory.read`", `"inventory.admin`", `"commands.register`"]")
[IO.File]::WriteAllText("$data/gameplay.toml",$toml)
if($toml -notmatch '"bulk-items"' -or $toml -notmatch 'max_characters = 12' -or $toml -notmatch '"test.bulk" = '){throw "test setup: gameplay.toml was not patched (its layout changed)"}
$utf8=[Text.Encoding]::UTF8
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Quote($s){'"'+$s+'"'}
function Launch($exe,$arguments,$name){
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput "$run/$name.jsonl" -RedirectStandardError "$run/$name.err"
    $null=$p.Handle;$processes.Add($p);return $p
}
# A client that reads its commands from standard input (--interactive), so a test can send a call
# that depends on an earlier reply. Its log goes to <name>.jsonl like the others'.
function LaunchInteractive($name,$login){
    $si=New-Object Diagnostics.ProcessStartInfo
    $si.FileName=$env:ComSpec
    $si.Arguments="/d /c `"`"$Client`" --port $port --login $login --interactive 1 > `"$run/$name.jsonl`" 2> `"$run/$name.err`"`""
    $si.UseShellExecute=$false;$si.RedirectStandardInput=$true;$si.CreateNoWindow=$true
    $p=[Diagnostics.Process]::Start($si);$p.StandardInput.AutoFlush=$true
    $processes.Add($p);return $p
}
# Complete log lines as JSON objects; text after the last newline is still being written. A complete
# line that starts with '{' must be valid JSON, or the test fails.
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
function Notices($name){@(Rows $name | Where-Object {$_.event -eq 'notice'} | ForEach-Object {$_.text})}
function Bytes($s){$utf8.GetByteCount($s)}
# Sends one command line and returns its result row.
$sentRequests=@{}
function Send($p,$name,$line){
    $before=[int]$sentRequests[$name]
    $sentRequests[$name]=$before+1
    $p.StandardInput.WriteLine($line)
    $answer=AwaitEvent $name result ($before+1)
    if($answer.request -ne $before+1){throw "Unexpected command reply for $name"}
    return $answer
}
$script:callId=0
# A UI bridge call; returns the parsed BRIDGE reply, after checking it fits one record and is valid JSON.
function Ui($p,$name,$method,$params){
    $script:callId++
    $call=@{id=$script:callId;method=$method}
    if($null -ne $params){$call.params=$params}
    $r=Send $p $name ('ui '+($call | ConvertTo-Json -Compress -Depth 5))
    if((Bytes $r.text) -gt 4096){throw "FAILED: $method reply is $(Bytes $r.text) bytes (evidence $run)"}
    try{$reply=$r.text | ConvertFrom-Json -ErrorAction Stop}catch{throw "FAILED: $method reply is not valid JSON: $($r.text) (evidence $run)"}
    if($reply.id -ne $script:callId){throw "FAILED: $method reply for call $($reply.id), not $($script:callId)"}
    return $reply
}
# Every page of a list, following next_cursor; checks totals, revisions and the record size.
function Walk($p,$name,$method,$key,$extra){
    $all=@();$cursor=$null;$pages=0;$revision=$null
    do{
        $params=@{};if($extra){foreach($k in $extra.Keys){$params[$k]=$extra[$k]}}
        if($cursor){$params.cursor=$cursor}
        $reply=Ui $p $name $method $params
        if(!$reply.ok){throw "FAILED: $method page $pages refused: $($reply.code) $($reply.message) (evidence $run)"}
        $page=@($reply.result.$key)
        if($page.Count -eq 0){throw "FAILED: $method page $pages is empty (evidence $run)"}
        if($revision -and $reply.result.revision -ne $revision){throw "FAILED: $method revision changed while paging"}
        $revision=$reply.result.revision
        $all+=$page;$cursor=$reply.result.next_cursor;$pages++
    }while($cursor)
    return [pscustomobject]@{entries=$all;pages=$pages;total=$reply.result.total;last=$reply.result}
}
try{
    Write-Output 'phase 1: server with the test resource'
    $s=Launch $Server @('--port','0','--data',(Quote $data),'--diagnostics-ms','500') 'server'
    $ready=AwaitEvent server gameplay_ready
    Check ($ready.resources -eq 6) 'six Lua resources started (five shipped, one test-only)'
    $port=(AwaitEvent server listen).port
    # Bob asks for his own characters, so alice can later try to read one of them.
    [IO.File]::WriteAllText("$run/bob-commands.txt",'ui {"id":1,"method":"characters.list"}')
    $bob=Launch $Client @('--port',$port,'--login','synthetic:bob','--commands-file',(Quote "$run/bob-commands.txt"),'--duration-ms','120000') 'bob'
    $bobList=(AwaitEvent bob result).text | ConvertFrom-Json
    $bobCharacter=@($bobList.result.characters)[0].character_id
    Check ($bobList.ok -and $bobCharacter) 'bob has a character'
    $null=AwaitEvent bob login
    $alice=LaunchInteractive 'alice' 'synthetic:alice'
    $login=AwaitEvent alice login
    Check ($login.ok -and $login.text -match 'playing Alice') 'alice logged in and plays Alice'

    Write-Output 'phase 2: a full inventory of long-named items'
    # The sandbox budget also covers SQLite writes. Seed 28 entries in small commands.
    # Measure coalescing on the final two changes in a single command.
    foreach($first in 1,3,5,7,9,11,13,15,17,19,21,23,25,27){
        $r=Send $alice 'alice' "bulk-items 2 $first"
        Check ($r.ok -and $r.text -eq '2') "two long-label items seeded at slot $first"
    }
    $null=Send $alice 'alice' 'balance'
    $r=Send $alice 'alice' 'bulk-items 2 29'
    Check ($r.ok -and $r.text -eq '2') 'added final two entries to reach 30 items with 63-byte labels'
    $r=Send $alice 'alice' 'balance'
    # Select by the state produced by this command. Earlier replies can precede
    # their asynchronous inventory notice on a loaded Debug server.
    $deadline=[datetime]::UtcNow.AddSeconds(12)
    do{
        $events=@(Notices alice | Where-Object {$_ -match '"name":"inventory.changed"' -and ($_ | ConvertFrom-Json).data.total -gt 28})
        if($events.Count -and ($events[-1] | ConvertFrom-Json).data.total -eq 30){break}
        Start-Sleep -Milliseconds 80
    }while([datetime]::UtcNow -lt $deadline)
    Check ($events.Count -eq 1) "final two changes in one command sent $($events.Count) inventory.changed (built once per tick, not once per change)"
    $last=$events[-1] | ConvertFrom-Json
    Check ((Bytes $events[-1]) -le 4096) "inventory.changed fits one record ($(Bytes $events[-1]) bytes)"
    Check ($last.data.total -eq 30 -and @($last.data.items).Count -lt 30 -and $last.data.next_cursor) "inventory.changed carries the first page ($(@($last.data.items).Count) of 30) and a cursor"
    Check ($last.data.weight -ne $null -and $last.data.capacity -ne $null) 'inventory.changed keeps weight and capacity (B''s schema)'
    $inv=Walk $alice 'alice' 'inventory.list' 'items' $null
    Check ($inv.total -eq 30 -and $inv.entries.Count -eq 30 -and $inv.pages -ge 2) "inventory.list pages: $($inv.pages) pages, 30 items"
    Check (@($inv.entries | ForEach-Object id | Sort-Object -Unique).Count -eq 30) 'every item once'
    $label=([string][char]0x20AC)*20+' '  # the test resource's labels: 20 euro signs, a space, two digits
    Check (@($inv.entries | Where-Object {$_.name.Length -eq 23 -and $_.name.StartsWith($label)}).Count -eq 30) 'labels arrive whole (UTF-8, not cut)'
    Check (@($inv.entries | Where-Object {$_.category.Length -eq 32}).Count -eq 30) 'categories bounded to 32 bytes'
    Check ($null -eq $inv.last.next_cursor) 'the last page has next_cursor null'
    $small=Ui $alice 'alice' 'inventory.list' @{limit=3}
    Check ($small.ok -and @($small.result.items).Count -eq 3 -and $small.result.next_cursor) 'limit 3: three items and a cursor'
    $first=Ui $alice 'alice' 'inventory.list' $null
    Check ($first.ok -and $first.result.revision -eq $last.data.revision -and @($first.result.items).Count -eq @($last.data.items).Count) 'inventory.list without parameters (B''s page today) gives the same first page as the event'

    Write-Output 'phase 3: refusals instead of cut or wrong pages'
    foreach($bad in @(@{limit=0},@{limit=51},@{limit='5'},@{cursor='nope'},@{cursor=5})){
        $reply=Ui $alice 'alice' 'inventory.list' $bad
        Check (!$reply.ok -and $reply.code -eq 'invalid_params') "invalid_params for $($bad | ConvertTo-Json -Compress)"
    }
    $old=$small.result.next_cursor
    $drop=Ui $alice 'alice' 'inventory.drop' @{item='bulk_01';quantity=1}
    Check ($drop.ok -and $drop.result.total -eq 29 -and $drop.result.next_cursor) 'inventory.drop replies with the first page of 29'
    $stale=Ui $alice 'alice' 'inventory.list' @{cursor=$old}
    Check (!$stale.ok -and $stale.code -eq 'cursor_expired') 'a cursor from before the drop: cursor_expired'
    $big=Send $alice 'alice' 'bulk-big'
    Check (!$big.ok -and $big.text -match '^too-large: ' -and (Bytes $big.text) -lt 200) 'a resource result over 4096 bytes is refused, not cut'

    Write-Output 'phase 4: characters and payees'
    foreach($n in 'Bea','Cat','Dot','Eve','Fay','Gus','Hal','Ivy','Jon','Kim','Lou'){
        $r=Send $alice 'alice' "character-create $n Example"
        if(!$r.ok){throw "FAILED: character-create $n Example: $($r.text) (evidence $run)"}
    }
    $whole=Walk $alice 'alice' 'characters.list' 'characters' $null
    Check ($whole.total -eq 12 -and $whole.entries.Count -eq 12) "characters.list: 12 characters in $($whole.pages) page(s) of at most 50"
    $chars=Walk $alice 'alice' 'characters.list' 'characters' @{account_id='ignored';limit=5}
    Check ($chars.pages -eq 3 -and $chars.entries.Count -eq 12 -and @($chars.entries | ForEach-Object character_id | Sort-Object -Unique).Count -eq 12) 'characters.list with limit 5: three pages, every character once'
    Check (@($chars.entries | Where-Object {$_.PSObject.Properties.Name -contains 'metadata'}).Count -eq 0) 'character metadata (resources'' data) is not sent to pages'
    Check (@($chars.entries | Where-Object {$_.appearance -and $_.name}).Count -eq 12) 'every character has its name and appearance'
    $one=Ui $alice 'alice' 'characters.list' @{account_id='ignored';limit=1}
    Check ($one.ok -and @($one.result.characters).Count -eq 1 -and $one.result.max_characters -eq 12) 'characters.list limit 1, with max_characters'
    $summary=Ui $alice 'alice' 'bank.summary' $null
    Check ($summary.ok -and $summary.result.payees_total -eq 1 -and $null -eq $summary.result.payees_next_cursor -and @($summary.result.payees)[0].name -eq 'Bob') 'bank.summary: payees page with payees_total and payees_next_cursor'
    Check (@($summary.result.transactions).Count -le 10) 'bank.summary: at most 10 transactions'
    $payees=Ui $alice 'alice' 'bank.payees' @{limit=1}
    Check ($payees.ok -and $payees.result.total -eq 1 -and @($payees.result.payees)[0].name -eq 'Bob' -and $null -eq $payees.result.next_cursor) 'bank.payees pages'

    Write-Output 'phase 5: each player sees only their own data'
    $other=Ui $alice 'alice' 'characters.get' @{character_id=$bobCharacter}
    Check (!$other.ok -and $other.code -eq 'not_found') 'characters.get of bob''s character from alice: not_found'
    Check (@($whole.entries | Where-Object character_id -eq $bobCharacter).Count -eq 0) 'alice''s character list holds none of bob''s'
    Check (@(Notices bob | Where-Object {$_ -match '"name":"inventory.changed"' -and ($_ | ConvertFrom-Json).data.total -ge 29}).Count -eq 0) 'bob never receives alice''s inventory'

    Write-Output 'phase 6: every notice and result is whole'
    foreach($n in 'alice','bob'){
        foreach($t in Notices $n){
            if((Bytes $t) -gt 4096){throw "FAILED: a $n notice is $(Bytes $t) bytes"}
            if($t.StartsWith('{')){try{$null=$t | ConvertFrom-Json -ErrorAction Stop}catch{throw "FAILED: a $n notice is cut JSON: $t (evidence $run)"}}
        }
    }
    Check $true 'every notice is at most 4096 bytes and every JSON notice parses'
    $alice.StandardInput.WriteLine('quit')
    Check ($alice.WaitForExit(15000)) 'alice left'
    Write-Output 'UI LIMITS PASSED'
}finally{
    foreach($p in $processes){if(!$p.HasExited){try{$p.Kill()}catch{}}}
}
