# Compare trusted engine APIs in separate load contexts. No project assembly is required.
#requires -Version 7.4
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $TrustedBaseline,
    [Parameter(Mandatory)][string] $TrustedCandidate,
    # Check the earlier externally callable signatures while allowing new
    # declarations and private implementation changes. This does not check
    # struct layout or substitute for native ABI and game execution tests.
    [switch] $AllowApiAdditions
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'

function Test-CosmicApiMember([Reflection.MemberInfo] $Member) {
    if ($Member -is [Reflection.MethodBase] -or $Member -is [Reflection.FieldInfo]) {
        return $Member.IsPublic -or $Member.IsFamily -or $Member.IsFamilyOrAssembly
    }
    if ($Member -is [Reflection.PropertyInfo]) {
        foreach ($method in $Member.GetAccessors($true)) {
            if (Test-CosmicApiMember $method) { return $true }
        }
    }
    if ($Member -is [Reflection.EventInfo]) {
        return (Test-CosmicApiMember $Member.GetAddMethod($true)) -or (Test-CosmicApiMember $Member.GetRemoveMethod($true))
    }
    # Exported nested types already have their own type rows.
    return $false
}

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
                if ($AllowApiAdditions -and !(Test-CosmicApiMember $member)) { continue }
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
    (!$AllowApiAdditions -and ($previous.TypeCount -ne $current.TypeCount -or $previous.Rows.Length -ne $current.Rows.Length))) {
    throw 'Scripting assembly identity or type and member counts changed.'
}
# Compare ordinally sorted multisets. A newly added overload must never
# substitute for an existing signature or change a parameter default.
$cursor=0
foreach ($row in $previous.Rows) {
    while ($AllowApiAdditions -and $cursor -lt $current.Rows.Length -and
           [string]::CompareOrdinal($current.Rows[$cursor],$row) -lt 0) { $cursor++ }
    if ($cursor -ge $current.Rows.Length -or ![string]::Equals($row,$current.Rows[$cursor],[StringComparison]::Ordinal)) {
        throw "Scripting API missing or changed declaration $row"
    }
    $cursor++
}
if ($AllowApiAdditions) {
    Write-Output "Retained $($previous.TypeCount) exported types and $($previous.Rows.Length-$previous.TypeCount) public or protected declarations."
    Write-Output "Candidate has $($current.TypeCount) exported types and $($current.Rows.Length-$current.TypeCount) public or protected declarations."
} else {
    Write-Output "Matched $($current.TypeCount) exported types and $($current.Rows.Length-$current.TypeCount) declared members."
}
Write-Output "Baseline SHA256 $($previous.Sha256)"
Write-Output "Candidate SHA256 $($current.Sha256)"
