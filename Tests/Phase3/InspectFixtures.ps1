# Inventory local dependencies and existing verification records without
# running archived programs or crediting their results to a new build.
#requires -Version 7.4
[CmdletBinding()]
param(
    [string]$TrustedHistory,
    [string]$EvidenceRoot,
    [string]$SponzaSource,
    [string]$LanternFile,
    [string]$Report
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../..")
if (!$EvidenceRoot) { $EvidenceRoot="$root/out" }
if (!$SponzaSource) { $SponzaSource="$root/ArtExamples/main_sponza" }
if (!$LanternFile) { $LanternFile="$EvidenceRoot/Phase3/External/Lantern/Lantern.glb" }
$items=[Collections.Generic.List[object]]::new()
function Read-Record([string]$Relative) {
    $path=Join-Path $EvidenceRoot $Relative
    $provenance.Add($Relative,(Get-FileHash -LiteralPath $path).Hash)
    if ($Relative.EndsWith('.csv')) { return Import-Csv -LiteralPath $path }
    Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
}
function Add-Observation([string]$Name,[string]$Type,[scriptblock]$Inspect) {
    $provenance=[ordered]@{}
    $status=if ($Type -eq 'input') {'Available'} else {'Archived'}
    $reason=$null
    $data=$null
    try { $data=& $Inspect }
    catch [System.Management.Automation.ItemNotFoundException],[IO.FileNotFoundException],[IO.DirectoryNotFoundException] {
        $status='Untested'
        $reason=$_.Exception.Message
    }
    catch {
        $status='Failed'
        $reason=$_.Exception.Message
    }
    $items.Add([pscustomobject]@{name=$Name;type=$Type;status=$status;reason=$reason;data=$data;records=$provenance})
}
Add-Observation 'Lantern' input {
    $file=Get-Item -LiteralPath $LanternFile
    $sha=(Get-FileHash -LiteralPath $file.FullName).Hash
    if ($sha -cne 'A79458C4B02D695187A952F23A63B8BF278E7BC3D316A3C2A314F2D6974181F1') {
        throw 'Khronos Lantern.glb digest mismatch.'
    }
    [pscustomobject]@{path=$file.FullName;bytes=$file.Length;sha256=$sha}
}
Add-Observation 'Sponza 284' input {
    $dir=Get-Item -LiteralPath $SponzaSource
    $manifest="$root/Tools/Sponza284/Sources.csv"
    $files=@(Import-Csv -LiteralPath $manifest)
    foreach ($row in $files) {
        if (!(Test-Path -LiteralPath (Join-Path $dir.FullName $row.File) -PathType Leaf)) {
            throw [IO.FileNotFoundException]::new("Missing Sponza input $($row.File)")
        }
    }
    $null=& "$root/Tools/TestSponza284.ps1" -SourceDirectory $dir.FullName
    [pscustomobject]@{path=$dir.FullName;files=$files.Count;bytes=[long]($files | Measure-Object Bytes -Sum).Sum
        manifest=(Get-FileHash -LiteralPath $manifest).Hash}
}
Add-Observation 'Preserved Moonwake and Sunspire' input {
    if (!$TrustedHistory) { throw [IO.FileNotFoundException]::new('No trusted history supplied.') }
    $history=& "$root/Tests/PriorGames.ps1" -TrustedHistory $TrustedHistory -CheckOnly
    [pscustomobject]@{path=$history.source;files=$history.payload.Count;projectFiles=$history.projectFiles
        references=$history.references.Count;referenceImages=$history.referenceImages;manifest=$history.manifest}
}
Add-Observation 'Desktop Release' record {
    $cases=@(Read-Record 'Tests/RendererNative-4f4b47f/central-all-03-summary.csv')
    if (!$cases.Count -or @($cases.name | Sort-Object -Unique).Count -ne $cases.Count) {
        throw 'Missing or duplicate Desktop case names.'
    }
    $gpu=@($cases | Where-Object { 'gpu' -in ($_.labels -split ';') })
    $ref=@($cases | Where-Object { 'reference' -in ($_.labels -split ';') })
    $both=@($gpu | Where-Object { 'reference' -in ($_.labels -split ';') })
    [pscustomobject]@{cases=$cases.Count;reportedPassed=@($cases | Where-Object result -eq 'Passed').Count
        gpu=$gpu.Count;reference=$ref.Count;both=$both.Count}
}
Add-Observation 'Games' record {
    $record=Read-Record 'Phase3/SingleGamesFinal/Summary.json'
    $stages=@(Read-Record 'Phase3/SingleGamesFinal/Stages.json')
    if (!$stages.Count -or $stages.Count -ne $record.games -or
        @($stages.stage | Sort-Object -Unique).Count -ne $stages.Count -or
        (Compare-Object $stages.stage $record.requested -CaseSensitive)) {throw 'Inconsistent game records.'}
    [pscustomobject]@{kit=$record.kit;result=$record.status;games=$stages.stage
        reportedPassed=@($stages | Where-Object passed).Count}
}
Add-Observation 'Creators' record {
    $stages=@(Read-Record 'Phase3/ReleaseCreators/Stages.json')
    $comparison=Read-Record 'Phase3/ReleaseCreators/Match.json'
    $kit=Read-Record 'Phase3/ReleaseCreators/Installed/Verification/Matched.json'
    if ($kit.before -cne $kit.after -or !$stages.Count -or @($stages.stage | Sort-Object -Unique).Count -ne $stages.Count) {
        throw 'Missing creator stages, duplicate stages or changed installation.'
    }
    [pscustomobject]@{kit=$kit.before;archive=$kit.sha256;stages=$stages.Count
        zeroExit=@($stages | Where-Object exitCode -eq 0).Count;sameAuthoredData=$comparison.sameAuthoredData
        studioWorld=$comparison.studio.world;agentWorld=$comparison.agent.world}
}
Add-Observation 'Starline reference' record {
    $stages=@(Read-Record 'Phase3/SingleStarline/Stages.csv')
    $course=Read-Record 'Phase3/SingleStarline/Course.json'
    $film=Read-Record 'Phase3/SingleStarline/Film.json'
    if (!$stages.Count -or @($stages.Stage | Sort-Object -Unique).Count -ne $stages.Count) {
        throw 'Missing or duplicate Starline reference stages.'
    }
    [pscustomobject]@{stages=$stages.Count;updates=$course.totalUpdates;comparisons=$course.comparisons
        diskRestores=$course.diskRestores;frames=$film.frameCount;matchesReference=$film.matchesReferenceImages
        manifest=$film.manifest}
}
Add-Observation 'Starline session' record {
    $record=Read-Record 'Phase3/SingleStarlineSession/Summary.json'
    $stages=@(Read-Record 'Phase3/SingleStarlineSession/Stages.json')
    $routes=[ordered]@{}
    $frames=0
    foreach ($route in 'clean','pause','practice','miss') {
        $images=@(Read-Record "Phase3/SingleStarlineSession/$route.json")
        $routes[$route]=[pscustomobject]@{count=$images.Count;exact=@($images | Where-Object different -eq 0).Count}
        $frames+=$images.Count
    }
    if ($frames -ne $record.frames -or $stages.Count -ne $record.stages) {throw 'Inconsistent Starline session record.'}
    [pscustomobject]@{kit=$record.kit;archive=$record.archive;stages=$stages.Count;result=$record.status
        frames=$frames;routes=$routes}
}

$failed=@($items | Where-Object status -eq 'Failed')
$unavailable=@($items | Where-Object status -eq 'Untested')
$summary=[pscustomobject]@{
    status=if ($failed.Count) {'Failed'} elseif ($unavailable.Count) {'Incomplete'} else {'Inventoried'}
    executed=$false;evidenceRoot=[IO.Path]::GetFullPath($EvidenceRoot);items=$items.ToArray()
}
if ($Report) {
    $path=[IO.Path]::GetFullPath($Report)
    if (!$path.StartsWith("$root\out\",[StringComparison]::OrdinalIgnoreCase)) {throw 'Use a new report under out.'}
    $json=$summary | ConvertTo-Json -Depth 8
    $stream=[IO.File]::Open($path,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write)
    try { $stream.Write([Text.Encoding]::UTF8.GetBytes($json)) }
    finally { $stream.Dispose() }
}
$summary
if ($failed.Count) { throw ("Invalid inputs or records. "+($failed.name -join ', ')) }
