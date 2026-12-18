# Windows ZIP portability and identity checks on the delivery copies, read only.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Review,
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Check
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$stage="$root/out/Staging/$Review"
$out="$root/out/Phase3/$Check"
$null=New-Item $out -ItemType Directory
$m=Get-Content -LiteralPath "$root/out/Phase3/$Review/Review.json" -Raw|ConvertFrom-Json
function Read-Archive([string]$Role,[string]$Zip,[string]$Folder,[string]$Expected) {
    $base=(Get-Item -LiteralPath $Folder).FullName
    $outside=@($root,$env:USERPROFILE)|ForEach-Object {$_,$_.Replace('\','\\'),$_.Replace('\','/')}
    $files=@(Get-ChildItem -LiteralPath $base -File -Recurse -Force)
    $known=[Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach($info in $files){
        if($info.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)){throw "Unexpected link $info"}
        $path=[IO.Path]::GetRelativePath($base,$info.FullName).Replace('\','/')
        $known.Add($path,$info.FullName)
    }
    $digest=(Get-FileHash -LiteralPath $Zip).Hash
    if($digest -cne $Expected){throw "Changed ZIP $Zip"}
    $names=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $archive=[IO.Compression.ZipFile]::OpenRead((Get-Item -LiteralPath $Zip).FullName)
    try{
        $rows=@(foreach($entry in $archive.Entries) {
            $name=$entry.FullName
            if(!$names.Add($name) -or [IO.Path]::IsPathRooted($name) -or $name -match '[\\:*?"<>|]|(^|/)\.\.?(/|$)|[. ](/|$)|(^|/)(CON|NUL|AUX|PRN|COM[1-9]|LPT[1-9])([./]|$)' -or !$known.ContainsKey($name)){
                throw "Duplicate, unsafe or unknown entry $name"
            }
            $stream=$entry.Open()
            try{$actual=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream))}
            finally{$stream.Dispose()}
            $item=$known[$name]
            if($actual -cne (Get-FileHash -LiteralPath $item).Hash){throw "Extracted file mismatch $name"}
            $text=$name -match '\.(json|txt|md|cs|py|ps1|cmd|cui|props|targets|cosmicbuild|cosmicversion|csproj|xml|gltf|gitignore|gitattributes)$'
            if($text -and (Select-String -LiteralPath $item -SimpleMatch -Pattern $outside -Quiet)){throw "Local path in $name"}
            [pscustomobject]@{name=$name;bytes=$entry.Length;sha256=$actual;pathsChecked=$text}
        })
    }
    finally{$archive.Dispose()}
    if($names.Count -ne $known.Count){throw 'Mismatch in number of files'}
    $fileList="$out/$Role.csv"
    $rows|Sort-Object -Property name |Export-Csv -LiteralPath $fileList -NoTypeInformation -Encoding utf8
    $longest=($rows|Sort-Object {$_.name.Length} -Descending|Select-Object -First 1).name
    return [pscustomobject]@{role=$Role;sha256=$digest;files=$names.Count;bytes=(Get-Item -LiteralPath $Zip).Length;
        expanded=($rows |Measure-Object -Property bytes -Sum).Sum;longestPath=$longest;pathLength=$longest.Length;
        manifest=(Get-FileHash -LiteralPath $fileList).Hash;portableText=@($rows|Where-Object pathsChecked).Count}
}
foreach($entry in @("Inspect Bellwater.cmd","Play Bellwater.cmd","Open Studio.cmd","Watch crossing.cmd",
        "Studio/OpenStudio.cmd","Studio/bin/OpenOrbit.cmd","Studio/bin/Cosmic.Orbit/release/Notices.txt",
        "Studio/bin/Cosmic.Orbit/release/licenses/Orbit/ANGLE.txt",
        "Studio/bin/Cosmic.Orbit/release/licenses/Orbit/HarfBuzz-LICENSE.txt",
        "Studio/bin/Cosmic.Orbit/release/licenses/Orbit/HarfBuzz-THIRD-PARTY-NOTICES.txt",
        "Studio/bin/Cosmic.Orbit/release/licenses/Orbit/Skia-LICENSE.txt",
        "Studio/bin/Cosmic.Orbit/release/licenses/Orbit/Skia-THIRD-PARTY-NOTICES.txt",
        "Studio/OrbitStudio.md","Studio/StudioPackages.md","Studio/licenses","Player/licenses","Bellwater/Scripts/Skipper.cs",
        "Bellwater/Assets/UI/Voyage.cui","Player/Play.exe","Replays/Crossing.creplay","Replays/Keyboard.creplay")){
    if(!(Test-Path -LiteralPath "$stage/$entry")){throw "Missing review artifact $entry"}
}
$bundle=Read-Archive Combined "$stage.zip" $stage $m.bundle
$player=Read-Archive Standalone "$stage-Bellwater.zip" "$stage/Player" $m.standalone
if($player.files -ne $m.playerFiles -or $player.expanded -ne $m.playerBytes){throw 'Standalone counts differ'}
[ordered]@{status="Passed";kit=$m.installation;combined=$bundle;standalone=$player}|ConvertTo-Json|Tee-Object -FilePath "$out/Audit.json"
