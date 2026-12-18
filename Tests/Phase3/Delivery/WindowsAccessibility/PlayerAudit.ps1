# Locally inspect the imports of each standalone export, then run the
# standalone ZIP on a private .NET root containing only the base runtime.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Creators,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Name,
    [ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Review
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$source="$root/out/Phase3/$Creators"
$d=[IO.Path]::GetFullPath("$root/out/Phase3/$Name")
$null=New-Item $d -ItemType Directory
$vswhere=[IO.Path]::Combine([Environment]::GetFolderPath('ProgramFilesX86'),'Microsoft Visual Studio','Installer','vswhere.exe')
$dump=& $vswhere -latest -products '*' -find 'VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe' | Sort-Object -Descending | Select-Object -First 1
if(!$dump){throw 'Use the compiler tools installed for Cosmic.'}
$blocked='Avalonia|Presentation(Core|Framework)|WindowsBase|WindowsDesktop|System\.Windows\.Forms|Cosmic\.(Studio|Tools|Orbit|Editor|Authoring|Packages)|wpfgfx|CosmicStudio|CosmicViewport|CosmicEditor'
function Get-ExportInfo([string]$Label,[string]$Directory) {
    $base=(Get-Item -LiteralPath $Directory).FullName
    $package=Get-Content -LiteralPath "$base/Game.cosmicbuild" -Raw | ConvertFrom-Json
    $options=Get-Content -LiteralPath "$base/Cosmic.Player.runtimeconfig.json" -Raw | ConvertFrom-Json
    $deps=Get-Content -LiteralPath "$base/Cosmic.Player.deps.json" -Raw |ConvertFrom-Json
    $libs=@($deps.libraries.psobject.Properties.Name | Sort-Object)
    if($options.runtimeOptions.framework.name -cne 'Microsoft.NETCore.App' -or
       $options.runtimeOptions.tfm -ne 'net10.0' -or $libs.Count -ne 2 -or
       @($libs|Where-Object {$_ -notmatch '^Cosmic(\.Player)?/\d+\.\d+\.\d+$'}).Count -or
       ($options | ConvertTo-Json -Depth 10) -match $blocked){throw "$Label runtime references"}
    $files=@(Get-ChildItem -LiteralPath $base -File -Recurse -Force)
    if($files.Count -ne $package.files.Count+1 -or $files.Name -match $blocked){throw "$Label file mismatch"}
    foreach($row in $package.files) {
        $path=[IO.Path]::GetFullPath([IO.Path]::Combine($base,$row.path))
        if(![IO.Path]::GetDirectoryName($path).StartsWith($base,[StringComparison]::OrdinalIgnoreCase) -or
           (Get-FileHash -LiteralPath $path).Hash -ne $row.sha256){throw "$Label changed $($row.path)"}
    }
    $rows=@(foreach($file in $files |Where-Object Extension -in '.dll','.exe'|Sort-Object Name) {
        $pe=[System.Reflection.PortableExecutable.PEReader]::new($file.OpenRead())
        try{
            $info=[ordered]@{file=[IO.Path]::GetRelativePath($base,$file.FullName).Replace('\','/')
                sha256=(Get-FileHash -LiteralPath $file.FullName).Hash;managed=$pe.HasMetadata}
            if($pe.HasMetadata){
                $metadata=[System.Reflection.Metadata.PEReaderExtensions]::GetMetadataReader($pe)
                $assemblies=@(foreach($handle in $metadata.AssemblyReferences){
                    $metadata.GetString($metadata.GetAssemblyReference($handle).Name)
                })
                $imports=@(foreach($handle in $metadata.MethodDefinitions) {
                    $method=$metadata.GetMethodDefinition($handle)
                    if($method.Attributes -band [System.Reflection.MethodAttributes]::PinvokeImpl) {
                        $import=$method.GetImport()
                        $metadata.GetString($metadata.GetModuleReference($import.Module).Name)
                    }
                })
                $modules=@($imports|Sort-Object -Unique)
                if($assemblies -match $blocked -or $modules -match $blocked -or
                    @($assemblies|Where-Object {$_ -notmatch '^(Cosmic(\.UI)?|System\..+)$'}).Count -or
                    @($modules|Where-Object {$_ -notin 'CosmicNative','CosmicPhysics'}).Count){throw "Unexpected import $file"}
                $info['references']=@($assemblies|Sort-Object)
                $info['pinvoke']=$modules
                $info['methods']=$imports.Count
            } else {
                $dlls=@(& $dump /nologo /dependents $file.FullName | Where-Object {$_ -match '^\s+[\w.-]+\.dll\s*$'} | ForEach-Object {$_.Trim()})
                if($LASTEXITCODE -or !$dlls.Count -or $dlls -match $blocked){throw "Check PE imports in $file"}
                $info['dependencies']=$dlls
            }
            [pscustomobject]$info
        }finally{$pe.Dispose()}
    })
    $managed=@($rows|Where-Object managed)
    $native=@($rows|Where-Object {!$_.managed})
    if($managed.Count -ne 4 -or $native.Count -ne 3 -or $native.dependencies -notcontains 'vulkan-1.dll' -or
       $managed.pinvoke -notcontains 'CosmicNative' -or $managed.pinvoke -notcontains 'CosmicPhysics'){throw "$Label export structure"}
    [ordered]@{role=$Label;project=$package.id;framework=$options.runtimeOptions.framework;libraries=$libs;imports=$rows} |
        ConvertTo-Json -Depth 10 | Set-Content -LiteralPath "$d/$Label.json" -Encoding utf8
    return [pscustomobject]@{
        role=$Label;project=$package.id;files=$files.Count;managed=$managed.Count;native=$native.Count
        framework=$options.runtimeOptions.framework.name;runtime=$options.runtimeOptions.framework.version
        pinvoke=($managed.methods|Measure-Object -Sum).Sum
        imports=(Get-FileHash -LiteralPath "$d/$Label.json").Hash
        build=(Get-FileHash -LiteralPath "$base/Game.cosmicbuild").Hash
    }
}
$reports=@(foreach($role in 'human','agent') {
    $exports=@(Get-ChildItem -LiteralPath "$source/$role/Bellwater/Builds" -Directory |Where-Object {Test-Path -LiteralPath "$($_.FullName)/Play.exe"})
    if($exports.Count -ne 1){throw "Expected one export for $role"}
    Get-ExportInfo $role $exports[0].FullName
})
if($reports[0].project -eq $reports[1].project){throw 'The two exports must have independent project IDs.'}
$reports|ConvertTo-Json|Set-Content -LiteralPath "$d/Exports.json" -Encoding utf8
if(!$Review){$reports;return}
$manifest=Get-Content -LiteralPath "$root/out/Phase3/$Review/Review.json" -Raw | ConvertFrom-Json
$zip="$root/out/Staging/$Review-Bellwater.zip"
if((Get-FileHash -LiteralPath $zip).Hash -cne $manifest.standalone) {throw 'Expected the StageReview archive'}
$game="$d\Unpacked Ω"
[IO.Compression.ZipFile]::ExtractToDirectory($zip,$game)
$bare=Get-ExportInfo 'player' $game
if($bare.build -cne $reports[0].build){throw 'The ZIP must contain the same Studio export.'}
. "$PSScriptRoot/CoreRuntime.ps1"
$baseRuntime=New-BaseRuntime $d
$v=$baseRuntime.version
$play=[Diagnostics.ProcessStartInfo]::new("$game\Play.exe")
$play.UseShellExecute=$false
$play.CreateNoWindow=$true
$play.WorkingDirectory=$d
$play.RedirectStandardError=$true
$play.RedirectStandardOutput=$true
Set-BaseRuntime $play $baseRuntime
foreach($arg in '--replay',"$source/human/Reopen/Crossing.creplay",'--verify','--validation','--diagnostics',
    '--raster','--size','1280x720','--no-checkpoints','--capture',"$d/Win.png",'--pipeline-cache',"$d/Cache",'--audio-out',"$d/Crossing.wav"){
    $play.ArgumentList.Add($arg)
}
$clock=[Diagnostics.Stopwatch]::StartNew()
$child=[Diagnostics.Process]::Start($play)
try{
    $outTask=$child.StandardOutput.ReadToEndAsync()
    $errTask=$child.StandardError.ReadToEndAsync()
    $observation=Wait-BaseRuntime $child $baseRuntime
    $log=$outTask.Result+[Environment]::NewLine+$errTask.Result
    $log|Set-Content -LiteralPath "$d/Player.log" -Encoding utf8
    if($child.ExitCode){throw "Player failed with $($child.ExitCode). See Player.log."}
}finally{$child.Dispose()}
$clock.Stop()
$seen=$observation.paths
if(!$observation.core -or $observation.global.Count -or $observation.desktop.Count -or
   !$seen.Contains("$game\CosmicNative.dll") -or !$seen.Contains("$game\CosmicPhysics.dll") -or
   $observation.names -match $blocked){
    throw 'Check actual runtime paths in Modules.txt.'
}
foreach($phrase in "world=$($manifest.world)","Game UI tick=1200 hash=$($manifest.hud)",
    "Headless audio matched through tick 1200 hash=$($manifest.mix)",
    'Headless replay matched all 349 world matrices at tick 1200','Validation errors: 0','droppedTicks=0'){
    if(!$log.Contains($phrase)){throw "Missing $phrase in Player.log"}
}
if((Get-FileHash -LiteralPath "$d/Win.png").Hash -cne $manifest.png -or
   (Get-FileHash -LiteralPath "$d/Crossing.wav").Hash -cne $manifest.wav){throw 'Player capture differs'}
[ordered]@{
    status='Passed';exports=$reports;standalone=$manifest.standalone;framework='Microsoft.NETCore.App';version=$v
    coreOnly=$true;modules=$seen.Count;samples=$observation.samples;seconds=$clock.Elapsed.TotalSeconds
    ticks=1200;world=$manifest.world;png=$manifest.png;wav=$manifest.wav
} | ConvertTo-Json -Depth 8 | Tee-Object -FilePath "$d/Summary.json"
