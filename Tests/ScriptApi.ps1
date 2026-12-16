# Compare trusted engine APIs in separate load contexts. No project assembly is required.
#requires -Version 7.4
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $TrustedBaseline,
    [Parameter(Mandatory)][string] $TrustedCandidate
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'

function Get-CosmicApiShape([string] $File) {
    $source=Get-Item -LiteralPath $File
    if ($source.Name -cne 'Cosmic.dll') { throw 'Supply the trusted scripting assemblies.' }
    $context=[Runtime.Loader.AssemblyLoadContext]::new([guid]::NewGuid().ToString('N'),$true)
    try {
        $api=$context.LoadFromAssemblyPath($source.FullName)
        if ($api.GetName().Name -cne 'Cosmic') { throw 'Expected the Cosmic scripting API.' }
        $rows=[Collections.Generic.List[string]]::new()
        $flags=[Reflection.BindingFlags]'DeclaredOnly,Instance,Static,Public,NonPublic'
        $types=$api.GetExportedTypes()
        foreach ($type in $types) {
            $name=$type.FullName
            $interfaces=@($type.GetInterfaces() | ForEach-Object { $_.ToString() } | Sort-Object -CaseSensitive)
            $rows.Add("$name | $($type.Attributes) | $($type.BaseType) | $($interfaces -join ',')")
            # Include nonpublic members of exported types to detect changes
            # to backing fields and generated accessors as well as public methods.
            foreach ($member in $type.GetMembers($flags)) {
                $detail="$name | $($member.MemberType) | $($member.Attributes) | $member"
                if ($member -is [Reflection.FieldInfo] -and $member.IsLiteral) {
                    $detail+=" = $($member.GetRawConstantValue())"
                }
                if ($member -is [Reflection.MethodBase]) {
                    foreach ($parameter in $member.GetParameters()) {
                        $detail+=" | $($parameter.Name) $($parameter.Attributes)"
                        if ($parameter.HasDefaultValue) { $detail+=" = $($parameter.RawDefaultValue)" }
                    }
                }
                $rows.Add($detail)
            }
        }
        $rows.Sort([StringComparer]::Ordinal)
        [pscustomobject]@{
            TypeCount=$types.Length; Rows=$rows.ToArray(); Assembly=$api.FullName
            Sha256=(Get-FileHash -LiteralPath $source.FullName -Algorithm SHA256).Hash
        }
    } finally { $context.Unload() }
}

$previous=Get-CosmicApiShape $TrustedBaseline
$current=Get-CosmicApiShape $TrustedCandidate
if (!$previous.TypeCount -or $previous.Assembly -cne $current.Assembly -or
    $previous.TypeCount -ne $current.TypeCount -or $previous.Rows.Length -ne $current.Rows.Length) {
    throw 'Scripting assembly identity or type and member counts changed.'
}
for ($index=0; $index -lt $previous.Rows.Length; $index++) {
    if ($previous.Rows[$index] -cne $current.Rows[$index]) {
        throw "Scripting API changed near $($previous.Rows[$index]) versus $($current.Rows[$index])"
    }
}
Write-Output "Matched $($current.TypeCount) exported types and $($current.Rows.Length-$current.TypeCount) declared members."
Write-Output "Baseline SHA256 $($previous.Sha256)"
Write-Output "Candidate SHA256 $($current.Sha256)"
