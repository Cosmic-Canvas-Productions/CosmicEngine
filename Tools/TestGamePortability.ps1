# Rebuild from source, save and reopen the project, then check a private export.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$StudioChecks,
    [Parameter(Mandatory)][string]$Output,
    [ValidateSet('Orbit','Relay','Meridian','MarbleRack','Balance','Highline','Moonwake',IgnoreCase=$false)]
    [string[]]$Game=@('Orbit','Relay','Meridian','MarbleRack','Balance','Highline','Moonwake'),
    [switch]$Render
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new game portability evidence folder.' }
$null=[IO.Directory]::CreateDirectory($root)
$checks=(Get-Item -LiteralPath $StudioChecks).FullName
$repo=[IO.Path]::GetFullPath("$PSScriptRoot/..")

foreach ($name in $Game) {
    $proof=Join-Path $root $name
    & $checks --game-portability $repo $name $proof *> "$proof.log"
    if ($LASTEXITCODE) {
        Get-Content -LiteralPath "$proof.log" -Tail 16
        throw "$name failed authoring or packed gameplay checks. See $proof.log"
    }
    $expected=Get-Content -LiteralPath "$proof/Expected.json" -Raw | ConvertFrom-Json
    $build="$proof/Standalone"
    if ((Get-FileHash -LiteralPath "$build/Game.cosmicbuild").Hash -ne $expected.manifest) {
        throw "$name published a different game."
    }
    $player="$build/Play.exe"
    & $player --verify-build *> "$proof/Verify.log"
    if ($LASTEXITCODE) {throw "$name failed standalone verification. See $proof/Verify.log"}
    if ($Render) {
        $log="$proof/Playback.log"
        $timeline="$proof/Playback.csv"
        & $player --no-checkpoints --verify --validation --diagnostics --raster --mute --workers 2 --size 384x216 `
            --replay "$proof/Run.creplay" --profile scripts --profile-csv $timeline --pipeline-cache "$root/Cache" `
            --capture "$proof/Playback.png" *> $log
        $status=$LASTEXITCODE
        $text=Get-Content -LiteralPath $log -Raw
        if ($status -or !$text -or $text -match 'VUID-|Unhandled exception|Validation Error\b' -or
            $text -cnotmatch "(?m)^.+ frames=[0-9]+ ticks=$($expected.ticks) retries=0 droppedTicks=0 world=$($expected.world)\r?$" -or
            $text -cnotmatch "(?m)^Headless replay matched all $($expected.objects) world matrices at tick $($expected.ticks)\r?$" -or
            $text -cnotmatch '(?m)^Managed fixed callback bytes=0\r?$' -or
            $text -cnotmatch '(?m)^Validation errors: 0\r?$' -or
            !(Test-Path -LiteralPath "$proof/Playback.png" -PathType Leaf)) {
            Get-Content -LiteralPath $log -Tail 12
            throw "$name diverged in Play.exe. See $log"
        }
        $ticks=@(Import-Csv -LiteralPath $timeline)
        if ($ticks.Count -ne $expected.ticks) {throw "$name lost profile samples"}
        for($i=0;$i -lt $ticks.Count;++$i) {
            $tick=$ticks[$i]
            if ([int]$tick.Tick -ne $i+1 -or $tick.Mode -ne 'Scripts' -or $tick.FailedStage -ne 'Complete' -or
                [int]$tick.Bodies -ne $expected.bodies) {throw "$name has unexpected body or timing data at tick $($i+1)"}
        }
        if ($name -eq 'MarbleRack' -and ([int]$ticks[0].MembershipChanges -ne 1 -or
            [int]$ticks[180].MembershipChanges -ne 2 -or [int]$ticks[-1].Suspended -ne 1)) {
            throw 'The packaged marble rack changed its suspension pattern.'
        }
        if ($name -eq 'Moonwake' -and (($ticks | Measure-Object -Property ContactEvents -Sum).Sum -ne 36 -or
            ($ticks | Measure-Object -Property MembershipChanges -Sum).Sum -ne 36 -or [int]$ticks[-1].Suspended -ne 4)) {
            throw 'The new canal layout changed the catch or release count.'
        }
    }
    Write-Output "Verified $name. $($expected.ticks) ticks, $($expected.objects) objects, $($expected.bodies) live bodies."
}
