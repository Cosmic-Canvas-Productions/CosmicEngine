# Windows / PowerShell 7. Run a trusted local benchmark with independent
# GPU counters. Never close another game or change clock / power settings.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [scriptblock] $Workload,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [switch] $Nvidia,
    [switch] $FailOnOverlap,
    [switch] $RequireActivity
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (!$IsWindows) { throw 'Windows GPU Engine counters are required.' }
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new GPU measurement folder.' }
if ($Nvidia) { $smi = (Get-Command nvidia-smi.exe -CommandType Application).Source }
$activityRoot = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$samples = Join-Path $activityRoot 'Activity.csv'
$clockLog = Join-Path $activityRoot 'Clocks.csv'
$signal = [System.Threading.ManualResetEventSlim]::new()
$stop = [System.Threading.ManualResetEventSlim]::new()
$sampleJob = $null
$driver = $null
try {
    # Querying in a thread job avoids blocking the process launching the
    # games. Record totals only, never names or paths of unrelated programs.
    $sampleJob = Start-ThreadJob -ArgumentList $signal,$stop,$samples -ScriptBlock {
        param($ready,$stop,$path)
        $ErrorActionPreference = 'Stop'
        $games = 'CosmicLightwell','CosmicSandbox','Cosmic.Player','CosmicContentRendererTests'
        function Get-CosmicRunningIds {
            Get-Process -Name $games -ErrorAction SilentlyContinue | ForEach-Object Id
        }
        # A continuous Get-Counter query can keep only the instances present
        # at startup. Refresh the category each time, pairing raw readings
        # only for engines that exist on both sides of the sample interval.
        $category = [Diagnostics.PerformanceCounterCategory]::new('GPU Engine')
        $previous = $category.ReadCategory()['Utilization Percentage']
        if (!$previous.Count) { throw 'Windows GPU Engine counters are unavailable.' }
        $last = @(Get-CosmicRunningIds)
        $overlap = 0
        $ready.Set()
        do {
            [void]$stop.Wait(500)
            $current = $category.ReadCategory()['Utilization Percentage']
            if (!$current.Count) { throw 'No GPU engines returned during the measurement.' }
            $timestamp = [DateTime]::UtcNow
            $live = @(Get-CosmicRunningIds)
            if ($live.Count -gt 1) { ++$overlap }
            $game = 0.0
            $other = 0.0
            $invalid = 0
            $invalidGame = 0
            $matching = @{}
            $seen = @{}
            foreach ($instance in $current.Values) {
                $key = $instance.InstanceName
                if ($key -notmatch '^pid_(\d+)_.*_engtype_3d$' -or !$previous.Contains($key)) { continue }
                $id = [int]$Matches[1]
                $prior = $previous[$key].Sample
                $next = $instance.Sample
                $ours = $id -in $live -or $id -in $last
                # Windows can reset an engine's cumulative running time
                # without changing its instance name. A negative delta
                # can decode as an enormous but finite percentage.
                $value = [Diagnostics.CounterSample]::Calculate($prior,$next)
                if ($next.RawValue -lt $prior.RawValue -or ![double]::IsFinite($value) -or
                    $value -lt 0 -or $value -gt 200) {
                    # Individual instances can run slightly above 100%
                    # from sample skew. The guard applies before summing.
                    ++$invalid
                    if ($ours) { ++$invalidGame }
                    continue
                }
                if ($ours) {
                    $seen[$id] = $true
                    $game += $value
                    if ($value -ge 1) { $matching[$id] = $true }
                } else { $other += $value }
            }
            [pscustomobject]@{
                Utc = $timestamp.ToString('o')
                Instances = $live.Count
                Measured = $seen.Count
                Rendering = $matching.Count
                Cosmic3D = [math]::Round($game,3)
                Other3D = [math]::Round($other,3)
                Invalid = $invalid
                InvalidCosmic = $invalidGame
            } | Export-Csv -NoTypeInformation -Append -LiteralPath $path
            $last = $live
            $previous = $current
        } while (!$stop.IsSet)
        $overlap
    }
    $limit = [Diagnostics.Stopwatch]::StartNew()
    while (!$signal.Wait(100)) {
        if ($sampleJob.State -ne 'Running' -and $sampleJob.State -ne 'NotStarted') {
            Receive-Job -Job $sampleJob
            throw 'Windows GPU counters were unavailable.'
        }
        if ($limit.Elapsed.TotalSeconds -gt 30) { throw 'GPU counter startup timed out.' }
    }
    if ($Nvidia) {
        $columns = 'timestamp,index,pstate,utilization.gpu,utilization.memory,clocks.current.graphics,clocks.current.memory,power.draw,temperature.gpu,memory.used'
        $driver = Start-Process -FilePath $smi -ArgumentList "--query-gpu=$columns",'--format=csv,nounits','-lms','500' -WindowStyle Hidden -PassThru -RedirectStandardOutput $clockLog -RedirectStandardError "$activityRoot\Driver.log"
    }
    $start = [DateTimeOffset]::UtcNow
    & $Workload
    $finish = [DateTimeOffset]::UtcNow
    $stop.Set()
    if (!(Wait-Job -Job $sampleJob -Timeout 15)) { throw 'GPU counter shutdown timed out.' }
    $overlap = Receive-Job -Job $sampleJob
    if ($sampleJob.State -ne 'Completed') { throw 'GPU counter recording failed.' }
    if ($Nvidia -and ($driver.HasExited -or !(Test-Path -LiteralPath $clockLog -PathType Leaf))) {
        throw 'NVIDIA telemetry failed. Check Driver.log.'
    }
} finally {
    $stop.Set()
    if ($null -ne $driver) {
        try {
            if (!$driver.HasExited) { $driver.Kill() }
            $driver.WaitForExit()
        } finally { $driver.Dispose() }
    }
    if ($null -ne $sampleJob) {
        if ($sampleJob.State -eq 'Running') { Stop-Job -Job $sampleJob }
        Remove-Job -Job $sampleJob -Force
    }
    $stop.Dispose()
    $signal.Dispose()
}
$rows = @(Import-Csv -LiteralPath $samples)
if (!$rows.Count) { throw 'No GPU samples.' }
if ($Nvidia -and !(Get-Content -LiteralPath $clockLog -TotalCount 2 | Select-Object -Skip 1)) {
    throw 'NVIDIA telemetry returned no readings.'
}
$summary = [pscustomobject]@{
    StartUtc = $start.ToString('o')
    EndUtc = $finish.ToString('o')
    TimeZone = [TimeZoneInfo]::Local.Id
    Samples = $rows.Count
    MultipleGames = $overlap
    RenderingSamples = @($rows | Where-Object Rendering -gt 0).Count
    MaxCosmic3D = ($rows | Measure-Object Cosmic3D -Maximum).Maximum
    MaxOther3D = ($rows | Measure-Object Other3D -Maximum).Maximum
    MaxInvalid = ($rows | Measure-Object Invalid -Maximum).Maximum
    RejectedCosmic = ($rows | Measure-Object InvalidCosmic -Sum).Sum
}
$summary | Export-Csv -NoTypeInformation -LiteralPath "$activityRoot\Summary.csv"
$summary | Format-List
if ($FailOnOverlap -and $overlap) { throw 'Multiple Cosmic players ran during the measurement.' }
if ($RequireActivity -and !$summary.RenderingSamples) { throw 'No Cosmic GPU activity was recorded.' }

