# Run against matched, trusted authoring tools and Player. All changes are
# confined to a newly-created disposable game and sibling build outputs.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tools,
    [Parameter(Mandatory)][string]$Player,
    [Parameter(Mandatory)][string]$Output,
    [switch]$Render
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$app=(Get-Item -LiteralPath $Tools).FullName
$hostFile=(Get-Item -LiteralPath $Player).FullName
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Use an unused output folder for runtime checks.' }
[void][IO.Directory]::CreateDirectory($root)
$game=Join-Path $root 'Independent'
$entry=Join-Path $game 'Game.cosmicproject'
& $app --create-project $game --name 'Independent' --template desk-fan
if ($LASTEXITCODE) { throw 'Project creation failed.' }
$code=Join-Path $game 'Scripts/Rotor.cs'
$rotor=[IO.File]::ReadAllText($code)
$directives='[assembly: SaveOnExit(0)]'
if (!$rotor.Contains($directives) -or !$rotor.Contains('initial = item.Local;') -or !$rotor.Contains('Expose(1,')) { throw 'Rotor fixture changed.' }
# Both the loose fixed-frame player and the published game must bind the
# former field to the current script without rewriting the authored file.
$authored=Join-Path $game 'Assets/Game.scene.json'
$document=Get-Content -LiteralPath $authored -Raw | ConvertFrom-Json -AsHashtable
$document.objects[0].scriptFields=@(@{script='1';id=1;type='float';value=37})
[IO.File]::WriteAllText($authored,($document|ConvertTo-Json -Depth 40 -Compress))
$before=(Get-FileHash -LiteralPath $authored).Hash
$rotor=$rotor.Replace('Expose(1,','FormerField(1),Expose(8,')
$library=Join-Path $root 'PrivateLibrary'
[void][IO.Directory]::CreateDirectory($library)
[IO.File]::WriteAllText("$library/LevelText.csproj",'<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><TargetFramework>net10.0</TargetFramework></PropertyGroup></Project>')
[IO.File]::WriteAllText("$library/LevelText.cs",'public static class Welcome { public static string Load() => "Private library loaded"; }')
& dotnet build "$library/LevelText.csproj" --source $library --configuration Release --disable-build-servers -m:1 -p:NuGetAudit=false -p:ImportDirectoryBuildProps=false -p:ImportDirectoryBuildTargets=false --verbosity quiet
if ($LASTEXITCODE) { throw 'Cannot prepare private dependency.' }
Copy-Item -LiteralPath "$library/bin/Release/net10.0/LevelText.dll" -Destination "$game/LevelText.dll"
$physics=Join-Path (Split-Path -Parent $hostFile) 'CosmicPhysics.dll'
Copy-Item -LiteralPath $physics -Destination "$game/ExampleNative.dll"
$project=Join-Path $game 'Game.csproj'
$items='<ItemGroup><None Include="LevelText.dll;ExampleNative.dll" CopyToOutputDirectory="Always" /></ItemGroup>'
[IO.File]::WriteAllText($project,([IO.File]::ReadAllText($project)).Replace('</Project>',$items+'</Project>'))
$declarations=@'
[assembly: GameDependency("LevelText.dll")]
[assembly: GameDependency("ExampleNative.dll",true)]
[assembly: GameAction(23,"Inventory","Key.I")]
[assembly: RequiresGameAction(23,"Inventory")]
'@
$read=@'
if (DegreesPerSecond!=37) throw new System.Exception("Lost the authored field during startup");
var context=System.Runtime.Loader.AssemblyLoadContext.GetLoadContext(typeof(Rotor).Assembly)!;
var native=System.Runtime.InteropServices.NativeLibrary.Load("ExampleNative",typeof(Rotor).Assembly,null);
if (!System.Runtime.InteropServices.NativeLibrary.TryGetExport(native,"cosmic_physics_version",out _))
    throw new System.Exception("Native game library was not loaded");
var library=context.LoadFromAssemblyName(new System.Reflection.AssemblyName("LevelText"));
var text=(string)library.GetType("Welcome")!.GetMethod("Load")!.Invoke(null,null)!;
if (library.IsDynamic || System.Runtime.Loader.AssemblyLoadContext.GetLoadContext(library)!=context)
    throw new System.Exception("Private dependency escaped its context");
item.Log(text);
'@
$source=$rotor.Replace($directives,$declarations).Replace('initial = item.Local;',$read+'initial = item.Local;')
function Submit-CosmicRuntimeCase([string]$Name,[string]$Program,[string]$Problem='') {
    $dest=Join-Path $root $Name
    [IO.File]::WriteAllText($code,$Program)
    $response=& $app --export-project $entry --destination $dest 2>&1
    $status=$LASTEXITCODE
    if ($Problem) {
        if ($status -ne 1 -or (Test-Path -LiteralPath $dest) -or "$response" -notmatch $Problem -or
            "$response" -match 'Fatal error|Unhandled exception') {
            throw "$Name failed to reject $Problem. Exit $status $response"
        }
        Write-Output "Rejected $Name before publication"
    } elseif ($status) { throw "Cannot export $Name. $response" }
}
Submit-CosmicRuntimeCase 'MissingLibrary' $source.Replace('LevelText.dll','Absent.dll') 'Missing managed game dependency Absent.dll'
Submit-CosmicRuntimeCase 'MissingNative' $source.Replace('ExampleNative.dll','Absent.dll') 'Missing native game dependency Absent.dll'
Submit-CosmicRuntimeCase 'ConflictingKinds' $source.Replace('ExampleNative.dll','LevelText.dll') 'both managed and native'
Submit-CosmicRuntimeCase 'InvalidLibrary' $source.Replace('LevelText.dll','../Abuse.dll') 'Invalid game dependency'
Submit-CosmicRuntimeCase 'WrongBinding' $source.Replace('GameAction(23,"Inventory","Key.I")','GameAction(23,"Different","Key.I")') 'requires game action 23'
Submit-CosmicRuntimeCase 'MissingAction' $source.Replace('[Script(1)]','[Script(1),RequiresGameAction(55)]') 'requires game action 55'
if ($Render) {
    $settings=Join-Path $game 'ProjectSettings/Windows.json'
    $profiles=Get-Content -LiteralPath $settings -Raw | ConvertFrom-Json -AsHashtable
    foreach ($profile in $profiles.profiles) { $profile.verifyStartup=$true }
    [IO.File]::WriteAllText($settings,($profiles|ConvertTo-Json -Depth 10))
    Submit-CosmicRuntimeCase 'DynamicStartup' $source.Replace('item.Log(text);','if (text.Length>0) throw new System.Exception("Missing dynamic resource");') 'Missing dynamic resource'
}
$published=Join-Path $root 'Published'
Submit-CosmicRuntimeCase 'Published' $source
if ((Get-FileHash -LiteralPath $authored).Hash -ne $before) { throw 'Export modified an authored script field.' }
foreach ($file in 'LevelText.dll','ExampleNative.dll') {
    if ((Get-FileHash -LiteralPath "$game/$file").Hash -ne (Get-FileHash -LiteralPath "$published/Scripts/$file").Hash) {
        throw "$file was not staged accurately."
    }
}
$renamed=Join-Path $published 'Solstice.exe'
[IO.File]::Move("$published/Play.exe",$renamed)
$result=& $renamed --verify-build 2>&1
if ($LASTEXITCODE) { throw "Renamed game verification failed. $result" }
if ($Render) {
    $common=@('--frames','1','--verify','--size','320x180','--raster','--mute','--no-checkpoints','--diagnostics','--pipeline-cache',"$root/Frame.cache")
    $scene=Join-Path $published 'Assets/Game.scene.json'
    $pack=Join-Path $published 'Assets/Game.cpack'
    $trusted=Join-Path $published 'Scripts/Game.dll'
    $raw=& $hostFile --scene $authored --library $pack --scripts $trusted --title 'Independent' @common 2>&1
    if ($LASTEXITCODE) { throw "Loose launch failed. $raw" }
    if ((Get-FileHash -LiteralPath $authored).Hash -ne $before) { throw 'Loose startup modified the source scene.' }
    $built=& $renamed @common 2>&1
    if ($LASTEXITCODE) { throw "Renamed game failed. $built" }
    foreach ($log in @("$raw","$built")) {
        if ($log -notmatch 'Private library loaded' -or $log -notmatch 'Rotor ready' -or
            $log -notmatch 'Independent frames=1' -or $log -match 'Orbit|Observatory') {
            throw "Inconsistent game or script identity. $log"
        }
    }
    $empty=Join-Path $root 'Scriptless.scene.json'
    $document=Get-Content -LiteralPath $scene -Raw | ConvertFrom-Json -AsHashtable
    foreach ($object in $document.objects) {
        $object.Remove('scripts')
        $object.Remove('scriptFields')
    }
    [IO.File]::WriteAllText($empty,($document|ConvertTo-Json -Depth 40 -Compress))
    $alone=& $hostFile --scene $empty --library $pack --title 'Scriptless' @common 2>&1
    if ($LASTEXITCODE -or "$alone" -notmatch 'Scriptless frames=1' -or "$alone" -match 'Rotor ready|Orbit|Observatory') {
        throw "Unexpected implicit game code. $alone"
    }
}
# The same private dependencies must load when audio selects the managed
# project driver. A one-second, silent PCM fixture keeps this check offline.
$audioPath=Join-Path $root 'BankInput'
[void][IO.Directory]::CreateDirectory($audioPath)
$wave=[IO.BinaryWriter]::new([IO.File]::Open("$audioPath/Silence.wav",[IO.FileMode]::CreateNew))
try {
    $wave.Write([Text.Encoding]::ASCII.GetBytes('RIFF'))
    $wave.Write([int]96036)
    $wave.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt '))
    $wave.Write([int]16)
    $wave.Write([int16]1)
    $wave.Write([int16]1)
    $wave.Write([int]48000)
    $wave.Write([int]96000)
    $wave.Write([int16]2)
    $wave.Write([int16]16)
    $wave.Write([Text.Encoding]::ASCII.GetBytes('data'))
    $wave.Write([int]96000)
    $wave.BaseStream.SetLength(96044)
} finally { $wave.Dispose() }
$manifest='{"cosmicAudio":2,"voices":8,"sounds":[{"id":"91","name":"Silence","file":"Silence.wav","storage":"mapped"}]}'
[IO.File]::WriteAllText("$audioPath/Bank.json",$manifest)
$installed=& $app --import-audio $entry --source "$audioPath/Bank.json" 2>&1
if ($LASTEXITCODE) { throw "Cannot install the sound bank. $installed" }
$probe=@'
item.Log(text);
if (!item.Sound.Available || !item.Sound.Catalog!.TryFind(91,out _))
    throw new System.Exception("Required game sound disappeared");
item.Sound.Channel(23).Play(91,true);
item.Log("Private audio started");
if (System.Environment.GetEnvironmentVariable("COSMIC_TEST_AUDIO_OVERFLOW")=="yes")
    for (int i=0;i<8192;++i) item.Log("Audio journal pressure");
item.Log("Audio diagnostic sample",LogLevel.Error);
'@
$audioSource=$source.Replace('item.Log(text);',$probe).Replace('[Script(1)]','[Script(1),RequiresSound(91)]')
Submit-CosmicRuntimeCase 'MissingSound' $audioSource.Replace('RequiresSound(91)','RequiresSound(92)') 'requires sound 92'
Submit-CosmicRuntimeCase 'WithAudio' $audioSource
$audioBuild=Join-Path $root 'WithAudio'
$audioPlayer=Join-Path $audioBuild 'Play.exe'
$verified=& $audioPlayer --verify-build 2>&1
if ($LASTEXITCODE -or "$verified" -notmatch 'Verified audio clips=1 voices=8') { throw "Audio verification failed. $verified" }
if ((Get-FileHash -LiteralPath "$game/Assets/Audio/Game.caudio").Hash -ne
    (Get-FileHash -LiteralPath "$audioBuild/Assets/Game.caudio").Hash) { throw 'Audio export changed the approved bytes.' }
if ($Render) {
    $loose=@('--scene',"$audioBuild/Assets/Game.scene.json",'--library',"$audioBuild/Assets/Game.cpack",
             '--scripts',"$audioBuild/Scripts/Game.dll",'--audio',"$audioBuild/Assets/Game.caudio",'--title','Independent')
    $prior=[Environment]::GetEnvironmentVariable('COSMIC_TEST_AUDIO_OVERFLOW')
    try {
        foreach ($overflow in 'no','yes') {
            $env:COSMIC_TEST_AUDIO_OVERFLOW=$overflow
            $raw=& $hostFile @loose @common 2>&1
            if ($LASTEXITCODE) { throw "Loose audio launch failed. $raw" }
            $built=& $audioPlayer @common 2>&1
            if ($LASTEXITCODE) { throw "Exported audio launch failed. $built" }
            $overwritten=@()
            foreach ($log in @("$raw","$built")) {
                if ($log -notmatch 'Audio diagnostic sample' -or $log -notmatch 'Rotor ready' -or
                    ($overflow -eq 'no' -and ($log -notmatch 'Private library loaded' -or $log -notmatch 'Private audio started'))) {
                    throw 'Missing startup or error diagnostics with audio.'
                }
                $lost=[regex]::Matches($log,'Earlier diagnostics overwritten=(\d+)')
                if ($overflow -eq 'no' -and $lost.Count) { throw 'Unexpected journal overflow.' }
                if ($overflow -eq 'yes') {
                    if ($lost.Count -ne 1 -or [int]$lost[0].Groups[1].Value -le 0) { throw 'Missing journal overflow count.' }
                    $overwritten+=$lost[0].Groups[1].Value
                }
            }
            if ($overflow -eq 'yes' -and $overwritten[0] -ne $overwritten[1]) { throw 'Journal losses differ by launch mode.' }
        }
    } finally { [Environment]::SetEnvironmentVariable('COSMIC_TEST_AUDIO_OVERFLOW',$prior) }
}
Write-Output 'Verified game dependency, action, sound and launch contracts.'
