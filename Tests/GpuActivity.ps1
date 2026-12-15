# Offline reader fixtures, including a real Windows counter discontinuity.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$tool = Join-Path $PSScriptRoot '../Tools/TestGpuActivity.ps1'
$root = (New-Item -ItemType Directory -Force -Path 'GpuActivityFixture').FullName
$utc = '2026-12-14T00:12:'
'Sample,Build,Run,Frames,StartUtc,EndUtc',
"Marble,after,1,600,${utc}30Z,${utc}32Z" |
    Set-Content -LiteralPath "$root/runs.csv" -Encoding utf8
$header = 'Utc,Instances,Measured,Rendering,Cosmic3D,Other3D,Invalid'
$first = "${utc}30.500Z,1,1,1,99.658,1.487,0"
$reset = "${utc}31.000Z,1,1,1,347441010311168,1.223,0"
$last = "${utc}31.500Z,1,1,1,100.48,1.516,0"
function Test-CosmicCounterWindow([string[]]$Rows,[bool]$Pass) {
    $Rows | Set-Content -LiteralPath "$root/Activity.csv" -Encoding utf8
    try {
        & $tool -ActivityDirectory $root -ComparisonDirectory $root | Out-Null
        if (!$Pass) { throw 'Unexpected success validating a broken GPU recording' }
    } catch {
        if ($Pass -or $_.Exception.Message -notlike '*lacked Cosmic GPU readings*') { throw }
    }
    Import-Csv -LiteralPath "$root/Coverage.csv"
}
$old = Test-CosmicCounterWindow @($header,$first,$reset,$last) $true
if ($old.Rejected -ne '1' -or $old.Rendering -ne '2' -or $old.Samples -ne '3' -or
    [double]$old.MaxCosmic3D -ne 100.48 -or [double]$old.MaxGapMs -ne 1000) {
    throw 'Invalid read claimed GPU coverage or affected the measured peak'
}
$next = Test-CosmicCounterWindow @("$header,InvalidCosmic","$first,0","${utc}31Z,1,0,0,0,1.223,1,1","$last,0") $true
if ($next.Rejected -ne $old.Rejected -or $next.Rendering -ne $old.Rendering -or
    $next.MaxCosmic3D -ne $old.MaxCosmic3D -or $next.MaxGapMs -ne $old.MaxGapMs) {
    throw 'The sampler and reader disagree about rejected readings'
}
foreach ($invalid in $reset,$reset.Replace('347441010311168','NaN'),$reset.Replace('347441010311168','0')) {
    $bad = Test-CosmicCounterWindow @($header,$invalid) $false
    if ($bad.Rejected -ne '1' -or [double]$bad.MaxGapMs -ne 2000) { throw 'Bad activity window' }
}
$concurrent = Test-CosmicCounterWindow @($header,$first,$reset.Replace('Z,1,','Z,2,'),$last) $false
if ($concurrent.MultipleGames -ne '1') { throw 'A rejected reading hid an overlapping game' }
Write-Host 'Valid readings, counter resets, lost coverage and concurrent games passed'
