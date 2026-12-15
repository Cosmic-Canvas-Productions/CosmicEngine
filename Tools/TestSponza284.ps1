# Compare local Sponza inputs or Windows x64 outputs to milestone 284.
# This check only reads the listed files. Extra files are ignored.
[CmdletBinding(DefaultParameterSetName='Sources')]
param(
    [Parameter(ParameterSetName='Sources')]
    [ValidateNotNullOrEmpty()]
    [string] $SourceDirectory = (Join-Path $PSScriptRoot '../ArtExamples/main_sponza'),

    [Parameter(Mandatory, ParameterSetName='Cooked')]
    [ValidateNotNullOrEmpty()]
    [string] $CookedDirectory
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($PSCmdlet.ParameterSetName -eq 'Cooked') {
    $directory = $CookedDirectory
    $manifest = 'Cooked.csv'
    $expected = 7
} else {
    $directory = $SourceDirectory
    $manifest = 'Sources.csv'
    $expected = 138
}
if (!(Test-Path -LiteralPath $directory -PathType Container)) {
    throw "Missing Sponza directory '$directory'. See Documentation/BuildingFromGit.md."
}
$folder = (Get-Item -LiteralPath $directory).FullName
$files = @(Import-Csv -LiteralPath (Join-Path $PSScriptRoot "Sponza284/$manifest"))
if ($files.Count -ne $expected) { throw "Expected $expected entries in $manifest." }

$seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
$issues = [Collections.Generic.List[string]]::new()
[long] $bytes = 0
foreach ($file in $files) {
    if ($file.File -cnotmatch '^(textures/)?[a-zA-Z0-9_-][a-zA-Z0-9._-]*$' -or
        $file.Bytes -notmatch '^[1-9][0-9]*$' -or $file.SHA256 -notmatch '^[0-9a-f]{64}$' -or
        !$seen.Add($file.File)) {
        throw "Invalid or duplicate entry in $manifest for '$($file.File)'."
    }
    $path = Join-Path $folder $file.File
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) {
        $issues.Add("Missing $($file.File)")
    } elseif ((Get-Item -LiteralPath $path).Length -ne [long] $file.Bytes) {
        $issues.Add("Size mismatch for $($file.File)")
    } elseif ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $file.SHA256) {
        $issues.Add("SHA-256 mismatch for $($file.File)")
    }
    $bytes += [long] $file.Bytes
}
if ($issues.Count) {
    throw "$($issues.Count) Sponza 284 differences under '$folder'`n$($issues -join "`n")"
}
Write-Output "Sponza 284 verified $expected files ($bytes bytes) in '$folder'."
