[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Project,
    [Parameter(Mandatory)] [string] $Player,
    [Parameter(Mandatory)] [string] $RepeatPlayer
)
$ErrorActionPreference='Stop'
$dev="$project/bin/Release/net10.0/Game.dll"
$builds="$project/Library/ScriptBuilds"
$accept=Get-Content -Raw -LiteralPath "$builds/Accepted.json" | ConvertFrom-Json
$studio=Join-Path $builds (([Guid]$accept.Folder).ToString('N')+'/Game.dll')
if((Get-FileHash -LiteralPath $studio).Hash -ne $accept.Managed){throw 'Studio cache identity mismatch'}
$compiler=Join-Path $RepeatPlayer 'Scripts/Game.dll'
$final="$player/Scripts/Game.dll"
function Compare-GameFile([string]$a,[string]$b){
    $first=(Get-FileHash -LiteralPath $a).Hash
    $second=(Get-FileHash -LiteralPath $b).Hash
    if($first -ne $second){throw "Different files $a and $b"}
    "$(Split-Path $a -Leaf) $first"
}
Compare-GameFile $compiler $final
Compare-GameFile "$project/API/Cosmic.dll" "$player/Cosmic.dll"
Compare-GameFile "$project/Assets/Audio/Game.caudio" "$player/Assets/Game.caudio"
foreach($file in 'Game.crig','Game.cpack'){
    Compare-GameFile "$RepeatPlayer/Assets/$file" "$player/Assets/$file"
}
function Get-AssemblyMethods([string]$path){
    $file=[IO.File]::OpenRead($path)
    $pe=[System.Reflection.PortableExecutable.PEReader]::new($file)
    try{
        $data=[System.Reflection.Metadata.PEReaderExtensions]::GetMetadataReader($pe)
        $debug=($pe.ReadDebugDirectory()|ForEach-Object {$_.Type}) -join ','
        Write-Host "$(Split-Path -Parent $path) debug directory [$debug] size $($file.Length)"
        foreach($handle in $data.MethodDefinitions){
            $method=$data.GetMethodDefinition($handle)
            $type=$data.GetTypeDefinition($method.GetDeclaringType())
            $name=$data.GetString($type.Name)+'.'+$data.GetString($method.Name)
            $sig=[Convert]::ToHexString($data.GetBlobBytes($method.Signature))
            $il='none'
            if($method.RelativeVirtualAddress -ne 0){
                $body=[System.Reflection.Metadata.PEReaderExtensions]::GetMethodBody($pe,$method.RelativeVirtualAddress)
                $il=[Convert]::ToHexString([System.Security.Cryptography.SHA256]::HashData($body.GetILBytes()))
            }
            "$name $sig $il"
        }
    }finally{
        $pe.Dispose()
        $file.Dispose()
    }
}
$edit=@(Get-AssemblyMethods $dev)
$release=@(Get-AssemblyMethods $final)
$accepted=@(Get-AssemblyMethods $studio)
if($edit.Count -lt 20 -or $edit.Count -ne $release.Count -or $edit.Count -ne $accepted.Count){throw 'Method count mismatch'}
for($index=0;$index -lt $edit.Count;$index++){
    if($edit[$index] -cne $release[$index]){throw "IL or signature mismatch for $($edit[$index])"}
    if($accepted[$index] -cne $release[$index]){throw "Studio IL or signature mismatch for $($accepted[$index])"}
}
"Matched $($edit.Count) method names, signatures and IL bodies in the project, Studio and export. The repeated export matches the first byte for byte."
