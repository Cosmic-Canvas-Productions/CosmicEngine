# Storage accounting for new development output only. No deletion entry point.
function Get-CosmicFootprint([string] $Root,[hashtable] $NativeState) {
    $sizes = [ordered]@{}
    $skipped = [Collections.Generic.List[string]]::new()
    $stack = [Collections.Generic.Stack[IO.DirectoryInfo]]::new()
    $total = 0L
    if ([IO.Directory]::Exists($Root)) { $stack.Push([IO.DirectoryInfo]::new($Root)) }
    while ($stack.Count) {
        $current = $stack.Pop()
        if ($current.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            $skipped.Add($current.FullName)
            continue
        }
        foreach ($file in $current.EnumerateFileSystemInfos()) {
            if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                $skipped.Add($file.FullName)
            } elseif ($file -is [IO.DirectoryInfo]) {
                $stack.Push($file)
            } else {
                $relative = $file.FullName.Substring($Root.Length + 1)
                $key = $relative.Split([IO.Path]::DirectorySeparatorChar,2)[0]
                $sizes[$key] = [long]$sizes[$key] + $file.Length
                $total += $file.Length
                if ($null -ne $NativeState -and $key -eq 'Build' -and
                    $file.Extension -in '.obj','.dll','.exe','.lib') {
                    # Measure completed native work even when MSBuild omits
                    # compiler and linker command lines or localizes its output.
                    $NativeState[$relative] = "$($file.LastWriteTimeUtc.Ticks):$($file.Length)"
                }
            }
        }
    }
    [pscustomobject]@{
        Root = $Root
        Bytes = $total
        FreeBytes = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($Root)).AvailableFreeSpace
        WarningBytes = 40GB
        BudgetBytes = 50GB
        Areas = $sizes
        SkippedLinks = $skipped.ToArray()
    }
}

function Assert-CosmicBudget($Usage,[long] $Additional,[bool] $AllowLarge) {
    if ($Usage.SkippedLinks.Count) {
        throw "Redirected entries in development output. Inspect with Storage. First entry $($Usage.SkippedLinks[0])"
    }
    if ($Usage.FreeBytes -lt $Additional) { throw "Insufficient free space for the estimated $Additional additional bytes." }
    $peak = $Usage.Bytes + $Additional
    if ($peak -ge $Usage.WarningBytes) {
        Write-Warning ("Forecast peak {0:N2} GiB under {1}. Review Storage and Clean -Preview." -f ($peak / 1GB),$Usage.Root)
    }
    if ($peak -gt $Usage.BudgetBytes -and $Additional -ge 1GB -and !$AllowLarge) {
        throw 'Forecast exceeds the 50 GiB disposable budget. Review the estimate and use -AllowLarge to continue.'
    }
}

# Only successful, closed build transcripts may be proposed for retirement.
# Filenames are derived from immutable receipt identities. A corrupt receipt,
# changed file or redirected directory is never a cleanup instruction.
function Get-CosmicCleanupPreview($Usage) {
    if ($Usage.SkippedLinks.Count) { throw 'Preview refused because development output contains a redirected entry.' }
    $folder = Join-Path $Usage.Root 'Temporary/BuildLogs'
    if (![IO.Directory]::Exists($folder)) { return }
    foreach ($receipt in [IO.Directory]::EnumerateFiles($folder,'*.json')) {
        try {
            $id = [IO.Path]::GetFileNameWithoutExtension($receipt)
            if ($id -cnotmatch '^[a-f0-9]{32}$' -or ([IO.FileInfo]::new($receipt)).Length -gt 4096) { continue }
            $r = Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
            if ($r.version -ne 1 -or $r.id -cne $id -or $r.kind -cne 'verified-build-log' -or
                ([datetimeoffset]$r.lastUse).AddDays(7) -gt [datetimeoffset]::UtcNow) { continue }
            $file = [IO.FileInfo]::new((Join-Path $folder "$id.log"))
            if (!$file.Exists -or $file.Length -ne $r.bytes -or $file.LastWriteTimeUtc.Ticks -ne $r.ticks) { continue }
            $stream = $file.Open([IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::None)
            try { $digest = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream)) }
            finally { $stream.Dispose() }
            if ($digest -ceq $r.sha256) {
                [pscustomobject]@{Path=$file.FullName; Bytes=$r.bytes; Owner=$r.operation; LastUse=$r.lastUse}
            }
        } catch { Write-Verbose "Skipping unreadable or active record $receipt" }
    }
}

function Save-CosmicLogReceipt([string] $Log,[string] $Operation) {
    $file = Get-Item -LiteralPath $Log
    $receipt = [ordered]@{
        version=1; kind='verified-build-log'; id=$file.BaseName; operation=$Operation
        bytes=$file.Length; ticks=$file.LastWriteTimeUtc.Ticks; sha256=(Get-FileHash -LiteralPath $Log).Hash
        lastUse=[datetimeoffset]::UtcNow.ToString('O')
    }
    $receipt | ConvertTo-Json | Set-Content -LiteralPath ([IO.Path]::ChangeExtension($Log,'.json')) -Encoding utf8NoBOM
}
