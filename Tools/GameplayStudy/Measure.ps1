# Fresh processes and rotating order. All candidates must produce exactly
# the first checkpoint for the same workload, including all overridden data.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Executable,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [ValidateSet(1024,2048,4096,8192,16384,32768,65536)] [int] $Slots = 65536,
    [ValidateRange(1,1000)] [int] $Warmup = 48,
    [ValidateRange(1,10000)] [int] $Ticks = 360,
    [ValidateRange(1,24)] [int] $Repeat = 6,
    [switch] $Graph,
    [switch] $Individual
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$app = (Get-Item -LiteralPath $Executable).FullName
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new output directory.' }
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$binary = Get-FileHash -LiteralPath $app
$binary | Select-Object Path,Hash | Export-Csv "$root/Binary.csv" -NoTypeInformation
$stores = 'pools','shared4','indexed','pools4','shared','indexed4'
$scenarios = 'dense','sparse','variants','churn'
$groups = @{}
$references = @{}
$changes = @{}
$families = 0
function Get-GameplayMedian([double[]] $Data) {
    [Array]::Sort($Data)
    return ($Data[($Data.Count-1) -shr 1] + $Data[$Data.Count -shr 1]) / 2
}
function Invoke-GameplayTrial([string] $Name, [string] $Scenario, [string] $Path) {
    $launch = [Diagnostics.ProcessStartInfo]::new($app)
    $launch.UseShellExecute = $false
    $launch.CreateNoWindow = $true
    $launch.WorkingDirectory = $Path
    $launch.RedirectStandardOutput = $launch.RedirectStandardError = $true
    foreach ($arg in $Name,$Scenario,$Slots,$Warmup,$Ticks) { $launch.ArgumentList.Add([string]$arg) }
    if ($Graph) { $launch.ArgumentList.Add('--graph') }
    if ($Individual) { $launch.ArgumentList.Add('--individual') }
    if ($references.ContainsKey($Scenario)) {
        $launch.ArgumentList.Add('--match')
        $launch.ArgumentList.Add("../$($references[$Scenario].Directory)/Checkpoint.scene.json")
    }
    $start = [DateTimeOffset]::UtcNow
    $process = [Diagnostics.Process]::Start($launch)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(600000)) {
            $process.Kill()
            $process.WaitForExit()
            throw "Gameplay trial timed out in $Path"
        }
        $result = $process.ExitCode
        $log = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
        [IO.File]::WriteAllText("$Path/Trial.log",$log)
        if ($result -or $log -notmatch 'verified \d+ bytes and restart') { throw "Trial failed in $Path" }
    }
    finally { $process.Dispose() }
    return $start.ToString('o')
}

for ($round = 0; $round -lt $Repeat; ++$round) {
    foreach ($offset in 0..($scenarios.Count-1)) {
        $scenario = $scenarios[($offset+$round)%$scenarios.Count]
        Write-Host "Round $($round+1) of $Repeat, $scenario, $Slots slots"
        for ($position = 0; $position -lt $stores.Count; ++$position) {
            $store = $stores[($position+$round)%$stores.Count]
            $name = "$scenario-$store-$($round+1)"
            $folder = (New-Item -ItemType Directory -Path "$root/$name").FullName
            $time = Invoke-GameplayTrial $store $scenario $folder
            if (!$references.ContainsKey($scenario)) {
                $saved = Get-FileHash -LiteralPath "$folder/Checkpoint.scene.json"
                $references[$scenario] = [pscustomobject]@{
                    Scenario = $scenario
                    Directory = $name
                    SHA256 = $saved.Hash
                }
            }
            $data = @(Import-Csv -LiteralPath "$folder/Ticks.csv")
            $setup = Import-Csv -LiteralPath "$folder/Setup.csv"
            if ($data.Count -ne $Ticks) { throw "Unexpected number of ticks for $name" }
            if (!$families) { $families = [int]$setup.Families }
            if ($families -notin 1,64,1024 -or $families -ne [int]$setup.Families -or
                [int]$setup.Individual -ne [int]$Individual.IsPresent -or
                [int]$setup.Transforms -ne (2*$Slots*[int]$Graph.IsPresent)) {
                throw "Unexpected graph or model count in $name"
            }
            $counts = [string]::Join(',', [string[]]$data.ChangedActors)
            if (!$changes.ContainsKey($scenario)) { $changes[$scenario] = $counts }
            if ($counts -cne $changes[$scenario]) { throw "Different changed actors per tick in $name" }
            $key = "$scenario-$store"
            if (!$groups.ContainsKey($key)) {
                $groups[$key] = [pscustomobject]@{
                    Scenario = $scenario
                    Backend = $store
                    Samples = [Collections.Generic.List[object]]::new()
                    Runs = [Collections.Generic.List[object]]::new()
                }
            }
            $group = $groups[$key]
            $tick = $Warmup
            foreach ($row in $data) {
                ++$tick
                $total = [double]$row.TotalMs
                $parts = [double]$row.EditMs + [double]$row.SystemsMs + [double]$row.PublishMs + [double]$row.TransformMs
                if ([int]$row.Tick -ne $tick -or ![double]::IsFinite($total) -or $total -lt 0 -or
                    ![double]::IsFinite($parts) -or [int]$row.ChangedActors -lt 0 -or [int]$row.ChangedActors -gt $Slots -or
                    (!$Graph -and ([int]$row.ChangedActors -or [double]$row.TransformMs)) -or
                    [math]::Abs($total-$parts) -gt .000003 -or [long]$row.FlecsOsAllocCalls -lt 0) {
                    throw "Inconsistent tick $tick in $name"
                }
                $group.Samples.Add($row)
            }
            $summary = [pscustomobject]@{
                Scenario = $scenario
                Backend = $store
                Round = $round + 1
                Position = $position + 1
                Slots = $Slots
                Families = $families
                Transforms = $setup.Transforms
                Individual = $Individual.IsPresent
                Warmup = $Warmup
                Ticks = $Ticks
                StartUtc = $time
                MedianMs = Get-GameplayMedian $data.TotalMs
                PrivateMiB = ([long]$setup.LoadedPrivate - [long]$setup.InitialPrivate)/1MB
                ChangeMiB = ([long]$setup.EndPrivate - [long]$setup.WarmPrivate)/1MB
                CreateMs = $setup.CreateMs
                FirstMs = $setup.FirstMs
                Tables = $setup.EndTables
                ExtractMs = $setup.ExtractMs
                EncodeMs = $setup.EncodeMs
                DecodeMs = $setup.DecodeMs
                RebuildMs = $setup.RebuildMs
                Bytes = $setup.Bytes
                SHA256 = $references[$scenario].SHA256
                Directory = $name
            }
            $summary | Export-Csv "$root/Runs.csv" -NoTypeInformation -Append
            $group.Runs.Add($summary)
        }
    }
}
foreach ($ref in $references.Values) {
    if ((Get-FileHash -LiteralPath "$root/$($ref.Directory)/Checkpoint.scene.json").Hash -ne $ref.SHA256) {
        throw 'A baseline checkpoint changed during measurement.'
    }
}
if ($binary.Hash -ne (Get-FileHash -LiteralPath $app).Hash) { throw 'The benchmark changed during the tests.' }
$references.Values | Sort-Object Scenario | Export-Csv "$root/Checkpoints.csv" -NoTypeInformation
$all = foreach ($key in $groups.Keys | Sort-Object) {
    $group = $groups[$key]
    $rows = $group.Samples
    $runs = $group.Runs
    $times = [double[]]$rows.TotalMs
    if ($runs.Count -ne $Repeat -or $times.Count -ne $Repeat*$Ticks) { throw "Incomplete group $key" }
    [Array]::Sort($times)
    [pscustomobject]@{
        Scenario = $group.Scenario
        Backend = $group.Backend
        Ticks = $times.Count
        Slots = $Slots
        Families = $families
        Transforms = $runs[0].Transforms
        Individual = $Individual.IsPresent
        ChangedActors = Get-GameplayMedian $rows.ChangedActors
        EditMs = Get-GameplayMedian $rows.EditMs
        SystemsMs = Get-GameplayMedian $rows.SystemsMs
        PublishMs = Get-GameplayMedian $rows.PublishMs
        TransformMs = Get-GameplayMedian $rows.TransformMs
        MedianMs = Get-GameplayMedian $times
        P95Ms = $times[[Math]::Ceiling($times.Count*.95)-1]
        P99Ms = $times[[Math]::Ceiling($times.Count*.99)-1]
        MaxMs = $times[-1]
        OverBudget = @($times.Where({ $_ -gt 1000/120 })).Count
        CppCalls = ($rows.CppCalls | Measure-Object -Sum).Sum
        CppBytes = ($rows.CppBytes | Measure-Object -Sum).Sum
        FlecsOsAllocCalls = ($rows.FlecsOsAllocCalls | Measure-Object -Sum).Sum
        PrivateMiB = Get-GameplayMedian $runs.PrivateMiB
        ChangeMiB = Get-GameplayMedian $runs.ChangeMiB
        CreateMs = Get-GameplayMedian $runs.CreateMs
        FirstMs = Get-GameplayMedian $runs.FirstMs
        MinRunMedianMs = ($runs.MedianMs | Measure-Object -Minimum).Minimum
        MaxRunMedianMs = ($runs.MedianMs | Measure-Object -Maximum).Maximum
        Tables = Get-GameplayMedian $runs.Tables
        ExtractMs = Get-GameplayMedian $runs.ExtractMs
        EncodeMs = Get-GameplayMedian $runs.EncodeMs
        DecodeMs = Get-GameplayMedian $runs.DecodeMs
        RebuildMs = Get-GameplayMedian $runs.RebuildMs
    }
}
if ($all.Count -ne $stores.Count*$scenarios.Count) { throw 'Missing results.' }
$all | Export-Csv -NoTypeInformation -LiteralPath "$root/Summary.csv"
$all | Format-Table Scenario,Backend,Ticks,MedianMs,P99Ms,MaxMs,OverBudget,PrivateMiB
Write-Host "Verified all checkpoints, rows and program identity in $root"
