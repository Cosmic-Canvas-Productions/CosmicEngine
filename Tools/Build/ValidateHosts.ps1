# Inspect only freshly built or extracted trusted hosts. The PE metadata
# reader never executes a game or the assembly being inspected.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Directory,
    [Parameter(Mandatory)][ValidateSet('Cosmic.Player','Cosmic.Tools','Cosmic.Studio','Cosmic.MCP','Cosmic.Checks','Cosmic.OrbitChecks','Cosmic.StudioChecks')][string]$HostName,
    [string]$ExpectedNative,
    [string]$Report,
    [switch]$PassThru
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=(Get-Item -LiteralPath $Directory).FullName
$module="$root/CosmicNative.dll"
$hash=(Get-FileHash -LiteralPath $module).Hash
if ($ExpectedNative -and $hash -ne (Get-FileHash -LiteralPath $ExpectedNative).Hash) {
    throw "$HostName is staged with the wrong native library at $module"
}
$required=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$physics=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$versions=@{}
$assemblies=@('Cosmic',$HostName)
if ($HostName -in 'Cosmic.StudioChecks','Cosmic.OrbitChecks') { $assemblies+='Cosmic.Studio' }
foreach ($assembly in $assemblies) {
    $stream=[IO.File]::OpenRead("$root/$assembly.dll")
    try {
        $pe=[Reflection.PortableExecutable.PEReader]::new($stream)
        try {
            $reader=[Reflection.Metadata.PEReaderExtensions]::GetMetadataReader($pe)
            if ($assembly -eq 'Cosmic') {
                foreach ($token in $reader.TypeDefinitions) {
                    $type=$reader.GetTypeDefinition($token)
                    $owner=$reader.GetString($type.Name)
                    if ($owner -cnotin 'Native','PhysicsNative' -or $reader.GetString($type.Namespace) -cne 'Cosmic') { continue }
                    foreach ($fieldToken in $type.GetFields()) {
                        $field=$reader.GetFieldDefinition($fieldToken)
                        if ($reader.GetString($field.Name) -cne 'Version') { continue }
                        $constant=$reader.GetConstant($field.GetDefaultValue())
                        if ($constant.TypeCode -ne [Reflection.Metadata.ConstantTypeCode]::UInt32) {
                            throw "Unexpected type for $owner.Version."
                        }
                        $versions[$owner]=[BitConverter]::ToUInt32($reader.GetBlobBytes($constant.Value),0)
                    }
                }
            }
            foreach ($handle in $reader.MethodDefinitions) {
                $method=$reader.GetMethodDefinition($handle)
                if (!($method.Attributes -band [Reflection.MethodAttributes]::PinvokeImpl)) { continue }
                $import=$method.GetImport()
                $library=$reader.GetString($reader.GetModuleReference($import.Module).Name)
                $name=$reader.GetString($import.Name)
                if ($library -eq 'CosmicNative') { [void]$required.Add($name) }
                if ($library -eq 'CosmicPhysics') { [void]$physics.Add($name) }
            }
        } finally { $pe.Dispose() }
    } finally { $stream.Dispose() }
}
# A module can expose the same functions while interpreting an older
# structure layout. Read only the zero-argument version export of a trusted host.
if (!('Cosmic.Build.ReadVersion' -as [type])) {
    Add-Type -TypeDefinition 'namespace Cosmic.Build {
        [System.Runtime.InteropServices.UnmanagedFunctionPointer(System.Runtime.InteropServices.CallingConvention.Cdecl)]
        public delegate uint ReadVersion();
    }'
}
function Assert-CosmicExports([string]$File,$Symbols,[string]$Entry,[string]$Owner) {
    if (!$versions.ContainsKey($Owner) -or !$Symbols.Contains($Entry)) {
        throw "$HostName is missing the managed $Owner version contract."
    }
    $handle=[Runtime.InteropServices.NativeLibrary]::Load([IO.Path]::GetFullPath($File))
    try {
        $missing=@(foreach($name in $Symbols) {
            $symbol=[IntPtr]::Zero
            if (![Runtime.InteropServices.NativeLibrary]::TryGetExport($handle,$name,[ref]$symbol)) { $name }
        })
        if ($missing.Count) { throw "$HostName requires missing exports in $File. Rebuild the matching native and managed projects. $($missing -join ', ')" }
        $entryPoint=[Runtime.InteropServices.NativeLibrary]::GetExport($handle,$Entry)
        $read=[Runtime.InteropServices.Marshal]::GetDelegateForFunctionPointer($entryPoint,[Cosmic.Build.ReadVersion])
        $actual=$read.Invoke()
        if ($actual -ne $versions[$Owner]) {
            throw "$HostName expects $Owner ABI $($versions[$Owner]) but $File reports ABI $actual. Rebuild and stage the matching module."
        }
    } finally { [Runtime.InteropServices.NativeLibrary]::Free($handle) }
}
if (!$required.Contains('cosmic_version')) {throw 'Failed to identify the native runtime contract.'}
Assert-CosmicExports $module $required cosmic_version Native
if ([IO.File]::Exists("$root/CosmicPhysics.dll")) { Assert-CosmicExports "$root/CosmicPhysics.dll" $physics cosmic_physics_version PhysicsNative }
$evidence=[ordered]@{
    host=$HostName
    module=[IO.Path]::GetFullPath($module)
    nativeSha256=$hash
    apiSha256=(Get-FileHash -LiteralPath "$root/Cosmic.dll").Hash
    requiredExports=$required.Count
    scriptAbi=$versions['Native']
    physicsAbi=$versions['PhysicsNative']
    physicsChecked=[IO.File]::Exists("$root/CosmicPhysics.dll")
}
if ($Report) { [IO.File]::WriteAllText($Report,($evidence|ConvertTo-Json)) }
Write-Host "Verified $HostName with $($required.Count) native symbols in $module ($hash)"
if ($PassThru) { [pscustomobject]$evidence }
