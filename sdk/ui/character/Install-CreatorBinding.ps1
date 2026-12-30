param([Parameter(Mandatory)][string]$UiRoot,[string]$CharacterResource)
$ErrorActionPreference='Stop'
$index=Join-Path $UiRoot 'character/index.html'
$api=Join-Path $UiRoot 'demo_api.json'
$utf8=New-Object Text.UTF8Encoding($false)
if ($CharacterResource) {
    # Only import the reviewed presentation files. Keep the host manifest,
    # method registry and browser isolation policy owned by the integration.
    $files=@('index.html','character.css','app.js','common.js','kit/kit.css','kit/kit.js','kit/icons.js')
    foreach($file in $files){
        if(!(Test-Path -LiteralPath "$CharacterResource/$file" -PathType Leaf)){throw "Missing B010 creator file: $file"}
    }
    $sourceManifest=Get-Content -LiteralPath "$CharacterResource/manifest.json" -Raw | ConvertFrom-Json
    $hostManifest=Get-Content -LiteralPath "$UiRoot/character/manifest.json" -Raw | ConvertFrom-Json
    if($sourceManifest.id -ne 'character' -or $hostManifest.id -ne 'character' -or
       $sourceManifest.entry -ne $hostManifest.entry -or
       (Compare-Object @($sourceManifest.permissions) @($hostManifest.permissions))){throw 'Creator permissions or entry differ from the staged host'}
    [void][IO.Directory]::CreateDirectory("$UiRoot/character/kit")
    foreach($file in $files){Copy-Item -LiteralPath "$CharacterResource/$file" -Destination "$UiRoot/character/$file" -Force}
}
$html=[IO.File]::ReadAllText($index)
if(!$html.Contains('href="kit/kit.css"') -or !$html.Contains('class="mx-header-end"') -or !(Test-Path "$UiRoot/character/kit/kit.js")){
    throw 'The staged host contains the legacy creator. Supply the reviewed B010 character resource using SIXM_CREATOR_RESOURCE_DIR.'
}
if(!$html.Contains('id="select-view"')){throw 'The creator has a different layout. Review the binding before packaging.'}
$registry=[IO.File]::ReadAllText($api)|ConvertFrom-Json
$methods=[IO.File]::ReadAllText("$PSScriptRoot/methods.json")|ConvertFrom-Json
foreach($method in $methods.PSObject.Properties){
    $registry.script_functions | Add-Member -NotePropertyName $method.Name -NotePropertyValue $method.Value -Force
}
Copy-Item -LiteralPath "$PSScriptRoot/runtime-model.js" -Destination "$UiRoot/character/runtime-model.js"
$encoded=$registry|ConvertTo-Json -Depth 80
if([IO.File]::ReadAllText($api) -cne $encoded){[IO.File]::WriteAllText($api,$encoded,$utf8)}
if(!$html.Contains('src="runtime-model.js"')){
    if(!$html.Contains('</head>')){throw 'Creator page has no head'}
    [IO.File]::WriteAllText($index,$html.Replace('</head>','<script src="runtime-model.js" defer></script></head>'),$utf8)
}
