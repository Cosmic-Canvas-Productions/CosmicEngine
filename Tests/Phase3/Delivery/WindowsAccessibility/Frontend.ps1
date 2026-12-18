# Compatibility evidence. Make two new copies under out without any WPF host.
# Never modify an existing installation or change a project pin.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$StudioKit,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Name,
    [switch]$Launch
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$PSNativeCommandUseErrorActionPreference=$false
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$kit=(Get-Item -LiteralPath $StudioKit).FullName
$d="$root/out/Phase3/$Name"
if([IO.Path]::Exists($d)){throw 'Use a fresh folder'}
$null=New-Item $d -ItemType Directory
$env:DOTNET_CLI_HOME="$root/out/Cache/Home"
$env:NUGET_PACKAGES="$root/out/Cache/Packages"
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
function Read-HostReferences([string]$File) {
    $stream=[IO.File]::OpenRead($File)
    try{
        $pe=[Reflection.PortableExecutable.PEReader]::new($stream)
        try{
            $md=[Reflection.Metadata.PEReaderExtensions]::GetMetadataReader($pe)
            foreach($ref in $md.AssemblyReferences){$md.GetString($md.GetAssemblyReference($ref).Name)}
        }finally{$pe.Dispose()}
    }finally{$stream.Dispose()}
}
function Copy-CheckedFile([string]$Relative,[string]$Target,[string]$Hash) {
    if([IO.Path]::IsPathRooted($Relative) -or $Relative -match '(^|[\\/])\.\.?([\\/]|$)|:'){throw 'Invalid entry'}
    $file=[IO.Path]::GetFullPath("$Target/$Relative")
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file))
    [IO.File]::Copy("$kit/$Relative",$file)
    if((Get-FileHash -LiteralPath $file).Hash -cne $Hash){throw "Changed $Relative"}
}
$tool="$kit/bin/Cosmic.Tools/release/Cosmic.Tools.dll"
$full=dotnet $tool --engine-info|ConvertFrom-Json
$manifest=Get-Content -LiteralPath "$kit/CosmicStudio.json" -Raw|ConvertFrom-Json
if($LASTEXITCODE -or $full.status -ne 'verified' -or $manifest.contentId -cne $full.installation.contentId){throw 'Use a verified kit.'}
$graph=dotnet msbuild "$root/Studio/Orbit/Cosmic.Orbit.csproj" -nologo -p:Configuration=Release '-getItem:Compile,ProjectReference' '-getProperty:TargetFramework,UseWPF' |ConvertFrom-Json
if($LASTEXITCODE -or $graph.Properties.UseWPF -eq 'true'){throw 'Check .NET framework selection.'}
$shared=@($graph.Items.Compile|Where-Object {$_.FullPath -like "$root\Studio\Editor\*"}|ForEach-Object {[IO.Path]::GetFileName($_.FullPath)}|Sort-Object)
$refs=@($graph.Items.ProjectReference|ForEach-Object {[IO.Path]::GetFileName($_.FullPath)}|Sort-Object)
if('Cosmic.Studio.csproj' -in $refs){throw 'A WPF project reference exists.'}
$orbit='bin/Cosmic.Orbit/release'
$wpf='bin/Cosmic.Studio/release'
$desktop=Get-Content -LiteralPath "$kit/$orbit/Cosmic.Studio.runtimeconfig.json" -Raw|ConvertFrom-Json
$legacy=Get-Content -LiteralPath "$kit/$wpf/Cosmic.Studio.runtimeconfig.json" -Raw|ConvertFrom-Json
$runtime=$desktop.runtimeOptions.framework.name
$both=$legacy.runtimeOptions.frameworks.name
$direct=@(Read-HostReferences "$kit/$orbit/Cosmic.Studio.dll"|Sort-Object)
$old=@(Read-HostReferences "$kit/$wpf/Cosmic.Studio.dll"|Sort-Object)
if($runtime -ne 'Microsoft.NETCore.App' -or 'Microsoft.WindowsDesktop.App' -notin $both -or
    'PresentationFramework' -in $direct -or 'PresentationFramework' -notin $old -or 'Avalonia.Controls' -notin $direct){
    throw 'Check desktop references'
}
$omitted=@($manifest.files | Where-Object {$_.path.StartsWith("$wpf/")})
$independent=@($manifest.files | Where-Object {$_.path.StartsWith("$orbit/")})
if(!$omitted.Count -or !$independent.Count){throw 'Expected a dual host kit'}
$partial="$d/Partial"
$solo="$d/Loose"
foreach($file in $manifest.files){
    if(!$file.path.StartsWith("$wpf/")){Copy-CheckedFile $file.path $partial $file.sha256}
}
Copy-CheckedFile 'CosmicStudio.json' $partial (Get-FileHash -LiteralPath "$kit/CosmicStudio.json").Hash
$reject=dotnet $tool --engine-info --kit $partial |ConvertFrom-Json
$exit=$LASTEXITCODE
$reject|ConvertTo-Json -Depth 7|Set-Content "$d/Incomplete.json" -Encoding utf8
if($exit -ne 2 -or $reject.status -ne 'invalid'){throw 'Changed installation incorrectly validated.'}
$report=[ordered]@{
    installation=$manifest.contentId
    target=$graph.Properties.TargetFramework
    references=$refs;sharedSource=$shared
    avalonia=[ordered]@{runtime=$runtime;direct=$direct;entries=$independent.Count}
    wpf=[ordered]@{runtime=$both;direct=$old;entries=$omitted.Count}
    incompleteKit=[ordered]@{filesOmitted=$omitted.Count;result=$reject.status;exitCode=$exit}
    launched=$false
}
if($Launch){
    foreach($file in $independent){Copy-CheckedFile $file.path $solo $file.sha256}
    $sample=(Get-Item -LiteralPath "$kit/Meridian").FullName
    foreach($source in Get-ChildItem -LiteralPath $sample -Recurse -File -Force){
        $path=[IO.Path]::GetRelativePath($kit,$source.FullName)
        Copy-CheckedFile $path $solo (Get-FileHash -LiteralPath $source.FullName).Hash
    }
    if([IO.Path]::Exists("$solo/bin/Cosmic.Studio") -or @(Get-ChildItem -LiteralPath "$solo/bin" -Directory).Count -ne 1){
        throw 'Unexpected sibling'
    }
    $start=[Diagnostics.ProcessStartInfo]::new("$solo/$orbit/Cosmic.Studio.exe")
    $start.WorkingDirectory=$solo
    $start.UseShellExecute=$false
    $start.CreateNoWindow=$true
    $start.RedirectStandardError=$true
    foreach($a in @('--scene',"$solo/Meridian/Assets/Game.scene.json",'--library',"$solo/Meridian/Assets/Game.library.json",
        '--scripts',"$solo/Meridian/Compiled/Meridian.dll",'--reload-scripts','--save-directory',"$d/Scenes",
        '--cache',"$d/Cache",'--profile',"$d/Separate profile",'--no-user-packages','--validation','--raster','--check',"$d/Window")){
        $start.ArgumentList.Add($a)
    }
    $null=[IO.Directory]::CreateDirectory("$d/Scenes")
    . "$PSScriptRoot/CoreRuntime.ps1"
    $baseRuntime=New-BaseRuntime $d
    Set-BaseRuntime $start $baseRuntime
    $proc=[Diagnostics.Process]::Start($start)
    try{
        $log=$proc.StandardError.ReadToEndAsync()
        $observation=Wait-BaseRuntime $proc $baseRuntime
        $log.Result|Set-Content -LiteralPath "$d/Studio.log" -Encoding utf8
        if($proc.ExitCode -or !(Test-Path -LiteralPath "$d/Window/Studio.png") -or !$log.Result.Contains('22 objects')){
            throw 'Check loose sample Studio.log'
        }
        if(!$observation.core -or $observation.global.Count -or $observation.desktop.Count){
            throw 'Unexpected desktop dependency or runtime location. Check Modules.txt.'
        }
        $report.baseRuntime=[ordered]@{
            version=$observation.version;coreOnly=$true;modules=$observation.paths.Count;samples=$observation.samples
        }
        $report.launched=$true
        $report.scene='Meridian'
        $report.objects=22
        $report.sceneImage=(Get-FileHash -LiteralPath "$d/Window/Studio.png").Hash
    }
    finally{$proc.Dispose()}
}
$after=dotnet $tool --engine-info |ConvertFrom-Json
if($LASTEXITCODE -or $after.status -ne 'verified' -or $manifest.contentId -cne $after.installation.contentId){throw 'Initial kit changed.'}
$report.originalUnchanged=$true
$report|ConvertTo-Json -Depth 8|Set-Content -LiteralPath "$d/Frontend.json" -Encoding utf8
[pscustomobject]$report | Select-Object installation,launched,originalUnchanged,incompleteKit|ConvertTo-Json -Compress
