# Windows x64. Exercise the extracted Studio and native kits with private
# results, pipeline caches and save slots. No previous development tree required.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Runtime,
    [Parameter(Mandatory)] [string] $NativeKit,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $Python = 'python',
    [switch] $Record,
    [switch] $CompareReferenceImages,
    [switch] $Install
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$kit = (Get-Item -LiteralPath $Runtime).FullName
$sdk = (Get-Item -LiteralPath $NativeKit).FullName
$tools = "$kit\bin\Cosmic.Tools\release"
$studio = "$kit\bin\Cosmic.Studio\release\Cosmic.Studio.dll"
foreach ($path in $studio,"$tools\Cosmic.Tools.dll","$kit\Project.ps1","$kit\ExportGame.ps1","$kit\examples\Mica\Aster.py") {
    Get-Item -LiteralPath $path | Out-Null
}
Get-Command $Python,dotnet,cmake,ffmpeg | Out-Null
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new results directory.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$logs = (New-Item -ItemType Directory -Path "$out\Logs").FullName
$project = "$out\Editable\Starline"
$proof = (New-Item -ItemType Directory -Path "$out\Proof").FullName
$player = "$out\Candidate\Starline"
$checks = "$PSScriptRoot\Checks"
$strict = @()
if ($CompareReferenceImages) { $strict += '--compare-images' }

function Invoke-StarlineCheck([string] $Name, [scriptblock] $Run) {
    $log = Join-Path $logs "$Name.log"
    Write-Host "Checking $Name"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    try {
        & $Run *> $log
        if ($LASTEXITCODE) { throw "Process exited with $LASTEXITCODE" }
    } catch {
        if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Tail 15 | Out-Host }
        throw "Starline $Name failed. Inspect $log. $_"
    }
    [pscustomobject]@{ Stage=$Name; Seconds=[Math]::Round($clock.Elapsed.TotalSeconds,2); Log="$Name.log" } |
        Export-Csv -LiteralPath "$out\Stages.csv" -NoTypeInformation -Append
}
function Invoke-StarlinePython {
    & $Python -B @args
    if ($LASTEXITCODE) { throw "Python check failed in $($args[0])" }
}

Invoke-StarlineCheck Prepare {
    & "$PSScriptRoot\Prepare.ps1" -Runtime $kit -OutputDirectory "$out\Authoring" -Python $Python -Install:$Install
    Invoke-StarlinePython "$checks\PackageProject.py" $kit "$out\Authoring\Starline" $out
}
# All checks below use the files in the newly extracted editable ZIP.
$checks = "$project\Checks"
Invoke-StarlineCheck Compile {
    & "$kit\Project.ps1" -GameDirectory $project -BuildOnly
    if ($LASTEXITCODE) { throw 'Game script build failed.' }
    dotnet build "$checks\StarlineChecks.csproj" --source $project -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false "-p:RuntimeBin=$tools" --artifacts-path "$out\Harness"
    if ($LASTEXITCODE) { throw 'Starline harness failed to build.' }
    foreach ($file in 'Cosmic.dll','CosmicNative.dll','CosmicPhysics.dll') {
        if ((Get-FileHash -LiteralPath "$tools\$file").Hash -ne
            (Get-FileHash -LiteralPath "$out\Harness\bin\StarlineChecks\release\$file").Hash) {
            throw "Mismatched $file in the Starline harness."
        }
    }
    cmake -S $checks -B "$out\Contact" -A x64 "-DCMAKE_PREFIX_PATH=$sdk" -DCMAKE_CONFIGURATION_TYPES=Release
    if ($LASTEXITCODE) { throw 'Contact check configuration failed.' }
    cmake --build "$out\Contact" --config Release --parallel 1
}
Invoke-StarlineCheck Checks {
    $paths = @()
    foreach ($route in 'clean','practice','late','resume','pause','miss','controls','arrival') {
        dotnet "$out\Harness\bin\StarlineChecks\release\StarlineChecks.dll" $project "$proof\$route" $route
        if ($LASTEXITCODE) { throw "Simulation failed on $route" }
        $paths += "$proof\$route\Motion.bin"
    }
    if ((Get-FileHash -LiteralPath "$proof\clean\Starline.creplay").Hash -ne
        (Get-FileHash -LiteralPath "$project\Starline.creplay").Hash) { throw 'Reference input changed.' }
    & "$out\Contact\Release\Contact.exe" "$project\Assets" @paths "$proof\arrival\Landings.bin"
}
foreach ($hostName in 'Headless','Studio') {
    $entry = if ($hostName -eq 'Studio') { $studio } else { "$tools\Cosmic.Tools.dll" }
    $folder = (New-Item -ItemType Directory -Path "$out\$hostName").FullName
    foreach ($route in 'clean','practice','pause','miss') {
        Invoke-StarlineCheck "$hostName-$route" {
            Invoke-StarlinePython "$checks\Studio.py" $entry "$project\Game.cosmicproject" "$proof\$route" "$folder\$route"
        }
    }
}
Invoke-StarlineCheck Editing {
    Invoke-StarlinePython "$checks\Edit.py" $studio $project "$out\Editing" --export-original
    & "$kit\ExportGame.ps1" -TrustedProject $project -Destination "$out\Player"
}
Invoke-StarlineCheck Assemblies {
    $receipt = Get-Content -LiteralPath "$out\Editing\Original\Build.json" -Raw | ConvertFrom-Json
    $repeat = Join-Path $project $receipt.directory
    & "$checks\Assemblies.ps1" -Project $project -Player "$out\Player" -RepeatPlayer $repeat
    Invoke-StarlinePython "$checks\Distribute.py" "$out\Player" $repeat "$out\Candidate"
}
Invoke-StarlineCheck Trace {
    Invoke-StarlinePython "$checks\Trace.py" $proof "$out\Studio" $player --compare "$out\Headless"
}
$playerCheck = "$checks\Player.py"
$cache = "$out\Pipeline"
Invoke-StarlineCheck Cold {
    Invoke-StarlinePython $playerCheck $player "$proof\clean" "$out\Cold" speed --size 1920x1080 --cache $cache
}
Invoke-StarlineCheck Runs {
    Invoke-StarlinePython $playerCheck $player "$proof\clean" "$out\Runs" preview tap direct replay auto split --cache $cache
}
Invoke-StarlineCheck Again {
    Invoke-StarlinePython $playerCheck $player "$proof\clean" "$out\Again" split --cache $cache
}
Invoke-StarlineCheck Performance {
    Invoke-StarlinePython $playerCheck $player "$proof\clean" "$out\Performance720" speed raster --cache $cache
    Invoke-StarlinePython $playerCheck $player "$proof\clean" "$out\Performance1080" speed raster --size 1920x1080 --cache $cache
}
Invoke-StarlineCheck Course {
    Invoke-StarlinePython "$checks\Course.py" $out @strict
}
Invoke-StarlineCheck StationFilm {
    Invoke-StarlinePython "$checks\PlayerProcess.py" "$out\StationFilm.usage.json" "$player\Play.exe" --replay "$out\Runs\Station\Controls.creplay" --film "$out\StationFilm" --film-fps 30 --size 1280x720 --validation --diagnostics --no-checkpoints --pipeline-cache $cache
}
Invoke-StarlineCheck StationAudit {
    Invoke-StarlinePython "$checks\Film.py" $out station
}
if ($Record) {
    # At most 6 GiB of PNGs plus audio, controls, manifest and filesystem
    # overhead. The short matching capture above is always checked first.
    $drive = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($out))
    if ($drive.AvailableFreeSpace -lt 7GB) { throw 'Insufficient space for the full recording.' }
    Invoke-StarlineCheck Film {
        Invoke-StarlinePython "$checks\PlayerProcess.py" "$out\Film.usage.json" "$player\Play.exe" --replay "$project\Starline.creplay" --film "$out\Film" --film-fps 60 --size 1920x1080 --film-images-mib 6144 --diagnostics --no-checkpoints --pipeline-cache $cache
    }
    Invoke-StarlineCheck FilmAudit {
        Invoke-StarlinePython "$checks\Film.py" $out game @strict
    }
}
Write-Host "Starline passed. See $out\Course.json and $out\Stages.csv"
