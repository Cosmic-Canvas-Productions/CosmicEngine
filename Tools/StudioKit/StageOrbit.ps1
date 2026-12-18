# Invoked by PackageStudio on a fresh extracted starter. Only known Win64
# runtime files enter the installation. No profiles, user extensions or PDBs.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Stage,[Parameter(Mandatory)][string]$Bin)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$source=Join-Path $Bin 'Cosmic.Orbit/release'
$target=Join-Path $Stage 'bin/Cosmic.Orbit/release'
if (Test-Path -LiteralPath $target) {throw 'Use a fresh Orbit staging folder.'}
$shared=@('Cosmic.dll','Cosmic.Authoring.dll','Cosmic.Transport.dll','CosmicPhysics.dll','CosmicNative.dll',
    'ModelContextProtocol.Core.dll','Microsoft.Extensions.AI.Abstractions.dll','Microsoft.Extensions.Logging.Abstractions.dll',
    'Microsoft.Extensions.DependencyInjection.Abstractions.dll','Assets/Display.clut')
foreach ($item in $shared) {
    $expected=(Get-FileHash -LiteralPath "$Stage/bin/Cosmic.Studio/release/$item").Hash
    if ((Get-FileHash -LiteralPath "$source/$item").Hash -cne $expected) { throw "Inconsistent frontend input $item" }
}
$files=$shared+@(
    'Cosmic.Studio.exe','Cosmic.Studio.dll','Cosmic.Studio.deps.json','Cosmic.Studio.runtimeconfig.json',
    'CosmicGuard.dll','CosmicGuardCheck.exe','Cosmic.Editor.Avalonia.dll','Cosmic.Editor.UI.dll','Cosmic.UI.dll',
    'Avalonia.Base.dll','Avalonia.Controls.dll','Avalonia.DesignerSupport.dll','Avalonia.Dialogs.dll','Avalonia.dll',
    'Avalonia.HarfBuzz.dll','Avalonia.Markup.dll','Avalonia.Markup.Xaml.dll','Avalonia.Metal.dll','Avalonia.MicroCom.dll',
    'Avalonia.OpenGL.dll','Avalonia.Remote.Protocol.dll','Avalonia.Skia.dll','Avalonia.Themes.Fluent.dll',
    'Avalonia.Vulkan.dll','Avalonia.Win32.Automation.dll','Avalonia.Win32.dll',
    'AvaloniaEdit.dll','zh-Hans/AvaloniaEdit.resources.dll',
    'MicroCom.Runtime.dll','SkiaSharp.dll','HarfBuzzSharp.dll','runtimes/win-x64/native/av_libglesv2.dll',
    'runtimes/win-x64/native/libHarfBuzzSharp.dll','runtimes/win-x64/native/libSkiaSharp.dll',
    'Notices.txt','licenses/Orbit/ANGLE.txt','licenses/Orbit/Skia-LICENSE.txt','licenses/Orbit/Skia-THIRD-PARTY-NOTICES.txt',
    'licenses/Orbit/HarfBuzz-LICENSE.txt','licenses/Orbit/HarfBuzz-THIRD-PARTY-NOTICES.txt',
    'Packages/Kit/com.cosmic.bitmap/package.json','Packages/Kit/com.cosmic.bitmap/Worker/CosmicBitmap.exe',
    'Packages/Kit/com.cosmic.git/package.json','Packages/Kit/com.cosmic.git/Editor/GitProvider.cs',
    'Packages/Kit/com.cosmic.selection/package.json','Packages/Kit/com.cosmic.selection/Editor/Selection.cs',
    'Packages/Kit/com.cosmic.tuning/package.json','Packages/Kit/com.cosmic.tuning/Runtime/PlayTuning.cs')
foreach ($file in $files) {
    $entry=Get-Item -LiteralPath "$source/$file"
    if (!$entry.Length -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {throw "Invalid Orbit file $file"}
    $null=[IO.Directory]::CreateDirectory((Split-Path -Parent "$target/$file"))
    [IO.File]::Copy($entry.FullName,"$target/$file")
}
[IO.File]::Copy("$PSScriptRoot/OpenOrbit.cmd","$Stage/bin/OpenOrbit.cmd")
& "$PSScriptRoot/StageGuides.ps1" -Stage $Stage
