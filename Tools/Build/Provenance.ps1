# Record the build context once per package. Keep Git and machine-specific
# provenance out of compiler inputs, templates and creator projects.
function Get-CosmicProvenance([string] $Root,[string] $GraphicsBuild) {
    $revision='archive'
    $tree='archive'
    if (Test-Path -LiteralPath (Join-Path $Root '.git')) {
        $revision=git -C $Root rev-parse --verify HEAD
        if ($LASTEXITCODE -or $revision -cnotmatch '^[0-9a-f]{40}$') { throw 'Cannot identify source revision.' }
        $status=@(git -C $Root status --porcelain --untracked-files=normal)
        if ($LASTEXITCODE) { throw 'Cannot identify source tree changes.' }
        $tree=if ($status.Count) { 'modified' } else { 'clean' }
    }
    $cache=Get-Content -LiteralPath "$GraphicsBuild/CMakeCache.txt"
    $slang=($cache -cmatch '^SLANGC:FILEPATH=' -replace '^SLANGC:FILEPATH=','')
    if (@($slang).Count -ne 1) { throw 'Cannot identify Slang from the selected build.' }
    $cmakeVersion=cmake --version | Select-Object -First 1
    $sdk=dotnet --version
    if ($LASTEXITCODE) { throw 'Cannot identify the .NET SDK.' }
    if ($cmakeVersion -notmatch '^cmake version ([0-9.]+)') { throw 'Cannot identify CMake version.' }
    $cmake=$Matches[1]
    $compilerFile=Join-Path $GraphicsBuild "CMakeFiles/$cmake/CMakeCXXCompiler.cmake"
    $line=Get-Content -LiteralPath $compilerFile | Where-Object { $_ -match '^set\(CMAKE_CXX_COMPILER_VERSION "' }
    if ($line -notmatch '^set\(CMAKE_CXX_COMPILER_VERSION "([0-9.]+)"\)') { throw 'Missing C++ compiler version.' }
    [ordered]@{
        revision=$revision
        tree=$tree
        configuration='Release'
        dotnet=$sdk
        cmake=$cmake
        compiler="MSVC $($Matches[1])"
        slangSha256=(Get-FileHash -LiteralPath $slang[0] -Algorithm SHA256).Hash
    }
}
