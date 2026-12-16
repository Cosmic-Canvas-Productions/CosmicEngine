# Match the loose and installed asset layouts consumed by CompareCore.ps1.
# Fail before a lengthy verification builds against a different sample graph.
function Get-CosmicReference([string] $Directory) {
    $root=(Get-Item -LiteralPath $Directory -ErrorAction Stop).FullName
    $assets=Join-Path $root 'Assets'
    $parent=Join-Path $root '../Assets'
    $display=Join-Path $assets 'Display.clut'
    if (![IO.File]::Exists($display)) { $display=Join-Path $parent 'Display.clut' }
    $scene=if ([IO.File]::Exists("$assets/Sponza.cscene")) { $assets } else { $parent }
    $files=@("$root/CosmicLightwell.exe","$root/CosmicSandbox.exe",$display,"$assets/Gallery.level")
    foreach ($name in 'Sponza.cscene','Sponza.ctail','Sponza.ccards','Sponza.cbvh','Kloppenheim.cibl') {
        $files+=Join-Path $scene $name
    }
    $compressed=[IO.File]::Exists("$scene/Sponza.cbc7")
    if ($compressed) { $files+=Join-Path $scene 'Sponza.cbc7' }
    $paths=@(foreach ($path in $files) {
        $info=[IO.FileInfo]::new($path)
        if (!$info.Exists -or !$info.Length) { throw "Missing or empty comparison input $($info.FullName)" }
        $info.FullName
    })
    [pscustomobject]@{Directory=$root; Files=$paths; Compressed=$compressed}
}

function Assert-CosmicReferenceBuild($Reference,[string] $Build) {
    $cache=Get-Content -LiteralPath "$Build/CMakeCache.txt" -ErrorAction Stop
    foreach ($flag in 'COSMIC_BUILD_SAMPLES','COSMIC_SPONZA','COSMIC_BUILD_TESTS') {
        if (!($cache -match "^$flag(:\w+)?=(ON|YES|TRUE|1)$")) {
            throw "$flag must be enabled for sample comparison. Configure the reference build first."
        }
    }
    if ($Reference.Compressed -ne [bool]($cache -match '^COSMIC_COOK_BC7(:\w+)?=(ON|YES|TRUE|1)$')) {
        throw 'COSMIC_COOK_BC7 must match the comparison assets. Configure the reference build first.'
    }
    if (!$Reference.Compressed -and [IO.File]::Exists("$Build/Assets/Sponza.cbc7")) {
        throw 'This build already contains BC7 data. Keep it intact and use a matching compressed reference or a separate build.'
    }
}
