# Builds the two game files of the pause map's Online tab (tools/freeroam/map-legend.json) and checks them against the
# pins there: mapcontroller.zmt (which blips a tab or row shows) and maplist.zmt (the tabs and rows). The steps, for each:
#   1. The stock file, read out of the game with openrage-cli (-GameDir; the controller is enciphered in data.rpf, so the
#      executable's keys are needed), or -StockZmt and -StockList.
#   2. openrage-cli meta to-xml --anyway (the export flags opaque sections it cannot name; step 4 keeps them from the
#      stock file).
#   3. Edit-MapLegend.ps1 (the tab's and rows' blip filters), Edit-MapList.ps1 (the tab and its rows).
#   4. openrage-cli meta from-xml --like <stock>: the stock file's type table and layout, SixM's values. Read back and
#      compared with step 3 (style lists compared as sets: the encoder lays them out by hash; a name and its hash are equal; tables compared without their order).
#   5. The pins: length and SHA-256 of the result. A changed definition changes the hash: pin it in the same commit.
# Output: <OutputDirectory>\mapcontroller.zmt and maplist.zmt (served by the loader at map-legend.json's loose_paths).
# Example (the 1.0.2.1 install):
#   powershell -NoProfile -File tools/freeroam/New-MapLegend.ps1 -GameDir "<game>"
#     -OpenRageCli <openrage>\target\release\openrage-cli.exe -OutputDirectory <new folder>
[CmdletBinding()]
param(
    [string]$GameDir,
    [string]$StockZmt,
    [string]$StockList,
    [Parameter(Mandatory)][string]$OpenRageCli,
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$pin = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'map-legend.json') | ConvertFrom-Json
if ($pin.schema -cne 'sixm.map-legend.v2') { throw 'map-legend.json: unknown schema' }
if ([bool]$GameDir -eq [bool]($StockZmt -and $StockList)) { throw 'Give -GameDir, or -StockZmt and -StockList.' }
$cli = (Resolve-Path -LiteralPath $OpenRageCli).Path
$out = [IO.Path]::GetFullPath($OutputDirectory)
if ((Test-Path -LiteralPath $out) -and @(Get-ChildItem -LiteralPath $out -Force).Count) { throw "$out is not empty: choose a new folder" }
[void][IO.Directory]::CreateDirectory($out)
$work = Join-Path $out 'work'
[void][IO.Directory]::CreateDirectory($work)

# 1. The stock files.
if ($GameDir) {
    $exe = (Resolve-Path -LiteralPath (Join-Path $GameDir 'game_scarlett_master.exe')).Path
    # By the entries' path hashes: no names index needed.
    & $cli rpf9 extract (Join-Path $GameDir 'data.rpf') $work --entry $pin.archive_entry_hash --decrypt --exe $exe
    if ($LASTEXITCODE) { throw 'openrage-cli could not read the map controller out of data.rpf' }
    $StockZmt = Join-Path $work ('hash_{0}.zmt' -f $pin.archive_entry_hash.Substring(2).ToLowerInvariant())
    & $cli rpf9 extract (Join-Path $GameDir $pin.list.archive) $work ('hash_{0}' -f $pin.list.nested_hash.Substring(2).ToLowerInvariant()) --entry $pin.list.entry_hash --decrypt --exe $exe
    if ($LASTEXITCODE) { throw "openrage-cli could not read the map list out of $($pin.list.archive)" }
    $StockList = Join-Path $work ('hash_{0}.zmt' -f $pin.list.entry_hash.Substring(2).ToLowerInvariant())
}

function Get-Joaat([string]$Text) {
    [uint64]$h = 0
    foreach ($b in [Text.Encoding]::UTF8.GetBytes($Text.ToLowerInvariant())) {
        $h = ($h + $b) -band 0xFFFFFFFFL; $h = ($h + ($h -shl 10)) -band 0xFFFFFFFFL; $h = $h -bxor ($h -shr 6)
    }
    $h = ($h + ($h -shl 3)) -band 0xFFFFFFFFL; $h = $h -bxor ($h -shr 11); $h = ($h + ($h -shl 15)) -band 0xFFFFFFFFL
    return 'hash_{0:X8}' -f $h
}
function Get-Canonical([string]$Path, [string]$StylesTag) {
    $d = New-Object Xml.XmlDocument
    $d.Load($Path)
    function Walk($e) {
        $kids = @($e.ChildNodes | Where-Object { $_.NodeType -eq 'Element' } | ForEach-Object { Walk $_ })
        if ($e.LocalName -ceq $StylesTag) { $kids = @($kids | Sort-Object) }
        # A table (Key, Value, Key, Value...): its order in the file is the encoder's, by hash.
        if ($kids.Count -gt 1 -and !($kids.Count % 2) -and $kids[0].StartsWith('<Key ') -and $kids[1].StartsWith('<Value ')) {
            $kids = @(@(for ($i = 0; $i -lt $kids.Count; $i += 2) { $kids[$i] + $kids[$i + 1] }) | Sort-Object)
        }
        $attrs = @($e.Attributes | Sort-Object Name | ForEach-Object { "$($_.Name)=$($_.Value)" }) -join ' '
        $text = if ($kids.Count) { '' } else { $e.InnerText.Trim() }
        # The exporter writes a hash it has the word for as that word.
        if ($text -cmatch '^[A-Za-z][A-Za-z0-9_ ]*$' -and $text -cnotmatch '^hash_[0-9A-F]{8}$') { $text = Get-Joaat $text }
        "<$($e.LocalName) $attrs>$text$($kids -join '')</>"
    }
    return Walk $d.DocumentElement
}
# 2-5 for one file.
function Build-One([string]$Stock, [string]$Editor, [string]$Name, $Pins, [string]$StylesTag) {
    $stock = (Resolve-Path -LiteralPath $Stock).Path
    if ((Get-FileHash -LiteralPath $stock).Hash -ne $Pins.stock_sha256) { throw "Expected the stock 1.0.2.1 file for $Name ($($Pins.stock_sha256)): another game build?" }
    $stockXml = Join-Path $work "$Name.stock.xml"; $sixmXml = Join-Path $work "$Name.sixm.xml"; $backXml = Join-Path $work "$Name.back.xml"
    $result = Join-Path $out $Name
    & $cli meta to-xml $stock $stockXml --anyway | Out-Null
    if ($LASTEXITCODE) { throw "openrage-cli could not export the stock file for $Name" }
    & (Join-Path $PSScriptRoot $Editor) -In $stockXml -Out $sixmXml | Out-Null
    & $cli meta from-xml $sixmXml $result --like $stock | Out-Null
    if ($LASTEXITCODE) { throw "openrage-cli could not encode $Name" }
    & $cli meta to-xml $result $backXml --anyway | Out-Null
    if ($LASTEXITCODE) { throw "openrage-cli could not read the encoded $Name back" }
    if ((Get-Canonical $sixmXml $StylesTag) -cne (Get-Canonical $backXml $StylesTag)) { throw "The encoded $Name does not read back as the edited one." }
    $length = (Get-Item -LiteralPath $result).Length
    $hash = (Get-FileHash -LiteralPath $result).Hash
    if ($length -ne $Pins.length -or $hash -ne $Pins.target_sha256) {
        throw "$Name is $length bytes, $hash; map-legend.json pins $($Pins.length) bytes, $($Pins.target_sha256). If the change is intended, pin the new values."
    }
    return [ordered]@{ file = $result; sha256 = $hash; length = $length; loose_path = $Pins.loose_path }
}
$controller = Build-One $StockZmt 'Edit-MapLegend.ps1' 'mapcontroller.zmt' $pin $pin.fields.styles
$list = Build-One $StockList 'Edit-MapList.ps1' $pin.list.file $pin.list ''
Remove-Item -LiteralPath $work -Recurse -Force
[Console]::Out.WriteLine(([ordered]@{event = 'map_legend_built'; controller = $controller; list = $list} | ConvertTo-Json -Compress))
