# Verify the data-only player independently of a project build. The extracted
# installation, asset files and GPU must still be trusted. No MSBuild job,
# script context, body world or user checkpoint is required for this command.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Kit,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [Parameter(Mandatory)] [string] $Cache,
    [string] $GamePlayer
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=(Get-Item -LiteralPath $Kit).FullName
$out=(New-Item -ItemType Directory -Path $OutputDirectory).FullName
$cachePath=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Cache)
$source=Join-Path $root 'bin/Cosmic.Player/release'
$player=Join-Path $source 'Cosmic.Player.exe'
$thin=Join-Path $out 'Player without solver'
New-Item -ItemType Directory -Path "$thin/Assets" | Out-Null
foreach ($file in 'Cosmic.Player.exe','Cosmic.Player.dll','Cosmic.Player.runtimeconfig.json',
                  'Cosmic.Player.deps.json','Cosmic.dll','CosmicNative.dll','Orbit.dll') {
    Copy-Item -LiteralPath "$source/$file" -Destination $thin
}
Copy-Item -LiteralPath "$source/Assets/Display.clut" -Destination "$thin/Assets"
$detached=Join-Path $thin 'Cosmic.Player.exe'
$common=@('--validation','--diagnostics','--pipeline-cache',$cachePath)
$unicode=' & '+[char]0x03a9
function Read-SceneFiles([string] $Folder) {
    @(Get-ChildItem -LiteralPath $Folder -File -Recurse -Force | Sort-Object FullName | ForEach-Object {
        (Get-FileHash -LiteralPath $_.FullName).Hash+'  '+$_.FullName
    }) -join [char]10
}

function Invoke-Picture([string] $Title,[string] $Exe,[string[]] $Options,
                        [int] $Width=640,[int] $Height=360,[int] $Frames=8) {
    $png="$out/$Title$unicode.png"
    $log="$out/$Title.log"
    & $Exe --authored @Options @common --capture $png *> $log
    $code=$LASTEXITCODE
    $text=Get-Content -LiteralPath $log -Raw
    if ($code -or $text.Contains('VUID-') -or !$text.Contains('Validation errors: 0') -or
        $text.Contains('Managed fixed callback') -or !$text.Contains("Authored frames=$Frames ticks=0 ") -or
        $text -notmatch 'world=([a-f0-9]{16})') {
        throw "$Title did not capture the authored scene. Inspect $log"
    }
    $world=$Matches[1]
    $header=[IO.File]::ReadAllBytes($png)
    if ($header.Length -lt 33 -or [Convert]::ToHexString($header,0,8) -ne '89504E470D0A1A0A' -or
        [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($header,16)) -ne $Width -or
        [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($header,20)) -ne $Height) {
        throw "Unexpected PNG or dimensions for $Title"
    }
    [pscustomobject]@{Name=$Title;Width=$Width;Height=$Height;Frames=$Frames;World=$world;
        Image=(Get-FileHash -LiteralPath $png).Hash}
}

$results=@(foreach ($id in 'DeskFan','Balance','Highline','Moonwake','Empty') {
    $folder="$out/$id$unicode"
    $project=& "$root/NewGame.ps1" -Template $id -Destination $folder -Name $id
    $saved="$folder/Assets/Game.scene.json"
    $provider=if ($id -in 'Highline','Moonwake') {
        @('--library',"$folder/Assets/Game.library.json")
    } else {
        @('--catalog',"$folder/Assets/Game.assets.json")
    }
    if ([IO.Path]::GetFullPath($project.file) -ne [IO.Path]::GetFullPath("$folder/Game.cosmicproject")) {
        throw "Missing $id project"
    }
    $before=Read-SceneFiles $folder
    $normal=Invoke-Picture $id $player (@('--scene',$saved)+$provider)
    $normal
    if ((Read-SceneFiles $folder) -cne $before) {throw "$id preview changed the project"}
    # A second directory contains only assets and deliberately broken project
    # files. Its DLL cannot be loaded and every SDK build would fail.
    $copy="$out/Detached $id$unicode"
    New-Item -ItemType Directory -Path "$copy/Scripts" | Out-Null
    Copy-Item -LiteralPath "$folder/Assets" -Destination $copy -Recurse
    foreach ($path in 'Game.cosmicproject','Game.csproj','Scripts/Game.dll','Scripts/Script.cs') {
        'invalid' | Set-Content -LiteralPath "$copy/$path" -Encoding utf8NoBOM
    }
    $before=Read-SceneFiles $copy
    $options=@('--scene',"$copy/Assets/Game.scene.json",$provider[0],(Join-Path "$copy/Assets" (Split-Path -Leaf $provider[1])))
    $second=Invoke-Picture "$id-Detached" $detached $options
    $second
    if ($second.Image -ne $normal.Image -or $second.World -ne $normal.World -or
        (Read-SceneFiles $copy) -cne $before) {throw "Detached $id did not match"}

    # Independently remove every script, saved field and body. Both the
    # presented pixels and the digest of every transform must still agree.
    $doc=[Text.Json.Nodes.JsonNode]::Parse([IO.File]::ReadAllText($saved))
    [void]$doc.Remove('physics')
    foreach ($node in $doc['objects']) {
        foreach ($key in 'scripts','scriptFields','body') { [void]$node.Remove($key) }
    }
    $clean="$out/Clean-$id.scene.json"
    [IO.File]::WriteAllText($clean,$doc.ToJsonString())
    $other=Invoke-Picture "$id-Clean" $detached (@('--scene',$clean)+$provider)
    $other
    if ($other.Image -ne $normal.Image -or $other.World -ne $normal.World) {
        throw "Script and body data affected the $id preview"
    }
    if ($id -eq 'DeskFan') {
        $fan=@('--scene',$saved)+$provider
        $firstFile="$out/$id$unicode.png"
        Invoke-Picture 'Custom' $player ($fan+@('--raster','--size','384x216','--frames','3')) 384 216 3
    }
})
$results | Export-Csv -LiteralPath "$out/Pictures.csv" -NoTypeInformation -Encoding utf8NoBOM
$blocked="$out/Blocked.png"
$bad="$out/Invalid.scene.json"
[IO.File]::WriteAllText($bad,'{}')
$existing=(Get-FileHash -LiteralPath $firstFile).Hash
$rows=[Collections.Generic.List[object]]::new()
function Assert-Rejection([string] $Label,[string[]] $Options,[string] $Command=$player) {
    $log="$out/Rejected-$Label.log"
    & $Command @Options *> $log
    $code=$LASTEXITCODE
    $text=Get-Content -LiteralPath $log -Raw
    if ($code -ne 1 -or !$text.Contains('Cosmic Player:') -or
        $text.Contains('Authored frames=') -or (Test-Path -LiteralPath $blocked)) {
        throw "$Label was accepted or produced an image. Inspect $log"
    }
    $rows.Add([pscustomobject]@{Case=$Label;Result=$code;Message=($text.Trim() -split [char]10)[0]})
}

$request=@('--authored')+$fan+@('--capture',$blocked)
foreach ($flag in 'scripts','profile','profile-csv','input','record','replay','snapshot','verify',
                  'reload-from','apply-at','window-check','resume-checkpoint','use-save-profile','checkpoint-info') {
    Assert-Rejection $flag ($request+@("--$flag","$out/missing.bin"))
}
Assert-Rejection 'noScene' @('--authored','--capture',$blocked,'--catalog',$fan[3])
Assert-Rejection 'noProvider' @('--authored','--scene',$fan[1],'--capture',$blocked)
Assert-Rejection 'noOutput' (@('--authored')+$fan)
Assert-Rejection 'missingValue' ($request+'--size')
Assert-Rejection 'invalidScene' @('--authored','--scene',$bad,'--catalog',$fan[3],'--capture',$blocked)
Assert-Rejection 'both' ($request+@('--library',$fan[3]))
Assert-Rejection 'duplicate' ($request+@('--scene',$fan[1]))
Assert-Rejection 'switchTwice' ($request+@('--raster','--raster'))
Assert-Rejection 'invalidFrames' ($request+@('--frames','0'))
Assert-Rejection 'invalidSize' ($request+@('--size','8193x1'))
Assert-Rejection 'collision' ($request+@('--pipeline-cache',$blocked))
Assert-Rejection 'exists' (@('--authored')+$fan+@('--capture',$firstFile))
Assert-Rejection 'wrongOrder' ($fan+@('--authored','--capture',$blocked))
if ($GamePlayer) {
    Assert-Rejection 'exported' $request (Get-Item -LiteralPath $GamePlayer).FullName
    if (!$rows[$rows.Count-1].Message.Contains('contents of an exported game are fixed')) {
        throw 'Play.exe did not reject the override before trying to load a game.'
    }
}
if ((Get-FileHash -LiteralPath $firstFile).Hash -ne $existing -or
    @(Get-ChildItem -LiteralPath $out -Filter 'Orbit-*.png' -File).Count -ne 0) {
    throw 'A rejected preview changed its destination or left a staged image'
}
$rows | Export-Csv -LiteralPath "$out/Rejections.csv" -NoTypeInformation -Encoding utf8NoBOM
Write-Host "Authored capture verified $($results.Count) images, $($rows.Count) rejections, zero simulation ticks."
exit 0
