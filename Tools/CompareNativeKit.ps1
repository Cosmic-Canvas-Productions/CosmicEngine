# Compare a freshly extracted archive with the staged SDK before accepting
# the package. Old archives and the user's installed kits remain untouched.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Staging,
    [Parameter(Mandatory)][string]$Extracted,
    [Parameter(Mandatory)][string]$Report
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if(Test-Path -LiteralPath $Report){throw 'Choose a new SDK inventory path.'}
function Get-CosmicSdkInventory([string]$Directory) {
    $root=Get-Item -LiteralPath $Directory -Force
    if(!$root.PSIsContainer -or ($root.Attributes -band [IO.FileAttributes]::ReparsePoint)){
        throw "Expected a local kit directory $Directory"
    }
    $prefix=$root.FullName.TrimEnd([char[]]'\/')+[IO.Path]::DirectorySeparatorChar
    foreach($item in Get-ChildItem -LiteralPath $prefix -Recurse -Force) {
        if(($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
           !$item.FullName.StartsWith($prefix,[StringComparison]::Ordinal)){
            throw "Unexpected kit entry $($item.FullName)"
        }
        if($item.PSIsContainer){continue}
        [pscustomobject]@{
            File=$item.FullName.Substring($prefix.Length).Replace('\','/')
            Bytes=$item.Length
            SHA256=(Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash
        }
    }
}
$expected=@(Get-CosmicSdkInventory $Staging | Sort-Object -Property File -CaseSensitive)
$actual=@(Get-CosmicSdkInventory $Extracted | Sort-Object -Property File -CaseSensitive)
if(!$expected.Count -or !$actual.Count){throw 'Empty SDK directory.'}
$changes=@(Compare-Object -ReferenceObject $expected -DifferenceObject $actual -Property File,Bytes,SHA256 -CaseSensitive)
if($changes.Count){
    $examples=($changes | Select-Object -First 4 | ForEach-Object {$_.File}) -join ', '
    throw "Extracted SDK differs from staging in $($changes.Count) file records including $examples"
}
$expected|Export-Csv -LiteralPath $Report -NoTypeInformation -Encoding utf8 -NoClobber
Write-Host "Verified $($expected.Count) SDK files after extraction."
