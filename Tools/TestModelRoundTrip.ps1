# Exercise local model files through a fresh editable game, two Studio
# processes and the exported Player. Supply Cosmic.OrbitChecks.exe from a
# full managed build and a starter with an editable asset library.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Checks,
    [Parameter(Mandatory)][string]$Template,
    [Parameter(Mandatory)][string[]]$Models,
    [Parameter(Mandatory)][string]$Output,
    [switch]$Raster,
    # Also run the same export through software traversal with required
    # surface GI. Useful for comparing a charted project across backends.
    [switch]$CheckSoftwareCache,
    # Optional exact name of a camera in the imported models. Select it
    # in the private project only, leaving normal placement unchanged.
    [ValidateNotNullOrEmpty()][string]$SourceCamera
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$checks=(Get-Item -LiteralPath $Checks).FullName
$sources=@(foreach ($model in $Models) { (Get-Item -LiteralPath $model).FullName })
$root=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
if (Test-Path -LiteralPath $root) {throw 'Choose a new model test directory.'}

function Invoke-ModelCheck([string]$Step,[string]$Program,[string[]]$Arguments) {
    # Studio creates the output on its own. Preserve early messages and
    # flush each later line so a stalled render still leaves diagnostics.
    $log=[Text.StringBuilder]::new()
    $writer=$null
    try {
        & $Program @Arguments 2>&1 | ForEach-Object {
            [void]$log.AppendLine([string]$_)
            if ($null -ne $writer) {$writer.WriteLine([string]$_)}
            elseif ([IO.Directory]::Exists($root)) {
                $writer=[IO.StreamWriter]::new("$root/$Step.log",$false)
                $writer.AutoFlush=$true
                $writer.Write($log.ToString())
            }
        }
        $status=$LASTEXITCODE
    } finally {
        if ($null -ne $writer) {$writer.Dispose()}
    }
    $text=$log.ToString()
    if ($null -eq $writer -and [IO.Directory]::Exists($root)) {[IO.File]::WriteAllText("$root/$Step.log",$text)}
    if ($status -ne 0 -or $text -match 'Unhandled exception|Fatal error|VUID-') {
        throw "$Step exited $status. $text"
    }
    if ($Step -in 'Import','Reopen' -and $text -notmatch 'Device diagnostics:') {
        throw "$Step did not enable GPU fault reporting. $text"
    }
    if ($Step -eq 'SoftwareCache' -and ($text -notmatch 'Tracing: software BVH' -or
        $text -notmatch 'Surface cache:' -or $text -notmatch 'Validation errors: 0\b' -or
        $text -notmatch 'Headless replay matched' -or !(Test-Path -LiteralPath "$root/SoftwareCache.png"))) {
        throw "Expected software traversal, surface GI, validation, replay and a frame. $text"
    }
}

$desktop=$env:COSMIC_CHECK_DESKTOP
$audio=$env:SDL_AUDIO_DRIVER
try {
    $env:COSMIC_CHECK_DESKTOP='separate'
    $env:SDL_AUDIO_DRIVER='dummy'
    $renderer=if($Raster){'-raster'}else{''}
    $camera=@()
    if($SourceCamera){$camera=@('--source-camera',$SourceCamera)}
    Invoke-ModelCheck 'Import' $checks (@("--model-roundtrip$renderer",$Template,$root)+$camera+$sources)
    Invoke-ModelCheck 'Reopen' $checks @("--model-reopen$renderer",$root,'--trust-project')
    Invoke-ModelCheck 'Verification' "$root/Published/Play.exe" @('--verify-build')
    if ($CheckSoftwareCache) {
        Invoke-ModelCheck 'SoftwareCache' "$root/Published/Play.exe" @('--verify','--frames','3','--mute',
            '--no-checkpoints','--size','320x180','--validation','--diagnostics',
            '--rays','software','--gi','cache','--pipeline-cache',"$root/SoftwarePipeline",
            '--capture',"$root/SoftwareCache.png")
    }
    Write-Output "Verified model import, Studio reopening and Player export in $root."
} finally {
    $env:COSMIC_CHECK_DESKTOP=$desktop
    $env:SDL_AUDIO_DRIVER=$audio
}
