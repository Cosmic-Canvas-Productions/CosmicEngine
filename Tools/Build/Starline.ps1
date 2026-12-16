# Keep editable source, expensive generated assets and exported play builds separate.
function Get-CosmicDigest([string[]] $Files,[string] $Variant="") {
    $hasher=[Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
    try {
        $hasher.AppendData([Text.Encoding]::UTF8.GetBytes($Variant+"`n"))
        foreach ($file in ($Files | Sort-Object -Unique -CaseSensitive)) {
            $item=Get-Item -LiteralPath $file
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unexpected link at $file" }
            $hasher.AppendData([Text.Encoding]::UTF8.GetBytes([IO.Path]::GetRelativePath($repo,$item.FullName)+"`n"))
            $hasher.AppendData([Convert]::FromHexString((Get-FileHash -LiteralPath $file).Hash))
        }
        [Convert]::ToHexString($hasher.GetHashAndReset()).Substring(0,32)
    } finally { $hasher.Dispose() }
}

# Incomplete work is evidence. Use the first unoccupied sibling on retry.
# Refuse damage to a completed entry rather than silently discarding it.
function Get-CosmicCacheSlot([string] $Base,[string] $Suffix) {
    for ($i=0; $i -lt 32; $i++) {
        $path=if ($i) { "$Base-retry$i" } else { $Base }
        if ([IO.File]::Exists("$path$Suffix")) { return $path }
        if (![IO.Path]::Exists($path)) { return $path }
    }
    throw "Too many interrupted attempts at $Base. Review Storage and the failed logs."
}

function Get-CosmicMirrorDigest([string] $Game) {
    # Never compile an unexpected file or MSBuild override in a private mirror.
    # Record every authored file, including the project, before any reuse.
    $files=@(foreach ($item in Get-ChildItem -LiteralPath $Game -Force) {
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unexpected link at $($item.FullName)" }
        if (!$item.PSIsContainer) {
            if ($item.Name -cnotin '.gitignore','Game.cosmicproject','Game.csproj','Starline.creplay') {
                throw "Unexpected private project input $($item.FullName)"
            }
            $item.FullName
        } elseif ($item.Name -cin 'Assets','API','Scripts','Scenes') {
            Get-ChildItem -LiteralPath $item.FullName -Recurse -File -Force | ForEach-Object FullName
        } elseif ($item.Name -cne 'Library') {
            throw "Unexpected private project directory $($item.FullName)"
        }
    })
    Get-CosmicDigest $files
}

function Save-CosmicCacheReceipt([string] $Path,[string] $Value) {
    $part="$Path.$id.part"
    [IO.File]::WriteAllText($part,$Value)
    [IO.File]::Move($part,$Path,$true)
}

function Get-CosmicStarlinePlayer {
    $src="$repo/Samples/Starline"
    $tools="$($paths.Managed)/bin/Cosmic.Tools/release"
    $player="$($paths.Managed)/bin/Cosmic.Player/release"
    $character="$repo/Tools/CharacterStudy"
    $root="$($paths.Cache)/Starline"
    $art=@("$src/Prepare.ps1","$src/Checks/Reference.json","$src/Starline.creplay",
        "$src/Game.cosmicproject","$src/Game.csproj","$character/Mica.py","$character/Aster.py")
    $art+=@(Get-ChildItem -LiteralPath "$src/Art","$src/Score" -File | ForEach-Object FullName)
    # Build inputs for import, character setup and the bank compiler. Changes
    # to the editor, transport, MCP SDK or unrelated games do not recook art.
    foreach ($leaf in 'Cosmic.Tools.dll','Cosmic.Authoring.dll','Cosmic.dll','CosmicImport.exe','CosmicNative.dll') {
        $art+="$tools/$leaf"
    }
    $sources=@(Get-ChildItem -LiteralPath "$src/Scripts" -File -Filter '*.cs' | ForEach-Object FullName)
    $inputs=$art+$sources+@("$src/Assets/Game.scene.json")
    $inputs+=@(Get-ChildItem -LiteralPath $player,"$($paths.Managed)/licenses" -Recurse -File |
        Where-Object Extension -ne '.pdb' | ForEach-Object FullName)
    $version=Get-CosmicDigest $inputs
    $dest=Get-CosmicCacheSlot "$root/Players/$version" '.sha256'
    if (![IO.File]::Exists("$dest.sha256")) {
        $names=($sources | Sort-Object -CaseSensitive | ForEach-Object { [IO.Path]::GetFileName($_) }) -join '|'
        $content=Get-CosmicDigest $art $names
        $prepared=Get-CosmicCacheSlot "$root/Content/$content" '/Complete'
        $game="$prepared/Starline"
        if (![IO.File]::Exists("$prepared/Complete")) {
            Add-Content -LiteralPath $transcript -Value 'Preparing Starline assets'
            Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$src/Prepare.ps1",'-Runtime',$paths.Managed,
                '-OutputDirectory',$prepared,'-CharacterTools',$character,'-Development')
            if ((Get-CosmicDigest $art $names) -cne $content) { throw 'Starline inputs changed during preparation.' }
            Save-CosmicCacheReceipt "$prepared/Complete" (Get-CosmicMirrorDigest $game)
        } else {
            if ((Get-CosmicMirrorDigest $game) -cne [IO.File]::ReadAllText("$prepared/Complete")) {
                throw "Modified Starline inputs preserved at $game. Review the cached project before reuse."
            }
            Add-Content -LiteralPath $transcript -Value 'Reusing Starline assets'
        }
        $expected=Get-Content -LiteralPath "$src/Checks/Reference.json" -Raw | ConvertFrom-Json -AsHashtable
        foreach ($pair in $expected.assets.GetEnumerator()) {
            if ($pair.Key -eq 'Assets/Game.scene.json') { continue }
            if ((Get-FileHash -LiteralPath "$game/$($pair.Key)").Hash -ne $pair.Value) {
                throw "Damaged prepared asset $($pair.Key). The cached project was preserved at $game."
            }
        }
        foreach ($leaf in 'Game.csproj','Game.cosmicproject') {
            if ((Get-FileHash -LiteralPath "$game/$leaf").Hash -ne (Get-FileHash -LiteralPath "$src/$leaf").Hash) {
                throw "Unexpected $leaf in the private project $game"
            }
        }
        # Update the generated source mirror only after checking its receipt.
        $extras=@(Get-ChildItem -LiteralPath "$game/Scripts" -File -Recurse -Force -Filter '*.cs' |
            Where-Object { ![IO.File]::Exists("$src/Scripts/$($_.Name)") })
        if ($extras.Count) { throw "Unexpected source in private cache $($extras[0].FullName)" }
        foreach ($file in $sources) { Copy-CosmicBinary $file "$game/Scripts/$([IO.Path]::GetFileName($file))" }
        Copy-CosmicBinary "$src/Assets/Game.scene.json" "$game/Assets/Game.scene.json"
        $mirror=Get-CosmicMirrorDigest $game
        Save-CosmicCacheReceipt "$prepared/Complete" $mirror
        $null=[IO.Directory]::CreateDirectory("$root/Players")
        Add-Content -LiteralPath $transcript -Value 'Exporting Starline player'
        Invoke-CosmicCommand dotnet @("$tools/Cosmic.Tools.dll",'--export-project',$game,'--destination',$dest)
        if ((Get-CosmicDigest $inputs) -cne $version -or (Get-CosmicMirrorDigest $game) -cne $mirror) {
            throw 'Starline inputs changed during export.'
        }
        $digest=Get-CosmicDigest @(Get-ChildItem -LiteralPath $dest -Recurse -File -Force | ForEach-Object FullName)
        Save-CosmicCacheReceipt "$dest.sha256" $digest
    } else {
        Add-Content -LiteralPath $transcript -Value 'Reusing Starline player'
    }
    $observed=Get-CosmicDigest @(Get-ChildItem -LiteralPath $dest -Recurse -File -Force | ForEach-Object FullName)
    if ($observed -cne [IO.File]::ReadAllText("$dest.sha256")) { throw "Modified Starline build preserved at $dest" }
    return "$dest/Play.exe"
}
