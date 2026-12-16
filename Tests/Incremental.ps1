#requires -Version 7.4
# Exercise real CMake and .NET dependencies using a small private source
# subset. Never touch the working source, existing builds or user games.
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$repo=Split-Path -Parent $PSScriptRoot
$fixture=& "$repo/Tools/Build/Path.ps1" Tests "Incremental-$([guid]::NewGuid().ToString('N'))"
$null=[IO.Directory]::CreateDirectory($fixture)
$inputs=@(git -C $repo ls-files -- CMakeLists.txt Cosmic.ps1 Tools/Build cmake/Core.cmake cmake/Canvas.cmake cmake/Audio.cmake `
    Engine/Core Engine/UI Engine/Audio Engine/Scripting Samples/Games/Directory.Build.props Samples/Games/Orbit `
    Tests/Core.cpp Tests/Actions.cpp Tests/FrameScheduler.cpp Tests/Playback.cpp Tests/Diagnostics.cpp `
    Tests/AudioClip.cpp Tests/AudioMixer.cpp Tests/AudioTransport.cpp Tests/Canvas.cpp Tests/WindowsText.cpp)
if ($LASTEXITCODE -or !$inputs.Count) { throw 'Run this probe in a source checkout.' }
foreach ($inputFile in $inputs) {
    $target=[IO.Path]::GetFullPath($inputFile,$fixture)
    if (!$target.StartsWith("$fixture\",[StringComparison]::Ordinal)) { throw "Invalid fixture input $inputFile" }
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
    [IO.File]::Copy((Join-Path $repo $inputFile),$target)
}
Write-Host "Isolated dependency checks at $fixture"
function Invoke-CoreProbe([string] $Label,[int] $Sources,[int] $Libraries) {
    $result=& "$fixture/Cosmic.ps1" Build -Target Core -Configuration Development -Offline -Json | ConvertFrom-Json
    $work=$result.work
    if ($result.status -ne 'Passed' -or ($Sources -ge 0 -and $work.NativeSources -ne $Sources) -or
        ($Libraries -ge 0 -and $work.Archives -ne $Libraries) -or $work.ManagedCompiles -or $work.Shaders -or $work.Cooks) {
        throw "$Label produced unexpected work. See $($result.log)"
    }
    $result | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath "$fixture/$Label.json"
    Write-Host "Passed $Label ($($result.seconds) s, $($work.NativeSources) native sources, $($work.Archives) archives)"
}
Invoke-CoreProbe Cold -1 -1
'Documentation only' | Set-Content -LiteralPath "$fixture/Notes.md"
Invoke-CoreProbe Documentation 0 0
'// private edit' | Add-Content -LiteralPath "$fixture/Engine/Core/Diagnostics.cpp"
Invoke-CoreProbe Implementation 1 1
'// shared header edit' | Add-Content -LiteralPath "$fixture/Engine/Core/Playback.hpp"
Invoke-CoreProbe Consumers 2 1
$library="$fixture/out/Build/win-x64/Core/RelWithDebInfo/CosmicCore.lib"
[IO.File]::Move($library,"$fixture/Original.lib")
Invoke-CoreProbe Relink 0 1
$source="$fixture/Engine/Core/WorkBatch.cpp"
$original=[IO.File]::ReadAllBytes($source)
$failed=$false
try {
    '#error Deliberate failure in the isolated probe' | Add-Content -LiteralPath $source
    $null=& "$fixture/Cosmic.ps1" Build -Target Core -Configuration Development -Offline -Json
} catch {
    $record=Get-Content -LiteralPath "$fixture/out/Reports/LastBuild.json" -Raw | ConvertFrom-Json
    $failed=$record.status -ceq 'Failed' -and [bool](Select-String -LiteralPath $record.log -SimpleMatch 'Deliberate failure')
} finally { [IO.File]::WriteAllBytes($source,$original) }
if (!$failed) { throw 'Compiler failure was not recorded.' }
Invoke-CoreProbe Recovered 1 1
Invoke-CoreProbe Repeated 0 0

$game="$fixture/Samples/Games/Orbit"
$bin="$fixture/out/Managed/bin"
function Invoke-GameProbe([string] $Label,[string[]] $Expected) {
    $log="$fixture/$Label.log"
    dotnet build "$game/Orbit.csproj" --source $fixture --configuration Development -m:1 --disable-build-servers `
        -p:UseSharedCompilation=false -p:NuGetAudit=false --verbosity normal *> $log
    if ($LASTEXITCODE) { throw "Managed probe failed. See $log" }
    $observed=@(foreach ($line in [IO.File]::ReadLines($log)) {
        if ($line -match 'csc\.(dll|exe)"? .*[/\-]out:.*[/\\](Cosmic|Orbit)\.dll(?: |\x22)') { $Matches[2] }
    })
    if (($observed -join ',') -cne ($Expected -join ',')) { throw "Unexpected managed compilation in $log" }
    Write-Host "Passed $Label ($($observed.Count) C# compiles)"
}
Invoke-GameProbe InitialGame @('Cosmic','Orbit')
$api=(Get-FileHash -LiteralPath "$bin/Cosmic/development/Cosmic.dll").Hash
Invoke-GameProbe UnchangedGame @()
'// game-only edit' | Add-Content -LiteralPath "$game/Orbit.cs"
Invoke-GameProbe GameOnly @('Orbit')
if ($api -cne (Get-FileHash -LiteralPath "$bin/Cosmic/development/Cosmic.dll").Hash) {
    throw 'A game-only edit changed the public API.'
}
Write-Host 'Development dependency checks passed.'
