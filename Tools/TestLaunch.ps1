# Exercise the exact launch plans the source driver uses with a fresh
# independent project and an extracted trusted Studio kit.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Kit,
    [Parameter(Mandatory)][string]$Fixture,
    [Parameter(Mandatory)][string]$Output
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot/Build/Graph.ps1"
. "$PSScriptRoot/Build/Driver.ps1"
. "$PSScriptRoot/Build/Actions.ps1"
if (Test-Path -LiteralPath $Output) { throw 'Choose a new launch evidence directory.' }
$root=[IO.Directory]::CreateDirectory($Output).FullName
$paths=@{Managed=(Get-Item -LiteralPath $Kit).FullName; Cache="$root/Cache"; Temporary=$root}
$fixture=(Get-Item -LiteralPath $Fixture).FullName
$Command='Run'
$managedConfig='release'
$transcript="$root/Commands.log"
$steps=[Collections.Generic.List[object]]::new()
$id='launch'
$Json=$Explain=$false
$Game=$Scene=$Library=$Catalog=$Scripts=$Sample=$TrustedProject=$null
$default=Get-CosmicLaunch (Get-CosmicGraph StudioKit)
if ($default.ArgumentList.Count -ne 1 -or $default.ArgumentList[0] -ne '--start') {
    throw 'The default launcher should open project selection.'
}
function Invoke-VerifiedStart([string]$Target,[string]$Name) {
    $request=Get-CosmicLaunch (Get-CosmicGraph $Target)
    $request.CreateNoWindow=$true
    $request.RedirectStandardOutput=$true
    $request.RedirectStandardError=$true
    foreach ($option in @('--raster','--mute','--frames','1','--verify','--size','384x216','--no-checkpoints',
                          '--capture',"$root/$Name.png")) { $request.ArgumentList.Add($option) }
    $process=[Diagnostics.Process]::Start($request)
    try {
        $stdout=$process.StandardOutput.ReadToEndAsync()
        $stderr=$process.StandardError.ReadToEndAsync()
        $process.WaitForExit()
        $log=$stdout.GetAwaiter().GetResult()+$stderr.GetAwaiter().GetResult()
        [IO.File]::WriteAllText("$root/$Name.log",$log)
        if ($process.ExitCode -ne 0 -or $log -notmatch 'Headless replay matched' -or
            $log -notmatch 'frames=1' -or !(Test-Path -LiteralPath "$root/$Name.png" -PathType Leaf)) {
            throw "$Name failed. $log"
        }
    } finally { $process.Dispose() }
}
$Game="$fixture/Game folder"
Invoke-VerifiedStart BuiltGame 'Installed'
$Game=$null
$TrustedProject="$fixture/Published sources Ω"
Invoke-VerifiedStart ProjectPlayer 'Project'
if ((Get-FileHash -LiteralPath "$root/Project.png").Hash -ne (Get-FileHash -LiteralPath "$root/Installed.png").Hash) {
    throw 'The verified project launch diverged from the already installed game.'
}
$TrustedProject=$null
# Strip the game logic so a single standalone scene can run without the
# level graph and save policy of the full project.
$assets="$fixture/First draft/Assets"
$source=Get-Content -LiteralPath "$assets/Game.scene.json" -Raw | ConvertFrom-Json -AsHashtable
$item=$source.objects | Where-Object { $_.ContainsKey('mesh') } | Select-Object -First 1
[void]$item.Remove('scripts')
[void]$item.mesh.Remove('motion')
$Scene="$root/Standalone.scene.json"
[IO.File]::WriteAllText($Scene,($source|ConvertTo-Json -Depth 20))
$Library="$assets/Game.library.json"
Invoke-VerifiedStart LoosePlayer 'Library'
$Library=$null
$Catalog="$root/Alternate assets.json"
$index=Get-Content -LiteralPath "$repo/Templates/Gallery.json" -Raw | ConvertFrom-Json -AsHashtable
$index.meshes[0].name='Hull'
$index.materials[0].name='Finish'
[IO.File]::WriteAllText($Catalog,($index|ConvertTo-Json -Depth 20))
$item.mesh.asset=$index.meshes[0].id
$item.mesh.materials=@($index.materials[0].id)
[IO.File]::WriteAllText($Scene,($source|ConvertTo-Json -Depth 20))
Invoke-VerifiedStart LoosePlayer 'Catalog'
Write-Output 'Verified default Studio selection and project, installed, loose library and custom catalog launches.'
