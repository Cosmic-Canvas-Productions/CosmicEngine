# Stage the portable guides and their reviewed source examples beside the
# installed kit. Never take samples from a user's game, profile or build tree.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Stage)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../..")
$install=[IO.Path]::GetFullPath($Stage)
$examples=@(
    'Studio/Restricted/Decoder.hpp','Studio/Restricted/Stl.cpp',
    'Studio/Api/Editor.cs','Studio/Api/SceneEditor.cs','Studio/Api/VersionControl.cs','Studio/Advanced/Panel.cs','Studio/Restricted/Job.hpp',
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
foreach ($key in 'Renderer.md','Scenes.md','LocalLights.md','Transport.md','GameRendering.md','Particles.md','AssetRevisions.md','ScenePhysics.md') {
    $guides[$key]=[IO.File]::ReadAllText("$root/Documentation/$key")
}
# The managed starter contributes its own guides before Studio is staged.
# Resolve their links against the same set of shipped guides and examples.
foreach ($file in Get-ChildItem -LiteralPath $install -Filter '*.md' -File) {
    if ($file.Name -ne 'README.md' -and !$guides.ContainsKey($file.Name)) {
        $guides[$file.Name]=[IO.File]::ReadAllText($file.FullName)
    }
}
foreach ($key in $guides.Keys) {
    $guide=$guides[$key]
    foreach ($example in $examples) { $guide=$guide.Replace("](../$example)","](examples/$example)") }
    if ($key -notin 'Studio.md','StudioPackages.md') {
        # Source links in technical guides are useful in a checkout. Preserve
        # their labels when the linked implementation is outside the kit.
        $guide=[regex]::Replace($guide,'\[([^\]]+)\]\(([^)#]+)(?:#[^)]*)?\)',{
            param($match)
            $path=$match.Groups[2].Value
            if ($path -match '^https?://' -or $guides.ContainsKey($path) -or
                (!$path.Contains('..') -and [IO.File]::Exists("$install/$path"))) {return $match.Value}
            return $match.Groups[1].Value
        })
    }
    [IO.File]::WriteAllText("$install/$key",$guide)
}
$intro=@'
# Cosmic Studio for Windows

Double-click **OpenStudio.cmd** to create or inspect a project. See the [Studio guide](Studio.md), [Package Manager](StudioPackages.md) and [Bellwater example](examples/Templates/Bellwater/README.md). Keep this installation with the games it creates.

'@
$readme="$install/README.md"
$starter=if ([IO.File]::Exists($readme)) {[IO.File]::ReadAllText($readme)} else {''}
[IO.File]::WriteAllText($readme,$intro+[Environment]::NewLine+$starter)

foreach ($key in @($guides.Keys)+@('README.md','examples/Templates/Bellwater/README.md')) {
    $directory=Split-Path -Parent "$install/$key"
    foreach ($match in [regex]::Matches([IO.File]::ReadAllText("$install/$key"),'\]\(([^)#]+)')) {
        $path=$match.Groups[1].Value
        if ($path -match '^https?://') {continue}
        $file=[IO.Path]::GetFullPath($path,[IO.Path]::GetFullPath($directory))
        if (!$file.StartsWith("$install\",[StringComparison]::OrdinalIgnoreCase) -or ![IO.File]::Exists($file)) {
            throw "Unresolved guide link in $key to $path"
        }
    }
}
