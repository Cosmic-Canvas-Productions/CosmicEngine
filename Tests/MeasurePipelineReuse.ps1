# Read existing Player logs, traces and captures in launch order. This never
# invokes Player, changes a cache or writes into the evidence directory.
# ./Tests/MeasurePipelineReuse.ps1 $dir -Name First,Other,Repeat -References @{Repeat='First'} -RequireContinuity
# Add -RequireReuse Repeat to enforce the warm pipeline target on Repeat.
[CmdletBinding()]
param(
    [Parameter(Mandatory,Position=0)] [string] $Directory,
    [Parameter(Mandatory)] [string[]] $Name,
    [hashtable] $References = @{},
    [string] $ReferenceDirectory = $Directory,
    [string[]] $RequireReuse = @(),
    [string[]] $RequireCold = @(),
    [switch] $RequireContinuity
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Get-CaptureDigest([string] $Root, [string] $Case) {
    $stream = [IO.File]::OpenRead((Convert-Path -LiteralPath (Join-Path $Root "Images/$Case.png")))
    try {
        # Guard against empty files or a failed capture saved under a PNG
        # extension. CompareFrames.py performs the full decoded pixel check.
        $header = [byte[]]::new(16)
        $stream.ReadExactly($header,0,$header.Length)
        if ($stream.Length -lt 57 -or [Convert]::ToHexString($header) -ne '89504E470D0A1A0A0000000D49484452') {
            throw "Invalid PNG header in $Case"
        }
        $stream.Position = 0
        (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash
    } finally { $stream.Dispose() }
}

# Verify the selection so a misspelled case cannot silently skip an assertion.
foreach ($key in @($Name) + @($References.Values)) {
    if ($key -isnot [string] -or $key -cnotmatch '^[A-Za-z0-9][A-Za-z0-9_.-]*\z') { throw "Invalid case identifier $key" }
}
foreach ($key in @($References.Keys) + $RequireCold + $RequireReuse) {
    if ($key -isnot [string] -or $key -cnotin $Name) { throw "Unknown case $key" }
}
if (@($Name | Sort-Object -Unique).Count -ne $Name.Count) { throw 'Duplicate run name' }

$feedback = '(?m)^Pipeline cache (\d+) bytes loaded, (\d+) bytes available, (\d+) application hits across (\d+) reported / (\d+) pipelines, '
$bounded = '(?m)^Bounded pipeline snapshot (\d+) of (\d+) bytes\r?$'
$archive = '(?m)^Pipeline archive (\d+) initial bytes, (\d+) final bytes, (\d+) groups evicted\r?$'
$previous = $null
$previousArchive = $null
foreach ($id in $Name) {
    $log = Get-Content -Raw -LiteralPath (Join-Path $Directory "Runs/$id.log")
    $file = Join-Path $Directory "Summary/$id-Startup.json"
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { $file = Join-Path $Directory "Runs/$id.json" }
    $trace = Get-Content -Raw -LiteralPath $file | ConvertFrom-Json
    $stats = [regex]::Matches($log,$feedback)
    if ($stats.Count -ne 1 -or $log -match 'Pipeline cache .* skipped|Validation errors: [1-9]|VUID-|VK_ERROR_DEVICE_LOST') {
        throw "Missing or ambiguous cache feedback, cache failure or validation error in $id"
    }
    $loaded,$available,$hits,$reported,$created = foreach ($group in 1..5) {
        [long]$stats[0].Groups[$group].Value
    }
    if (!$created -or $hits -gt $reported -or $reported -gt $created) { throw "Invalid feedback counts in $id" }
    if ($id -cin $RequireCold -and $loaded) { throw "$id unexpectedly loaded $loaded bytes" }

    # A v2 workload reads only the archive groups that its shaders use.
    # Compare physical archive lengths between serial runs. Older logs
    # have a single driver payload and report only the payload length.
    $archives = [regex]::Matches($log,$archive)
    if ($archives.Count -gt 1 -or (!$archives.Count -and $log -match 'Pipeline archive ')) {
        throw "Invalid archive feedback in $id"
    }
    $initial = $final = $evicted = $null
    if ($archives.Count) {
        $initial,$final,$evicted = foreach ($group in 1..3) { [long]$archives[0].Groups[$group].Value }
        # A full v1 file can survive a pure hit without rewriting. Its
        # entire payload, plus exactly the legacy envelope, was loaded.
        $legacy = $initial -eq $final -and $loaded -le 128MB -and $loaded+32 -eq $initial
        if (($final -gt 128MB -and !$legacy) -or $loaded -gt $initial -or ($available -gt 32 -and $final -le 32)) {
            throw "Inconsistent archive sizes in $id"
        }
        if ($id -cin $RequireCold -and $initial) { throw "$id unexpectedly found an existing archive" }
    }
    $cuts = [regex]::Matches($log,$bounded)
    $snapshot = $available
    if ($cuts.Count) {
        $snapshot = 0L
        foreach ($cut in $cuts) {
            $written = [long]$cut.Groups[1].Value
            $source = [long]$cut.Groups[2].Value
            if ($written -le 32 -or $written -ge $source -or $source -gt $available -or
                (!$archives.Count -and ($cuts.Count -ne 1 -or $source -ne $available))) {
                throw "Invalid bounded snapshot in $id"
            }
            $snapshot += $written
        }
    }
    if ($RequireContinuity -and $null -ne $previous) {
        if ($archives.Count) {
            $expected = if ($null -ne $previousArchive) { $previousArchive } elseif ($previous) { $previous + 32 } else { 0 }
            if ($initial -ne $expected) { throw "$id opened $initial archive bytes after a file of $expected bytes" }
        } elseif ($null -ne $previousArchive -or $loaded -ne $previous) {
            throw "$id loaded $loaded bytes after a snapshot of $previous bytes"
        }
    }
    $previous = $snapshot
    $previousArchive = $final

    # Jobs can overlap. Use the enclosing span for wall time. Job counts
    # cover that batch alone, while feedback covers the whole logical device.
    $events = @($trace.events | Where-Object kind -in pipeline,pipelineJob)
    $setup = @($trace.events | Where-Object kind -eq rendererSetup)
    $batch = @($events | Where-Object kind -eq pipeline)
    $native = $trace.measurements.nativeCallFromEntryNs
    $submit = $trace.measurements.firstSubmitFromEntryNs
    if ([string]$trace.missed -cne '0' -or $setup.Count -ne 1 -or $batch.Count -ne 1 -or
        $native -isnot [long] -or $native -lt 0 -or $submit -isnot [long] -or $submit -le $native -or
        (($setup + $events) | Where-Object {
            $_.failed -isnot [bool] -or $_.failed -or $_.unit -ne 'span' -or $_.atNs -isnot [long] -or $_.atNs -lt 0 -or
            $_.durationNs -isnot [long] -or $_.durationNs -lt 0 -or $_.atNs -gt [long]::MaxValue - $_.durationNs
        })) {
        throw "Incomplete or ambiguous startup trace in $id"
    }
    $start = $batch[0].atNs
    $end = $start + $batch[0].durationNs
    $jobs = @($events | Where-Object {
        $_.kind -eq 'pipelineJob' -and $_.atNs -ge $start -and $_.atNs + $_.durationNs -le $end
    } | Sort-Object durationNs -Descending)
    # Recorder timestamps start at recorder creation. Player milestones
    # start at managed entry. Compare durations across these two origins.
    if (!$jobs.Count -or $jobs.Count -ne $events.Count-1 -or $batch[0].durationNs -eq 0 -or
        $start -lt $setup[0].atNs -or $end -gt $setup[0].atNs + $setup[0].durationNs -or
        $setup[0].durationNs -gt $submit - $native) {
        throw "Invalid pipeline timing in $id"
    }
    # Full Player traces retain a job total. Compact startup extracts
    # omit it. New benchmark logs also include the batch's own report.
    $lanes = @($trace.events | Where-Object {
        $_.kind -eq 'batch' -and $_.atNs -ge $start -and $_.atNs + $_.durationNs -le $end
    })
    $label = if ($lanes.Count -eq 1 -and $lanes[0].PSObject.Properties['label']) { $lanes[0].label }
    if ($trace.PSObject.Properties['counters'] -or ($trace.PSObject.Properties['schema'] -and $label -ceq 'frame')) {
        if (!$trace.PSObject.Properties['counters']) { throw "Missing pipeline trace counters in $id" }
        $counter = @($trace.counters | Where-Object kind -ceq pipelineJob)
        if ($counter.Count -ne 1 -or $counter[0].count -isnot [string] -or $counter[0].count -cne [string]$jobs.Count -or
            $counter[0].failures -isnot [string] -or $counter[0].failures -cne '0') {
            throw "Inconsistent pipeline trace counter in $id"
        }
    }
    $startup = [regex]::Matches($log,'(?m)^Startup pipelines[^\r\n]*')
    if ($startup.Count) {
        if ($startup.Count -ne 1 -or
            $startup[0].Value -cnotmatch '^Startup pipelines ([1-9][0-9]*) jobs, ([1-9][0-9]*) workers, ([0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?) ms elapsed\z') {
            throw "Invalid pipeline startup report in $id"
        }
        $expected = [long]$Matches[1]
        $workers = [long]$Matches[2]
        $elapsed = [double]::Parse($Matches[3],[Globalization.CultureInfo]::InvariantCulture)
        $limit = if ($batch[0].value) { $batch[0].value } else { 6 }
        if ($jobs.Count -ne $expected -or $workers -gt $expected -or $workers -gt $limit -or
            @($jobs.thread | Sort-Object -Unique).Count -gt $workers -or $lanes.Count -ne 1) {
            throw "Inconsistent pipeline job or worker count in $id"
        }
        # Unlabelled WorkBatch traces record items. A frame-priority
        # JobScheduler batch reports lanes that can each run many jobs.
        $span = $lanes[0]
        $count = if ($label -ceq 'frame') { $workers } else { $expected }
        if (($label -and $label -cne 'frame') -or $span.value -isnot [long] -or $span.value -ne $count -or
            $span.failed -isnot [bool] -or $span.failed -or $span.unit -ne 'span' -or
            $span.atNs -isnot [long] -or $span.durationNs -isnot [long] -or $span.durationNs -lt 0 -or
            ($jobs | Where-Object { $_.atNs -lt $span.atNs -or $_.atNs + $_.durationNs -gt $span.atNs + $span.durationNs })) {
            throw "Inconsistent pipeline batch in $id"
        }
        # The logged execute() interval encloses the scheduler batch and
        # fits inside the pipeline span. Allow clock and print rounding.
        $upper = $batch[0].durationNs / 1e6
        $tolerance = [Math]::Max(0.01, $upper * 1e-5)
        if ($elapsed -lt $span.durationNs / 1e6 - $tolerance -or $elapsed -gt $upper + $tolerance) {
            throw "Inconsistent pipeline elapsed time in $id"
        }
    }
    # A repeated label and shader size merits inspection. Specialization
    # and graphics state can differ, so this alone does not prove a duplicate.
    $repeated = $jobs | Group-Object label,value | Where-Object Count -gt 1
    $ms = $batch[0].durationNs / 1e6
    $reuse = $loaded -gt 0 -and $hits -eq $created
    if ($id -cin $RequireReuse -and (!$reuse -or $ms -ge 1000)) {
        throw "$id missed the warm target with $hits/$created hits in $ms ms"
    }
    $digest = Get-CaptureDigest $Directory $id
    $reference = $References[$id]
    if ($reference -and $digest -ne (Get-CaptureDigest $ReferenceDirectory $reference)) {
        throw "$id differs from the reference PNG $reference"
    }
    [pscustomobject]@{
        Name=$id; LoadedBytes=$loaded; AvailableBytes=$available; BoundedBytes=if ($cuts.Count) { $snapshot }
        InitialArchiveBytes=$initial; FinalArchiveBytes=$final; EvictedGroups=$evicted
        Hits=$hits; Reported=$reported; Created=$created; FullReuse=$reuse
        PipelineMs=$ms; FirstSubmitMs=$submit/1e6; BatchJobs=$jobs.Count
        OtherJobs=$events.Count - 1 - $jobs.Count
        LongestJob=$jobs[0].label; LongestJobMs=$jobs[0].durationNs/1e6
        RepeatedLabels=($repeated | ForEach-Object Name) -join ' | '
        Reference=$reference; CaptureSHA256=$digest
    }
}
