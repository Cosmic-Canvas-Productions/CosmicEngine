# Resumption is limited to this checkout's own full-verification records.
# The path map below is code, never a list of paths supplied by a receipt.
function Get-VerificationProducts([string] $Name) {
    switch ($Name) {
        Build { }
        Physics { 'Physics' }
        Managed { 'Relay'; 'Relay-Importer' }
        PhysicsRows { 'Physics/Rows' }
        Gameplay { 'Gameplay' }
        Studio { 'Studio' }
        Identity { 'Binaries.csv' }
        Native { 'Native' }
        Starter { 'Starter'; 'Starter-UiGuide' }
        StudioKit { 'StudioKit'; 'StudioComparison' }
        Film { 'StudioKit/Film' }
        Switchyard { 'Switchyard' }
        Comparison { 'Comparison' }
        Tests { 'Results.xml' }
        Hashes { 'SHA256SUMS.txt' }
        default { throw "Unknown verification stage $Name" }
    }
}

function Assert-VerificationRoot([string] $Directory) {
    $expected=[IO.Path]::GetFullPath((& "$PSScriptRoot/Path.ps1" Tests))
    $absolute=[IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath($Directory))
    if ([IO.Path]::GetDirectoryName($absolute) -cne $expected -or
        [IO.Path]::GetFileName($absolute) -cnotmatch '^Windows-[0-9a-f]{32}$') {
        throw 'Verification checkpoints require a driver-owned run under out/Tests.'
    }
    for ($dir=[IO.DirectoryInfo]::new($absolute); $dir; $dir=$dir.Parent) {
        if (!$dir.Exists -or $dir.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Missing or redirected verification path $dir"
        }
    }
    $absolute
}

# Include paths as well as file bytes. Re-read all protected bytes on resume,
# even when lengths and timestamps match. Reject redirected dependencies.
function Get-VerificationDigest([string[]] $Paths,[string[]] $Exclude=@(),[string] $Context='',
                                [string] $PipelineCache='') {
    $files=[Collections.Generic.SortedSet[string]]::new([StringComparer]::Ordinal)
    $stack=[Collections.Generic.Stack[string]]::new()
    foreach ($path in $Paths) { $stack.Push([IO.Path]::GetFullPath($path)) }
    while ($stack.Count) {
        $path=$stack.Pop()
        if ($path -in $Exclude) { continue }
        if (![IO.Path]::Exists($path)) { $null=$files.Add("absent|$path"); continue }
        $info=[IO.File]::GetAttributes($path)
        if ($info -band [IO.FileAttributes]::ReparsePoint) { throw "Redirected verification input $path" }
        if ($path -ceq $PipelineCache) {
            # The Sponza application writes these disposable driver blobs during
            # rendering, after the build receipt. Check the directory and every
            # entry before omitting them. All other release paths stay covered.
            if (!($info -band [IO.FileAttributes]::Directory)) { throw "Expected a pipeline cache directory at $path" }
            foreach ($child in [IO.Directory]::EnumerateFileSystemEntries($path)) {
                if ([IO.File]::GetAttributes($child) -band ([IO.FileAttributes]::ReparsePoint -bor [IO.FileAttributes]::Directory) -or
                    [IO.Path]::GetFileName($child) -cnotmatch '^vk-[0-9]+-[0-9]+-64\.cache(?:\.[0-9]+\.tmp)?\z') {
                    throw "Unexpected renderer cache entry $child"
                }
            }
            continue
        }
        if ($info -band [IO.FileAttributes]::Directory) {
            $null=$files.Add("directory|$path")
            foreach ($child in [IO.Directory]::EnumerateFileSystemEntries($path)) { $stack.Push($child) }
        } else { $null=$files.Add("file|$path") }
    }
    $hash=[Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
    try {
        $hash.AppendData([Text.Encoding]::UTF8.GetBytes($Context+"`n"))
        foreach ($entry in $files) {
            $hash.AppendData([Text.Encoding]::UTF8.GetBytes($entry+"`n"))
            if (!$entry.StartsWith('file|')) { continue }
            $stream=[IO.File]::OpenRead($entry.Substring(5))
            try { $hash.AppendData([Security.Cryptography.SHA256]::HashData($stream)) }
            finally { $stream.Dispose() }
        }
        [Convert]::ToHexString($hash.GetHashAndReset())
    } finally { $hash.Dispose() }
}

function Get-VerificationInputs {
    $revision=git -C $root rev-parse --verify HEAD
    if ($LASTEXITCODE) { throw 'A local Git revision is required for verification checkpoints.' }
    $changes=@(git -C $root status --porcelain --untracked-files=normal)
    if ($LASTEXITCODE -or $changes.Count) { throw 'Verification inputs changed. Start a fresh run.' }
    $source=@(git -C $root -c core.quotepath=false ls-files)
    if ($LASTEXITCODE -or !$source.Count) { throw 'Cannot enumerate the verified source.' }
    $files=@(foreach ($item in $source) { Join-Path $root $item })
    $files+="$graphics/CMakeCache.txt"
    $cache=Get-Content -LiteralPath "$graphics/CMakeCache.txt"
    if ($cache -cmatch '^COSMIC_SPONZA:BOOL=ON$') {
        $files+=@($cache -cmatch '^SPONZA_DIR:PATH=' -replace '^SPONZA_DIR:PATH=','')
    }
    $files+=@($cache -cmatch '^SLANGC:FILEPATH=' -replace '^SLANGC:FILEPATH=','')
    if ($ReferenceDirectory) { $files+=$reference; $files+=$comparison.Files }
    if ($Offline -and $Managed) { $files+=$PackageSource }
    $machine=[ordered]@{
        schema=1; root=$root; out=$out; revision=$revision; graphics=$graphics
        windows=[Environment]::OSVersion.VersionString; computer=$env:COMPUTERNAME
        powershell=$PSVersionTable.PSVersion.ToString(); sdk=$env:VULKAN_SDK
        cmake=@(cmake --version)[0]; ctest=@(ctest --version)[0]
        dotnet=if ($Managed) { dotnet --version }; python=(& python -V)
        gpu=if (Get-Command nvidia-smi -ErrorAction SilentlyContinue) {
            @(nvidia-smi '--query-gpu=uuid,name,driver_version' '--format=csv,noheader')
        } else { @(Get-CimInstance Win32_VideoController | Select-Object Name,DriverVersion) }
        cycles=$Cycles; reference=$ReferenceDirectory; managed=[bool]$Managed; studio=[bool]$Studio
        switchyard=[bool]$Switchyard; physics=[bool]$Physics; offline=[bool]$Offline; packages=$PackageSource
    }
    Get-VerificationDigest $files -Context ($machine | ConvertTo-Json -Depth 6 -Compress)
}

function Get-VerificationStageDigest([string] $Name,[string] $ManagedRoot=(& "$PSScriptRoot/Path.ps1" Managed)) {
    $items=@("$logs/$Name.log")
    foreach ($path in Get-VerificationProducts $Name) { $items+=Join-Path $out $path }
    $skip=@()
    $pipelineCache=''
    # These subfolders are owned by later stages with separate receipts.
    if ($Name -eq 'Physics') { $skip+=[IO.Path]::GetFullPath("$out/Physics/Rows") }
    if ($Name -eq 'StudioKit') { $skip+=[IO.Path]::GetFullPath("$out/StudioKit/Film") }
    $buildRoot=[IO.Path]::GetDirectoryName($graphics)
    # These EXCLUDE_FROM_ALL libraries share the desktop bin directory
    # with the default native build, but are produced by later stages.
    # Include their import libraries and exports in the owning receipt.
    $hostFiles=@{}
    foreach ($owner in 'Managed','Studio') {
        $target=if ($owner -eq 'Managed') { 'CosmicOrbitHost' } else { 'CosmicStudioHost' }
        $hostFiles[$owner]=@(foreach ($extension in 'dll','lib','exp','pdb') {
            [IO.Path]::GetFullPath("$graphics/Release/$target.$extension")
        })
    }
    switch ($Name) {
        Build {
            $skip+=$hostFiles.Managed+$hostFiles.Studio
            $pipelineCache=[IO.Path]::GetFullPath("$graphics/Release/PipelineCache")
            $items+=@("$graphics/Release","$graphics/GalleryDemo/Release","$graphics/Assets",
                "$graphics/CTestTestfile.cmake","$graphics/cmake_install.cmake")
        }
        Physics { $items+=@("$buildRoot/Physics/Release","$buildRoot/Physics/CMakeCache.txt") }
        Managed {
            $items+=$hostFiles.Managed
            $items+=@("$buildRoot/Headless/Release","$buildRoot/Headless/CMakeCache.txt")
            foreach ($target in 'Cosmic.Tools','Cosmic.MCP','Cosmic.Checks','Cosmic.Player','Meridian','Orbit','Relay') {
                $items+="$managedRoot/bin/$target/release"
            }
        }
        Gameplay {
            $items+=@("$buildRoot/Switchyard/Release","$buildRoot/Switchyard/CMakeCache.txt",
                      "$managedRoot/bin/Switchyard.Game/release")
        }
        Studio {
            $items+=$hostFiles.Studio
            $items+=@("$managedRoot/bin/Cosmic.Studio/release","$managedRoot/bin/Cosmic.StudioChecks/release")
            $items+=@("$managedRoot/bin/Cosmic.Orbit/release","$managedRoot/bin/Cosmic.OrbitChecks/release",
                      "$graphics/Studio/Restricted/Release")
        }
    }
    Get-VerificationDigest $items $skip $Name -PipelineCache $pipelineCache
}

function Save-VerificationProgress([string] $Next) {
    $state=[ordered]@{
        schema=1; directory=$out; inputs=$inputId; started=$started; current=$Next
        passed=$history.ToArray()
    }
    $temp="$checkpoint.$([guid]::NewGuid().ToString('N')).part"
    $state | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $temp -Encoding utf8NoBOM
    [IO.File]::Move($temp,$checkpoint,$true)
}

function Read-VerificationProgress {
    $file=Get-Item -LiteralPath $checkpoint
    if ($file.Length -gt 1MB -or $file.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Invalid verification checkpoint.'
    }
    $record=Get-Content -LiteralPath $checkpoint -Raw | ConvertFrom-Json -AsHashtable
    if ($record.schema -ne 1 -or $record.directory -cne $out -or $record.inputs -cne $inputId -or
        $record.current -eq 'Complete' -or $record.passed.Count -gt 15) {
        throw 'The verification is finished or its configuration, checkout or environment changed. Start a fresh run.'
    }
    foreach ($prior in $record.passed) {
        if ($prior.record.State -cne 'Passed' -or $prior.digest -cne (Get-VerificationStageDigest $prior.name)) {
            throw "Evidence or binaries changed for $($prior.name). Start a fresh run."
        }
    }
    $record
}

# Preserve all failed outputs in place under a unique attempt directory.
# Call only after checking the exact stage sequence and earlier evidence.
function Save-VerificationAttempt([string] $Name) {
    $base=Assert-VerificationRoot $out
    $backup=Join-Path $base "Attempt-$Name-$([guid]::NewGuid().ToString('N'))"
    $targets=@('Verification.md','Checkpoint.json',"Logs/$Name.log") + @(Get-VerificationProducts $Name)
    $moves=@(foreach ($relative in $targets) {
        $path=[IO.Path]::GetFullPath($relative,$base)
        $destination=[IO.Path]::GetFullPath($relative,$backup)
        if (!$path.StartsWith("$base\",[StringComparison]::Ordinal) -or
            !$destination.StartsWith("$backup\",[StringComparison]::Ordinal)) { throw 'Unexpected verification path.' }
        if (![IO.Path]::Exists($path)) { continue }
        $item=Get-Item -LiteralPath $path -Force
        for ($entry=$item; $entry.FullName -cne $base;) {
            if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Redirected attempt $entry" }
            $entry=if ($entry -is [IO.FileInfo]) { $entry.Directory } else { $entry.Parent }
        }
        [pscustomobject]@{Source=$path; Target=$destination; Copy=$relative -eq 'Checkpoint.json'}
    })
    foreach ($move in $moves) {
        $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($move.Target))
        if ($move.Copy) { Copy-Item -LiteralPath $move.Source -Destination $move.Target -ErrorAction Stop }
        else { Move-Item -LiteralPath $move.Source -Destination $move.Target -ErrorAction Stop }
    }
    Write-Host "Previous attempt preserved at $backup"
}
