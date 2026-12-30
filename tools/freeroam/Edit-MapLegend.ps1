# Adds SixM's Online tab to the game's map controller data (an XML export of mapcontroller.zmt made with openrage-cli
# meta to-xml): tools/freeroam/map-legend.json says what. This file only says which blips a tab or a row shows; the tab
# itself is in the map list (Edit-MapList.ps1). New-MapLegend.ps1 runs both on the stock exports and encodes them;
# tests/map-legend.ps1 runs them on small fixtures with the same structure (no game data).
#
# What the export holds:
#   <filters>  key -> {styles: blip styles and modifiers, flag}: one filter per key, keys in ascending hash order.
#   <trees>    key -> {roots: nodes}; a node is {Name: the id of a tab or a row, Filter: filter key, icons: the blip
#              icons (blip_data linkages) the group is limited to, children: nodes}. The game looks a node up by the id
#              of the tab or row the player chose and shows a blip when the filter's styles and the icons match, or,
#              with children, when a child matches (0x22AD500). No node: every blip stays on the map.
# The edit adds one filter per entry and, at the top of each context, the Online tab's node and one node per entry.
# It refuses an export that already holds any of them, so it never runs twice on the same data.
param(
    [Parameter(Mandatory)][string]$In,
    [Parameter(Mandatory)][string]$Out,
    [string]$Definition
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if (!$Definition) { $Definition = Join-Path $PSScriptRoot 'map-legend.json' }

# RAGE's one-at-a-time hash, lowercased (shared/map_legend.hpp joaat).
function Get-Joaat([string]$Text) {
    [uint64]$m = 4294967295  # 0xFFFFFFFF is Int32 -1 in PowerShell 5.1
    [uint64]$h = 0
    foreach ($c in [Text.Encoding]::ASCII.GetBytes($Text.ToLowerInvariant())) {
        $h = ($h + $c) -band $m
        $h = ($h + ($h -shl 10)) -band $m
        $h = $h -bxor ($h -shr 6)
    }
    $h = ($h + ($h -shl 3)) -band $m
    $h = $h -bxor ($h -shr 11)
    $h = ($h + ($h -shl 15)) -band $m
    return [uint32]$h
}
# A name as the export writes it ("hash_1A2B3C4D" or a resolved name such as Story000) or as map-legend.json gives it
# ("0x1A2B3C4D" or a label to hash) -> its hash.
function Get-Hash([string]$Name) {
    if ($Name -cmatch '^hash_([0-9A-F]{8})$' -or $Name -cmatch '^0x([0-9A-Fa-f]{1,8})$') { return [uint32]([Convert]::ToUInt32($Matches[1], 16)) }
    if (!$Name) { throw 'empty name' }
    return Get-Joaat $Name
}
function Format-Hash([uint32]$Hash) { 'hash_{0:X8}' -f $Hash }

$def = Get-Content -Raw -LiteralPath $Definition | ConvertFrom-Json
if ($def.schema -cne 'sixm.map-legend.v2') { throw "${Definition}: unknown schema" }
$f = $def.fields
$doc = New-Object Xml.XmlDocument
$doc.PreserveWhitespace = $false
$doc.Load((Resolve-Path -LiteralPath $In).Path)
$root = $doc.DocumentElement
function One($Parent, [string]$XPath) {
    $m = $Parent.SelectNodes($XPath)
    if ($m.Count -ne 1) { throw "want one $XPath, got $($m.Count)" }
    return , $m[0]
}
function New-Element([string]$Tag, [string]$Text) {
    $e = $doc.CreateElement($Tag)
    if ($Text) { $e.InnerText = $Text }
    return , $e
}
function New-List([string]$Tag, $Hashes) {
    $e = New-Element $Tag
    foreach ($h in $Hashes) { [void]$e.AppendChild((New-Element 'Item' (Format-Hash $h))) }
    return , $e
}
# A tree node: {Name, Filter, icons, children}, in the field order of the export.
function New-Node([uint32]$Name, $Filter, $Icons, $Children) {
    $n = New-Element 'Item'
    [void]$n.AppendChild((New-Element 'Name' (Format-Hash $Name)))
    [void]$n.AppendChild((New-Element $f.filter $(if ($null -ne $Filter) { Format-Hash $Filter } else { '' })))
    [void]$n.AppendChild((New-List $f.icons @($Icons)))
    $c = New-Element $f.children
    foreach ($child in @($Children)) { if ($child) { [void]$c.AppendChild($child) } }
    [void]$n.AppendChild($c)
    return , $n
}

# The entries: their id (also the filter's key), the styles of their kinds (and a kind's fallback style), the icons.
$kinds = @{}
foreach ($k in $def.kinds) { $kinds[$k.kind] = $k }
$entries = foreach ($e in $def.entries) {
    $styles = New-Object 'Collections.Generic.List[uint32]'
    $icons = New-Object 'Collections.Generic.List[uint32]'
    foreach ($kn in $e.kinds) {
        $k = $kinds[$kn]
        if (!$k) { throw "entry $($e.id): unknown kind $kn" }
        foreach ($s in @($k.style) + @($(if ($k.PSObject.Properties['fallback_style']) { $k.fallback_style }))) {
            if ($s -and !$styles.Contains((Get-Hash $s))) { $styles.Add((Get-Hash $s)) }
        }
        if ($k.icon -and !$icons.Contains((Get-Hash $k.icon))) { $icons.Add((Get-Hash $k.icon)) }
    }
    # A group limited to icons must name the icon of every kind it holds: a kind without one lists by style alone.
    if ($icons.Count -and @($e.kinds | Where-Object { !$kinds[$_].icon }).Count) { throw "entry $($e.id) mixes kinds with and without an icon" }
    [pscustomobject]@{ id = $e.id; filter = Get-Hash $e.group; styles = $styles.ToArray(); icons = $icons.ToArray() }
}
$section = Get-Hash $def.tab.id
$ours = @($entries | ForEach-Object { $_.filter }) + $section
if (@($ours | Select-Object -Unique).Count -ne $ours.Count) { throw 'two entries share an id' }

# 1. The filters: one per entry, inserted in ascending key order.
$filters = One $root "./$($f.filters)"
$pairs = @($filters.ChildNodes | Where-Object { $_.NodeType -eq 'Element' })
if ($pairs.Count % 2) { throw 'the filter map is not key/value pairs' }
$existing = for ($i = 0; $i -lt $pairs.Count; $i += 2) {
    if ($pairs[$i].LocalName -cne 'Key' -or $pairs[$i + 1].LocalName -cne 'Value') { throw 'the filter map is not key/value pairs' }
    [pscustomobject]@{ hash = Get-Hash $pairs[$i].InnerText; key = $pairs[$i] }
}
foreach ($e in $entries) {
    if (@($existing | Where-Object { $_.hash -eq $e.filter }).Count) { throw "the export already has filter $(Format-Hash $e.filter) ($($e.id)): SixM's tab is there already, or a key collides" }
    $key = New-Element 'Key' (Format-Hash $e.filter)
    $value = New-Element 'Value'
    [void]$value.AppendChild((New-List $f.styles $e.styles))
    $flag = New-Element $f.filter_flag
    $flag.SetAttribute('value', 'false')
    [void]$value.AppendChild($flag)
    $next = @($existing | Where-Object { $_.hash -gt $e.filter } | Select-Object -First 1)
    if ($next.Count) { [void]$filters.InsertBefore($key, $next[0].key) } else { [void]$filters.AppendChild($key) }
    [void]$filters.InsertAfter($value, $key)
    $existing = @($existing) + [pscustomobject]@{ hash = $e.filter; key = $key } | Sort-Object hash
}

# 2. The trees: the Online tab and the entries at the top of each context.
$trees = One $root "./$($f.trees)"
$treePairs = @($trees.ChildNodes | Where-Object { $_.NodeType -eq 'Element' })
$personal = $def.personal_group
foreach ($ctx in $def.contexts) {
    $want = Get-Hash $ctx.key
    $value = $null
    for ($i = 0; $i -lt $treePairs.Count; $i += 2) {
        if ($treePairs[$i].LocalName -ceq 'Key' -and (Get-Hash $treePairs[$i].InnerText) -eq $want) { $value = $treePairs[$i + 1] }
    }
    if (!$value) { throw "the export has no legend tree $($ctx.key)" }
    $roots = One $value "./$($f.roots)"
    foreach ($n in @($roots.SelectNodes('./Item/Name'))) {
        if ($ours -contains (Get-Hash $n.InnerText)) { throw "legend tree $($ctx.key) already has a top-level $($n.InnerText): SixM's tab is there already, or an id collides" }
    }
    $group = { param($e) New-Node $e.filter $e.filter $e.icons @() }
    $groups = @($entries | ForEach-Object { & $group $_ })
    $nodes = New-Object Collections.ArrayList
    switch ($ctx.layout) {
        'pages' {
            $mine = { New-Node (Get-Hash $personal.name) (Get-Hash $personal.filter) @() @() }
            [void]$nodes.Add((New-Node $section $null @() (@(& $mine) + $groups)))
            foreach ($e in $entries) { [void]$nodes.Add((New-Node $e.filter $null @() @((& $mine), (& $group $e)))) }
        }
        'index' {
            [void]$nodes.Add((New-Node $section $null @() $groups))
            foreach ($e in $entries) { [void]$nodes.Add((New-Node $e.filter $e.filter $e.icons @())) }
        }
        default { throw "context $($ctx.key): unknown layout $($ctx.layout)" }
    }
    $first = $roots.SelectSingleNode('./Item')
    foreach ($n in $nodes) { if ($first) { [void]$roots.InsertBefore($n, $first) } else { [void]$roots.AppendChild($n) } }
}

$settings = New-Object Xml.XmlWriterSettings
$settings.Indent = $true
$settings.IndentChars = '  '
$settings.Encoding = New-Object Text.UTF8Encoding($false)
$writer = [Xml.XmlWriter]::Create([IO.Path]::GetFullPath($Out), $settings)
try { $doc.Save($writer) } finally { $writer.Close() }
