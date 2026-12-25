# Exercise the command-line exporter and installed Player in a fresh directory.
# Pass -Render on a Vulkan host to also execute one real frame per valid fixture.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tools,
    [Parameter(Mandatory)][string]$Output,
    [switch]$Render
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$app=(Get-Item -LiteralPath $Tools).FullName
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Use an unused output folder for export checks.' }
[void][IO.Directory]::CreateDirectory($root)
$game=Join-Path $root 'Source'
$entry=Join-Path $game 'Game.cosmicproject'
& $app --create-project $game --name 'Independent' --template desk-fan
if ($LASTEXITCODE) { throw 'Project creation failed.' }
$file=Join-Path $game 'Assets/Game.scene.json'
$code=Join-Path $game 'Scripts/Rotor.cs'
$asset=Join-Path $game 'Assets'
$original=[IO.File]::ReadAllText($file)
$rotor=[IO.File]::ReadAllText($code)

function Test-CosmicExport([string]$Name,[string]$Problem='') {
    $folder=Join-Path $root $Name
    $before=(Get-FileHash -LiteralPath $file).Hash
    $result=& $app --export-project $entry --destination $folder 2>&1
    $status=$LASTEXITCODE
    if ($before -ne (Get-FileHash -LiteralPath $file).Hash) { throw "$Name modified the source scene" }
    if ($Problem) {
        if ($status -ne 1 -or (Test-Path -LiteralPath $folder) -or
            "$result" -notmatch $Problem -or "$result" -match 'Fatal error|Unhandled exception') {
            throw "$Name expected a clean refusal matching $Problem. Exit $status $result"
        }
        Write-Output "Rejected $Name before publication"
        return
    }
    if ($status) { throw "$Name export failed. $result" }
    $play=Join-Path $folder 'Play.exe'
    $inspection=& $play --verify-build 2>&1
    if ($LASTEXITCODE) { throw "$Name verification failed. $inspection" }
    Write-Output "Verified $Name"
    if ($Render) {
        $frame=& $play --frames 1 --no-checkpoints --size 320x180 --raster --pipeline-cache "$root/$Name.cache" 2>&1
        if ($LASTEXITCODE -or "$frame" -notmatch 'frames=1 ticks=4') { throw "$Name startup failed. $frame" }
        Write-Output "Drew $Name"
    }
}

$scene=$original | ConvertFrom-Json -AsHashtable
$scene.objects[0].scriptFields=@(@{script='1';id=1;type='float';value=33})
[IO.File]::WriteAllText($file,($scene|ConvertTo-Json -Depth 20 -Compress))
$migrated=$rotor.Replace('Expose(1,','FormerField(1),Expose(8,').Replace('initial = item.Local;',
    'if (DegreesPerSecond != 33) throw new System.Exception("Lost migrated field"); initial = item.Local;')
if (!$migrated.Contains('FormerField(1)') -or !$migrated.Contains('Lost migrated field')) { throw 'Migration fixture changed.' }
[IO.File]::WriteAllText($code,$migrated)
Test-CosmicExport 'FormerField'
[IO.File]::WriteAllText($code,$migrated.Replace('[Script(1)]','[Script(1,PoolSize=2)]'))
Test-CosmicExport 'PersistentRoot' 'Pool root 1, object 1, script 1'

$scene=$original | ConvertFrom-Json -AsHashtable
$scene.objects[0].parent='3'
$scene.objects[2].scripts=@('2')
[IO.File]::WriteAllText($file,($scene|ConvertTo-Json -Depth 20 -Compress))
[IO.File]::WriteAllText($code,$rotor+' [Script(2,PoolSize=2)] public sealed class Pool : Behaviour {}')
Test-CosmicExport 'PersistentChild' 'Pool root 3, object 1, script 1'
[IO.File]::WriteAllText($file,$original)
$noState='using Cosmic; [assembly: SaveOnCheckpoint(0)] [Script(1)] public sealed class NoState : Behaviour {}'
[IO.File]::WriteAllText($code,$noState)
Test-CosmicExport 'NoRecords' 'SaveOnCheckpoint requires'
[IO.File]::WriteAllText($code,$noState.Replace('SaveOnCheckpoint','SaveOnExit'))
Test-CosmicExport 'OptionalExit'

$data=Join-Path $asset 'Game.data.json'
$raw='{"greeting":"Hello"}'
[IO.File]::WriteAllText("$asset/Dialogue.json",$raw)
[IO.File]::WriteAllText("$asset/Private.json",'{}')
$sha=(Get-FileHash -LiteralPath "$asset/Dialogue.json").Hash
$read='string text=System.IO.File.ReadAllText(System.IO.Path.Combine(System.AppContext.BaseDirectory,"Assets","Dialogue.json")); if (!text.Contains("Hello")) throw new System.Exception("Data missing");'
[IO.File]::WriteAllText($code,$rotor.Replace('initial = item.Local;',$read+'initial = item.Local;'))
function Set-CosmicTestData([object[]]$Files) {
    [IO.File]::WriteAllText($data,(@{cosmicData=1;files=$Files}|ConvertTo-Json -Depth 5))
}
Set-CosmicTestData @(@{source='Dialogue.json';target='../outside'})
Test-CosmicExport 'Escape' 'Invalid game data path'
Set-CosmicTestData @(@{source='Dialogue.json';target='Game.scene.json'})
Test-CosmicExport 'Reserved' 'Reserved game path'
Set-CosmicTestData @(@{source='Dialogue.json'},@{source='Dialogue.json';target='DIALOGUE.json'})
Test-CosmicExport 'Collision' 'Conflicting game data target'
Set-CosmicTestData @(@{source='Dialogue.json';sha256=('0'*64)})
Test-CosmicExport 'BadDigest' 'SHA-256 mismatch'
Set-CosmicTestData @(@{source='Dialogue.json';bytes=$raw.Length;sha256=$sha},
    @{source='Dialogue.json';target='Locales/en/Intro.json'})
Test-CosmicExport 'Data'
if ((Test-Path "$root/Data/Assets/Private.json") -or
    (Get-FileHash -LiteralPath "$root/Data/Assets/Locales/en/Intro.json").Hash -ne $sha) {
    throw 'The packaged data set differs from its declaration.'
}
[IO.File]::WriteAllText("$root/Data/Assets/Dialogue.json",$raw.Replace('Hello','World'))
$tampered=& "$root/Data/Play.exe" --verify-build 2>&1
if ($LASTEXITCODE -ne 1 -or "$tampered" -notmatch 'Game file check failed for Assets/Dialogue.json') {
    throw "Accepted an edited game file. $tampered"
}
Write-Output 'Verified game data selection and tamper detection.'
