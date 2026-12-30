# The Online tab of the pause map's list (tools/freeroam/map-legend.json): its definition agrees with shared/map_legend.hpp
# and with the module (adapters/larp/map_tab.hpp), and the two editors add it to small fixtures with the structure of the
# game's two files (no game data) and refuse to add it twice. With SIXM_GAME_DIR and SIXM_OPENRAGE_CLI set (the 1.0.2.1
# install and openrage-cli.exe), both files are rebuilt from the game and must hash to the pins.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$repo = Split-Path $PSScriptRoot
$run = Join-Path ([IO.Path]::GetTempPath()) ('sixm-map-legend-' + [guid]::NewGuid().ToString('N'))
function Check($value, $why) { if (!$value) { throw "FAILED: $why ($run)" }; Write-Output "  [ ok ] $why" }
function Hex([string]$h) { '0x{0:X8}u' -f [Convert]::ToUInt32($h.Substring(2), 16) }
function Joaat([string]$t) {
    [uint64]$h = 0
    foreach ($b in [Text.Encoding]::ASCII.GetBytes($t)) { $h = ($h + $b) -band 0xFFFFFFFFL; $h = ($h + ($h -shl 10)) -band 0xFFFFFFFFL; $h = $h -bxor ($h -shr 6) }
    $h = ($h + ($h -shl 3)) -band 0xFFFFFFFFL; $h = $h -bxor ($h -shr 11); '0x{0:X8}' -f (($h + ($h -shl 15)) -band 0xFFFFFFFFL)
}
try {
    [void][IO.Directory]::CreateDirectory($run)
    $def = Get-Content -Raw "$repo/tools/freeroam/map-legend.json" | ConvertFrom-Json
    Check ($def.schema -ceq 'sixm.map-legend.v2' -and $def.stock_sha256 -ceq 'F48606F374C6BFB86FD51556707A8339AE562EFB25AA48DA8269EC37EF713815' -and
           $def.list.stock_sha256 -ceq 'D330D5E5A74EB349C05C9AA54AC8E7325FD9D7057726BB0668D6C49308A9C13A') 'the 1.0.2.1 stock files are pinned'
    Check ($def.length -eq 69616 -and $def.target_sha256 -ceq '1478978F654C322291EF11C17657ECB5BBB140B74DFC0CE862C9059A1428B559' -and
           $def.list.length -eq 46256 -and $def.list.target_sha256 -ceq 'CB62ADCF37B119FF2958BB0A8BBD80909EF23E62A7BEE7E6769976314A459C64') 'and SixM''s two results'
    Check ($def.loose_path -ceq 'platform/data/ui/loose/map/controllers/mapcontroller.zmt' -and
           $def.list.loose_path -ceq "row/$($def.list.row)-$($def.list.stock_length)-$($def.list.stock_sha256.ToLowerInvariant())-$($def.list.target_sha256.ToLowerInvariant()).zmt") 'the controller is served by its path, the list by the length and hash of the game''s own file'

    # One list of kinds: shared/map_legend.hpp (blips, F8) and the files must not drift apart.
    $hpp = [IO.File]::ReadAllText("$repo/shared/map_legend.hpp")
    $listed = @([regex]::Matches($hpp, '(?m)^\s*\{"([a-z_]+)", (0x[0-9A-F]{8}u), (0x[0-9A-F]{8}u|0), (true|false), "([a-z_]*)"\}') | ForEach-Object {
        [pscustomobject]@{ kind = $_.Groups[1].Value; style = $_.Groups[2].Value; label = $_.Groups[3].Value; entry = $_.Groups[5].Value } })
    Check ($listed.Count -ge 22) "map_legend.hpp has $($listed.Count) kinds"
    foreach ($k in $listed) {
        $mine = @($def.kinds | Where-Object kind -ceq $k.kind)
        if ($k.kind -cin 'objective', 'objective_minor', 'race_finish' -or $k.kind -clike 'area_*') { Check (!$mine.Count) "kind $($k.kind): no row"; continue }
        $entry = if ($k.entry) { $k.entry } else { $k.kind }
        Check ($mine.Count -eq 1 -and (Hex $mine[0].style) -ceq $k.style -and (Hex $mine[0].name_label) -ceq $k.label -and $mine[0].entry -ceq $entry) "kind $($k.kind): style, name and row as in map_legend.hpp"
        Check (@($def.entries | Where-Object { $_.id -ceq $entry -and $_.kinds -ccontains $k.kind }).Count -eq 1) "kind $($k.kind) is under row $entry"
    }
    Check (!@($def.kinds | Where-Object { $listed.kind -cnotcontains $_.kind }).Count) 'no kind that map_legend.hpp does not have'
    # The icons the module sets (iconOf in the same file): the map's rows filter by them too.
    $icons = @{}
    foreach ($m in [regex]::Matches($hpp, '(?m)^\s*\{(0x[0-9A-F]{8})u, (0x[0-9A-F]{8})u\},')) { $icons[$m.Groups[1].Value] = $m.Groups[2].Value }
    Check ($icons.Count -ge 18) "map_legend.hpp has $($icons.Count) icons"
    foreach ($k in $def.kinds) { Check ([string]$k.icon -ceq [string]$icons[[string]$k.style]) "kind $($k.kind): icon as in map_legend.hpp ($($k.icon))" }
    # blip_data gives these no background: drawn all black on a style that is not their own (robberies, seen 12-24).
    $bare = 'blip_car', 'blip_taxi', 'blip_van', 'blip_robbery_safe', 'blip_robbery_atm', 'blip_robbery_alarm', 'blip_robbery_burglary', 'blip_robbery_cash_till', 'blip_ambient_safe', 'blip_ambient_vault' |
        ForEach-Object { Joaat $_ }
    Check ($bare[2] -ceq '0xE3C9FC15' -and $bare[3] -ceq '0xC06E07FE') 'the hashes of icons without a background'
    Check (!@($def.kinds | Where-Object { $bare -ccontains $_.icon -and $_.kind -cnotin 'vehicle', 'taxi' }).Count) 'no icon without a background, but on the style whose own it is'
    $golf = @($def.kinds | Where-Object kind -ceq 'golf')[0]
    Check ($golf.fallback_style -ceq '0x0C19DA63' -and [IO.File]::ReadAllText("$repo/shared/presentation_record.hpp") -match 'blipFallbackStyle = 0x0C19DA63u') 'Mini Golf also matches the golf blip''s fallback style'

    # The module puts places under these rows and gives the game SixM's own texts.
    $tabHpp = [IO.File]::ReadAllText("$repo/adapters/larp/map_tab.hpp")
    Check ($tabHpp.Contains("joaat(`"$($def.tab.id)`")") -and $def.tab.text -ceq 'Online') 'the module knows the tab'
    foreach ($e in $def.entries) { Check ($tabHpp.Contains("{`"$($e.id)`", joaat(`"$($e.group)`")}")) "the module fills row $($e.id)" }
    Check ([regex]::Matches($tabHpp, '\{"[a-z_]+", joaat\("').Count -eq $def.entries.Count) 'and no other'
    $own = @($def.tab.text) + @($def.entries | Where-Object own_text | ForEach-Object text)
    $texts = [regex]::Match($tabHpp, 'texts\{([^}]*)\}').Groups[1].Value
    Check ((($own | ForEach-Object { "`"$_`"" }) -join ', ') -ceq $texts) "SixM's own texts are the module's: $texts"
    Check (!@($def.entries | Where-Object { !$_.own_text -and !$_.label }).Count) 'every other row is named by a text of the game'

    # Edit-MapList.ps1 on a fixture: a normal list and three others, one of which has not the usual tabs.
    $l = $def.list.fields
    $order = { param($ids) "<$($l.order)>" + (($ids | ForEach-Object { "<Item>hash_$_</Item>" }) -join '') + "</$($l.order)>" }
    $nodes = { param($ids) "<$($l.nodes)>" + (($ids | ForEach-Object { "<Item><DataKey>hash_$_</DataKey><$($l.subgroups)/><Groupings/></Item>" }) -join '') + "</$($l.nodes)>" }
    $usual = '1458B7E2', '4A49FFAF'
    $fixture = '<?xml version="1.0" encoding="UTF-8"?><hash_89B98E15>' + "<$($l.base)>" + (& $nodes $usual) + (& $order $usual) + "</$($l.base)>" +
        "<$($l.sets)><Key>hash_2F40BA1F</Key><Value>$(& $order $usual)</Value><Key>hash_11111111</Key><Value>$(& $order @('22222222'))</Value>" +
        "<Key>hash_E6050D85</Key><Value>$(& $order $usual)</Value></$($l.sets)>" +
        '<Tabs><Key>hash_1458B7E2</Key><Value><Flags>0x8</Flags></Value></Tabs><Groupings><Key>hash_33333333</Key><Value/></Groupings></hash_89B98E15>'
    [IO.File]::WriteAllText("$run/list.xml", $fixture)
    & "$repo/tools/freeroam/Edit-MapList.ps1" -In "$run/list.xml" -Out "$run/list2.xml"
    $d = [xml][IO.File]::ReadAllText("$run/list2.xml")
    $tabValue = $d.SelectSingleNode("/*/Tabs/Key[.='hash_DA35725F']/following-sibling::Value[1]")
    Check ($tabValue.Flags -ceq '0x0' -and $tabValue.($l.label) -ceq 'hash_380C8537' -and $tabValue.Icon.value -ceq $def.tab.icon) 'the tab: listed only with something in it (no flag), named by the hash of "Online"'
    $orders = @($d.SelectNodes("//$($l.order)") | ForEach-Object { (@($_.SelectNodes('Item') | ForEach-Object InnerText) -join ',') })
    $want = 'hash_1458B7E2,hash_DA35725F,hash_4A49FFAF'
    Check (($orders -join ' ') -ceq "$want $want hash_22222222 $want") 'second in the normal list and in both others with the usual tabs; the rest is left alone'
    $node = $d.SelectSingleNode("/*/$($l.base)/$($l.nodes)/Item[DataKey='hash_DA35725F']")
    Check ($node.PreviousSibling.DataKey -ceq 'hash_1458B7E2' -and @($node.SelectNodes('Groupings/Item')).Count -eq $def.entries.Count) 'its rows are under it'
    $values = @($d.SelectNodes('/*/Groupings/Value')) | Select-Object -Skip 1
    Check ($values.Count -eq $def.entries.Count -and !@($values | Where-Object { $_.Flags -cne '0x0' }).Count) 'the rows have no flag (0x1 and 0x2 would hide them in one of the game''s modes)'
    $again = $false
    try { & "$repo/tools/freeroam/Edit-MapList.ps1" -In "$run/list2.xml" -Out "$run/twice.xml" } catch { $again = "$_" -match 'already' }
    Check $again 'the tab is never added twice'

    # Edit-MapLegend.ps1 on a fixture: two filters and the three trees.
    $node = { param($name, $filter, $kids) "<Item><Name>$name</Name><hash_19AF2428>$filter</hash_19AF2428><hash_02D93D40/><hash_BFBEA94A>$kids</hash_BFBEA94A></Item>" }
    $fixture = '<?xml version="1.0" encoding="UTF-8"?><hash_6D9B0F5B><hash_6C15C522>' +
        '<Key>hash_02643C03</Key><Value><hash_F4E53011><Item>hash_B10E6543</Item></hash_F4E53011><hash_42D7CD9D value="false"/></Value>' +
        '<Key>hash_FB20DE86</Key><Value><hash_F4E53011><Item>hash_7D01D3FB</Item></hash_F4E53011><hash_42D7CD9D value="false"/></Value>' +
        '</hash_6C15C522><hash_3936FA16>' +
        '<Key>Story000</Key><Value><hash_0DC69749>' + (& $node 'hash_F9F36253' '' (& $node 'hash_AB209B55' 'hash_1C2B877D' '')) + '</hash_0DC69749></Value>' +
        '<Key>hash_7A6EB480</Key><Value><hash_0DC69749>' + (& $node 'hash_1458B7E2' '' '') + '</hash_0DC69749></Value>' +
        '<Key>hash_8309AB98</Key><Value><hash_0DC69749>' + (& $node 'hash_30B3451A' '' '') + '</hash_0DC69749></Value>' +
        '</hash_3936FA16></hash_6D9B0F5B>'
    [IO.File]::WriteAllText("$run/in.xml", $fixture)
    & "$repo/tools/freeroam/Edit-MapLegend.ps1" -In "$run/in.xml" -Out "$run/out.xml"
    $d = [xml][IO.File]::ReadAllText("$run/out.xml")
    $count = $def.entries.Count
    $keys = @($d.SelectNodes('/*/hash_6C15C522/Key') | ForEach-Object { [Convert]::ToUInt32($_.InnerText.Substring(5), 16) })
    Check ($keys.Count -eq 2 + $count -and (($keys | Sort-Object) -join ',') -ceq ($keys -join ',') -and @($d.SelectNodes('/*/hash_6C15C522/Value')).Count -eq $keys.Count) 'one filter per row, the filter keys stay in ascending order'
    $styles = { param($name) @($d.SelectNodes("/*/hash_6C15C522/Key[.='$name']/following-sibling::Value[1]/hash_F4E53011/Item") | ForEach-Object InnerText) -join ',' }
    Check ((& $styles 'hash_26DE43D8') -ceq 'hash_F6D28198') 'Races: BLIP_STYLE_ACTIVITY_RACING_STREET'
    Check ((& $styles 'hash_1FC6825C') -ceq 'hash_1418C1FF,hash_0C19DA63') 'Mini Golf: BLIP_STYLE_ACTIVITY_GOLF and its fallback'
    $roots = { param($mode) @($d.SelectNodes("/*/hash_3936FA16/Key[.='$mode']/following-sibling::Value[1]/hash_0DC69749/Item")) }
    $kidsOf = { param($n) @($n.SelectNodes('hash_BFBEA94A/Item')) }
    foreach ($tree in 'Story000', 'hash_7A6EB480', 'hash_8309AB98') {
        $all = @(& $roots $tree)
        $pages = $tree -cne 'hash_8309AB98'
        Check ($all.Count -eq 2 + $count -and $all[0].Name -ceq 'hash_DA35725F' -and @(& $kidsOf $all[0]).Count -eq $count + [int]$pages) "tree ${tree}: the Online tab with every row, found by the tab's id"
        Check ($all[1].Name -ceq 'hash_26DE43D8') "tree ${tree}: then one node per row, found by the row's id"
    }
    $races = @(& $kidsOf (@(& $roots 'Story000')[1]))
    $icon = 'hash_' + @($def.kinds | Where-Object kind -ceq 'race')[0].icon.Substring(2)
    Check ($races[1].hash_19AF2428 -ceq 'hash_26DE43D8' -and (@($races[1].SelectNodes('hash_02D93D40/Item') | ForEach-Object InnerText) -join ',') -ceq $icon) 'a row is limited to its icon (not to a text label: 0.2.41 to 0.2.46 put labels there and could match nothing)'
    $labels = @($def.kinds | ForEach-Object { 'hash_' + $_.name_label.Substring(2) })
    Check (!@($d.SelectNodes('//hash_02D93D40/Item') | Where-Object { $labels -ccontains $_.InnerText -and @($def.kinds | Where-Object icon | ForEach-Object { 'hash_' + $_.icon.Substring(2) }) -cnotcontains $_.InnerText }).Count) 'no name label is used as an icon'
    $again = $false
    try { & "$repo/tools/freeroam/Edit-MapLegend.ps1" -In "$run/out.xml" -Out "$run/twice.xml" } catch { $again = "$_" -match 'already' }
    Check $again 'the filters are never added twice'

    $game = $env:SIXM_GAME_DIR; $cli = $env:SIXM_OPENRAGE_CLI
    if ($game -and $cli -and (Test-Path -LiteralPath "$game/data.rpf") -and (Test-Path -LiteralPath $cli)) {
        $out = & "$env:SystemRoot/System32/WindowsPowerShell/v1.0/powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$repo/tools/freeroam/New-MapLegend.ps1" -GameDir $game -OpenRageCli $cli -OutputDirectory "$run/build"
        $built = @($out | Where-Object { "$_" -like '{*' } | ForEach-Object { "$_" | ConvertFrom-Json })[-1]
        Check ($built.controller.sha256 -ceq $def.target_sha256 -and $built.list.sha256 -ceq $def.list.target_sha256) 'both files rebuilt from the game are the pinned ones'
    } else {
        Write-Output '  [skip] full rebuild: set SIXM_GAME_DIR and SIXM_OPENRAGE_CLI to rebuild from the game'
    }
    Write-Output 'MAP LEGEND PASSED'
} finally {
    Remove-Item -Recurse -Force $run -ErrorAction SilentlyContinue
}
