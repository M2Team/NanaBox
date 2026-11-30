#requires -Version 7.0
#requires -RunAsAdministrator
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('InstallProvider','PublishProfile','RetireProfile','UninstallProvider')][string]$Action,
    [string]$ProviderDll,
    [string]$PackageManifest,
    [guid]$ManagedId,
    [guid]$ProfileId,
    [string]$UserSid
)
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess) { throw 'Run this installer in native 64-bit PowerShell.' }
$owner = 'NanaBox.GuestFilesystem.Namespace.v1'
$service = 'HKLM:\SYSTEM\CurrentControlSet\Services\NanaBox.GuestFilesystem.Namespace'
$providerKey = "$service\NetworkProvider"
$mapping = 'HKLM:\SOFTWARE\NanaBox\GuestFilesystemNamespace'
$orderKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\NetworkProvider\Order'
$providerName = 'NanaBox.GuestFilesystem.Namespace'
$trusted = @('S-1-5-18','S-1-5-32-544','S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')

function Assert-TrustedAcl([string]$Path,[switch]$Registry) {
    $acl = Get-Acl -LiteralPath $Path
    $ownerSid = $acl.GetOwner([Security.Principal.SecurityIdentifier]).Value
    if ($ownerSid -notin $trusted) { throw "Installation object has an untrusted owner: $Path" }
    $mutation = if ($Registry) {
        [int][Security.AccessControl.RegistryRights]::WriteKey -bor [int][Security.AccessControl.RegistryRights]::Delete -bor
        [int][Security.AccessControl.RegistryRights]::ChangePermissions -bor [int][Security.AccessControl.RegistryRights]::TakeOwnership
    } else {
        [int][Security.AccessControl.FileSystemRights]::Write -bor [int][Security.AccessControl.FileSystemRights]::Delete -bor
        [int][Security.AccessControl.FileSystemRights]::DeleteSubdirectoriesAndFiles -bor
        [int][Security.AccessControl.FileSystemRights]::ChangePermissions -bor [int][Security.AccessControl.FileSystemRights]::TakeOwnership
    }
    foreach ($ace in $acl.Access) {
        if ($ace.AccessControlType -ne 'Allow' -or $ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) { continue }
        $sid = $ace.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value
        $rights = if ($Registry) { [int]$ace.RegistryRights } else { [int]$ace.FileSystemRights }
        if (($rights -band $mutation) -and $sid -notin $trusted) { throw "Installation object is writable by an untrusted principal: $Path" }
    }
    if ($Registry) {
        if ((Get-Item -LiteralPath $Path).GetValueNames() -contains 'SymbolicLinkValue') { throw 'Registry links are not allowed.' }
    } elseif ((Get-Item -LiteralPath $Path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Reparse points are not allowed in the provider installation.'
    }
}
function Protect-Key([string]$Path) {
    if (Test-Path -LiteralPath $Path) { Assert-TrustedAcl $Path -Registry; return }
    New-Item -Path $Path -Force | Out-Null
    $acl = [Security.AccessControl.RegistrySecurity]::new()
    $acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CI;KR;;;BU)')
    Set-Acl -LiteralPath $Path -AclObject $acl
    Assert-TrustedAcl $Path -Registry
}
function Require-Owned([string]$Path) {
    Assert-TrustedAcl $Path -Registry
    if ((Get-ItemProperty -LiteralPath $Path -Name NanaBoxOwner).NanaBoxOwner -cne $owner) { throw 'Refusing a foreign namespace registration.' }
}
function Require-Identity {
    if ($ManagedId -eq [guid]::Empty -or $ProfileId -eq [guid]::Empty) { throw 'Select nonzero managed and expected profile identities.' }
    if ($UserSid -notmatch '^S-1-(5-21|12-1)-(0|[1-9][0-9]*)-(0|[1-9][0-9]*)-(0|[1-9][0-9]*)-(0|[1-9][0-9]*)$') { throw 'Select an individual Windows account SID.' }
    $sid = [Security.Principal.SecurityIdentifier]::new($UserSid)
    # Resolve now; a misspelled/unresolvable SID is not a provisioning target.
    $null = $sid.Translate([Security.Principal.NTAccount])
}

# Serialize official publish/retire operations across elevated processes. The
# expected profile check and key removal must not race another provisioning run.
Add-Type -AssemblyName System.Threading.AccessControl
$mutexSecurity = [Security.AccessControl.MutexSecurity]::new()
$mutexSecurity.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)')
$created = $false
$namespaceLock = [Threading.MutexAcl]::Create($false, 'Global\NanaBox.GuestFilesystem.Namespace.Registry', [ref]$created, $mutexSecurity)
$lockHeld = $false
try {
    try { $lockHeld = $namespaceLock.WaitOne(30000) }
    catch [Threading.AbandonedMutexException] { $lockHeld = $true }
    if (-not $lockHeld) { throw 'Namespace registration is busy; no changes were made.' }
if ($Action -eq 'PublishProfile') {
    Require-Identity
    $profileText = $ProfileId.ToString('D')
    $managedText = $ManagedId.ToString('D')
    $class = "HKLM:\SOFTWARE\WOW6432Node\WinFsp\Services\NanaBox.GuestFiles.Bootstrap.$profileText"
    Assert-TrustedAcl $class -Registry
    $record = Get-ItemProperty -LiteralPath $class
    if ($record.NanaBoxOwner -cne 'NanaBox.GuestFilesystem.v1' -or $record.RunAs -cne '.') { throw 'An owned ordinary-user hosted profile must be provisioned first.' }
    $prefix = '--guest-bootstrap ' + $profileText + ' ' + $managedText + ' --runtime-root '
    $suffix = ' --runtime-service "NanaBox.Runtime" --owner-sid ' + $UserSid + ' --mount %1 --instance %2'
    if (-not $record.CommandLine.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -or
        -not $record.CommandLine.EndsWith($suffix,[StringComparison]::Ordinal)) {
        throw 'The hosted profile must target this VM, account and production runtime service.'
    }
    # This is published automatically by the hosted installer, not a writable
    # per-user executable/command-line configuration. No paths enter the map.
    Protect-Key 'HKLM:\SOFTWARE\NanaBox'
    Protect-Key $mapping
    $existingRoot = Get-ItemProperty -LiteralPath $mapping
    if ($existingRoot.PSObject.Properties.Name -contains 'NanaBoxOwner' -and $existingRoot.NanaBoxOwner -cne $owner) { throw 'Refusing a foreign namespace mapping root.' }
    New-ItemProperty -LiteralPath $mapping -Name NanaBoxOwner -Value $owner -PropertyType String -Force | Out-Null
    $userKey = "$mapping\$UserSid"
    Protect-Key $userKey
    $key = "$userKey\$managedText"
    if (Test-Path -LiteralPath $key) {
        Require-Owned $key
        $old = Get-ItemProperty -LiteralPath $key
        if ($old.Profile -cne $profileText) { throw 'Retire the previous namespace mapping before replacing its hosted profile.' }
        Write-Output 'Namespace mapping is already published.'
        return
    }
    Protect-Key $key
    New-ItemProperty -LiteralPath $key -Name NanaBoxOwner -Value $owner -PropertyType String | Out-Null
    # Publish Instance first and Profile last. Incomplete registration cannot
    # start a mount; repeated provisioning retains a single lifecycle identity.
    New-ItemProperty -LiteralPath $key -Name Instance -Value ([guid]::NewGuid().ToString('D')) -PropertyType String | Out-Null
    New-ItemProperty -LiteralPath $key -Name Profile -Value $profileText -PropertyType String | Out-Null
    Write-Output 'Namespace mapping published.'
    return
}
if ($Action -eq 'RetireProfile') {
    Require-Identity
    $key = "$mapping\$UserSid\$($ManagedId.ToString('D'))"
    if (-not (Test-Path -LiteralPath $key)) { return }
    Require-Owned $mapping
    Require-Owned $key
    $existing = Get-ItemProperty -LiteralPath $key
    if ([guid]$existing.Profile -ne $ProfileId) {
        throw 'Namespace mapping belongs to a different hosted profile; it was retained.'
    }
    # Close discovery-to-launch selection before the hosted installer retires
    # the actual profile using its existing normal unmount/busy checks.
    Remove-Item -LiteralPath $key
    Write-Output 'Namespace mapping retired; hosted profile lifecycle remains separate.'
    return
}
if ($Action -eq 'UninstallProvider') {
    if (-not (Test-Path -LiteralPath $service)) { return }
    Require-Owned $service
    $order = (Get-ItemProperty -LiteralPath $orderKey -Name ProviderOrder).ProviderOrder
    $entries = @($order -split ',' | Where-Object { $_ -and $_ -ine $providerName })
    Set-ItemProperty -LiteralPath $orderKey -Name ProviderOrder -Value ($entries -join ',')
    if (Test-Path -LiteralPath $providerKey) { Assert-TrustedAcl $providerKey -Registry; Remove-Item -LiteralPath $providerKey }
    Remove-Item -LiteralPath $service
    # Explorer can still hold the module. Keep the protected binary and all
    # mappings; uninstalling discovery never deletes guest files or profiles.
    Write-Output 'Network provider unregistered. Sign out before removing the installed provider binary.'
    return
}

if (-not $ProviderDll -or -not $PackageManifest) { throw 'Supply the built provider DLL and its build manifest.' }
$ProviderDll = (Resolve-Path -LiteralPath $ProviderDll).Path
$package = Get-Content -LiteralPath $PackageManifest -Raw | ConvertFrom-Json
$nativeArchitecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString().ToLowerInvariant()
if ($package.Version -ne 1 -or $package.Architecture -cne $nativeArchitecture -or
    $package.Name -cne 'NanaBox.GuestFilesystem.NetworkProvider.dll' -or
    [uint64]$package.NetworkType -lt 65536 -or [uint64]$package.NetworkType -gt 4294901760 -or
    ([uint32]$package.NetworkType -band 0xffff) -ne 0 -or
    (Get-FileHash -LiteralPath $ProviderDll -Algorithm SHA256).Hash -cne $package.SHA256) {
    throw 'The native provider build manifest does not match this DLL and architecture.'
}
$installRoot = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox\GuestFilesystemNamespace'
$parent = Split-Path -Parent $installRoot
foreach ($directory in @([Environment]::GetFolderPath('ProgramFiles'),$parent,$installRoot)) {
    if (-not (Test-Path -LiteralPath $directory)) {
        New-Item -ItemType Directory -Path $directory | Out-Null
        $acl = [Security.AccessControl.DirectorySecurity]::new()
        $acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)')
        Set-Acl -LiteralPath $directory -AclObject $acl
    }
    Assert-TrustedAcl $directory
}
$destination = Join-Path $installRoot $package.Name
if (Test-Path -LiteralPath $destination) {
    Assert-TrustedAcl $destination
    if (-not (Test-Path -LiteralPath $service)) { throw 'Refusing to replace an existing unowned provider binary.' }
    Require-Owned $service
    if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -cne $package.SHA256) {
        throw 'Unregister the old provider and sign out before installing a different binary.'
    }
} else {
    # CreateNew avoids following an existing hard link or overwriting a file
    # selected by another process. The destination parent is already protected.
    $source = [IO.File]::OpenRead($ProviderDll)
    try {
        $target = [IO.File]::Open($destination,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try { $source.CopyTo($target) } finally { $target.Dispose() }
    } finally { $source.Dispose() }
    Assert-TrustedAcl $destination
    if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -cne $package.SHA256) { throw 'The installed provider failed its integrity check.' }
}
if (Test-Path -LiteralPath $service) { Require-Owned $service } else { Protect-Key $service }
New-ItemProperty -LiteralPath $service -Name NanaBoxOwner -Value $owner -PropertyType String -Force | Out-Null
Protect-Key $providerKey
New-ItemProperty -LiteralPath $providerKey -Name Name -Value 'NanaBox Guest Files' -PropertyType String -Force | Out-Null
New-ItemProperty -LiteralPath $providerKey -Name ProviderPath -Value $destination -PropertyType ExpandString -Force | Out-Null
New-ItemProperty -LiteralPath $providerKey -Name Class -Value 1 -PropertyType DWord -Force | Out-Null
# Only this provider's order entry is added. No virtual switch, adapter, bridge,
# address, route, credential, service logon, or guest network is changed.
$order = (Get-ItemProperty -LiteralPath $orderKey -Name ProviderOrder).ProviderOrder
$entries = @($order -split ',' | Where-Object { $_ -and $_ -ine $providerName })
Set-ItemProperty -LiteralPath $orderKey -Name ProviderOrder -Value ((@($providerName) + $entries) -join ',')
Write-Output 'Network provider installed. Sign out and back in to refresh Explorer provider discovery.'
} finally {
    if ($lockHeld) { $namespaceLock.ReleaseMutex() }
    $namespaceLock.Dispose()
}
