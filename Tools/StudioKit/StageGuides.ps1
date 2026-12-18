# Stage the two portable guides and their reviewed source examples beside the
# installed kit. Never take samples from a user's game, profile or build tree.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Stage)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../..")
$install=[IO.Path]::GetFullPath($Stage)
$examples=@(
    'Studio/Api/Editor.cs','Studio/Api/VersionControl.cs','Studio/Advanced/Panel.cs','Studio/Restricted/Job.hpp',
    'Templates/Editor/Composition.cs','Templates/Editor/Advanced.cs','Templates/Editor/InventoryTool.cs',
    'Templates/Editor/InspectorLayout.cs','Templates/Editor/PropDrawers.cs','Templates/Inventory.cui',
    'Templates/Inventory/Shop.cs','Templates/Inventory/Inventory.ctheme','Templates/Inventory/Inventory.cstyle',
    'Templates/Bellwater/README.md','Templates/Bellwater/Skipper.cs','Templates/Bellwater/Voyage.cui')
foreach ($example in $examples) {
    $target="$install/examples/$example"
    $null=[IO.Directory]::CreateDirectory((Split-Path -Parent $target))
    [IO.File]::Copy("$root/$example",$target)
}

$body=[IO.File]::ReadAllText("$root/Documentation/Studio.md")
$body=$body.Remove($body.IndexOf('## Start in a source checkout'),$body.IndexOf('## Start in an extracted Studio kit')-$body.IndexOf('## Start in a source checkout'))
$body=$body.Replace('[Phase 3 results](Phase3Report.md) · ','').Replace('[Prefab semantics](Prefabs.md)','Prefab semantics')
$body=$body -replace ' The \[collaboration test\].*?response fields\.', ''
$packages=[IO.File]::ReadAllText("$root/Documentation/StudioPackages.md")
$packages=$packages -replace '(?m)^(\*\*Windows · format 1\*\*).*','$1 · [Open Studio](Studio.md)'
$packages=$packages.Replace('from the checkout','from the extracted kit').Replace('out/Managed/bin/','bin/').Replace('Join-Path $PWD ("out/Phase3/Team-', 'Join-Path $env:TEMP ("Cosmic-Team-')
$packages=$packages.Replace('../Studio/Packages/Kit/','bin/Cosmic.Studio/release/Packages/Kit/')
$guides=@{'Studio.md'=$body;'StudioPackages.md'=$packages}
foreach ($key in $guides.Keys) {
    $guide=$guides[$key]
    foreach ($example in $examples) { $guide=$guide.Replace("](../$example)","](examples/$example)") }
    [IO.File]::WriteAllText("$install/$key",$guide)
}
foreach ($key in @('Studio.md','StudioPackages.md','examples/Templates/Bellwater/README.md')) {
    $directory=Split-Path -Parent "$install/$key"
    foreach ($match in [regex]::Matches([IO.File]::ReadAllText("$install/$key"),'\]\(([^)#]+)')) {
        $path=$match.Groups[1].Value
        if ($path.StartsWith('https://')) {continue}
        $file=[IO.Path]::GetFullPath($path,[IO.Path]::GetFullPath($directory))
        if (!$file.StartsWith("$install\",[StringComparison]::OrdinalIgnoreCase) -or ![IO.File]::Exists($file)) {
            throw "Unresolved guide link in $key to $path"
        }
    }
}

$intro=@'
# Cosmic Studio for Windows

Double-click **OpenStudio.cmd** to create or inspect a project. See the [Studio guide](Studio.md), [Package Manager](StudioPackages.md) and [Bellwater example](examples/Templates/Bellwater/README.md). Keep this installation with the games it creates.

'@
$readme="$install/README.md"
[IO.File]::WriteAllText($readme,$intro+[Environment]::NewLine+[IO.File]::ReadAllText($readme))
