# Verify window policy independently from physical and logical input tapes.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tools,
    [Parameter(Mandatory)][string]$Output
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new window test folder.' }
$null=[IO.Directory]::CreateDirectory($root)
$app=(Get-Item -LiteralPath $Tools).FullName
$game="$root/Window game"
$build="$root/Build"
function Invoke-WindowCase([string]$Name,[string]$Program,[string[]]$Arguments,[string]$Match,[int]$ExitCode=0) {
    $log="$root/$Name.log"
    & $Program @Arguments *> $log
    $code=$LASTEXITCODE
    $report=Get-Content -LiteralPath $log -Raw
    if ($code -ne $ExitCode -or $report -notmatch $Match -or $report -match 'VUID-|Unhandled exception') {
        throw "$Name failed ($code). See $log. $report"
    }
    Write-Output "Passed $Name"
}
Invoke-WindowCase 'Create' $app @('--create-project',$game,'--name','Wind gauge','--template','desk-fan') 'Wind gauge'
[IO.File]::WriteAllText("$game/Scripts/Rotor.cs",@'
using Cosmic;
[assembly: GameAction(1,"Menu","Key.Escape")]
[assembly: GameAction(2,"Use","Key.E")]
[assembly: GameAction(3,"Point","Mouse.Left")]
[Script(1)]
public sealed class Meter : Behaviour,IReplayState
{
    [Expose(1, Minimum = -180, Maximum = 180)]
    public float Rate=45;
    private ulong score;
    public ulong ReplayChecksum=>score;
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.GameTick==30) item.RequestExit();
        if (item.Buttons.Pressed(1)) score+=10;
        if (item.Buttons.Pressed(2)) score+=5;
        if (item.Buttons.Pressed(3)) score+=3;
        score+=(ulong)item.Input.Text.Length;
        item.Local.M41+=item.Move.X*.01f;
        item.Local.M42+=item.Move.Y*.01f;
    }
}
'@)
$null=[IO.Directory]::CreateDirectory("$game/ProjectSettings")
[IO.File]::WriteAllText("$game/ProjectSettings/Windows.json",@'
{
  "format":1,"default":"Player","profiles":[
    {"name":"Player","requireSaved":false,"requireAudio":false,"minimumLevels":0,"maximumMiB":0,"streaming":null,
     "window":{"width":384,"height":216,"display":256,"fullscreen":false,"developerKeys":false,"escapeExits":true,"maxCatchUp":3}}
  ]
}
'@)
Invoke-WindowCase 'Export' $app @('--export-project',"$game/Game.cosmicproject",'--destination',$build) 'Wind gauge'
$manifest=Get-Content -LiteralPath "$build/Game.cosmicbuild" -Raw|ConvertFrom-Json
if ($manifest.cosmicBuild -ne 9 -or $manifest.window.width -ne 384 -or $manifest.window.height -ne 216 -or
    $manifest.window.developerKeys -or $manifest.window.maxCatchUp -ne 3) {throw 'Lost the window profile'}
$play="$build/Play.exe"
$common=@('--raster','--mute','--diagnostics','--validation','--no-checkpoints','--pipeline-cache',"$root/Window cache")
$events="$root/Menu.json"
$expected="$root/MenuInput.json"
$trace="$root/Menu.creplay"
[IO.File]::WriteAllText("$root/Controls.json",'{"cosmicBindings":1,"controls":{"MoveRight":["Key.Q"],"Use":["Key.F5","Key.F6","Key.F7"]}}')
[IO.File]::WriteAllText($events,@'
[
  {"frame":0,"kind":"down","key":"Key.Q"},
  {"frame":0,"kind":"down","key":"Key.F7"},
  {"frame":1,"kind":"up","key":"Key.Q"},
  {"frame":1,"kind":"up","key":"Key.F7"},
  {"frame":1,"kind":"down","key":"Key.Escape"},
  {"frame":1,"kind":"up","key":"Key.Escape"},
  {"frame":1,"kind":"text","text":"Ω船"},
  {"frame":2,"kind":"touchDown","x":0.25,"y":0.5},
  {"frame":3,"kind":"touchUp","x":0.25,"y":0.5}
]
'@)
[IO.File]::WriteAllText($expected,@'
[
  {"ticks":4,"horizontal":1,"held":["Use"]},
  {"ticks":4,"taps":["Menu"],"extra":{"text":"Ω船","menu":["Cancel"]}},
  {"ticks":4,"held":["Point"],"extra":{"pointer":{"x":0.25,"y":0.5}}},
  {"ticks":4,"extra":{"pointer":{"x":0.25,"y":0.5}}}
]
'@)
$check=$common+@('--bindings',"$root/Controls.json",'--window-events',$events,'--frames','4','--verify')
Invoke-WindowCase 'Menu' $play ($check+@('--input',$expected,'--record',$trace)) 'Headless replay matched .*tick 16'
$report=Get-Content -LiteralPath "$root/Menu.log" -Raw
if ($report -notmatch 'Requested display 256 is unavailable' -or
    $report -notmatch 'developerKeys=0 escapeExits=1 maxCatchUp=3 testEvents=9') { throw 'Incorrect runtime policy' }
Invoke-WindowCase 'Rebound' $play ($check+@('--input',$expected,'--developer-keys','--display','0')) 'Headless replay matched .*tick 16'
Invoke-WindowCase 'Replay' $play ($common+@('--verify','--replay',$trace)) 'Headless replay matched .*tick 16'
[IO.File]::WriteAllText("$root/Wrong.json",'[{"ticks":16}]')
Invoke-WindowCase 'Mismatch' $play ($check+@('--input',"$root/Wrong.json")) 'expected input at tick 1' 1
[IO.File]::WriteAllText("$root/OutOfOrder.json",'[{"frame":1,"kind":"up","key":"Key.E"},{"frame":0,"kind":"down","key":"Key.E"}]')
Invoke-WindowCase 'Order' $play @('--frames','3','--window-events',"$root/OutOfOrder.json") 'Order events' 1
[IO.File]::WriteAllText("$root/Pauses.json",@'
[
  {"frame":0,"kind":"down","key":"Key.S"},
  {"frame":1,"kind":"down","key":"Key.F7"},{"frame":1,"kind":"up","key":"Key.F7"},
  {"frame":3,"kind":"down","key":"Key.F6"},{"frame":3,"kind":"up","key":"Key.F6"},
  {"frame":4,"kind":"up","key":"Key.S"},
  {"frame":4,"kind":"down","key":"Key.F7"},{"frame":4,"kind":"up","key":"Key.F7"},
  {"frame":5,"kind":"down","key":"Key.E"},{"frame":5,"kind":"up","key":"Key.E"}
]
'@)
[IO.File]::WriteAllText("$root/PausedInput.json",'[{"ticks":5,"vertical":-1},{"ticks":4},{"ticks":4,"taps":["Use"]}]')
Invoke-WindowCase 'Pause' $play ($common+@('--display','0','--developer-keys','--frames','6','--window-events',"$root/Pauses.json",
    '--input',"$root/PausedInput.json",'--verify')) 'Headless replay matched .*tick 13'
Invoke-WindowCase 'Limit' $play @('--max-catch-up','0') 'between 1 and 120' 1
Invoke-WindowCase 'VisibleMode' $play @('--visible','--window-check','--frames','12') 'Use --visible with --frames' 1
Invoke-WindowCase 'Preset' $play ($common+@('--bindings',"$root/Controls.json",'--frames','6','--window-check','--verify')) 'Headless replay matched .*tick 17'
# A fixed run deliberately exceeds the profiling ring without a window.
Invoke-WindowCase 'Tail' $play ($common+@('--profile','phases','--trace',"$root/Tail.json",'--frames','640',
    '--size','160x90')) 'ticks=2560'
$tail=(Get-Content -LiteralPath "$root/Tail.json" -Raw | ConvertFrom-Json).measurements
if ($tail.profileTicksMissed -ne 512 -or $tail.framesSubmitted -ne 640 -or $tail.interactive -ne 0 -or
    $null -ne $tail.firstWindowSubmitFromEntryNs -or $null -ne $tail.firstVisiblePixelNs -or
    $tail.presentationRequests -ne 0 -or $tail.firstSubmitFromEntryNs -le 0) { throw 'Incorrect offscreen measurements' }
# Exercise a real window and scripted exit on a desktop isolated from user input.
if (-not ('PlayerWindowCheck' -as [type])) { Add-Type -Path "$PSScriptRoot/../Tests/PlayerWindow.cs" }
$visible=@('--visible','--frames','2000','--mute','--raster','--no-checkpoints','--validation','--diagnostics',
    '--trace','Visible.json','--benchmark-csv','Visible.csv','--profile','phases',
    '--record','Exit.creplay','--verify','--pipeline-cache','Window cache')
$code=[PlayerWindowCheck]::Run($build,$root,$visible)
if ($code) { throw "Visible window test returned $code. See $root" }
Invoke-WindowCase 'ScriptExit' $play ($common+@('--verify','--replay',"$root/Exit.creplay")) 'Headless replay matched .*tick 30'
$run=(Get-Content -LiteralPath "$root/Visible.json" -Raw|ConvertFrom-Json).measurements
$csv=@(Import-Csv -LiteralPath "$root/Visible.csv")
if ($run.interactive -ne 1 -or $run.profileTicksMissed -ne 0 -or $run.droppedEvents -ne 0 -or
    $run.framesSubmitted -ne $csv.Count -or $csv.Count -lt 2 -or $csv.Count -ge 2000 -or
    $run.manifestReadyFromEntryNs -le 0 -or $run.scriptsReadyFromEntryNs -lt $run.manifestReadyFromEntryNs -or
    $run.nativeCallFromEntryNs -lt $run.scriptsReadyFromEntryNs -or $run.firstSubmitFromEntryNs -lt $run.nativeCallFromEntryNs -or
    $run.firstWindowSubmitFromEntryNs -lt $run.firstSubmitFromEntryNs -or $run.firstWindowSubmission -ne $csv[0].SubmissionId) {
    throw 'Missing or inconsistent visible window timing'
}
if ($run.presentationReports + $run.unreportedPresentations -ne $run.presentationRequests -or
    $run.visibleReports -gt $run.presentationReports -or
    ($run.visibleReports -eq 0) -ne ($null -eq $run.firstVisiblePixelNs)) { throw 'Incorrect presentation feedback counters' }
if ($run.visibleReports) {
    $shown=$csv|Where-Object { $_.SubmissionId -eq $run.firstVisibleSubmission }|Select-Object -First 1
    if (!$shown -or [uint64]$shown.FirstPixelVisibleNs -ne $run.firstVisiblePixelNs -or
        [uint64]$shown.TimeDomainId -ne $run.firstVisibleTimeDomain) { throw 'Visible timestamp disagrees with timeline' }
}
Write-Output "Verified script exit and $($run.framesSubmitted) submissions, $($run.visibleReports) visible timestamps."
$global:LASTEXITCODE=0
