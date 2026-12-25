#requires -Version 7.4
# A tiny consumer of the real shader rules. Never edits the tracked renderer.
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$repo=Split-Path -Parent $PSScriptRoot
$root=& "$repo/Tools/Build/Path.ps1" Tests "Shader inputs $([guid]::NewGuid().ToString('N'))"
$build=Join-Path $root 'Build'
$null=[IO.Directory]::CreateDirectory($root)
@'
cmake_minimum_required(VERSION 3.28)
project(Probe LANGUAGES CXX)
find_program(SLANGC slangc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
include("XXX/cmake/Shaders.cmake")
add_library(Probe STATIC Probe.cpp)
cosmic_variant(Probe Probe.slang mainCS firstCS "")
cosmic_variant(Probe Other.slang mainCS otherCS "")
cosmic_shader_inputs(Probe)
'@.Replace('XXX',$repo.Replace('\','/')) | Set-Content -LiteralPath "$root/CMakeLists.txt"
@'
#include <stdint.h>
#include "firstCS.h"
#include "otherCS.h"
uint32_t read_shader(int i) { return firstCS[i] + otherCS[i]; }
'@ | Set-Content -LiteralPath "$root/Probe.cpp"
'#define FACTOR 13' | Set-Content -LiteralPath "$root/Artist's Shared.slang"
@'
#include "Artist's Shared.slang"
[[vk::binding(0,0)]] RWStructuredBuffer<uint> values;
[shader("compute")]
[numthreads(1,1,1)]
void mainCS(uint3 id : SV_DispatchThreadID) { values[id.x] = id.x * FACTOR; }
'@ | Set-Content -LiteralPath "$root/Probe.slang"
(Get-Content -LiteralPath "$root/Probe.slang" -Raw).Replace('#include "Artist''s Shared.slang"', '#define FACTOR 2') |
    Set-Content -LiteralPath "$root/Other.slang"
cmake -S $root -B $build -A x64
if ($LASTEXITCODE) { throw 'Shader test configuration failed' }
function Invoke-Probe([string] $Label, [int] $Expected, [bool] $Compile) {
    $log=Join-Path $root "$Label.log"
    $obj="$build/Probe.dir/Release/Probe.obj"
    $prior=if (Test-Path -LiteralPath $obj) { [IO.File]::GetLastWriteTimeUtc($obj) }
    cmake --build $build --config Release --target Probe --parallel 1 *> $log
    if ($LASTEXITCODE) { Get-Content -LiteralPath $log -Tail 16; throw "Shader build failed for $Label" }
    $changed=[IO.File]::GetLastWriteTimeUtc($obj) -ne $prior
    $work=@(Select-String -LiteralPath $log -Pattern 'Compiling shader ')
    if ($work.Count -ne $Expected -or ($Expected -eq 1 -and $work[0].Line -notmatch 'firstCS') -or
        $changed -ne $Compile) { throw "Unexpected work during $Label ($($work.Count) shaders, C++ changed $changed). See $log" }
    Write-Host "Passed $Label ($Expected shaders, C++ changed $changed)"
}
Invoke-Probe Initial 2 $true
Invoke-Probe Unchanged 0 $false
'// Comment only' | Add-Content -LiteralPath "$root/Artist's Shared.slang"
Invoke-Probe Equivalent 1 $false
Invoke-Probe Repeated 0 $false
'#define FACTOR 14' | Set-Content -LiteralPath "$root/Artist's Shared.slang"
Invoke-Probe Semantic 1 $true
# A restored file can have different bytes but an identical size and timestamp.
$shared="$root/Artist's Shared.slang"
$originalTime=[IO.File]::GetLastWriteTimeUtc($shared)
'#define FACTOR 15' | Set-Content -LiteralPath $shared
[IO.File]::SetLastWriteTimeUtc($shared,$originalTime)
Invoke-Probe RestoredInclude 1 $true
Invoke-Probe StableInclude 0 $false
$header="$build/shaders/firstCS.h"
$digest=(Get-FileHash -LiteralPath $header).Hash
[IO.File]::Move($header,"$root/Preserved.h")
Invoke-Probe Missing 1 $true
$stamp=[IO.File]::GetLastWriteTimeUtc($header)
$bytes=[IO.File]::ReadAllBytes($header)
$bytes[0]=0
[IO.File]::WriteAllBytes($header,$bytes)
[IO.File]::SetLastWriteTimeUtc($header,$stamp)
Invoke-Probe Damaged 1 $true
if ((Get-FileHash -LiteralPath $header).Hash -cne $digest) { throw 'Header was not recovered' }
Invoke-Probe Recovered 0 $false
Write-Host "Checked shader dependencies in $root"
