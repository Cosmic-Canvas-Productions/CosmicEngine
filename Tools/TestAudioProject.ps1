# Run the sound guide in a private, newly created example project.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Runtime,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $FixtureDirectory,
    [switch] $Packaged,
    [switch] $ManagedOnly
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if ($ManagedOnly -and !$Packaged) { throw 'Use -ManagedOnly with the extracted starter kit.' }
$root=(Get-Item -LiteralPath "$PSScriptRoot\..").FullName
$checksRoot=if (!$Packaged -and (Test-Path -LiteralPath "$Runtime\bin\Cosmic.Checks\release\Cosmic.Checks.dll")) {
    $Runtime
} else { & "$PSScriptRoot\Build\Path.ps1" Managed }
$checks=Join-Path $checksRoot 'bin\Cosmic.Checks\release\Cosmic.Checks.dll'
$studioChecks=Join-Path $checksRoot 'bin\Cosmic.StudioChecks\release\Cosmic.StudioChecks.exe'
$tools="$Runtime\bin\Cosmic.Tools\release\Cosmic.Tools.dll"
$project=Join-Path $OutputDirectory 'Music desk'
$sources=Join-Path $OutputDirectory 'Music sources'
if ((Test-Path -LiteralPath $project) -or (Test-Path -LiteralPath $sources)) { throw 'Choose a clean sound test directory.' }
$guide=if ($Packaged) { "$Runtime\AudioGames.md" } else { "$root\Documentation\AudioGames.md" }
$text=[IO.File]::ReadAllText($guide)
function Read-AudioExample([string] $Language) {
    $match=[regex]::Matches($text,('(?ms)^```'+$Language+'\r?\n(.+?)\r?\n```\r?$'))
    if ($match.Count -ne 1) { throw "Expected one complete $Language example." }
    return $match[0].Groups[1].Value
}
$recipe=Read-AudioExample json
$code=Read-AudioExample csharp
if ($FixtureDirectory) {
    $null=New-Item -ItemType Directory -Path $sources
    foreach ($clip in 'Lead.wav','Chimes.wav') {
        Copy-Item -LiteralPath (Join-Path $FixtureDirectory $clip) -Destination $sources
    }
} else {
    dotnet $checks --sound-fixture $sources
    if ($LASTEXITCODE) { throw 'Could not create the WAVE examples.' }
}
$source=Join-Path $sources 'Bank.json'
[IO.File]::WriteAllText($source,$recipe)
if ($Packaged) {
    & "$Runtime\NewGame.ps1" -Template DeskFan -Name 'Music desk' -Destination $project | Out-Null
    if ($LASTEXITCODE) { throw 'Could not create the sound example.' }
    $receipt=& "$Runtime\ImportAudio.ps1" -GameDirectory $project -Source $source
    if ($LASTEXITCODE) { throw 'Could not import the sound example.' }
    $repeat=& "$Runtime\ImportAudio.ps1" -GameDirectory $project -ExpectedHash $receipt.FileHash
    if ($LASTEXITCODE -or $repeat.FileHash -ne $receipt.FileHash) { throw 'Unchanged sounds produced a different bank.' }
} else {
    dotnet $tools --create-project $project --name 'Music desk' --template desk-fan | Out-Null
    if ($LASTEXITCODE) { throw 'Could not create the sound project.' }
    $raw=dotnet $tools --import-audio $project --source $source
    if ($LASTEXITCODE) { throw 'Could not import sounds.' }
    $receipt=$raw | ConvertFrom-Json
}
if ($receipt.clips -ne 2 -or $receipt.Voices -ne 8 -or $receipt.DecodedBytes -ne 38400 -or
    $receipt.ResidentBytes -ne 38400 -or $receipt.MappedBytes -ne 0 -or
    $receipt.FileHash -ne (Get-FileHash -LiteralPath "$project\Assets\Audio\Game.caudio").Hash) {
    throw 'The documented sound recipe has changed.'
}
[IO.File]::WriteAllText("$project\Scripts\Rotor.cs",$code)
if ($Packaged) {
    & "$Runtime\Project.ps1" -GameDirectory $project -BuildOnly
} else {
    dotnet build "$project\Game.csproj" --source $project -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false
}
if ($LASTEXITCODE) { throw 'The documented audio script did not build.' }
if ($ManagedOnly) {
    $telemetry=Join-Path $OutputDirectory 'Observation.log'
    $sample=& "$Runtime\Project.ps1" -GameDirectory $project -Observe -ObjectId 1 -Component 1 -Ticks 160 -Diagnostics 2> $telemetry |
        ConvertFrom-Json
    if ($LASTEXITCODE -or $sample.state.tick -ne '160' -or $sample.fields.Count -ne 1 -or
        $sample.fields[0].name -ne 'Angle' -or [math]::Abs($sample.fields[0].value.number-60) -gt .0001 -or
        !(Select-String -Quiet -LiteralPath $telemetry -Pattern 'Audio ticks=160 hash=df6236cabcb6e63b .*clipped=0 ignored=0')) {
        throw 'The packaged live inspector disagrees with the documented sound script.'
    }
    $configuration=& "$Runtime\Project.ps1" -GameDirectory $project -McpConfig | ConvertFrom-Json
    $arguments=$configuration.mcpServers.cosmic.args
    $index=[array]::IndexOf($arguments,'--audio')
    if ($index -lt 0 -or $arguments[$index+1] -ne "$project\Assets\Audio\Game.caudio") {
        throw 'The MCP launch configuration lost the sound bank.'
    }
    $player=Join-Path $OutputDirectory 'Music player'
    $build=& "$Runtime\ExportGame.ps1" -TrustedProject $project -Destination $player
    if ($LASTEXITCODE -or $build.audioHash -ne $receipt.FileHash -or
        (Get-FileHash -LiteralPath "$player\Assets\Game.caudio").Hash -ne $receipt.FileHash -or
        (Get-ChildItem -LiteralPath $player -File -Recurse -Filter '*.wav')) {
        throw 'Wrong sound bank or source audio in the game.'
    }
    $result=& "$player\Play.exe" --verify-build
    if ($LASTEXITCODE -or !($result -match "Verified audio clips=2 voices=8 bytes=38400 sha256=$($receipt.FileHash)")) {
        throw 'The standalone player failed its sound bank verification.'
    }
    $result
    return
}
& $studioChecks --audio-bank-checks "$OutputDirectory\AudioBanks"
if ($LASTEXITCODE) { throw 'Sound bank revision, rollback or reference checks failed.' }
& $studioChecks --audio-editor $project "$OutputDirectory\AudioEditor"
if ($LASTEXITCODE) { throw 'Studio audio monitor checks failed.' }
$previousDriver=$env:SDL_AUDIO_DRIVER
try {
    foreach ($driver in 'cosmic-missing-driver','dummy') {
        $env:SDL_AUDIO_DRIVER=$driver
        & $studioChecks --audio-device $project
        if ($LASTEXITCODE) { throw "Studio device checks failed for $driver" }
    }
} finally { $env:SDL_AUDIO_DRIVER=$previousDriver }
if ($Packaged) {
    $read=Join-Path $OutputDirectory 'PlayMusic.json'
    $write=Join-Path $OutputDirectory 'ExportMusic.json'
    & "$Runtime\Project.ps1" -Studio -TrustedProject $project -McpConfig | Set-Content -LiteralPath $read -Encoding utf8
    & "$Runtime\Project.ps1" -Studio -TrustedProject $project -McpConfig -AllowProjectExport | Set-Content -LiteralPath $write -Encoding utf8
    & $studioChecks --audio-kit $read $write "$OutputDirectory\AudioAgent"
} else {
    & $studioChecks --audio-agent "$Runtime\bin\Cosmic.Studio\release\Cosmic.Studio.dll" $project "$OutputDirectory\AudioAgent" "$OutputDirectory\StudioCache"
}
if ($LASTEXITCODE) { throw 'Studio audio, game export or sound verification failed.' }
