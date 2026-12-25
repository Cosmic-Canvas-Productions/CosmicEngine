# Windows executable and working directory lengths are independent limits.
# Run from the source checkout or an installed kit with an unused Output.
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
if (Test-Path -LiteralPath $root) { throw 'Choose an unused path output directory.' }
[void][IO.Directory]::CreateDirectory($root)
$deep=Join-Path $root 'Nested export Ω'
while ($deep.Length -lt 340) { $deep=Join-Path $deep ('Game builds '+('layer-'*7)+'assets') }
[void][IO.Directory]::CreateDirectory($deep)
$dotnet=(Get-Command dotnet -CommandType Application|Select-Object -First 1).Source

function Test-GameVerification([string]$Directory) {
    $file=Join-Path $Directory 'Play.exe'
    $program=if ($Directory.Length -lt 248) { $file } else { $dotnet }
    $arguments=@()
    if ($program -eq $dotnet) { $arguments+=Join-Path $Directory 'Cosmic.Player.dll' }
    $result=& $program @arguments --verify-build 2>&1
    if ($LASTEXITCODE) {throw "Inspection failed at $($file.Length) characters. $result"}
    if ($Render) {
        $frame=& $program @arguments --verify-startup 2>&1
        if ($LASTEXITCODE -or "$frame" -notmatch 'Rotor ready' -or "$frame" -notmatch 'frames=1') {
            throw "Startup failed at $($file.Length) characters. $frame"
        }
    }
    Write-Output "Verified export under $($Directory.Length) characters"
}

foreach ($test in @(@($root,$deep),@($deep,$root))) {
    $game=Join-Path $test[0] 'Authoring'
    $dest=Join-Path $test[1] 'Staged game Ω'
    $result=& $app --create-project $game --name 'Independent' --template desk-fan 2>&1
    if ($LASTEXITCODE) { throw "Cannot create project under $($game.Length) characters. $result" }
    $result=& $app --export-project "$game/Game.cosmicproject" --destination $dest 2>&1
    if ($LASTEXITCODE) { throw "Cannot export under $($dest.Length) characters. $result" }
    Test-GameVerification $dest
}
$published=Join-Path $root 'Staged game Ω'
foreach ($length in @(233,242,247,248,260,300,384)) {
    if ($length -lt $root.Length+12) { continue }
    $directory=Join-Path $root "Case-$length"
    while ($length-$directory.Length -gt 90) { $directory=Join-Path $directory ('x'*60) }
    $directory=Join-Path $directory ('y'*($length-$directory.Length-1))
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $directory))
    Copy-Item -LiteralPath $published -Destination $directory -Recurse
    Test-GameVerification $directory
}
