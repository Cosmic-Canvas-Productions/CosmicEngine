# Run in a trusted checkout. All fixtures stay in a private test directory.
#requires -Version 7.4
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$repo=Split-Path -Parent $PSScriptRoot
$driver=Join-Path $repo 'Tools/Build'
. "$driver/Storage.ps1"
. "$driver/Graph.ps1"
. "$driver/Actions.ps1"
$Command='Build'
$TrustedProject=$null
function Assert-Rule([bool] $Pass,[string] $Label) {
    if (!$Pass) { throw "Failed policy check $Label" }
    Write-Host "Passed $Label"
}
function Assert-Refused([scriptblock] $Request,[string] $Label) {
    $rejected=$false
    try { & $Request } catch { $rejected=$true }
    Assert-Rule $rejected $Label
}
$base=& "$driver/Path.ps1" Root
Assert-Rule ($base -eq "$repo\out") 'output root'
foreach ($area in 'Headless','Desktop','Core','Physics','Switchyard','Managed','Cache','Tests','Staging','Logs','Temporary','Reports') {
    Assert-Rule ((& "$driver/Path.ps1" $area).StartsWith("$base\")) "output area $area"
}
Assert-Refused { & "$driver/Path.ps1" Root '../build/snapshots' } 'output traversal'
$player=Get-CosmicGraph Player
Assert-Rule (!$player.Samples -and !$player.Demo -and !$player.Studio -and !$player.Headless) 'standalone player'
Assert-Rule (!(Get-CosmicGraph Studio).Player) 'independent editor'
Assert-Rule (!(Get-CosmicGraph MCP).Native.Contains('Desktop')) 'headless MCP'
Assert-Rule ((Get-CosmicGraph MCP).Managed.Contains('Cosmic.MCP') -and
    !(Get-CosmicGraph MCP).Managed.Contains('Cosmic.Tools')) 'dedicated agent entry'
Assert-Rule ((Get-CosmicGraph CLI).Managed.Contains('Cosmic.Tools') -and
    !(Get-CosmicGraph CLI).Managed.Contains('Cosmic.MCP')) 'independent CLI'
Assert-Rule ((Get-CosmicGraph StudioKit).Managed.Contains('Cosmic.MCP')) 'kit includes dedicated agent'
foreach ($key in 'Core','Headless','Runtime','Player','CLI','MCP','Studio','StudioKit','Orbit','Meridian','Relay','Switchyard','Starline','StudioTests') {
    foreach ($project in (Get-CosmicGraph $key).Managed.Values) {
        if (![IO.File]::Exists((Join-Path $repo $project))) { throw "Missing $key project at $project" }
    }
}
foreach ($project in 'Tools/Authoring/Cosmic.Authoring.csproj','Tools/MCP/Transport/Cosmic.Transport.csproj',
        'Tools/CommandLine/Cosmic.Tools.csproj','Tools/MCP/Cosmic.MCP.csproj','Studio/Editor/Cosmic.Studio.csproj') {
    $file=Join-Path $repo $project
    $model=[xml](Get-Content -LiteralPath $file -Raw)
    foreach ($reference in $model.SelectNodes('//ProjectReference')) {
        $dependency=[IO.Path]::GetFullPath($reference.Include,(Split-Path -Parent $file))
        if (![IO.File]::Exists($dependency)) { throw "Missing project reference $dependency" }
        $info=[xml](Get-Content -LiteralPath $dependency -Raw)
        if ($info.SelectSingleNode('//OutputType[text()="Exe" or text()="WinExe"]')) {
            throw "$project references an executable at $dependency"
        }
    }
}
Assert-Rule (!(Select-String -LiteralPath "$repo/cmake/Hosts.cmake" -Pattern 'Samples/')) 'sample-free native hosts'
Assert-Rule (!(Get-CosmicGraph Scripting).Native.Count) 'independent scripting API'
Assert-Rule (!(Get-CosmicGraph Runtime).Managed.Count) 'native runtime'
$fixture=Join-Path $base "Tests/BuildPolicy-$([guid]::NewGuid().ToString('N'))"
$logs=Join-Path $fixture 'Temporary/BuildLogs'
$null=[IO.Directory]::CreateDirectory($logs)
$before=@{}
$after=@{}
$null=Get-CosmicFootprint $fixture $before
$native=Join-Path $fixture 'Build/Fixture'
$null=[IO.Directory]::CreateDirectory($native)
foreach ($leaf in 'new.obj','game.dll','game.lib','static.lib','tool.exe','readme.txt') {
    Set-Content -LiteralPath "$native/$leaf" -Value 'test'
}
$transcript=Join-Path $logs 'test.log'
Set-Content -LiteralPath $transcript -Value '  3>Generating shaders/example.h','  Baking textures','csc.dll /out:Game.dll'
$null=Get-CosmicFootprint $fixture $after
$counts=Get-CosmicWorkCounts $transcript $before $after
Assert-Rule ($counts.NativeSources -eq 1 -and $counts.Links -eq 2 -and $counts.Archives -eq 1) 'changed native outputs'
Assert-Rule ($counts.Shaders -eq 1 -and $counts.Cooks -eq 1 -and $counts.ManagedCompiles -eq 1) 'shader, cook and C# transcript'
$same=Get-CosmicWorkCounts "$logs/absent.log" $after $after
Assert-Rule (!(($same.PSObject.Properties.Value | Measure-Object -Sum).Sum)) 'no work on unchanged inputs'
$file=Join-Path $logs "$([guid]::NewGuid().ToString('N')).log"
Set-Content -LiteralPath $file -Value 'test log'
Save-CosmicLogReceipt $file 'policy fixture'
$receipt=[IO.Path]::ChangeExtension($file,'.json')
$usage=Get-CosmicFootprint $fixture
Assert-Rule (@(Get-CosmicCleanupPreview $usage).Count -eq 0) 'recent records retained'
$entry=Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
$entry.lastUse=[datetimeoffset]::UtcNow.AddDays(-9).ToString('O')
$entry | ConvertTo-Json | Set-Content -LiteralPath $receipt
Set-Content -LiteralPath "$logs/unknown.log" -Value 'personal data'
Set-Content -LiteralPath "$logs/Game.cosmicproject" -Value 'unowned fixture'
$candidates=@(Get-CosmicCleanupPreview $usage)
Assert-Rule ($candidates.Count -eq 1 -and $candidates[0].Path -eq [IO.Path]::GetFullPath($file)) 'only an unchanged owned disposable transcript'
$lease=[IO.File]::Open($file,'Open','ReadWrite','None')
try { Assert-Rule (@(Get-CosmicCleanupPreview $usage).Count -eq 0) 'in-use output retained' }
finally { $lease.Dispose() }
Set-Content -LiteralPath $file -Value 'edit log'
[IO.File]::SetLastWriteTimeUtc($file,[datetime]::new($entry.ticks,[DateTimeKind]::Utc))
Assert-Rule (@(Get-CosmicCleanupPreview $usage).Count -eq 0) 'same-size replacement retained'
Assert-Rule ([IO.File]::Exists($file) -and [IO.File]::Exists("$logs/unknown.log")) 'preview preserves files'
$usage.Bytes=49GB
$usage.FreeBytes=60GB
Assert-Refused { Assert-CosmicBudget $usage 2GB $false -WarningAction SilentlyContinue } 'large operation over budget'
$usage.FreeBytes=1GB
Assert-Refused { Assert-CosmicBudget $usage 2GB $true } 'disk space floor'
$usage.SkippedLinks=@('redirected')
Assert-Refused { Get-CosmicCleanupPreview $usage } 'redirected paths'
Write-Host "Build policy checks passed. Fixtures at $fixture"
