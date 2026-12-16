# Keep editable source, expensive generated assets and exported play builds separate.
function Get-CosmicDigest([string[]] $Files) {
    $hasher=[Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
    try {
        foreach ($file in ($Files | Sort-Object -Unique -CaseSensitive)) {
            $item=Get-Item -LiteralPath $file
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unexpected link at $file" }
            $hasher.AppendData([Text.Encoding]::UTF8.GetBytes([IO.Path]::GetRelativePath($repo,$item.FullName)+"`n"))
            $hasher.AppendData([Convert]::FromHexString((Get-FileHash -LiteralPath $file).Hash))
        }
        [Convert]::ToHexString($hasher.GetHashAndReset()).Substring(0,32)
    } finally { $hasher.Dispose() }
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
    $art+=@(Get-ChildItem -LiteralPath $tools -File | Where-Object Extension -in '.dll','.exe' | ForEach-Object FullName)
    $prepared="$root/Content/$(Get-CosmicDigest $art)"
    $game="$prepared/Starline"
    if (![IO.File]::Exists("$prepared/Complete")) {
        if ([IO.Directory]::Exists($prepared)) { throw "Incomplete preparation preserved at $prepared" }
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$src/Prepare.ps1",'-Runtime',$paths.Managed,
            '-OutputDirectory',$prepared,'-CharacterTools',$character)
        [IO.File]::WriteAllText("$prepared/Complete",$id)
    }
    $expected=Get-Content -LiteralPath "$src/Checks/Reference.json" -Raw | ConvertFrom-Json -AsHashtable
    foreach ($pair in $expected.assets.GetEnumerator()) {
        if ($pair.Key -eq 'Assets/Game.scene.json') { continue }
        if ((Get-FileHash -LiteralPath "$game/$($pair.Key)").Hash -ne $pair.Value) {
            throw "Damaged prepared asset $($pair.Key). The cached project was preserved at $game."
        }
    }
    $sources=@(Get-ChildItem -LiteralPath "$src/Scripts" -File -Filter '*.cs' | ForEach-Object FullName)
    $inputs=$art+$sources+@("$src/Assets/Game.scene.json")
    $inputs+=@(Get-ChildItem -LiteralPath $player,"$($paths.Managed)/licenses" -Recurse -File |
        Where-Object Extension -ne '.pdb' | ForEach-Object FullName)
    $version=Get-CosmicDigest $inputs
    $dest="$root/Players/$version"
    if (![IO.File]::Exists("$dest/Game.cosmicbuild")) {
        # Only update the private, generated source mirror, never the tracked game.
        $extras=@(Get-ChildItem -LiteralPath "$game/Scripts" -File -Filter '*.cs' |
            Where-Object { ![IO.File]::Exists("$src/Scripts/$($_.Name)") })
        if ($extras.Count) { throw "Unexpected source in private cache $($extras[0].FullName)" }
        foreach ($file in $sources) { Copy-CosmicBinary $file "$game/Scripts/$([IO.Path]::GetFileName($file))" }
        Copy-CosmicBinary "$src/Assets/Game.scene.json" "$game/Assets/Game.scene.json"
        $null=[IO.Directory]::CreateDirectory("$root/Players")
        Invoke-CosmicCommand dotnet @("$tools/Cosmic.Tools.dll",'--export-project',$game,'--destination',$dest)
        if ((Get-CosmicDigest $inputs) -cne $version) { throw 'Starline inputs changed during export.' }
        $digest=Get-CosmicDigest @(Get-ChildItem -LiteralPath $dest -Recurse -File | ForEach-Object FullName)
        [IO.File]::WriteAllText("$dest.sha256",$digest)
    }
    $observed=Get-CosmicDigest @(Get-ChildItem -LiteralPath $dest -Recurse -File | ForEach-Object FullName)
    if ($observed -cne [IO.File]::ReadAllText("$dest.sha256")) { throw "Modified Starline build preserved at $dest" }
    return "$dest/Play.exe"
}
