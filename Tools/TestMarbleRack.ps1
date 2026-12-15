# Run the supplied project as an author would. Require equivalent first
# and later placements and check an actual recording in a second process.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Kit,
    [Parameter(Mandatory)] [string] $Checks,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [switch] $Player
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath $Kit).FullName
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$script = "$root\Project.ps1"
$client = (Get-Item -LiteralPath $Checks).FullName
$game = @{
    GameDirectory = "$root\MarbleRack"
    Catalog = "$root\Game\Orbit.assets.json"
    Scene = "$root\MarbleRack\Game.scene.json"
}
$files = $game.Scene,$game.Catalog,"$root\MarbleRack\Rack.cs","$root\MarbleRack\Game.csproj"
$before = Get-FileHash -LiteralPath $files
& $script @game -BuildOnly
$views = @{}
foreach ($tick in 1,56,180,181,236,360,361,36000) {
    $timing = if ($tick -eq 36000) { @{TickProfile='phases';TickCsv="$out\Project.csv"} } else { @{} }
    $reply = & $script @game @timing -Observe -ObjectId 1 -Component 7120 -Ticks $tick
    $reply | Set-Content -LiteralPath "$out\$tick.json" -Encoding utf8
    $state = $reply | ConvertFrom-Json
    $fields = @{}
    foreach ($field in $state.fields) { $fields.Add($field.name,$field.value) }
    $changes = if ($tick -eq 1) { 1 } elseif ($tick % 180 -eq 1) { 2 } else { 0 }
    if ($state.id -cne '1' -or $state.script -cne '7120' -or !$state.state.playing -or
        [int]$state.state.tick -ne $tick -or $fields.Count -ne 4 -or
        $fields.Turns.integer -ne [Math]::Ceiling($tick/180.0) -or
        $fields.Stored.integer -ne 1 -or $fields.Changes.integer -ne $changes) {
        throw "Unexpected rack state at tick $tick"
    }
    $views[$tick] = $fields.Moving.vector
}
if ($views[1][0] -ge -1.8 -or $views[56][1] -lt 1.3 -or
    $views[180][0] -lt 0.8 -or [Math]::Abs($views[180][1]-0.28) -gt 0.001) {
    throw 'The first marble did not complete its arc.'
}
foreach ($tick in 1,56,180) {
    $a = $views[$tick]
    $b = $views[($tick+180)]
    if ($a[0] -ne -$b[0] -or $a[1] -ne $b[1] -or $a[2] -ne 0 -or $b[2] -ne 0) {
        throw "The flight at tick $tick was asymmetric."
    }
}
foreach ($i in 0..2) {
    if ($views[1][$i] -ne $views[361][$i] -or $views[360][$i] -ne $views[36000][$i]) {
        throw 'A retired marble retained motion or drifted at reuse.'
    }
}
Write-Host 'Both marbles repeated their motion after 200 turns.'
& $script @game -McpConfig | Set-Content -LiteralPath "$out\Mcp.json" -Encoding utf8
dotnet $client --rack-agent "$out\Mcp.json"
if ($LASTEXITCODE) { throw 'Marble Rack client failed.' }
$history = @(Import-Csv -LiteralPath "$out\Project.csv")
if ($history.Count -ne 2048 -or $history[0].Sequence -ne '33953' -or $history[-1].Tick -ne '36000' -or
    $history[0].Mode -ne 'Phases' -or $history[-1].Suspended -ne '1' -or
    @($history | Where-Object { $_.ManagedBytes -ne '0' -or $_.FailedStage -ne 'Complete' }).Count -ne 0) {
    throw 'The CLI did not retain the last 2,048 fixed ticks.'
}
if ($Player) {
    $program = "$root\bin\Cosmic.Player\release\Cosmic.Player.exe"
    $options = @('--scene',$game.Scene,'--catalog',$game.Catalog,'--scripts',"$root\MarbleRack\bin\Release\net10.0\Game.dll",
                 '--pipeline-cache',"$out\Cache",'--size','1280x720','--verify','--diagnostics','--validation')
    $runs = foreach ($pass in 'Recorded','Replayed') {
        $mode = if ($pass -eq 'Recorded') { @('--frames','59','--record',"$out\Flight.creplay") }
                else { @('--replay',"$out\Flight.creplay",'--profile','scripts','--profile-csv',"$out\Replay.csv") }
        $log = "$out\$pass.log"
        $image = "$out\$pass.png"
        & $program @options @mode --capture $image *> $log
        $code = $LASTEXITCODE
        $content = Get-Content -LiteralPath $log -Raw
        if ($code -or $content.Contains('VUID-') -or !$content.Contains('Validation errors: 0') -or
            !$content.Contains('Managed fixed callback bytes=0') -or !$content.Contains('ticks=236 ') -or
            $content -notmatch 'world=([a-f0-9]{16})') {
            throw "$pass failed. Inspect $log"
        }
        [pscustomobject]@{Pass=$pass;World=$Matches[1];Image=(Get-FileHash -LiteralPath $image).Hash}
    }
    $runs | Export-Csv -NoTypeInformation -LiteralPath "$out\Views.csv"
    if ($runs.Count -ne 2 -or $runs[0].World -cne $runs[1].World -or $runs[0].Image -cne $runs[1].Image) {
        throw 'Replaying the rack changed the final scene or image.'
    }
    $timing = @(Import-Csv -LiteralPath "$out\Replay.csv")
    if ($timing.Count -ne 236 -or $timing[0].Tick -ne '1' -or $timing[-1].Sequence -ne '236' -or
        $timing[0].MembershipChanges -ne '1' -or $timing[180].MembershipChanges -ne '2' -or
        @($timing | Where-Object {
            $_.CosmicTickProfile -ne '1' -or $_.Mode -ne 'Scripts' -or $_.Simulated -ne '1' -or
            $_.ManagedBytes -ne '0' -or $_.SlowObject -eq '0' -or $_.Suspended -ne '1' -or
            $_.FailedStage -ne 'Complete' -or
            [long]$_.TotalNs -ne ([long]$_.PrepareNs+[long]$_.DispatchNs+[long]$_.CommitNs+[long]$_.CheckpointNs)
        }).Count -ne 0) {
        throw 'Player tick costs lost a suspended body, a transition or callback identity.'
    }
    Write-Host "Marble Rack matched at tick 236 with world $($runs[0].World)"
}
if (Compare-Object $before (Get-FileHash -LiteralPath $files) -Property Path,Hash) {
    throw 'The rack check changed a source file.'
}
