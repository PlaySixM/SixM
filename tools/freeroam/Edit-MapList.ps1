# Adds SixM's Online tab to the pause map's list (an XML export of story000.rpf's map list data, entry D280E9825FB12112,
# made with openrage-cli meta to-xml): tools/freeroam/map-legend.json says what. New-MapLegend.ps1 runs it on the stock
# export and encodes the result; tests/map-legend.ps1 runs it on a small fixture with the same structure (no game data).
#
# What the export holds:
#   <base>       the list as the game normally shows it: <nodes> (a tab and the rows under it), <order> (the tabs, top
#                to bottom) and the tab that opens first.
#   <sets>       name -> another list a script can switch to (public transport); each has its own <order>.
#   <Tabs>       tab id -> {Flags, label: text label, Icon, ...}
#   <Groupings>  row id -> {Flags, label, BlipSprite, style, ...}
# The tab has no flag, as the game's own category tabs: it is listed while a row under it shows (0x2B1B310), and a row
# shows when the module has put a place under it (map_tab.hpp), so an empty kind takes no room and an Online tab nobody
# fills (no module, switched off) is not there. Rows have no flag: 0x1 and 0x2 would hide them
# in one of the game's two modes (0x2B19B80).
# It refuses an export that already holds the tab or a row, so it never runs twice on the same data.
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
$f = $def.list.fields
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
# The label of a tab or a row: the game's own text, or SixM's (the hash of the words, which the module supplies).
function Get-Label($Entry) {
    if ($Entry.PSObject.Properties['label'] -and $Entry.label) { return Get-Hash $Entry.label }
    return Get-Joaat $Entry.text
}
# Adds a key and its value to a map; the encoder puts the pairs where the game's hash look-up expects them.
function Add-Pair($Map, [uint32]$Key, $Value) {
    foreach ($k in $Map.SelectNodes('./Key')) {
        if ((Get-Hash $k.InnerText) -eq $Key) { throw "the export already has $(Format-Hash $Key): SixM's tab is there already, or an id collides" }
    }
    [void]$Map.AppendChild((New-Element 'Key' (Format-Hash $Key)))
    [void]$Map.AppendChild($Value)
}

$tab = Get-Hash $def.tab.id
$after = Get-Hash $def.tab.after

# 1. The tab.
$value = New-Element 'Value'
[void]$value.AppendChild((New-Element 'Flags' $def.tab.flags))
[void]$value.AppendChild((New-Element $f.label (Format-Hash (Get-Label $def.tab))))
$icon = New-Element 'Icon'
$icon.SetAttribute('value', $def.tab.icon)
[void]$value.AppendChild($icon)
[void]$value.AppendChild((New-Element 'SortBy' $f.sort))
[void]$value.AppendChild((New-Element $f.attributes))
Add-Pair (One $root './Tabs') $tab $value

# 2. The rows, with the icon and style of the first kind each lists.
$groupings = One $root './Groupings'
$rows = New-Element 'Groupings'
foreach ($e in $def.entries) {
    $kind = @($def.kinds | Where-Object { $_.kind -ceq $e.kinds[0] })
    if ($kind.Count -ne 1) { throw "entry $($e.id): unknown kind $($e.kinds[0])" }
    $value = New-Element 'Value'
    [void]$value.AppendChild((New-Element 'Flags' '0x0'))
    [void]$value.AppendChild((New-Element $f.label (Format-Hash (Get-Label $e))))
    [void]$value.AppendChild((New-Element 'BlipSprite' $(if ($kind[0].icon) { Format-Hash (Get-Hash $kind[0].icon) } else { '' })))
    [void]$value.AppendChild((New-Element $f.style (Format-Hash (Get-Hash $kind[0].style))))
    [void]$value.AppendChild((New-Element 'BlipModifier'))
    [void]$value.AppendChild((New-Element $f.condition))
    [void]$value.AppendChild((New-Element 'SortBy' $f.sort))
    [void]$value.AppendChild((New-Element $f.attributes))
    $id = Get-Hash $e.group
    Add-Pair $groupings $id $value
    $row = New-Element 'Item'
    [void]$row.AppendChild((New-Element 'DataKey' (Format-Hash $id)))
    [void]$row.AppendChild((New-Element 'Groupings'))
    [void]$row.AppendChild((New-Element $f.subgroups))
    [void]$rows.AppendChild($row)
}

# 3. The tab with its rows in the normal list, and its place in every list that has the usual tabs.
$base = One $root "./$($f.base)"
$node = New-Element 'Item'
[void]$node.AppendChild((New-Element 'DataKey' (Format-Hash $tab)))
[void]$node.AppendChild((New-Element $f.subgroups))
[void]$node.AppendChild($rows)
$nodes = One $base "./$($f.nodes)"
$first = @($nodes.SelectNodes('./Item') | Where-Object { (Get-Hash $_.SelectSingleNode('./DataKey').InnerText) -eq $after })
if ($first.Count -ne 1) { throw "the list has no tab $($def.tab.after)" }
[void]$nodes.InsertAfter($node, $first[0])
$orders = New-Object Collections.ArrayList
[void]$orders.Add((One $base "./$($f.order)"))
$sets = @((One $root "./$($f.sets)").ChildNodes | Where-Object { $_.NodeType -eq 'Element' })
foreach ($name in $def.list.in_sets) {
    $found = $false
    for ($i = 0; $i -lt $sets.Count; $i += 2) {
        if ((Get-Hash $sets[$i].InnerText) -eq (Get-Hash $name)) { [void]$orders.Add((One $sets[$i + 1] "./$($f.order)")); $found = $true }
    }
    if (!$found) { throw "the export has no list $name" }
}
foreach ($order in $orders) {
    $at = @($order.SelectNodes('./Item') | Where-Object { (Get-Hash $_.InnerText) -eq $after })
    if ($at.Count -ne 1) { throw "a list does not show the tab $($def.tab.after)" }
    [void]$order.InsertAfter((New-Element 'Item' (Format-Hash $tab)), $at[0])
}

$settings = New-Object Xml.XmlWriterSettings
$settings.Indent = $true
$settings.IndentChars = '  '
$settings.Encoding = New-Object Text.UTF8Encoding($false)
$writer = [Xml.XmlWriter]::Create([IO.Path]::GetFullPath($Out), $settings)
try { $doc.Save($writer) } finally { $writer.Close() }
