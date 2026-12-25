# Verify independently supplied art through the production converter,
# editable project, fresh-process cook and packed loader. Nothing from
# this corpus is required to build or run the engine.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string[]]$Models,
    [Parameter(Mandatory)][string]$Output,
    [ValidateRange(1,8)][int]$Workers=2
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
# Set-Location can change the caller's directory independently of the
# process directory used by .NET. Resolve once for both checks and writes.
$Output=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
if (Test-Path -LiteralPath $Output) { throw 'Choose a new corpus output folder.' }
if (!$Models.Length) { throw 'Provide at least one source file.' }
$inputs=foreach ($path in $Models) {
    $file=Get-Item -LiteralPath $path
    if ($file.PSIsContainer -or $file.Extension -notin '.gltf','.glb','.fbx','.obj') {
        throw "Expected a model file at $path"
    }
    $file
}
$root=[IO.Directory]::CreateDirectory($Output).FullName
# A build can be refreshed during a large run. Freeze the same standalone
# executable for all sources and record its digest next to the results.
$app=Join-Path $root 'CosmicImport.exe'
Copy-Item -LiteralPath $Importer -Destination $app
(Get-FileHash -LiteralPath $app).Hash | Set-Content -LiteralPath "$root/Importer.sha256"

function Invoke-CorpusStage([string]$Name,[string[]]$Arguments,[switch]$Conversion) {
    $log=Join-Path $folder "$Name.log"
    & $app @Arguments *> $log
    $code=$LASTEXITCODE
    $lines=Get-Content -LiteralPath $log -Raw
    if ($code -ne 0) {
        $message=Get-Content -LiteralPath $log -Tail 1
        throw "$Name failed ($code). $message"
    }
    if ($Conversion) {return}
    $digests=@([regex]::Matches($lines,'\bblake3=([a-f0-9]{64})\b') | ForEach-Object {$_.Groups[1].Value})
    if (!$digests.Length -or @($digests | Select-Object -Unique).Count -ne 1) {
        throw "$Name did not produce one consistent content digest."
    }
    $digests[0]
}

$index=0
$failures=0
foreach ($source in $inputs) {
    $index++
    $folder=[IO.Directory]::CreateDirectory((Join-Path $root "Case-$index")).FullName
    $path=$source.FullName
    $row=[ordered]@{Case=$index;Source=$path;Passed=$false;Digest='';Motion=$false;Error=''}
    try {
        $type=$source.Extension.ToLowerInvariant()
        if ($type -in '.fbx','.obj') {
            Invoke-CorpusStage 'Convert' @("convert-$($type.Substring(1))",$path,"$folder/Conversion") -Conversion
            $path=Join-Path $folder 'Conversion/Source.gltf'
        }
        $model=@('--model','89f0f7a76b5f48a1b9d1c9a6746d873d','55050bd5a77c4a08b2515b104a5d6ebb','Imported Model')
        $parallel=@('--workers',"$Workers")
        $row.Digest=Invoke-CorpusStage 'Import' (@('create',$path,"$folder/Project")+$model+$parallel)
        # Cook reopens the editable library, checks the packed copy and
        # validates matching motion data before publishing either output.
        $pack=Join-Path $folder 'Model.cpack'
        $motion=Join-Path $folder 'Model.crig'
        $cooked=Invoke-CorpusStage 'Cook' (@('cook',"$folder/Project/Game.library.json",$pack)+$parallel)
        $row.Motion=Test-Path -LiteralPath $motion -PathType Leaf
        $options=@('check',$pack)+$parallel
        if ($row.Motion) {$options+=@('--motion',$motion)}
        $reopened=Invoke-CorpusStage 'Packed' $options
        if ($row.Digest -ne $cooked -or $row.Digest -ne $reopened) {
            throw 'Content changed between import, cook and packed reopening.'
        }
        $row.Passed=$true
    } catch {
        $failures++
        $row.Error=$_.Exception.Message
        Write-Output "FAIL $index $($source.Name) $($row.Error)"
    }
    $row | ConvertTo-Json -Compress | Add-Content -LiteralPath "$root/Results.jsonl" -Encoding UTF8
}
Write-Output "Verified $($index-$failures) of $index models in $root."
if ($failures) {throw "$failures failing model(s). See Results.jsonl and the individual stage logs."}
