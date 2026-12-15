# Exercise the extracted kit in an isolated project and local save root.
# No interactive play, recordings, user profile or installed editor needed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Kit,
    [Parameter(Mandatory)] [string] $OutputDirectory
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$dir=(Get-Item -LiteralPath $Kit).FullName
$root=(New-Item -ItemType Directory -Path $OutputDirectory).FullName
$project="$root/Wind & Ω"
$target=[IO.Path]::Combine($root,"Windows")
$local=(New-Item -ItemType Directory -Path "$root/UserData").FullName
$manual=(New-Item -ItemType Directory -Path "$root/Manual").FullName
$cache=[IO.Path]::GetFullPath("$root/ExportCache")
& "$dir/NewGame.ps1" -Template DeskFan -Destination $project -Name 'Whirl Ω'
if ($LASTEXITCODE) {throw 'Failed to create a desktop fan'}
$file=& "$dir/ExportGame.ps1" -TrustedProject $project -Destination $target
if ($LASTEXITCODE -or $file.Directory -ne $target -or $file.Packed) {throw 'Failed to export the game'}
$file | ConvertTo-Json | Set-Content -LiteralPath "$root/Export.json" -Encoding utf8
$app="$target/Play.exe"
function Invoke-Player([string]$Name,[string[]]$Arguments,[bool]$Pass=$true) {
    $out="$root/$Name.log"
    & $app @Arguments *> $out
    $code=$LASTEXITCODE
    if (($code -eq 0) -ne $Pass) {
        Get-Content -LiteralPath $out -Tail 10
        throw "$Name failed with $code"
    }
    "$Name returned $code"
}
function Get-SaveInfo([string]$Folder,[string]$Name,[string[]]$Settings) {
    Invoke-Player $Name (@('--checkpoint-info','--checkpoint-directory',$Folder)+$Settings) | Out-Host
    $data=(Get-Content -LiteralPath "$root/$Name.log" -Raw | ConvertFrom-Json)
    if (!$data.Version) {throw "Missing checkpoint version $Name"}
    return $data
}
function Invoke-Frames([string]$Name,[int]$Frames,[string[]]$Options) {
    $settings=@('--frames',[string]$Frames,'--capture',"$root/$Name.png",'--size','1280x720','--pipeline-cache',$cache,'--diagnostics','--validation','--verify') + $Options
    Invoke-Player $Name $settings | Out-Host
    $log=Get-Content -LiteralPath "$root/$Name.log" -Raw
    if ($log -notmatch 'Validation errors: 0' -or $log -notmatch 'Managed fixed callback bytes=0' -or $log -notmatch 'Headless replay matched') {
        throw "$Name missing independent confirmation"
    }
    if ($log -notmatch 'world=([a-f0-9]+)') {throw "$Name missing digest"}
    [pscustomobject]@{Name=$Name;Frames=$Frames;Digest=$Matches[1];Image=(Get-FileHash -LiteralPath "$root/$Name.png").Hash}
}
Invoke-Player 'Verification' @('--verify-build')
$profile=@('--checkpoint-directory',$local,'--use-save-profile')
$before=Get-SaveInfo $local 'Empty' @('--use-save-profile')
if ($before.Version -ne 'empty') {throw 'Unexpected progress in the isolated save directory'}
$a=Invoke-Frames 'Start' 32 $profile
$first=Get-SaveInfo $local 'First' @('--use-save-profile')
if ($first.Tick -ne '128' -or $first.Records -ne 1 -or $first.Selected -ne '1') {throw 'First save is incorrect'}
$b=Invoke-Frames 'Continue' 32 $profile
$second=Get-SaveInfo $local 'Second' @('--use-save-profile')
if ($second.Tick -ne '256' -or $second.Selected -ne '2') {throw 'Second save is incorrect'}
$c=Invoke-Frames 'Control' 64 @('--no-checkpoints')
if ($c.Digest -ne $b.Digest -or $a.Digest -eq $c.Digest) {throw 'Continuation did not match uninterrupted play'}
$flags=@('--checkpoint-directory',$manual,'--checkpoint-slot','4294967295')
$d=Invoke-Frames 'Manual' 32 ($flags+@('--write-checkpoint','empty'))
$prefix=Get-SaveInfo $manual 'New' @('--checkpoint-slot','4294967295')
$e=Invoke-Frames 'Resume' 32 ($flags+@('--resume-checkpoint'))
$beforeUpdate=Get-SaveInfo $manual 'Read' @('--checkpoint-slot','4294967295')
if ($beforeUpdate.Version -ne $prefix.Version -or $e.Digest -ne $b.Digest -or $d.Digest -ne $a.Digest -or $d.Image -ne $a.Image -or $e.Image -ne $b.Image) {throw 'Manual and automatic checkpoints differ'}
$f=Invoke-Frames 'Update' 32 ($flags+@('--resume-checkpoint','--write-checkpoint',$prefix.Version))
if($f.Digest -ne $b.Digest -or $f.Image -ne $b.Image){throw 'Versioned update differs'}
Invoke-Player 'Stale' ($flags+@('--frames','1','--write-checkpoint',$prefix.Version)) $false
Invoke-Player 'Substitution' ($flags+@('--checkpoint-info','--game-id',([Guid]::NewGuid().ToString()))) $false
Invoke-Player 'Mixed' ($profile+@('--frames','2','--checkpoint-slot','0')) $false
Invoke-Player 'Incompatible' ($flags+@('--frames','2','--resume-checkpoint','--record',"$root/unexpected.creplay")) $false
if (Test-Path -LiteralPath "$root/unexpected.creplay") {throw 'An unportable recording survived'}
Invoke-Player 'Recheck' @('--verify-build')

# These variants live only in the throwaway test project. The shipping
# template contains no environment switches or synthetic failure paths.
$path="$project/Scripts/Rotor.cs"
$code=[IO.File]::ReadAllText($path)
$body=@'
    private static readonly string? Test=System.Environment.GetEnvironmentVariable("COSMIC_SAVE_TEST");
    private static int attempts;

    public void WriteState(StateWriter writer)
    {
        if (Test=="Encode" || Test=="AskEncode") throw new System.IO.IOException("Injected save error");
        writer.Write(Angle+(Test=="Mismatch" ? ++attempts : 0));
    }
    public override void OnStop()
    {
        if (Test=="Stop") throw new System.InvalidOperationException("Injected cleanup error");
    }
'@
if (!$code.Contains('public void WriteState(StateWriter writer) => writer.Write(Angle);') -or
    !$code.Contains('if (item.RestoredTick.HasValue)')) { throw 'Unexpected motor template' }
$code=$code.Replace('public void WriteState(StateWriter writer) => writer.Write(Angle);',$body)
$code=$code.Replace('if (item.RestoredTick.HasValue)',@'
if (Test=="Reference")
        {
            // Derive the reference independently. The motor accumulates
            // 128 float increments and the result need not be exactly 48.
            for (int tick=0;tick<128;++tick)
                Angle=(Angle+DegreesPerSecond*(float)(1.0/120.0))%360;
        }
        if (Test=="Start") throw new System.InvalidOperationException("Injected startup error");
        if (item.RestoredTick.HasValue || Test=="Reference")
'@)
$code=$code.Replace('float speed = DegreesPerSecond',@'
if (Test=="Update") throw new System.InvalidOperationException("Injected update error");
        float speed = DegreesPerSecond
'@)
$code=$code.Replace('[assembly: SaveOnExit(0)]',@'
[assembly: SaveOnExit(0)]
[assembly: SaveOnCheckpoint(0)]
'@)
$code=$code.Replace('float speed = DegreesPerSecond',@'
if (item.Time.Tick==4 && Test!=null && Test.StartsWith("Ask",System.StringComparison.Ordinal))
        {
            bool accepted=item.TryRequestCheckpoint();
            if (accepted==(Test=="AskDisabled")) throw new System.InvalidOperationException("Wrong checkpoint permission");
            if (Test=="AskInvalid")
            {
                item.Local.M44=0;
                return;
            }
        }
        if (item.Time.Tick==5 && Test=="AskThenFail")
            throw new System.InvalidOperationException("Injected failure after a confirmed tick");
        float speed = DegreesPerSecond
'@)
[IO.File]::WriteAllText($path,$code)
$testFolder=[IO.Path]::Combine($root,"Faults")
& "$dir/ExportGame.ps1" -TrustedProject $project -Destination $testFolder | Out-Null
if ($LASTEXITCODE) {throw 'Failed to build checkpoint test variants'}
$app="$testFolder/Play.exe"
$original=[Environment]::GetEnvironmentVariable('COSMIC_SAVE_TEST')
try {
    # A continuously rendered view accumulates history across 64 frames.
    # Compare against a fresh 32-frame run with the same initial angle as
    # the restored run, but with all game-save behavior turned off.
    $env:COSMIC_SAVE_TEST='Reference'
    $g=Invoke-Frames 'Reference' 32 @('--no-checkpoints')
    if ($g.Digest -ne $b.Digest -or $g.Image -ne $b.Image) {throw 'Restored and initialized poses differ'}
    $faults=[ordered]@{
        Start='Injected startup error'
        Update='Injected update error'
        Encode='Injected save error'
        Stop='Injected cleanup error'
        Mismatch='Headless checkpoint record 0 differs'
    }
    foreach ($name in $faults.Keys) {
        $env:COSMIC_SAVE_TEST=$name
        $failure='Failed'+$name
        $options=$profile+@('--frames','2','--capture',"$root/$failure.png",'--size','1280x720',
            '--pipeline-cache',$cache,'--validation','--verify')
        Invoke-Player $failure $options $false
        $detail=(Get-Content -LiteralPath "$root/$failure.log" -Raw)
        if (!$detail.Contains($faults[$name]) -or (Test-Path -LiteralPath "$root/$failure.png")) {
            throw "$name failed at an unexpected step"
        }
        $after=Get-SaveInfo $local ("After"+$name) @('--use-save-profile')
        if ($after.Version -ne $second.Version) {throw "$name changed the save slot"}
    }
}
finally {
    [Environment]::SetEnvironmentVariable('COSMIC_SAVE_TEST',$original)
}
$a,$b,$c,$d,$e,$f,$g | Export-Csv -LiteralPath "$root/Frames.csv" -NoTypeInformation -Encoding utf8
$a,$b,$c,$d,$e,$f,$g | Format-Table
"Checkpoint and fresh reference match. Continuous and resumed image hashes equal $($b.Image -eq $c.Image)."
"Startup, update, serialization, cleanup and comparison failures preserved the last valid save."
Invoke-Player 'RecheckFaults' @('--verify-build')


# Run the in-play policy against its own local slot. A checkpoint
# confirmed on tick 4 must survive a later error on tick 5.
$requests=(New-Item -ItemType Directory -Path "$root/Requests").FullName
$settings=@('--checkpoint-directory',$requests,'--use-save-profile')
$runtime=@('--size','1280x720','--pipeline-cache',$cache,'--validation','--diagnostics')
function Test-RequestState([string]$Name,[int]$Version,[int]$Tick) {
    $observed=Get-SaveInfo $requests $Name @('--use-save-profile')
    if ([int]$observed.Latest -ne $Version -or [int]$observed.Selected -ne $Version -or
        [int]$observed.Tick -ne $Tick -or $observed.Recovered) {
        throw "$Name observed version $($observed.Selected) at tick $($observed.Tick)"
    }
}
function Invoke-Request([string]$Name,[string]$Test,[int]$Frames,[string]$Failure='') {
    $env:COSMIC_SAVE_TEST=$Test
    Invoke-Player $Name ($runtime+$settings+@('--frames',[string]$Frames)) ($Failure -eq '')
    $result=Get-Content -LiteralPath "$root/$Name.log" -Raw
    if ($Failure -ne '') {
        if (!$result.Contains($Failure)){ throw "$Name did not return the expected failure" }
    }
    elseif (!$result.Contains('Validation errors: 0') -or !$result.Contains('Managed fixed callback bytes=0')) {
        throw "$Name missed a runtime check"
    }
}

try {
    # Two policies sharing a slot. No duplicate checkpoint at exit when
    # the last tick has already been published.
    Invoke-Request 'SameTick' 'Ask' 1
    Test-RequestState 'FirstRequest' 1 4
    Invoke-Request 'BothPolicies' 'Ask' 2
    Test-RequestState 'SecondRequest' 3 12

    # Change just the throwaway example. Disable the exit policy and ask
    # for another slot. A verified run must leave it untouched.
    $source=$code.Replace('[assembly: SaveOnExit(0)]','').Replace('[assembly: SaveOnCheckpoint(0)]','[assembly: SaveOnCheckpoint(7)]')
    [IO.File]::WriteAllText($path,$source)
    $export=[IO.Path]::Combine($root,"RequestBuild")
    & "$dir/ExportGame.ps1" -TrustedProject $project -Destination $export | Out-Null
    if ($LASTEXITCODE) {throw 'Failed to build request-only game'}
    $app="$export/Play.exe"
    Test-RequestState 'Unplayed' 0 0
    $env:COSMIC_SAVE_TEST='AskDisabled'
    Invoke-Player 'Disabled' ($runtime+@('--no-checkpoints','--frames','2'))
    Invoke-Player 'Independent' ($runtime+$settings+@('--frames','2','--verify'))
    Test-RequestState 'NoProgress' 0 0
    Invoke-Request 'RejectedPose' 'AskInvalid' 2 'transform'
    Test-RequestState 'NoCommit' 0 0
    Invoke-Request 'Accepted' 'Ask' 2
    Test-RequestState 'Midpoint' 1 4
    Invoke-Request 'LaterFailure' 'AskThenFail' 2 'Injected failure after a confirmed tick'
    Test-RequestState 'Preserved' 2 8
    Invoke-Request 'BadRecord' 'AskEncode' 2 'Injected save error'
    Test-RequestState 'Retried' 2 8
    Invoke-Request 'Continued' 'Ask' 2
    Test-RequestState 'Final' 3 12
    $env:COSMIC_SAVE_TEST='AskDisabled'
    Invoke-Player 'Continuous' ($runtime+@('--frames','4','--verify','--no-checkpoints'))
    $a1=Get-Content -LiteralPath "$root/Continued.log" -Raw
    $a2=Get-Content -LiteralPath "$root/Continuous.log" -Raw
    if ($a1 -notmatch 'ticks=8 .*world=([a-f0-9]+)') {throw 'Missing resumed state'}
    $digest=$Matches[1]
    if ($a2 -notmatch "ticks=16 .*world=$digest") {throw 'Resumption changed the motor'}
    Invoke-Player 'RecheckProfile' @('--verify-build')
    "Confirmed checkpoint requests survived a later failed tick. Sixteen continuous ticks matched resumed play. World=$digest"
}
finally {
    [Environment]::SetEnvironmentVariable('COSMIC_SAVE_TEST',$original)
}
