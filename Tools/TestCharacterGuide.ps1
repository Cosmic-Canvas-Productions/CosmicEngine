# Extract the exact script readers see. Use the same template and compiler
# shipped with the starter instead of a separately maintained code sample.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Kit,
    [Parameter(Mandatory)] [string] $Checks,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $Character
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new tutorial output directory.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$game = Join-Path $out 'Courier'
if (!$Character) {
    $Character = dotnet $Checks --character-fixture "$out\Model"
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath $Character -PathType Leaf)) { throw 'Could not create the guide character.' }
}
$source = Get-Content -LiteralPath "$Kit\CharacterGames.md" -Raw -Encoding utf8
$blocks = [regex]::Matches($source, '(?ms)^```csharp\r?\n(.+?)\r?\n```\r?$')
if ($blocks.Count -ne 1) { throw 'Expected one complete game component in CharacterGames.md.' }
& "$Kit\NewGame.ps1" -Character $Character -Name Courier -Destination $game -TextureSize 32 -PoseSlots 3 | Out-Null
if ($LASTEXITCODE) { throw 'Could not create the guide project.' }
$path = Join-Path $game 'Scripts\Performance.cs'
if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw 'Missing starter component.' }
[IO.File]::WriteAllText($path,$blocks[0].Groups[1].Value + [Environment]::NewLine)
& "$Kit\Project.ps1" -GameDirectory $game -BuildOnly
if ($LASTEXITCODE) { throw 'The documented C# example failed to build.' }
dotnet $Checks --character-guide $game "$out\Results"
if ($LASTEXITCODE) { throw 'The documented animation or restoration failed.' }
