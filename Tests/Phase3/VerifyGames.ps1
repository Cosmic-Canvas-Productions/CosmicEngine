# Run the existing public Studio clients against a newly extracted Avalonia
# installation. Use only a trusted kit and source tree. No original project,
# installed application or previous check folder is a writable fixture.
#requires -Version 7.4
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][string]$Destination,
    [string]$SwitchyardArchive,
    [string]$TrustedHistory,
    [string]$ManagedBin,
    [ValidateSet('Orbit','Relay','Meridian','MarbleRack','Switchyard','Balance','Highline','Moonwake','Sunspire')]
    [string[]]$Game
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../..")
$dest=[IO.Path]::GetFullPath($Destination)
$file=(Get-Item -LiteralPath $Archive).FullName
if ([IO.Path]::Exists($dest) -or !$dest.StartsWith("$root\out\",[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Select an unused verification folder under out.'
}
$current=@('Orbit','Relay','Meridian','MarbleRack','Switchyard','Balance','Highline','Moonwake')
$all=$current+@('Sunspire')
if (!$Game) { $Game=if ($TrustedHistory) {$all} else {$current} }
$Game=@($Game|Select-Object -Unique)
if (@($all|Where-Object {$_ -in $Game}).Count -ne $Game.Count) {throw 'Select distinct game names.'}
if (!$env:DOTNET_CLI_HOME) { $env:DOTNET_CLI_HOME="$root/out/Cache/Home" }
if (!$env:NUGET_PACKAGES) { $env:NUGET_PACKAGES="$root/out/Cache/Packages" }
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
$bin=if ($ManagedBin) {(Get-Item -LiteralPath $ManagedBin).FullName} else {"$root/out/Managed/bin"}
$checks="$bin/Cosmic.StudioChecks/release/Cosmic.StudioChecks.exe"
$compare="$bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.dll"
$kit="$dest/Installed"
$orbit=[IO.Path]::GetFullPath("$kit/bin/Cosmic.Studio/release/Cosmic.Studio.dll")
$launcher="$kit/Project.ps1"
$cache="$dest/StudioCache"
$events=[Collections.Generic.List[object]]::new()
$issues=[Collections.Generic.List[string]]::new()
$clock=[Diagnostics.Stopwatch]::StartNew()
$drive=[IO.DriveInfo]::new([IO.Path]::GetPathRoot($dest))
$start=$drive.AvailableFreeSpace
$null=[IO.Directory]::CreateDirectory("$dest/Logs")
[IO.Compression.ZipFile]::ExtractToDirectory($file,$kit)
function Get-GameKitId {
    $json=dotnet "$kit/bin/Cosmic.Tools/release/Cosmic.Tools.dll" --engine-info
    if ($LASTEXITCODE) {throw 'Invalid installation.'}
    $description=$json | ConvertFrom-Json
    if ($description.status -ne 'verified') {throw 'Expected matched Studio products.'}
    return $description.installation.contentId
}
$id=Get-GameKitId
function Invoke-GameCheck([string]$Name,[scriptblock]$Operation,[scriptblock]$Inputs) {
    if ($Name -notin $Game) {return}
    Write-Host ("{0,6:N1}s  {1}" -f $clock.Elapsed.TotalSeconds,$Name)
    $log="$dest/Logs/$Name.log"
    $problem=$null
    $watch=[Diagnostics.Stopwatch]::StartNew()
    $status='Passed'
    try {
        if ($Inputs) {
            try { & $Inputs *> $log }
            catch [System.Management.Automation.ItemNotFoundException],[IO.FileNotFoundException],[IO.DirectoryNotFoundException] {
                $status='Untested'
                $problem=$_.Exception.Message
                Write-Host "$Name untested. $problem"
                Set-Content -LiteralPath $log -Value $problem -Encoding utf8
            }
        }
        if ($status -ne 'Untested') { & $Operation *>> $log }
    }
    catch {
        $status='Failed'
        $problem=$_.Exception.Message
        $issues.Add("$Name · $problem")
        if (Test-Path -LiteralPath $log) {Get-Content -LiteralPath $log -Tail 10|Write-Host}
        Write-Host "$Name · $problem"
    }
    $events.Add([pscustomobject]@{stage=$Name;status=$status;passed=$status -eq 'Passed';issue=$problem;seconds=$watch.Elapsed.TotalSeconds
        freeBytes=$drive.AvailableFreeSpace;log=$log})
    $events.ToArray() | ConvertTo-Json -AsArray | Set-Content -LiteralPath "$dest/Stages.json" -Encoding utf8
}
function Confirm-GameExit([string]$Label) {
    if ($LASTEXITCODE -ne 0) {throw "$Label returned $LASTEXITCODE."}
}
function Save-GameConfig([string]$Name,[string]$Json) {
    $server=($Json | ConvertFrom-Json).mcpServers.cosmic
    if ($server.command -ne 'dotnet' -or [IO.Path]::GetFullPath($server.args[0]) -ne $orbit -or
        $server.args -notcontains '--stdio') {throw 'The launcher selected a different host.'}
    if (!(Test-Path -LiteralPath "$dest/$Name.json")) {
        Set-Content -LiteralPath "$dest/$Name.json" -Value $Json -Encoding utf8
    }
}
foreach ($sample in 'Orbit','Relay','Meridian','MarbleRack','Switchyard') {
    Invoke-GameCheck $sample {
        if ($sample -eq 'Switchyard') {
            # Switchyard ships separately with its own native dependency.
            if ($SwitchyardArchive) {
                [IO.Compression.ZipFile]::ExtractToDirectory((Get-Item -LiteralPath $SwitchyardArchive).FullName,"$dest/Yard")
                $yard="$dest/Yard/Switchyard"
                $scripts="$yard/Compiled/Switchyard.Game.dll"
                if ((Get-FileHash "$dest/Yard/bin/Cosmic.Player/release/Cosmic.dll").Hash -ne
                    (Get-FileHash "$kit/bin/Cosmic.Studio/release/Cosmic.dll").Hash) {throw 'Switchyard API mismatch.'}
            } else {
                $yard="$root/Samples/Games/Switchyard"
                $scripts="$bin/Switchyard.Game/release/Switchyard.Game.dll"
            }
            $arguments=@($orbit,'--scene',"$yard/Assets/Game.scene.json",'--library',"$yard/Assets/Game.library.json",
                '--scripts',$scripts,'--reload-scripts','--cache',$cache,'--stdio','--save-directory',[IO.Path]::GetFullPath("$dest/Switchyard"))
            $json=@{mcpServers=@{cosmic=@{command='dotnet';args=$arguments}}} | ConvertTo-Json -Depth 5
        } else {
            $project=@{}
            if ($sample -eq 'Meridian') { $project.Meridian=$true }
            if ($sample -in 'Relay','MarbleRack') {
                $project.GameDirectory="$kit/$sample"
                $project.Catalog="$kit/Game/Orbit.assets.json"
                if ($sample -eq 'MarbleRack') { $project.Scene="$kit/MarbleRack/Game.scene.json" }
            }
            & $launcher @project -BuildOnly
            Confirm-GameExit "$sample build"
            $json=& $launcher @project -Studio -McpConfig -AllowCopies -ReloadScripts -StudioCache $cache
        }
        Save-GameConfig $sample ($json -join [Environment]::NewLine)
        & $checks --kit "$dest/$sample.json" "$dest/$sample" $sample
        Confirm-GameExit 'Studio client'
        $proof="$dest/$sample"
        foreach ($capture in 'Initial.png','Orbit.png','Play.png','Replay.png','Reopened.png','Review/Studio.png') {
            if (![IO.File]::Exists("$proof/$capture")) {throw "Missing $capture"}
        }
    }
}
foreach ($sample in 'Highline','Moonwake') {
    Invoke-GameCheck $sample {
        & "$root/Tools/TestGameTemplate.ps1" -Kit $kit -Checks $checks -OutputDirectory $dest -Template $sample
        Confirm-GameExit "$sample template"
        Save-GameConfig $sample (Get-Content -LiteralPath "$dest/$sample.json" -Raw)
    }
}
Invoke-GameCheck Balance {
    $gamePath="$dest/Balance & Θ"
    & "$kit/NewGame.ps1" -Template Balance -Destination $gamePath -Name Balance | Out-Null
    $json=& $launcher -Studio -McpConfig -TrustedProject $gamePath -StudioCache $cache
    Save-GameConfig Balance ($json -join [Environment]::NewLine)
    & $checks --balance-kit "$dest/Balance.json" "$dest/Balance"
    Confirm-GameExit 'Balance client'
    $published="$dest/Balance player"
    $receipt=& "$kit/ExportGame.ps1" -TrustedProject $gamePath -Destination $published
    $receipt | ConvertTo-Json | Set-Content -LiteralPath "$dest/Balance/Build.json" -Encoding utf8
    if (!$receipt.Packed -or !$receipt.Physics -or
        (Get-FileHash -LiteralPath "$published/Game.cosmicbuild").Hash -ne $receipt.Manifest) {throw 'Invalid Balance export.'}
    $expected=Get-Content -LiteralPath "$dest/Balance/Run.json" -Raw | ConvertFrom-Json
    $log="$dest/Balance/Player.log"
    & "$published/Play.exe" --replay "$dest/Balance/Run.creplay" --verify --validation --diagnostics --size 1920x1080 --pipeline-cache $cache --capture "$dest/Balance/Standalone.png" *> $log
    Confirm-GameExit 'Balance standalone'
    $content=Get-Content -LiteralPath $log -Raw
    foreach ($line in "world=$($expected.World)","world matrices at tick $($expected.Ticks)",'Validation errors: 0','droppedTicks=0') {
        if (!$content.Contains($line) -or $content.Contains('VUID-')) {throw "Balance verification failed checking $line"}
    }
    & "$root/Tools/TestStationSaves.ps1" -Player "$published/Play.exe" -Pilot "$dest/Balance" -OutputDirectory "$dest/Balance/Checkpoints" -Cache $cache
    Confirm-GameExit 'Balance saves'
}
Invoke-GameCheck Sunspire {
    $legacy="$dest/Legacy"
    & "$root/Tests/PriorGames.ps1" -TrustedHistory $TrustedHistory -TrustedKit $kit -OutputDirectory $legacy
    Confirm-GameExit 'Preserved games and private exports'
    $original=Get-FileHash -LiteralPath "$legacy/Sunspire/Assets/Game.scene.json","$legacy/Sunspire/Game.cosmicproject","$legacy/Sunspire/Game.csproj"
    # StudioRun confines game, source and results to one disposable trial.
    python -B "$legacy/Checks/StudioRun.py" $orbit "$legacy/Sunspire/Game.cosmicproject" "$legacy/west" "$legacy/OrbitReview" 86eb81680d9bf89f
    Confirm-GameExit 'Sunspire MCP'
    # Keep an exact check against the preserved renderer output, independent
    # of the PNG codec. Separate sessions of this kit must also match bytes.
    $reference=Join-Path $TrustedHistory 'core270/Run4/Review1'
    dotnet $compare --compare-frames $reference "$legacy/OrbitReview" "$dest/Sunspire.json"
    Confirm-GameExit 'Sunspire image comparison'
    $images=@(Get-Content -LiteralPath "$dest/Sunspire.json" -Raw | ConvertFrom-Json)
    if ($images.Count -ne 14 -or @($images | Where-Object different -ne 0).Count) {
        throw 'Sunspire requires exact RGB equality for every archived frame.'
    }
    foreach ($image in $images) {
        $leaf=[IO.Path]::GetFileName($image.b)
        if ((Get-FileHash -LiteralPath "$legacy/Review/$leaf").Hash -cne
            (Get-FileHash -LiteralPath "$legacy/OrbitReview/$leaf").Hash) {
            throw "Repeated Sunspire capture changed at $leaf"
        }
    }
    foreach ($inputFile in $original) {
        if ((Get-FileHash -LiteralPath $inputFile.Path).Hash -ne $inputFile.Hash) {throw "Changed $($inputFile.Path)"}
    }
    if (Test-Path -LiteralPath "$legacy/Sunspire/Game.cosmicversion") {throw 'Sunspire was silently pinned.'}
} -Inputs {
    if (!$TrustedHistory) {
        throw [IO.FileNotFoundException]::new('Sunspire and historical Moonwake require -TrustedHistory with the preserved fixtures.')
    }
    $inventory=& "$root/Tests/PriorGames.ps1" -TrustedHistory $TrustedHistory -CheckOnly
    $inventory | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath "$dest/HistoricalInputs.json" -Encoding utf8
}
if ((Get-GameKitId) -cne $id) {$issues.Add('Studio installation changed.')}
$size=(Get-ChildItem -LiteralPath $dest -Recurse -File | Measure-Object -Property Length -Sum).Sum
$skipped=@($all|Where-Object {$_ -notin $Game}|ForEach-Object {
    [pscustomobject]@{game=$_;status='Untested';reason=if ($_ -eq 'Sunspire' -and !$TrustedHistory) {
        'Trusted historical fixtures were omitted. Historical Moonwake and Sunspire remain untested.'
    } else {'Outside selected games.'}}
})
$unavailable=@($events | Where-Object status -eq 'Untested')
$skipped+=@($unavailable | ForEach-Object { [pscustomobject]@{game=$_.stage;status=$_.status;reason=$_.issue} })
if ($events.Count -ne $Game.Count) { $issues.Add('Missing a requested game check.') }
$historical=$events|Where-Object stage -eq 'Sunspire'
$summary=[pscustomobject]@{status=if ($issues.Count) {'Failed'} elseif ($skipped.Count) {'Partial'} else {'Passed'}
    kit=$id;archiveSha256=(Get-FileHash -LiteralPath $file).Hash;seconds=$clock.Elapsed.TotalSeconds
    games=$events.Count-$unavailable.Count;passed=@($events|Where-Object passed).Count;requested=$Game;untested=$skipped
    historical=if (!$historical) {'Untested'} else {$historical.status}
    issues=$issues.ToArray();bytes=$size;freeBefore=$start;freeAfter=$drive.AvailableFreeSpace}
$summary | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath "$dest/Summary.json" -Encoding utf8
$summary
if ($issues.Count -or $unavailable.Count) {throw "Review $dest/Summary.json"}
