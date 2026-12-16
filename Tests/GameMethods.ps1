# Supplement replay and source checks when trusted game exports have different Git version stamps.
# Read CLI metadata without loading either assembly or running project code.
#requires -Version 7.4
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $TrustedBaseline,
    [Parameter(Mandatory)][string[]] $TrustedCandidate
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'

function Get-CosmicGameMethods([string] $File) {
    $source=Get-Item -LiteralPath $File
    $stream=$source.OpenRead()
    try {
        $pe=[Reflection.PortableExecutable.PEReader]::new($stream)
        try {
            $data=[Reflection.Metadata.PEReaderExtensions]::GetMetadataReader($pe)
            $rows=[Collections.Generic.List[string]]::new()
            # A user string can change without changing an IL token.
            $heap=[Reflection.Metadata.Ecma335.HeapIndex]::UserString
            $offset=[Reflection.Metadata.Ecma335.MetadataReaderExtensions]::GetHeapMetadataOffset($data,$heap)
            $length=[Reflection.Metadata.Ecma335.MetadataReaderExtensions]::GetHeapSize($data,$heap)
            if ($length) {
                $strings=[byte[]]$pe.GetMetadata().GetContent($offset,$length)
                $rows.Add("literals "+[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($strings)))
            }
            foreach ($handle in $data.AssemblyReferences) {
                $assembly=$data.GetAssemblyReference($handle)
                $token=[Convert]::ToHexString($data.GetBlobBytes($assembly.PublicKeyOrToken))
                $rows.Add("reference $($data.GetString($assembly.Name)) $($assembly.Version) $token")
            }
            foreach ($handle in $data.TypeReferences) {
                $type=$data.GetTypeReference($handle)
                $scope=[Reflection.Metadata.Ecma335.MetadataTokens]::GetToken($type.ResolutionScope)
                $rows.Add("type $scope $($data.GetString($type.Namespace)).$($data.GetString($type.Name))")
            }
            foreach ($handle in $data.MemberReferences) {
                $member=$data.GetMemberReference($handle)
                $owner=[Reflection.Metadata.Ecma335.MetadataTokens]::GetToken($member.Parent)
                $signature=[Convert]::ToHexString($data.GetBlobBytes($member.Signature))
                $rows.Add("member $owner $($data.GetString($member.Name)) $signature")
            }
            $count=0
            foreach ($handle in $data.MethodDefinitions) {
                $method=$data.GetMethodDefinition($handle)
                $type=$data.GetTypeDefinition($method.GetDeclaringType())
                $name="$($data.GetString($type.Namespace)).$($data.GetString($type.Name)).$($data.GetString($method.Name))"
                $signature=[Convert]::ToHexString($data.GetBlobBytes($method.Signature))
                $bodyHash='no-body'
                $locals=''
                if ($method.RelativeVirtualAddress) {
                    $rva=$method.RelativeVirtualAddress
                    $body=[Reflection.Metadata.PEReaderExtensions]::GetMethodBody($pe,$rva)
                    # Include the method header, IL and exception regions.
                    $bytes=[byte[]]$pe.GetSectionData($rva).GetContent(0,$body.Size)
                    $bodyHash=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes))
                    if (!$body.LocalSignature.IsNil) {
                        $local=$data.GetStandaloneSignature($body.LocalSignature)
                        $locals=[Convert]::ToHexString($data.GetBlobBytes($local.Signature))
                    }
                    $count++
                }
                $rows.Add("method $name $($method.Attributes) $($method.ImplAttributes) $signature $locals $bodyHash")
            }
            if (!$count) { throw "No game methods found in $File" }
            [pscustomobject]@{
                Assembly=$data.GetString($data.GetAssemblyDefinition().Name)
                Version=$source.VersionInfo.ProductVersion
                Bodies=$count
                Rows=$rows
            }
        } finally { $pe.Dispose() }
    } finally { $stream.Dispose() }
}

$previous=Get-CosmicGameMethods $TrustedBaseline
foreach ($file in $TrustedCandidate) {
    $current=Get-CosmicGameMethods $file
    if ($previous.Assembly -cne $current.Assembly -or $previous.Bodies -ne $current.Bodies -or
        $previous.Rows.Count -ne $current.Rows.Count) {
        throw "Different game assembly, reference count or method count in $file"
    }
    for ($i=0; $i -lt $previous.Rows.Count; ++$i) {
        if (![string]::Equals($previous.Rows[$i],$current.Rows[$i],[StringComparison]::Ordinal)) {
            throw "Game code or reference changed in $file at $($previous.Rows[$i]) versus $($current.Rows[$i])"
        }
    }
    Write-Output "Matched $($current.Bodies) game method bodies and signatures. $($previous.Version) -> $($current.Version) in $file"
}
