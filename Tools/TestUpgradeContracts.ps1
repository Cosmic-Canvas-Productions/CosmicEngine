# Work only on private copies inside a new output directory.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Kit,
    [Parameter(Mandatory)][string]$Output,
    [string]$PreviousUI,
    [string]$StudioChecks,
    [switch]$DeepPaths
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new test directory.' }
$kit=(Get-Item -LiteralPath $Kit).FullName
$app=Join-Path $kit 'bin/Cosmic.Tools/release/Cosmic.Tools.exe'
$null=[IO.Directory]::CreateDirectory($root)
function Invoke-ProjectTool([string[]]$Arguments,[switch]$Reject) {
    $reply=& $app @Arguments 2>&1
    if (($LASTEXITCODE -eq 0) -eq $Reject.IsPresent) {throw "Unexpected result for $Arguments ($LASTEXITCODE). $reply"}
    if (!$Reject) {return ($reply|ConvertFrom-Json)}
}
function Assert-Copy([bool]$Condition,[string]$Reason) {
    if (!$Condition) {throw $Reason}
}
function Save-JsonFile([string]$Path,$Data) {
    [IO.File]::WriteAllText($Path,($Data|ConvertTo-Json -Depth 20))
}
$first=Invoke-ProjectTool @('--engine-info')
Assert-Copy ($first.status -eq 'verified') 'Use a verified installation.'
$peer="$root/Peer"
$null=[IO.Directory]::CreateDirectory($peer)
foreach ($leaf in 'bin','licenses','Project.ps1','NewGame.ps1','ExportGame.ps1','OpenStudio.cmd','CosmicStudio.json','ImportAudio.ps1') {
    Copy-Item -LiteralPath "$kit/$leaf" -Destination $peer -Recurse
}
$preview="$peer/bin/Cosmic.Tools/release/Previews"
$null=[IO.Directory]::CreateDirectory($preview)
$img="$preview/empty.png"
Copy-Item -LiteralPath "$PSScriptRoot/StudioKit/Previews/balance.png" -Destination $img -Force
Invoke-ProjectTool @('--engine-info','--kit',$peer) -Reject
function Update-TestDescriptor {
    $file="$peer/CosmicStudio.json"
    $descriptor=Get-Content -LiteralPath $file -Raw|ConvertFrom-Json
    $paths=@('OpenStudio.cmd','Project.ps1','NewGame.ps1','ExportGame.ps1')
    if ($first.installation.capabilities -contains 'checked-distribution') {
        $paths+='ImportAudio.ps1'
        $paths+=@(Get-ChildItem -LiteralPath "$peer/licenses" -File -Recurse | ForEach-Object {[IO.Path]::GetRelativePath($peer,$_.FullName).Replace('\','/')})
    }
    $paths+=@(Get-ChildItem -LiteralPath "$peer/bin" -File -Recurse | ForEach-Object {[IO.Path]::GetRelativePath($peer,$_.FullName).Replace('\','/')})
    [array]::Sort($paths,[StringComparer]::Ordinal)
    $hash=[Text.StringBuilder]::new()
    $descriptor.files=@(foreach($relative in $paths) {
        $path="$peer/$relative"
        $sha=(Get-FileHash -LiteralPath $path).Hash
        [void]$hash.Append($sha).Append('  ').Append($relative).Append([char]10)
        [ordered]@{path=$relative;bytes=(Get-Item -LiteralPath $path).Length;sha256=$sha}
    })
    $descriptor.contentId=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($hash.ToString())))
    Save-JsonFile $file $descriptor
}
Update-TestDescriptor
$second=Invoke-ProjectTool @('--engine-info','--kit',$peer)
Assert-Copy ($second.installation.contentId -ne $first.installation.contentId -and
             $second.installation.engineId -eq $first.installation.engineId) 'Packaging-only changes affected project identity.'
$game="$root/Starter"
$null=Invoke-ProjectTool @('--create-project',$game,'--name','Association','--template','empty')
$check=@('--check-compatibility',$game,'--kit',$peer)
$match=Invoke-ProjectTool $check
Assert-Copy ($match.status -eq 'compatible' -and $match.result.canOpen) 'Preview-only update blocked opening.'
$pin=Get-Content -LiteralPath "$game/Game.cosmicversion" -Raw |ConvertFrom-Json
$pin.policy='pinned'
Save-JsonFile "$game/Game.cosmicversion" $pin
Assert-Copy ((Invoke-ProjectTool $check).status -eq 'migration-required') 'Explicit exact selection ignored.'
$pin.policy='same-engine'
Save-JsonFile "$game/Game.cosmicversion" $pin
[IO.File]::AppendAllText("$peer/NewGame.ps1","  ")
Update-TestDescriptor
Assert-Copy ((Invoke-ProjectTool $check).status -eq 'migration-required') 'A changed executable script was classified as art.'
Write-Output 'Installation integrity, preview-only change, exact selection and executable change passed.'
if ($first.installation.capabilities -contains 'checked-distribution') {
    [IO.File]::Move("$peer/licenses/STB.txt","$peer/Missing.txt")
    Invoke-ProjectTool @('--engine-info','--kit',$peer) -Reject
    [IO.File]::Move("$peer/Missing.txt","$peer/licenses/STB.txt")
    $null=Invoke-ProjectTool @('--engine-info','--kit',$peer)
    Write-Output 'Missing distribution notice rejected.'
}
$empty='{"cosmicScene":1,"lastId":"0","objects":[]}'
foreach ($case in 'Blank','Incomplete','Limit','Secondary','UI') {
    $source="$root/$case"
    $target="$root/Fixed$case"
    Copy-Item -LiteralPath $game -Destination $source -Recurse
    $pin.preferredEngine.contentId=$second.installation.contentId
    $pin.policy='pinned'
    Save-JsonFile "$source/Game.cosmicversion" $pin
    switch ($case) {
        Blank { [IO.File]::WriteAllText("$source/Assets/Game.scene.json",$empty) }
        Incomplete {
            $null=[IO.Directory]::CreateDirectory("$source/Scripts")
            [IO.File]::WriteAllText("$source/Scripts/Experiment.cs",'class Incomplete {')
        }
        Limit {
            $null=[IO.Directory]::CreateDirectory("$source/ProjectSettings")
            Save-JsonFile "$source/ProjectSettings/Windows.json" @{format=1;default='Tiny';profiles=@(
                @{name='Tiny';requireSaved=$false;requireAudio=$false;minimumLevels=0;maximumMiB=1;streaming=$null})}
        }
        Secondary {
            $null=[IO.Directory]::CreateDirectory("$source/Assets/Levels")
            Save-JsonFile "$source/Assets/Game.levels.json" @{cosmicLevels=1;levels=@(@{id=2;name='Draft'})}
            [IO.File]::WriteAllText("$source/Assets/Levels/2.scene.json",$empty)
        }
        UI {
            $ui="$source/API/Cosmic.UI.dll"
            if ($PreviousUI) { Copy-Item -LiteralPath $PreviousUI -Destination $ui }
            else { [IO.File]::WriteAllText($ui,"Stale UI fixture") }
        }
    }
    $review=@($source,'--kit',$kit,'--destination',$target)
    $plan=Invoke-ProjectTool (@('--plan-upgrade')+$review)
    $trusted=@('--upgrade-copy')+$review+@('--confirm',$plan.planId,'--trust-project')
    if ($case -eq 'UI') {
        $old=(Get-FileHash -LiteralPath $ui).Hash
        $expected=(Get-FileHash -LiteralPath "$kit/bin/Cosmic.Studio/release/Cosmic.UI.dll").Hash
        Assert-Copy ($old -ne $expected -and $plan.plan.oldUi -eq $old -and $plan.plan.newUi -eq $expected) 'Missing UI API review.'
        $copy=Invoke-ProjectTool $trusted
        Assert-Copy ($copy.status -eq 'published' -and !$copy.result.repairOnly -and
            (Get-FileHash -LiteralPath "$($copy.result.evidence)/Validation/Game.cosmicbuild").Hash -eq $copy.result.verifiedExport -and
            (Get-FileHash -LiteralPath $ui).Hash -eq $old -and
            (Get-FileHash -LiteralPath "$target/API/Cosmic.UI.dll").Hash -eq $expected) 'Incorrect UI API copy or export.'
        if ($StudioChecks) {
            & $StudioChecks --upgrade-screen $kit $target "$root/Republish"
            if ($LASTEXITCODE) {throw 'Failed to republish and export an upgraded screen.'}
        }
    } else {
        Invoke-ProjectTool $trusted -Reject
        Assert-Copy (!(Test-Path -LiteralPath $target)) "Unverified draft published for $case"
        $plan=Invoke-ProjectTool (@('--plan-repair')+$review)
        Assert-Copy (!$plan.plan.requiresTrustedProject) 'Repair runs project code.'
        Invoke-ProjectTool (@('--upgrade-copy')+$review+@('--confirm',$plan.planId,'--trust-project')) -Reject
        $copy=Invoke-ProjectTool (@('--repair-copy')+$review+@('--confirm',$plan.planId))
        Assert-Copy ($copy.status -eq 'repair-copy' -and $copy.result.repairOnly -and !$copy.result.verifiedExport -and
            !(Test-Path -LiteralPath "$($copy.result.evidence)/Validation")) 'Repair presented as validated.'
        Assert-Copy ((Invoke-ProjectTool @('--check-compatibility',$target,'--kit',$kit)).result.canOpen) 'The repair copy cannot open.'
    }
    $again=Invoke-ProjectTool (@('--plan-upgrade',$source,'--kit',$kit,'--destination',"$root/Next$case"))
    Assert-Copy ($again.plan.sourceDigest -eq $plan.plan.sourceDigest) 'Source changed during copy.'
    Write-Output "Passed $case"
}
if ($DeepPaths) {
    $original=Join-Path $root 'Upgrade source'
    $target=Join-Path $root 'New versions Ω'
    while ($target.Length -lt 340) { $target=Join-Path $target ('Local games '+('layer-'*7)+'assets') }
    $null=[IO.Directory]::CreateDirectory($target)
    $target=Join-Path $target 'Reviewed project'
    $createdGame=Invoke-ProjectTool @('--create-project',$original,'--name','Long delivery','--template','desk-fan')
    [IO.File]::Move("$original/Game.cosmicversion","$root/InitialVersion")
    $request=@($original,'--kit',$kit,'--destination',$target)
    $plan=Invoke-ProjectTool (@('--plan-upgrade')+$request)
    $copy=Invoke-ProjectTool (@('--upgrade-copy')+$request+@('--confirm',$plan.planId,'--trust-project'))
    Assert-Copy ($copy.status -eq 'published' -and $copy.result.projectId -eq $createdGame.id -and
        (Test-Path -LiteralPath "$target/Game.cosmicversion") -and !(Test-Path -LiteralPath "$original/Game.cosmicversion")) 'Deep upgrade changed the source or lost its identity.'
    Assert-Copy ((Invoke-ProjectTool @('--check-compatibility',$target,'--kit',$kit)).status -eq 'exact') 'Deep copy association failed.'
    Write-Output "Upgraded, reopened and verified a project under $($target.Length) characters."
}
