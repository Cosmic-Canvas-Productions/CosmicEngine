# Re-run each segment as a separate exported process. Compare at the saved
# tick and at the final displayed frame, which can be several ticks later.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Player,
    [Parameter(Mandatory)] [string] $Pilot,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [Parameter(Mandatory)] [string] $Cache,
    [ValidateSet('Balance','Moonwake')] [string] $Template='Balance'
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$app=(Get-Item -LiteralPath $Player).FullName
$scripted=(Get-Item -LiteralPath $Pilot).FullName
$segment=if ($Template -eq 'Moonwake') {'Wave'}else{'Station'}
$bytes=if ($Template -eq 'Moonwake') {132}else{156}
$expected=@(Get-Content -LiteralPath "$scripted/${segment}s.json" -Raw | ConvertFrom-Json)
if ($expected.Count -ne 3) {throw "Expected three $Template segments."}
$folder=(New-Item -ItemType Directory -Path $OutputDirectory).FullName
$progress=(New-Item -ItemType Directory -Path "$folder/Progress").FullName
$enabled=@('--use-save-profile','--checkpoint-directory',$progress)
$checks=@('--pipeline-cache',$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Cache),'--validation','--diagnostics','--size','1280x720')
function Read-Progress([string]$Name) {
    $reply=& $app @enabled --checkpoint-info
    if ($LASTEXITCODE) {throw "Unable to inspect $Name"}
    $reply | Set-Content -LiteralPath "$folder/$Name.json" -Encoding utf8NoBOM
    return ($reply | ConvertFrom-Json)
}

function Invoke-Segment([string]$Name,[int]$Ticks,[string]$Commands='',[switch]$Fresh) {
    if ($Ticks -le 0 -or $Ticks%4) {throw 'Expected one or more complete player frames'}
    $options=if ($Fresh) {@('--no-checkpoints','--verify')}else{$enabled}
    if ($Commands) {$options+=@('--input',$Commands)}
    $image="$folder/$Name.png"
    $log="$folder/$Name.log"
    & $app @checks @options --frames ($Ticks/4) --capture $image *> $log
    $code=$LASTEXITCODE
    $text=Get-Content -LiteralPath $log -Raw
    if ($code -or $text.Contains('VUID-') -or !$text.Contains('Validation errors: 0') -or
        !$text.Contains('Managed fixed callback bytes=0') -or !$text.Contains("ticks=$Ticks ") -or
        $text -notmatch 'world=([a-f0-9]{16})') {
        throw "$Name failed. Inspect $log"
    }
    $world=$Matches[1]
    return [PSCustomObject]@{Run=$Name;Ticks=$Ticks;World=$world;Image=(Get-FileHash -LiteralPath $image).Hash}
}

if ((Read-Progress 'Initial').Version -ne 'empty') {throw 'Expected an empty slot'}
$traces=@(for ($i=1;$i -le 3;++$i) {
    $goal=$expected[$i-1]
    $run=Invoke-Segment "$segment$i" $goal.session "$scripted/$segment$i.json"
    $saved=Read-Progress "Checkpoint$i"
    if ($goal.$segment -ne $i -or $saved.Selected -ne [string]$i -or $saved.Recovered -or
        $saved.Records -ne 1 -or $saved.Bytes -ne $bytes -or $saved.Tick -ne [string]$goal.game -or
        !$saved.Version.EndsWith('.'+$goal.hash) -or $run.World -ne $goal.world) {
        throw "Checkpoint or world diverged at $segment $i"
    }
    $run
})
$complete=Invoke-Segment 'Complete' 120
if ((Read-Progress 'Completed').Version -ne $saved.Version) {throw 'Completion republished an unchanged slot'}
'[{"ticks":1,"taps":["Restart"]}]' | Set-Content -LiteralPath "$folder/Restart.json" -Encoding utf8NoBOM
$reset=Invoke-Segment 'Restart' 120 "$folder/Restart.json"
$resumed=Invoke-Segment 'Resumed' 120
$fresh=Invoke-Segment 'Fresh' 120 -Fresh
$last=Read-Progress 'Reset'
if ($last.Latest -ne '4' -or $last.Selected -ne '4' -or [ulong]$last.Tick -ne 1+[ulong]$expected[2].game -or
    $reset.World -ne $fresh.World -or $resumed.World -ne $fresh.World -or
    $reset.Image -ne $fresh.Image -or $resumed.Image -ne $fresh.Image -or
    $complete.Image -eq $fresh.Image -or $complete.World -eq $fresh.World) {
    throw 'Reset did not reproduce the original state or completion was lost.'
}
$traces+=@($complete,$reset,$resumed,$fresh)
$traces | Export-Csv -LiteralPath "$folder/Views.csv" -NoTypeInformation -Encoding utf8
$traces | Format-Table
Write-Host "$Template matched all three saves and four launches after completion. Reset and fresh images are byte-identical."
