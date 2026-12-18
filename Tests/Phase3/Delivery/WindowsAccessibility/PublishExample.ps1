# Run the earlier installed editor only on our new authoring copy. Use MCP to
# inspect, publish and compile the changed screen before planning an upgrade.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$StudioKit,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Name
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$d=[IO.Path]::GetFullPath("$root/out/Phase3/$Name")
$game="$d\Authoring"
$studio=(Get-Item -LiteralPath $StudioKit).FullName
$pin=Get-Content -LiteralPath "$game/Game.cosmicversion" -Raw|ConvertFrom-Json
$cli="$studio/bin/Cosmic.Tools/release/Cosmic.Tools.dll"
$meta=dotnet $cli --engine-info|ConvertFrom-Json
if($LASTEXITCODE -or $meta.status -ne 'verified' -or $meta.installation.contentId -cne $pin.preferredEngine.contentId -or
   [IO.Path]::Exists("$d/Editor") -or [IO.Path]::Exists("$d/Published.json")){throw 'Use the matching kit and a new authoring folder.'}
$existing=(Get-FileHash -LiteralPath "$game/Scripts/Screen_Voyage.cs").Hash
$xml=(Get-FileHash -LiteralPath "$game/Assets/UI/Voyage.cui").Hash
$logic=(Get-FileHash -LiteralPath "$game/Scripts/Skipper.cs").Hash
# An earlier installation can have two applications with the same leaf
# name. Select only its fingerprinted Avalonia host to publish the old copy.
$manifest=Get-Content -LiteralPath "$studio/CosmicStudio.json" -Raw|ConvertFrom-Json
$files=$manifest.files.path
$frontend=@($files -cmatch '^bin/Cosmic\.(Studio|Orbit)/release/Avalonia\.Win32\.dll$')
if($manifest.contentId -cne $meta.installation.contentId -or $frontend.Count -ne 1){
    throw 'Expected exactly one verified Avalonia frontend in the original kit.'
}
$entry=$frontend[0].Replace('Avalonia.Win32.dll','Cosmic.Studio.exe')
if($entry -cnotin $files){throw 'Missing the verified Studio executable.'}
$ps=[Diagnostics.ProcessStartInfo]::new((Join-Path $studio $entry))
$ps.WorkingDirectory=$d
$ps.UseShellExecute=$false
$ps.CreateNoWindow=$true
$ps.RedirectStandardOutput=$true
$ps.RedirectStandardInput=$true
$ps.RedirectStandardError=$true
$ps.StandardInputEncoding=[Text.UTF8Encoding]::new($false)
$ps.StandardOutputEncoding=$ps.StandardErrorEncoding=[Text.Encoding]::UTF8
foreach($arg in '--project',$game,'--trust-project','--no-user-packages','--validation','--raster','--profile',"$d/Profile",
    '--cache',"$d/Cache",'--stdio','--allow-project-authoring','--check',"$d/Editor"){$ps.ArgumentList.Add($arg)}
$client=[Diagnostics.Process]::Start($ps)
$diagnostics=$client.StandardError.ReadToEndAsync()
$calls=[Collections.Generic.List[object]]::new()
function Send-Studio([string]$Method,[hashtable]$Body,[switch]$Notify) {
    $id=1+$calls.Count
    $msg=[ordered]@{jsonrpc='2.0';method=$Method;params=$Body}
    if(!$Notify){$msg.id=$id}
    $client.StandardInput.WriteLine(($msg|ConvertTo-Json -Compress -Depth 10))
    $client.StandardInput.Flush()
    if($Notify){return}
    for($i=0;$i -lt 64;$i++){
        $line=$client.StandardOutput.ReadLineAsync().WaitAsync([timespan]::FromSeconds(70)).GetAwaiter().GetResult()
        if([string]::IsNullOrWhiteSpace($line)){throw 'Early EOF'}
        $reply=$line|ConvertFrom-Json -AsHashtable -Depth 24
        if(!$reply.Contains('id')){continue}
        if($reply.id -ne $id){throw 'Unexpected response'}
        $failed=$reply.Contains('error') -or ($reply.result.Contains('isError') -and $reply.result.isError)
        $file="$d/Response-$id.json"
        $line|Set-Content -LiteralPath $file -Encoding utf8
        $calls.Add([ordered]@{id=$id;action=if($Body.Contains('name')){$Body.name}else{$Method};failed=$failed})
        $calls.ToArray()|ConvertTo-Json -AsArray|Set-Content -LiteralPath "$d/Calls.json" -Encoding utf8
        if($failed){throw "Check $file"}
        return $reply.result
    }
    throw "Timeout $Method"
}
function Invoke-StudioAction([string]$Action,[hashtable]$Options=@{}) {
    $answer=Send-Studio 'tools/call' @{name=$Action;arguments=$Options}
    return $answer.structuredContent
}
try{
    $null=Send-Studio 'initialize' @{protocolVersion='2025-06-18';capabilities=@{};clientInfo=@{name='EditAndUpgrade';version='1.0'}}
    Send-Studio 'notifications/initialized' @{} -Notify
    $identity=Invoke-StudioAction 'studio_project'
    if($identity.project -ne $pin.projectId -or $identity.state.objectCount -ne 349){throw 'Unexpected loaded game'}
    $screen=Invoke-StudioAction 'studio_screen_source' @{name='Voyage'}
    if($screen.digest -cne $xml -or !$screen.content.Contains('text="HARBOUR RUN"')){throw 'Check the edited screen'}
    $cooked=Invoke-StudioAction 'studio_publish_screen' @{name='Voyage';revision=$identity.state.revision
        fingerprint=$screen.fingerprint;scriptDigest=$existing}
    $after=(Get-FileHash -LiteralPath "$game/Scripts/Screen_Voyage.cs").Hash
    if($after -ceq $existing -or $after -cne $cooked.digest -or $cooked.path -ne 'Scripts/Screen_Voyage.cs' -or
       (Get-FileHash -LiteralPath "$game/Assets/UI/Voyage.cui").Hash -cne $xml -or
       (Get-FileHash -LiteralPath "$game/Scripts/Skipper.cs").Hash -cne $logic){throw 'Unexpected publication result'}
    $code=Invoke-StudioAction 'studio_project_status'
    $status=Invoke-StudioAction 'studio_status'
    $built=Invoke-StudioAction 'studio_build_scripts' @{revision=$status.state.revision;sources=$code.sources}
    if(!$built.succeeded){throw 'Check the generated controller build'}
    function Get-LiveRevision {return (Invoke-StudioAction 'studio_status').state.revision}
    $null=Invoke-StudioAction 'studio_replay' @{action='record';revision=(Get-LiveRevision)}
    $null=Invoke-StudioAction 'play_step' @{revision=(Get-LiveRevision);ticks=180;taps=@('Launch')}
    $values=Invoke-StudioAction 'play_observe' @{revision=(Get-LiveRevision);id='4';script='26841'}
    $pos=($values.fields|Where-Object {$_.name -eq 'Position'}).value.vector
    $bells=($values.fields|Where-Object {$_.name -eq 'Bells'}).value.integer
    $hud=Invoke-StudioAction 'play_ui' @{revision=(Get-LiveRevision)}
    $sound=Invoke-StudioAction 'play_audio' @{revision=(Get-LiveRevision)}
    if($pos[2] -gt -6.25 -or $pos[2] -lt -6.5 -or $bells -ne 1 -or $sound.mix.ticks -ne '180'){throw 'Check the changed Cruise speed'}
    $null=Invoke-StudioAction 'studio_replay' @{action='finish';revision=(Get-LiveRevision)}
    $null=Invoke-StudioAction 'play_end' @{revision=(Get-LiveRevision)}
    $null=Invoke-StudioAction 'studio_replay' @{action='replay';revision=(Get-LiveRevision)}
    $testRun=Invoke-StudioAction 'play_replay' @{revision=(Get-LiveRevision)}
    if(!$testRun.matched){throw 'Edited project diverged in replay'}
    $null=Invoke-StudioAction 'play_end' @{revision=(Get-LiveRevision)}
    [ordered]@{replayed=$testRun.matched;world=$testRun.world;ui=$hud.hash;audio=$sound.mix.hash;ticks=180;position=$pos;bells=$bells}|
        ConvertTo-Json|Set-Content "$d/BeforeUpgrade.json" -Encoding utf8
    for($i=0;$i -lt 100 -and !(Test-Path -LiteralPath "$d/Editor/Studio.png");$i++){Start-Sleep -Milliseconds 100}
    if(!(Test-Path -LiteralPath "$d/Editor/Studio.png")){throw 'Expected the original project window.'}
    $client.StandardInput.Close()
    if(!$client.WaitForExit(15000) -or $client.ExitCode){throw 'Check original editor shutdown'}
    [ordered]@{status='Published';from=$pin.preferredEngine.contentId;project=$identity.project;calls=$calls.Count
        generated=$cooked.path;oldDigest=$existing;newDigest=$after;screen=$xml;logic=$logic;bytes=$cooked.bytes
        fingerprint=$cooked.fingerprint;compiled=$built.succeeded;buildMs=$built.milliseconds} |
        ConvertTo-Json|Set-Content "$d/Published.json" -Encoding utf8
}finally{
    if(!$client.HasExited){
        $client.StandardInput.Close()
        if(!$client.WaitForExit(12000)){$client.Kill();$client.WaitForExit(4000)|Out-Null}
    }
    if($diagnostics.Wait(4000)){$diagnostics.Result|Set-Content "$d/Publish.log" -Encoding utf8}
    $client.Dispose()
}
