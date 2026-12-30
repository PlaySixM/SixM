[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$StockXml,
    [Parameter(Mandatory)][string]$ScreenXml,
    [Parameter(Mandatory)][string]$LabelsJson
)
$ErrorActionPreference = 'Stop'
$stock = [xml][IO.File]::ReadAllText((Resolve-Path $StockXml))
$screen = [xml][IO.File]::ReadAllText((Resolve-Path $ScreenXml))
$labels = Get-Content -Raw -LiteralPath $LabelsJson | ConvertFrom-Json
function Select-One($parent, [string]$xpath) {
    $nodes = $parent.SelectNodes($xpath)
    if ($nodes.Count -ne 1) { throw "Expected one occurrence of $xpath, found $($nodes.Count)" }
    return ,$nodes[0]
}
$page = Select-One $screen "/UIScreen/Children/Item[@type='rage__fwuiSubScreen'][Name='SS_SixM_Online']"
$root = Select-One $screen "/UIScreen/Children/Item[Name='PAN_Menu_Open']"
$top = Select-One $root ".//Item[Name='STACK_Navigation_Root_Index']/Children/Item[Name='PREFAB_List_Item_Online']"
[void](Select-One $top ".//Item[Message='rage__fwuiInputMessageAccept']/SubscreenLink[.='SS_SixM_Online']")
[void](Select-One $page "./BehaviorSet/Behaviors/Item[Message='rage__fwuiInputMessageBack']/SubscreenLink[.='fwuiExitSubscreen']")
[void](Select-One $root "./Children/Item/BindingSet/LinkRequests/Item[MemberPath/Path='Visible'][BindingSetup/Path='@.SCRN_PauseMenu.Children.SS_SixM_Online.Visible']/Converter/Invert[@value='true']")
$stack = Select-One $page ".//Item[Name='STACK_SixM_Online']"
[void](Select-One $stack "./BehaviorSet/Behaviors/Item[@type='uiScreenNavigationBehavior']/NavData/Flags[.='NAV_FLAGS_WRAPPING_Y']")
$accepts = $page.SelectNodes(".//Item[Message='rage__fwuiInputMessageAccept']")
if ($accepts.Count -ne 1 -or $page.SelectNodes('.//FlowOp | .//CodeEventOp').Count) {
    throw 'Unexpected native action in the Online screen.'
}
$row = Select-One $stack "./Children/Item[Name='PREFAB_SixM_SESSION']"
[void](Select-One $row ".//Item[@type='uiScreenFocusableBehavior']")
[void](Select-One $row ".//Item[Message='rage__fwuiInputMessageAccept']/ScriptEventOp[EventChannel='SIXM_PM_CURRENT_SESSION'][not(HashParameter)]")
[void](Select-One $row ".//Text[.='SIXM_PM_SESSION']")
if ($labels.SIXM_PM_SESSION -cne 'Current Session') { throw 'Missing Current Session label' }
if ($labels.SIXM_PM_ONLINE -ne 'Online') { throw 'Missing Online title' }
foreach ($xpath in "/UIScreen/Children/Item[Name='SS_SaveGame_Index_Open']", "//Item[Name='PREFAB_List_Item_Game']") {
    if ((Select-One $screen $xpath).OuterXml -cne (Select-One $stock $xpath).OuterXml) { throw "Changed stock branch $xpath" }
}
Write-Output 'Verified authored Online entry, Current Session action and labels, Back, wrapping navigation, root visibility and the original Game branch.'
