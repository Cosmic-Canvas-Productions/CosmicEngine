# Shared host probe for both managed applications. Uses only a new local
# test folder under out. Never changes the parent environment or machine.
function New-BaseRuntime([string]$Directory) {
    $d=(Get-Item -LiteralPath $Directory).FullName
    $work=[IO.Path]::GetFullPath("$PSScriptRoot/..")+[IO.Path]::DirectorySeparatorChar
    if(!$d.StartsWith($work,[StringComparison]::OrdinalIgnoreCase) -or [IO.Path]::Exists("$d/Base runtime")){
        throw 'Use an unused local folder in out/Phase3.'
    }
    # Use the local runtime only in the scratch directory. Do not copy the SDK,
    # ASP.NET, WindowsDesktop or machine PATH to the application environment.
    $installed=Split-Path (Get-Command dotnet.exe -CommandType Application|Select-Object -First 1).Source
    $runtime=Get-ChildItem -LiteralPath "$installed/shared/Microsoft.NETCore.App" -Directory -Filter '10.0.*' | Where-Object {
        $_.Name -match '^10\.0\.\d+$' -and (Test-Path -LiteralPath "$installed/host/fxr/$($_.Name)/hostfxr.dll")
    } | Sort-Object {[version]$_.Name} -Descending | Select-Object -First 1
    if(!$runtime){throw 'Expected installed .NET 10 x64 runtime'}
    $v=$runtime.Name
    $private="$d\Base runtime"
    foreach($part in 'host/fxr','shared/Microsoft.NETCore.App'){
        $null=New-Item -ItemType Directory -Path "$private/$part"
        Copy-Item -LiteralPath "$installed/$part/$v" -Destination "$private/$part/$v" -Recurse
    }
    foreach($file in 'dotnet.exe','LICENSE.txt','ThirdPartyNotices.txt'){
        if(Test-Path -LiteralPath "$installed/$file"){Copy-Item -LiteralPath "$installed/$file" -Destination "$private/$file"}
    }
    $available=@(& "$private/dotnet.exe" --list-runtimes)
    if($LASTEXITCODE -or $available.Count -ne 1 -or $available[0] -notlike "Microsoft.NETCore.App $v *"){throw 'Base runtime selection'}
    $available|Set-Content -LiteralPath "$d/Runtime.txt" -Encoding utf8
    $files=@(Get-ChildItem -LiteralPath $private -Recurse -File)
    if($files.Count -lt 50){throw 'Empty runtime copy.'}
    foreach($file in $files){
        $relative=[IO.Path]::GetRelativePath($private,$file.FullName)
        if((Get-FileHash -LiteralPath $file.FullName).Hash -cne (Get-FileHash -LiteralPath "$installed/$relative").Hash){
            throw "Changed $relative"
        }
    }
    return [pscustomobject]@{destination=$d;installed=$installed;root=$private;version=$v;files=$files.Count}
}

function Set-BaseRuntime([Diagnostics.ProcessStartInfo]$Start,[pscustomobject]$Runtime) {
    $private=$Runtime.root
    $d=$Runtime.destination
    foreach($key in @($Start.Environment.Keys)){
        if($key -match '^(DOTNET_|COREHOST_|NUGET_|COMPLUS_)'){$null=$Start.Environment.Remove($key)}
    }
    $Start.Environment['PATH']="$env:SystemRoot\System32;$env:SystemRoot"
    $Start.Environment['DOTNET_ROOT_X64']=$private
    $Start.Environment['DOTNET_ROOT']=$private
    $Start.Environment['DOTNET_HOST_TRACE']='1'
    $Start.Environment['DOTNET_HOST_TRACEFILE']="$d\Host.txt"
}

function Wait-BaseRuntime([Diagnostics.Process]$Child,[pscustomobject]$Runtime) {
    # Poll this test's own child only. The runtime location is observable
    # even without framework resolver diagnostics on older patch versions.
    $seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $clock=[Diagnostics.Stopwatch]::StartNew()
    $samples=0
    while(!$Child.WaitForExit(40)){
        if($clock.Elapsed.TotalSeconds -gt 120){$Child.Kill();$Child.WaitForExit();throw 'The base runtime test timed out.'}
        $Child.Refresh()
        try {
            foreach($module in $Child.Modules){$null=$seen.Add($module.FileName)}
            $samples++
        } catch { if(!$Child.HasExited){throw} }
    }
    $Child.WaitForExit()
    $seen|Sort-Object|Set-Content -LiteralPath "$($Runtime.destination)/Modules.txt" -Encoding utf8
    $root=$Runtime.root
    $v=$Runtime.version
    $core=$seen.Contains("$root\shared\Microsoft.NETCore.App\$v\coreclr.dll")
    $globalModules=@($seen|Where-Object {$_.StartsWith($Runtime.installed,[StringComparison]::OrdinalIgnoreCase)})
    $names=@($seen|ForEach-Object {[IO.Path]::GetFileName($_)})
    $desktop=@($names -match '^(Presentation(Core|Framework)|wpfgfx|System\.Windows\.Forms|WindowsBase|WindowsFormsIntegration|PenIMC)')
    return [pscustomobject]@{core=$core;version=$v;desktop=$desktop;global=$globalModules;paths=$seen;names=$names;samples=$samples}
}
