[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Program,
    [Parameter(Mandatory)][string]$Series,
    [Parameter(Mandatory)][string]$Output,
    [ValidateRange(1,10000)][int]$Ticks = 240,
    [ValidateRange(0,64)][int]$Repeats = 0
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$exe = (Get-Item -LiteralPath $Program).FullName
$source = (Get-Item -LiteralPath $Series).FullName
$rows = @(Import-Csv -LiteralPath (Join-Path $source 'Checkpoints.csv'))
if ($rows.Count -ne 4) { throw 'Expected one legacy checkpoint for each gameplay schedule' }
$out = (New-Item -ItemType Directory -Path $Output).FullName
function Assert-Checkpoint([string]$Path, [string]$Hash) {
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Hash) {
        throw "Checkpoint changed at $Path"
    }
}
function Invoke-Study([string]$Path, [string]$Name, [string[]]$Arguments) {
    Push-Location -LiteralPath $Path
    try {
        $messages = & $exe @Arguments 2>&1
        $code = $LASTEXITCODE
        $messages | Set-Content -LiteralPath $Name -Encoding utf8
        if ($code -ne 0) { throw "Save study failed in $Path ($code) $messages" }
    }
    finally { Pop-Location }
}
$receipts = foreach ($case in 'dense','sparse','variants','churn') {
    $record = @($rows | Where-Object { $_.Scenario -ceq $case })
    if ($record.Count -ne 1 -or $record[0].Directory -cnotmatch '^[a-z0-9_-]+$') {
        throw "Missing or invalid directory for $case"
    }
    $original = Join-Path (Join-Path $source $record[0].Directory) 'Checkpoint.scene.json'
    $legacy = $record[0].SHA256
    Assert-Checkpoint $original $legacy
    $folder = (New-Item -ItemType Directory -Path (Join-Path $out $case)).FullName
    $previous = Join-Path $folder 'Previous.scene.json'
    Copy-Item -LiteralPath $original -Destination $previous
    Assert-Checkpoint $previous $legacy
    Invoke-Study $folder 'Migrate.log' @('--migrate',$case)
    $migrated = Join-Path $folder 'Migrated.csave'
    $current = (Get-FileHash -LiteralPath $migrated -Algorithm SHA256).Hash
    if ($Repeats) { Invoke-Study $folder 'Profile.log' @('--measure',$case,$Repeats) }
    $expected = $null
    foreach ($backend in 'pools','pools4','shared','shared4','indexed','indexed4') {
        $work = (New-Item -ItemType Directory -Path (Join-Path $folder $backend)).FullName
        $start = Join-Path $work 'Migrated.csave'
        Copy-Item -LiteralPath $migrated -Destination $start
        Assert-Checkpoint $start $current
        Invoke-Study $work 'Continue.log' @('--resume',$case,$backend,$Ticks)
        Assert-Checkpoint $start $current
        $continued = (Get-FileHash -LiteralPath (Join-Path $work 'After.csave') -Algorithm SHA256).Hash
        if ($expected -and $continued -ne $expected) { throw "Continuation mismatch in $case on $backend" }
        $expected = $continued
        [pscustomobject]@{
            Scenario = $case
            Backend = $backend
            LegacyBytes = (Get-Item -LiteralPath $original).Length
            CurrentBytes = (Get-Item -LiteralPath $migrated).Length
            Ticks = $Ticks
            Legacy = $legacy
            Migrated = $current
            Continued = $continued
        }
    }
    Assert-Checkpoint $original $legacy
    Assert-Checkpoint $previous $legacy
    Assert-Checkpoint $migrated $current
    Write-Host "Verified $case on all six backends at +$Ticks ticks"
}
$receipts | Export-Csv -LiteralPath (Join-Path $out 'Continuations.csv') -NoTypeInformation -Encoding utf8
