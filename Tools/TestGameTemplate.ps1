# Drive a generated game through Studio, then export the project to
# a separate Windows player and replay both author input and the recording.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Kit,
    [Parameter(Mandatory)] [string] $Checks,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [Parameter(Mandatory)] [ValidateSet('Highline','Moonwake')] [string] $Template
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath $Kit).FullName
$out = (Get-Item -LiteralPath $OutputDirectory).FullName
$studio = (Get-Item -LiteralPath $Checks).FullName
$game = Join-Path $out ($Template + ' & ' + [char]0x03a9)
$mode = '--' + $Template.ToLowerInvariant() + '-kit'
$bodies = if ($Template -eq 'Moonwake') { 5 } else { 19 }
$settings = Join-Path $out "$Template.json"
$proof = Join-Path $out $Template
$player = Join-Path $out "$Template player"
$report = & "$root\NewGame.ps1" -Template $Template -Name $Template -Destination $game
if ($report.file -ne (Join-Path $game 'Game.cosmicproject')) { throw 'Unexpected game project.' }
& "$root\Project.ps1" -Studio -TrustedProject $game -McpConfig -StudioCache "$out\StudioCache" | Set-Content -LiteralPath $settings -Encoding utf8
& $studio $mode $settings $proof
if ($LASTEXITCODE) { throw "The packaged $Template project and editor disagreed." }
$shipment = & "$root\ExportGame.ps1" -TrustedProject $game -Destination $player
if (!$shipment.Packed -or !$shipment.Physics) { throw "$Template requires a packed game and physics." }
$shipment | ConvertTo-Json | Set-Content -LiteralPath "$proof\Build.json" -Encoding utf8NoBOM
$expected = Get-Content -LiteralPath "$proof\Run.json" -Raw | ConvertFrom-Json
if ($expected.Ticks % 4 -or (Get-FileHash -LiteralPath "$player\Game.cosmicbuild").Hash -ne $shipment.Manifest) {
    throw "$Template player manifest or input length differs."
}
$record = Join-Path $proof 'Player.creplay'
$timeline = Join-Path $proof 'Player.csv'
$base = @('--verify','--validation','--diagnostics','--size','1280x720','--pipeline-cache',"$out\StudioCache")
foreach ($pass in 'Standalone','Playback','Recorded') {
    $log = Join-Path $proof "$pass.log"
    $options = if ($pass -eq 'Standalone') {
        @('--input',"$proof\Input.json",'--frames',($expected.Ticks/4),'--record',$record)
    } elseif ($pass -eq 'Playback') {
        @('--replay',"$proof\Run.creplay",'--profile','scripts','--profile-csv',$timeline)
    } else {
        @('--replay',$record)
    }
    & "$player\Play.exe" @base @options --capture "$proof\$pass.png" 2>&1 | Out-File -LiteralPath $log -Encoding utf8
    if ($LASTEXITCODE -or (Select-String -LiteralPath $log -SimpleMatch 'VUID-' -Quiet)) {
        throw "The $Template player failed. Check $log"
    }
    foreach ($line in "world=$($expected.World)","world matrices at tick $($expected.Ticks)",
                       'Managed fixed callback bytes=0','Validation errors: 0','droppedTicks=0') {
        if (!(Select-String -LiteralPath $log -SimpleMatch $line -Quiet)) {
            throw "Expected $line in $log"
        }
    }
}
# The Player recording includes build provenance and intermediate state checks.
# The pilot covers the same inputs without those export-specific fields.
& $studio --compare-sample-input $player "$proof\Run.creplay" $record
if ($LASTEXITCODE) {throw "$Template replay inputs or expected worlds differ."}
foreach ($pair in @(@('Standalone.png','Recorded.png'),@('Standalone.png','Playback.png'))) {
    $a = (Get-FileHash -LiteralPath (Join-Path $proof $pair[0])).Hash
    $b = (Get-FileHash -LiteralPath (Join-Path $proof $pair[1])).Hash
    if ($a -ne $b) { throw "$Template files differ. Check $($pair[0]) and $($pair[1])." }
}
$rows = @(Import-Csv -LiteralPath $timeline)
if ($rows.Count -ne $expected.Ticks) { throw "Missing $Template timing samples." }
for ($i=0; $i -lt $rows.Count; ++$i) {
    $tick = $rows[$i]
    if ([int]$tick.Tick -ne $i+1 -or $tick.Mode -ne 'Scripts' -or $tick.FailedStage -ne 'Complete' -or
        [int]$tick.Bodies -ne $bodies -or [long]$tick.ManagedBytes -ne 0) { throw "$Template timing sample $i differs." }
}
if ($Template -eq 'Moonwake') {
    $transitions = ($rows | Measure-Object -Property MembershipChanges -Sum).Sum
    $events = ($rows | Measure-Object -Property ContactEvents -Sum).Sum
    if ($events -ne 36 -or $transitions -ne 36 -or [int]$rows[-1].Suspended -ne 4) {
        throw 'Expected eighteen activations, catches, retirements and exits.'
    }
    & "$PSScriptRoot\TestStationSaves.ps1" -Player "$player\Play.exe" -Pilot $proof `
        -OutputDirectory "$proof\Checkpoints" -Cache "$out\StudioCache" -Template Moonwake
    if ($LASTEXITCODE) {throw 'Moonwake checkpoint verification failed.'}
}
Write-Host "$Template player matched $($expected.Ticks) ticks, $($expected.Points.Count) observations and the Studio world."
