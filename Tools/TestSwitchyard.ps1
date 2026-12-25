# Run the real CLI and stdio client against either a development game or
# an extracted build. Keep all recordings and logs in one fresh directory.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Bin,
    [Parameter(Mandatory)] [string] $Scripts,
    [Parameter(Mandatory)] [string] $Assets,
    [Parameter(Mandatory)] [string] $InputFile,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [switch] $Player
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new validation directory.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$tools = Join-Path $Bin 'Cosmic.Tools\release'
$hostDll = Join-Path $tools 'Cosmic.Tools.dll'
$app = Join-Path $Bin 'Cosmic.Player\release\Cosmic.Player.exe'
$checks = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Checks\release\Cosmic.Checks.dll')
$scene = Join-Path $Assets 'Game.scene.json'
$library = Join-Path $Assets 'Game.library.json'
$pack = Join-Path $out 'Switchyard.cpack'
$trace = Join-Path $out 'Express.creplay'
$mode = if ($Player) { '--switchyard-preview' } else { '--switchyard' }
dotnet $checks $mode $Assets $Scripts $hostDll $out
if ($LASTEXITCODE) { throw 'Dispatch, checkpoint or MCP checks failed.' }
& "$tools\CosmicImport.exe" cook $library $pack
if ($LASTEXITCODE) { throw 'Could not cook the dispatch library.' }
# Remove a single cart through the public inspector, in a new file.
# A missing participant must fail before tick one in both hosts.
$broken = Join-Path $out 'Missing cart.scene.json'
$removed = dotnet $hostDll --scene $scene --library $pack --scripts $Scripts --inspect --object 101 --component 5102 --detach --save-as $broken |
    ConvertFrom-Json
if ($LASTEXITCODE -or !$removed.detached) { throw 'Could not produce the incomplete dispatch scene.' }
$bad = @('--scene',$broken,'--library',$pack,'--scripts',$Scripts,'--diagnostics')
$rejected = dotnet $hostDll @bad --ticks 1 2> "$out\Rejected.log"
if ($LASTEXITCODE -ne 1 -or $rejected) { throw 'Tools accepted the incomplete play session or published its state.' }
$lines = @(Get-Content -LiteralPath "$out\Rejected.log" -Encoding utf8 | Where-Object { $_.StartsWith('Cosmic diagnostics ') })
if ($lines.Count -ne 1) { throw 'Missing tool diagnostics on failure.' }
$page = $lines[0].Substring('Cosmic diagnostics '.Length) | ConvertFrom-Json
$failure = $page.records[0]
if ($page.state.playing -or $page.records.Count -ne 1 -or $failure.objectId -ne '1' -or
    $failure.script -ne '5101' -or $failure.phase -ne 'Ready' -or $failure.tick -ne '0' -or
    !$failure.failed -or $failure.message -notlike 'Switchyard needs*') { throw 'Incorrect failed play record.' }
if ($Player) {
    & $app @bad --frames 1 --validation --size 640x360 --pipeline-cache "$out\Cache" --capture "$out\Rejected.png" --record "$out\Rejected.creplay" --benchmark-csv "$out\Rejected.csv" *> "$out\RejectedPlayer.log"
    if ($LASTEXITCODE -ne 1) { throw 'Player accepted an incomplete dispatch board.' }
    $message = Get-Content -LiteralPath "$out\RejectedPlayer.log" -Raw
    if (!$message.Contains("tick=0 object=1 script=5101 phase=Ready failed] $($failure.message)") -or
        $message -match 'VUID-|Validation Error\b|Validation errors: [1-9]') { throw 'Player reported a different failure.' }
    foreach ($extension in 'png','creplay','csv') {
        if (Test-Path -LiteralPath "$out\Rejected.$extension") { throw 'Player published artifacts for an aborted session.' }
    }
}
Write-Host 'The incomplete yard failed at tick zero and retained the controller error after rollback.'
$cli = @('--scene',$scene,'--library',$pack,'--scripts',$Scripts,'--observe','1','5101')
$report = dotnet $hostDll @cli --replay $trace | ConvertFrom-Json
if ($LASTEXITCODE -or $report.state.tick -ne '2160' -or
    $report.fields[0].value.text -ne 'Complete' -or $report.fields[1].value.integer -ne 12 -or
    $report.fields[2].value.integer -ne 12 -or $report.fields[7].value.integer -ne 4095) {
    throw 'Cooked replay did not deliver all 12 carts.'
}
$report | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath "$out\Result.json" -Encoding utf8
Write-Host "The cooked game delivered 12/12 at tick 2160 with $($report.state.objectCount) scene objects."
if (!$Player) { return }

function Invoke-DispatchPlayer([string] $Name, [string] $LibraryFile, [int] $Ticks, [string[]] $Options) {
    $log = Join-Path $out "$Name.log"
    $image = Join-Path $out "$Name.png"
    & $app --scene $scene --library $LibraryFile --scripts $Scripts --size 960x540 --validation --verify --diagnostics --pipeline-cache "$out\Cache" --capture $image @Options 2>&1 |
        Out-File -LiteralPath $log -Encoding utf8
    if ($LASTEXITCODE) { throw "Player failed. See $log" }
    $text = Get-Content -LiteralPath $log -Raw -Encoding utf8
    if ($text -match 'VUID-|Validation Error\b|Validation errors: [1-9]' -or
        $text -cnotmatch '(?m)^Validation errors: 0\r?$' -or
        $text -cnotmatch "(?m)^Cosmic frames=[0-9]+ ticks=$Ticks retries=0 droppedTicks=0 world=[0-9a-f]{16}\r?$" -or
        $text -cnotmatch '(?m)^Managed fixed callback bytes=0\r?$' -or
        !$text.Contains("Headless replay matched all $($report.state.objectCount) world matrices at tick $Ticks") -or
        !(Test-Path -LiteralPath $image -PathType Leaf)) { throw "Unexpected player result. See $log" }
    if ($LibraryFile -eq $pack -and !$text.Contains('imagesDecoded=0 chartsBaked=0')) {
        throw 'Prebuilt game repeated source preparation.'
    }
    if (!$text.Contains('tick=0 object=1 script=5101 phase=Ready] Yard ready period=144 manifest=0') -or
        ($Ticks -eq 2160 -and (!$text.Contains('tick=2160 object=1 script=5101 phase=FixedUpdate] Delivery 12 matched=true score=12') -or
                              [regex]::Matches($text, 'phase=FixedUpdate\] Delivery ').Count -ne 12)) -or
        ($Name -eq 'Keyboard' -and !$text.Contains('tick=14 object=1 script=5101 phase=FixedUpdate] Dispatch started'))) {
        throw "Missing or out-of-order dispatch messages. See $log"
    }
    Write-Host "Switchyard $Name matched headless play at tick $Ticks."
}
function Confirm-DispatchFiles([string] $First, [string] $Second) {
    if ((Get-FileHash -LiteralPath $First).Hash -ne (Get-FileHash -LiteralPath $Second).Hash) {
        throw "Dispatch artifacts differ. Compare $First and $Second"
    }
}

# The JSON input and the independent C# timetable must produce identical
# samples and final matrices. Reopen using just the pack and recording.
Invoke-DispatchPlayer Source $library 2160 @('--frames','540','--input',$InputFile,'--record',"$out\Player.creplay",'--benchmark-csv',"$out\Source.csv")
dotnet $checks --compare-loose-input $scene $Scripts --library $pack $trace "$out\Player.creplay"
if ($LASTEXITCODE) { throw 'Switchyard player recording does not match the independent timetable.' }
Invoke-DispatchPlayer Packed $pack 2160 @('--replay',$trace,'--benchmark-csv',"$out\Packed.csv")
Confirm-DispatchFiles "$out\Source.png" "$out\Packed.png"
Invoke-DispatchPlayer Keyboard $pack 53 @('--window-check','--frames','15','--raster','--record',"$out\Keys.creplay")
$keys = dotnet $hostDll @cli --replay "$out\Keys.creplay" | ConvertFrom-Json
if ($LASTEXITCODE -or $keys.state.tick -ne '53' -or $keys.fields[0].value.text -ne 'Running' -or
    $keys.fields[8].value.integer -ne 40) { throw 'The physical space key did not dispatch the first cart at tick 14.' }
Write-Host 'The player, packaged library, CLI and agent agreed on every shipment.'
