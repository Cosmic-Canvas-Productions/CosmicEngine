# Extract the exact script readers see. Use the same template and compiler
# shipped with the starter instead of a separately maintained code sample.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Kit,
    [Parameter(Mandatory)] [string] $Checks,
    [Parameter(Mandatory)] [string] $OutputDirectory
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new tutorial output directory.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$game = Join-Path $out 'Workshop'
$source = Get-Content -LiteralPath "$Kit\GameLevels.md" -Raw -Encoding utf8
$blocks = [regex]::Matches($source, '(?ms)^```csharp\r?\n(.+?)\r?\n```\r?$')
if ($blocks.Count -ne 1) { throw 'Expected one complete game component in GameLevels.md.' }
& "$Kit\NewGame.ps1" -Template DeskFan -Destination $game -Name 'Workshop' | Out-Null
if ($LASTEXITCODE) { throw 'Could not create the guide project.' }
$path = Join-Path $game 'Scripts\ChangeShift.cs'
if (Test-Path -LiteralPath $path) { throw 'Guide class already exists.' }
[IO.File]::WriteAllText($path,$blocks[0].Groups[1].Value + [Environment]::NewLine)
& "$Kit\Project.ps1" -GameDirectory $game -BuildOnly
if ($LASTEXITCODE) { throw 'The documented C# example failed to build.' }
dotnet $Checks --level-guide $game "$out\Results"
if ($LASTEXITCODE) { throw 'The documented level change or restoration failed.' }
