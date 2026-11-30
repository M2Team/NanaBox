#requires -Version 7.0
#requires -RunAsAdministrator
[CmdletBinding()]
param(
    [string]$Executable = (Join-Path $PSScriptRoot 'nanabox-guest-vss.exe'),
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess) { throw 'Use native 64-bit PowerShell inside the Windows guest.' }
$serviceName = 'NanaBoxGuestCheckpointVss'
$owner = 'NanaBox.GuestCheckpoint.Vss.v1'
$classId = '{72da615f-07f7-4ed7-88ed-c8861d6bbc53}'
$classKey = "HKLM:\SOFTWARE\Classes\CLSID\$classId"
$appKey = "HKLM:\SOFTWARE\Classes\AppID\$classId"
$directory = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox\GuestCheckpoint'
$installed = Join-Path $directory 'nanabox-guest-vss.exe'
$command = '"' + $installed + '" --service'
$trusted = @('S-1-5-18','S-1-5-32-544','S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
function Assert-ProtectedPath([string]$Path) {
    $current = [IO.Path]::GetFullPath($Path)
    $depth = 0
    while ($current) {
        $item = Get-Item -LiteralPath $current -Force
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'The guest VSS installation cannot traverse reparse points.' }
        $acl = Get-Acl -LiteralPath $current
        if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $trusted) { throw 'The guest VSS installation has an untrusted owner.' }
        $mutation = [Security.AccessControl.FileSystemRights]'WriteData,WriteExtendedAttributes,WriteAttributes,Delete,DeleteSubdirectoriesAndFiles,ChangePermissions,TakeOwnership'
        if ($depth -le 1) { $mutation = $mutation -bor [Security.AccessControl.FileSystemRights]::AppendData }
        foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
            if ($ace.AccessControlType -eq 'Allow' -and -not ($ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
                ($ace.FileSystemRights -band $mutation) -and $ace.IdentityReference.Value -notin $trusted) { throw 'The guest VSS installation is writable by an untrusted principal.' }
        }
        if (++$depth -gt 128) { throw 'The guest VSS installation is too deep.' }
        $parent = [IO.Directory]::GetParent($current)
        if (-not $parent) { break }
        $current = $parent.FullName
    }
}
function Assert-OwnedKey([string]$Path) {
    $acl = Get-Acl -LiteralPath $Path
    if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $trusted) { throw 'The guest VSS COM registration has an untrusted owner.' }
    foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
        $mutation = [Security.AccessControl.RegistryRights]'WriteKey,Delete,ChangePermissions,TakeOwnership'
        if ($ace.AccessControlType -eq 'Allow' -and -not ($ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
            ($ace.RegistryRights -band $mutation) -and $ace.IdentityReference.Value -notin $trusted) { throw 'The guest VSS COM registration is writable by an untrusted principal.' }
    }
    $key = Get-Item -LiteralPath $Path
    if ($key.GetValueNames() -contains 'SymbolicLinkValue' -or $key.GetValue('NanaBoxOwner') -cne $owner) { throw 'Refusing a foreign guest VSS COM registration.' }
}
function Create-OwnedKey([string]$Path) {
    if (Test-Path -LiteralPath $Path) { Assert-OwnedKey $Path; return }
    New-Item -Path $Path -Force | Out-Null
    $acl = [Security.AccessControl.RegistrySecurity]::new()
    $acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CI;KR;;;BU)')
    Set-Acl -LiteralPath $Path -AclObject $acl
    New-ItemProperty -LiteralPath $Path -Name NanaBoxOwner -Value $owner -PropertyType String | Out-Null
}
function Invoke-Provider([string]$Action) {
    Assert-ProtectedPath $installed
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName=$installed; $start.UseShellExecute=$false; $start.CreateNoWindow=$true
    $start.WorkingDirectory=$directory; $start.ArgumentList.Add($Action)
    $process = [Diagnostics.Process]::Start($start)
    try {
        if (-not $process.WaitForExit(30000)) { throw 'Guest VSS registration exceeded its budget; inspect the exact child before retrying.' }
        if ($process.ExitCode -ne 0) { throw "Guest VSS registration failed: $($process.ExitCode)" }
    } finally { $process.Dispose() }
}
$existing = Get-CimInstance Win32_Service -Filter "Name='$serviceName'"
if ($existing -and ($existing.PathName -cne $command -or $existing.StartName -notin @('LocalSystem','NT AUTHORITY\SYSTEM'))) {
    throw 'A foreign service occupies the guest VSS service name.'
}
if ($Uninstall) {
    if (-not $existing) { return }
    Assert-OwnedKey $classKey; Assert-OwnedKey $appKey
    Stop-Service -Name $serviceName -ErrorAction Stop
    Invoke-Provider '--unregister'
    & sc.exe delete $serviceName | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'The guest VSS service could not be removed.' }
    if (Test-Path -LiteralPath "$classKey\LocalServer32") { Assert-OwnedKey "$classKey\LocalServer32"; Remove-Item -LiteralPath "$classKey\LocalServer32" }
    Remove-Item -LiteralPath $classKey
    Remove-Item -LiteralPath $appKey
    Write-Output 'Guest VSS integration unregistered; protected binaries and all guest data were retained.'
    return
}
$Executable = (Resolve-Path -LiteralPath $Executable).Path
if ([IO.Path]::GetExtension($Executable) -ine '.exe') { throw 'Choose the native guest VSS executable.' }
$parent = Split-Path -Parent $directory
foreach ($path in @($parent,$directory)) {
    if (-not (Test-Path -LiteralPath $path)) {
        $security = [Security.AccessControl.DirectorySecurity]::new()
        $security.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)')
        [IO.FileSystemAclExtensions]::Create([IO.DirectoryInfo]::new($path),$security)
    }
    Assert-ProtectedPath $path
}
if (Test-Path -LiteralPath $installed) {
    Assert-ProtectedPath $installed
    if (-not $existing) { throw 'Refusing to replace an unowned existing guest VSS binary.' }
    if ((Get-FileHash -LiteralPath $installed -Algorithm SHA256).Hash -cne (Get-FileHash -LiteralPath $Executable -Algorithm SHA256).Hash) {
        throw 'Uninstall the existing guest VSS integration before replacing its binary.'
    }
} else {
    $source=[IO.File]::OpenRead($Executable)
    try {
        $target=[IO.File]::Open($installed,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try { $source.CopyTo($target) } finally { $target.Dispose() }
    } finally { $source.Dispose() }
    Assert-ProtectedPath $installed
}
Create-OwnedKey $classKey; Create-OwnedKey $appKey; Create-OwnedKey "$classKey\LocalServer32"
Set-Item -LiteralPath "$classKey\LocalServer32" -Value $command
New-ItemProperty -LiteralPath $classKey -Name AppID -Value $classId -PropertyType String -Force | Out-Null
New-ItemProperty -LiteralPath $appKey -Name LocalService -Value $serviceName -PropertyType String -Force | Out-Null
if (-not $existing) { New-Service -Name $serviceName -BinaryPathName $command -StartupType Manual -DisplayName 'NanaBox guest checkpoint VSS provider' | Out-Null }
Invoke-Provider '--register'
Write-Output 'Guest VSS provider registered. Enable checkpoint quiescing separately in the guest integration service.'
