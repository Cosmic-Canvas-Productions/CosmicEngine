# Exercise the exact project, C# source and controls shipped in the guide.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Runtime,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [switch] $Packaged,
    [switch] $ManagedOnly
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if ($ManagedOnly -and !$Packaged) { throw 'Use -ManagedOnly with the extracted starter kit.' }
$root=(Get-Item -LiteralPath "$PSScriptRoot\..").FullName
$checks=(& "$PSScriptRoot\Build\Path.ps1" Managed "bin\Cosmic.StudioChecks\release\Cosmic.StudioChecks.exe")
$tools="$Runtime\bin\Cosmic.Tools\release\Cosmic.Tools.dll"
# The standalone starter checks supply a new subdirectory. The project
# creator needs its parent to exist and the project itself to be absent.
$parent=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$OutputDirectory=[IO.Directory]::CreateDirectory($parent).FullName
$project=Join-Path $OutputDirectory 'Deck controls'
if (Test-Path -LiteralPath $project) { throw 'Choose a clean UI test directory.' }
$guide=if ($Packaged) { "$Runtime\GameUI.md" } else { "$root\Documentation\GameUI.md" }
# Other C# blocks demonstrate individual callbacks. Compile the complete
# behaviour attached to the starter object's existing script slot.
$matchesFound=@([regex]::Matches([IO.File]::ReadAllText($guide),'(?ms)^```csharp\r?\n(.+?)\r?\n```\r?$') |
    Where-Object { $_.Groups[1].Value -match '(?m)^\[Script\(1\)\]\s+public sealed class Rotor\s*:' })
if ($matchesFound.Count -ne 1) { throw 'Expected one complete game UI example.' }
if ($Packaged) {
    & "$Runtime\NewGame.ps1" -Template DeskFan -Name 'Deck controls' -Destination $project | Out-Null
} else {
    dotnet $tools --create-project $project --name 'Deck controls' --template desk-fan | Out-Null
}
if ($LASTEXITCODE) { throw 'Could not create the UI example.' }
[IO.File]::WriteAllText("$project\Scripts\Rotor.cs",$matchesFound[0].Groups[1].Value)
if ($Packaged) {
    & "$Runtime\Project.ps1" -GameDirectory $project -BuildOnly
} else {
    dotnet build "$project\Game.csproj" --source $project -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false
}
if ($LASTEXITCODE) { throw 'The documented UI script did not build.' }
if ($ManagedOnly) {
    $telemetry=Join-Path $OutputDirectory 'UiObservation.log'
    $sample=& "$Runtime\Project.ps1" -GameDirectory $project -Observe -ObjectId 1 -Component 1 -Ticks 160 -Diagnostics 2> $telemetry |
        ConvertFrom-Json
    if ($LASTEXITCODE -or $sample.state.tick -ne '160' -or $sample.fields.Count -ne 1 -or
        $sample.fields[0].name -ne 'Angle' -or [math]::Abs($sample.fields[0].value.number-60) -gt .0001 -or
        !(Select-String -Quiet -LiteralPath $telemetry -Pattern 'Game UI tick=160 .*commands=17 .*buttons=2')) {
        throw 'The headless observation did not include the expected UI.'
    }
    $player=Join-Path $OutputDirectory 'Control player'
    & "$Runtime\ExportGame.ps1" -TrustedProject $project -Destination $player | Out-Null
    if ($LASTEXITCODE) { throw 'UI game export failed.' }
    & "$player\Play.exe" --verify-build
    if ($LASTEXITCODE) { throw 'UI game validation failed.' }
    return
}
if ($Packaged) {
    $read=Join-Path $OutputDirectory 'CheckControls.json'
    $write=Join-Path $OutputDirectory 'ExportControls.json'
    & "$Runtime\Project.ps1" -Studio -TrustedProject $project -McpConfig | Set-Content -LiteralPath $read -Encoding utf8
    & "$Runtime\Project.ps1" -Studio -TrustedProject $project -McpConfig -AllowProjectExport | Set-Content -LiteralPath $write -Encoding utf8
    & $checks --ui-kit $read $write "$OutputDirectory\UiAgent"
} else {
    & $checks --ui-editor $project "$OutputDirectory\UiEditor" "$OutputDirectory\StudioCache"
    if ($LASTEXITCODE) { throw 'Studio controls and game camera checks failed.' }
    & $checks --ui-agent "$Runtime\bin\Cosmic.Studio\release\Cosmic.Studio.dll" $project "$OutputDirectory\UiAgent" "$OutputDirectory\StudioCache"
}
if ($LASTEXITCODE) { throw 'Studio game UI, agent or exported player checks failed.' }
