# Run against the development binaries or a rebuilt game in the extracted kit.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Bin,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $StarterDirectory,
    [string] $PlayerModule,
    [switch] $Player
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new Relay verification folder.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$root = (Get-Item -LiteralPath "$PSScriptRoot\..").FullName
$bin = (Get-Item -LiteralPath $Bin).FullName
$checks = "$bin\Cosmic.Checks\release\Cosmic.Checks.dll"
$hostBin = $bin
if ($StarterDirectory) {
    $project = (Get-Item -LiteralPath $StarterDirectory).FullName
    $hostBin = "$project\bin"
    $game = "$project\Relay"
    $catalog = "$project\Game\Orbit.assets.json"
    $scripts = "$game\bin\Release\net10.0\Game.dll"
    $bundled = "$game\Compiled"
    $launcher = "$project\PlayRelay.cmd"
    & "$project\Project.ps1" -GameDirectory $game -Catalog $catalog -BuildOnly
} else {
    $game = "$root\Samples\Games\Relay"
    $catalog = "$root\Samples\Games\Orbit\Orbit.assets.json"
    $bundled = "$bin\Relay\release"
    $scripts = "$bundled\Relay.dll"
    $launcher = "$root\PlayRelay.cmd"
}

function Assert-RelayFile([string] $First, [string] $Second) {
    if ((Get-FileHash -LiteralPath $First).Hash -ne (Get-FileHash -LiteralPath $Second).Hash) {
        throw "Relay differs. See $First and $Second"
    }
}
foreach ($file in 'Cosmic.dll','CosmicNative.dll','CosmicPhysics.dll') {
    Assert-RelayFile "$hostBin\Cosmic.Tools\release\$file" "$bin\Cosmic.Checks\release\$file"
    if ($Player -and $file -ne 'CosmicNative.dll') {
        Assert-RelayFile "$hostBin\Cosmic.Player\release\$file" "$bin\Cosmic.Checks\release\$file"
    }
}
if ($Player) {
    # The player embeds the scene bridge in its rendering module. Compare
    # it to the built host or, for the kit, the checked source player.
    if (!$PlayerModule) {
        if (!$StarterDirectory) { throw 'Supply the built player module for Relay verification.' }
        $PlayerModule = "$bin\Cosmic.Player\release\CosmicNative.dll"
    }
    Assert-RelayFile "$hostBin\Cosmic.Player\release\CosmicNative.dll" $PlayerModule
}

$scene = "$game\Assets\Game.scene.json"
$hostDll = "$hostBin\Cosmic.Tools\release\Cosmic.Tools.dll"
$trace = "$out\Lap.creplay"
$config = "$out\Client.json"
dotnet $checks --relay $scene $catalog $scripts $out
if ($LASTEXITCODE) { throw 'The physics lap or a worker replay failed.' }
$result = Get-Content -LiteralPath "$out\Lap.json" -Raw | ConvertFrom-Json
if ($StarterDirectory) {
    Assert-RelayFile $trace "$bundled\Lap.creplay"
    $json = & "$project\Project.ps1" -GameDirectory $game -Catalog $catalog -McpConfig -Replay $trace -Diagnostics -ReloadScripts -Preview:$Player
} else {
    Copy-Item -LiteralPath $trace -Destination $bundled
    $params = @($hostDll,'--stdio','--scene',$scene,'--catalog',$catalog,'--scripts',$scripts,
                '--diagnostics','--reload-scripts','--replay',$trace)
    if ($Player) { $params += @('--preview','--preview-cache',"$out\Cache") }
    $json = @{mcpServers=@{cosmic=@{command='dotnet';args=$params}}} | ConvertTo-Json -Depth 6
}
[IO.File]::WriteAllText($config,($json -join [Environment]::NewLine),[Text.UTF8Encoding]::new($false))
dotnet $checks --relay-agent $config $out
if ($LASTEXITCODE) { throw 'The MCP driver could not reproduce the physics lap.' }

if ($Player) {
    $app = "$hostBin\Cosmic.Player\release\Cosmic.Player.exe"
    if ($result.ticks % 4) { throw 'Use an integral number of offscreen frames for the capture test.' }
    $frames = [int]($result.ticks / 4)
    $base = @('--scene',$scene,'--catalog',$catalog,'--scripts',$scripts,'--pipeline-cache',"$out\Cache",
              '--size','960x540','--validation','--diagnostics','--verify')
    $record = "$out\Recorded.creplay"
    foreach ($pass in 'Live','Recorded') {
        $params = $base + @('--capture',"$out\$pass.png")
        if ($pass -eq 'Live') { $params += @('--input',"$out\Lap.input.json",'--frames',$frames,'--record',$record) }
        else { $params += @('--replay',$record) }
        $log = "$out\$pass.log"
        & $app @params 2>&1 | Out-File -LiteralPath $log -Encoding utf8
        $code = $LASTEXITCODE
        $data = Get-Content -LiteralPath $log -Raw
        if ($code -or $data -notmatch 'Validation errors: 0' -or $data -match 'VUID-' -or
            $data -notmatch 'Managed fixed callback bytes=0\b' -or
            $data -notmatch "frames=$frames ticks=$($result.ticks) retries=0 droppedTicks=0 world=$($result.world)\b") {
            throw "Relay player verification failed. See $log"
        }
    }
    dotnet $checks --compare-loose-input $scene $scripts --catalog $catalog $trace $record --states "$out\Recorded.states.json"
    if ($LASTEXITCODE) { throw 'Relay player recording does not match the independent lap.' }
    Assert-RelayFile "$out\Live.png" "$out\Recorded.png"
    & $launcher --check 2>&1 | Out-File -LiteralPath "$out\Launch.log" -Encoding utf8
    if ($LASTEXITCODE -or !(Select-String -LiteralPath "$out\Launch.log" -Quiet -SimpleMatch "world=$($result.world)")) {
        throw "Relay launcher diverged. See $out\Launch.log"
    }
}
Write-Host "Relay verified in $out"
