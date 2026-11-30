# Run in the Windows guest as administrator.
#requires -Version 7.0
#requires -RunAsAdministrator
param(
    [switch]$EnableFileExchange,
    [switch]$AllowClockSet,
    [switch]$EnableDnsTunnel,
    [switch]$EnableUnicodeInput,
    [string]$NativeExecutable,
    [switch]$EnableGuestFilesystem,
    [switch]$AllowGuestFilesystemWrite,
    [string]$FilesystemExecutable,
    [switch]$EnableCheckpointQuiesce,
    [string]$CheckpointVssExecutable
)
$ErrorActionPreference = 'Stop'
if ($CheckpointVssExecutable -and -not $EnableCheckpointQuiesce) {
    throw 'A checkpoint VSS executable requires -EnableCheckpointQuiesce.'
}
function Open-ProtectedCheckpointInstaller([string]$Path) {
    $trusted=@('S-1-5-18','S-1-5-32-544','S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
    $current=[IO.Path]::GetFullPath($Path); $depth=0
    while ($current) {
        $item=Get-Item -LiteralPath $current -Force
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or ($depth -eq 0 -and $item.PSIsContainer)) {
            throw 'Checkpoint setup requires a regular protected installer without linked ancestors.'
        }
        $acl=Get-Acl -LiteralPath $current
        if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $trusted) {
            throw 'The checkpoint installer or an ancestor has an untrusted owner.'
        }
        $mutation=[Security.AccessControl.FileSystemRights]'WriteData,WriteExtendedAttributes,WriteAttributes,Delete,DeleteSubdirectoriesAndFiles,ChangePermissions,TakeOwnership'
        if ($depth -le 1) { $mutation=$mutation -bor [Security.AccessControl.FileSystemRights]::AppendData }
        foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
            if ($ace.AccessControlType -eq 'Allow' -and -not ($ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
                ($ace.FileSystemRights -band $mutation) -and $ace.IdentityReference.Value -notin $trusted) {
                throw 'The checkpoint installer or an ancestor permits untrusted modification.'
            }
        }
        if (++$depth -gt 128) { throw 'The checkpoint installer path is too deep.' }
        $parent=[IO.Directory]::GetParent($current); if (-not $parent) { break }; $current=$parent.FullName
    }
    return [IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
}
if ($EnableCheckpointQuiesce) {
    if (-not [Environment]::Is64BitProcess) { throw 'Use native 64-bit PowerShell for checkpoint setup.' }
    $checkpointArchitecture=[Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    if (-not $CheckpointVssExecutable) {
        $CheckpointVssExecutable=switch ($checkpointArchitecture) {
            X64 { Join-Path $PSScriptRoot 'nanabox-guest-vss.exe' }
            Arm64 { Join-Path $PSScriptRoot 'arm64\nanabox-guest-vss.exe' }
            default { throw 'Checkpoint quiescing requires a supported native Windows guest architecture.' }
        }
    }
    $checkpointSource=Get-Item -LiteralPath $CheckpointVssExecutable -Force
    if ($checkpointSource.PSIsContainer -or ($checkpointSource.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Provide a regular native guest VSS provider executable.'
    }
    $CheckpointVssExecutable=$checkpointSource.FullName
    $checkpointInstaller=Join-Path $PSScriptRoot 'InstallWindowsGuestCheckpoint.ps1'
    $checkpointInstallerPin=Open-ProtectedCheckpointInstaller $checkpointInstaller
    try { & $checkpointInstaller -Executable $CheckpointVssExecutable }
    finally { $checkpointInstallerPin.Dispose() }
    # Registration does not freeze volumes or prove writer consistency.
}
if (($AllowGuestFilesystemWrite -or $FilesystemExecutable) -and -not $EnableGuestFilesystem) {
    throw 'Guest filesystem options require -EnableGuestFilesystem.'
}
if ($EnableGuestFilesystem) {
    if (-not $FilesystemExecutable) {
        $filesystemArch = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
        $FilesystemExecutable = switch ($filesystemArch) {
            X64 { Join-Path $PSScriptRoot 'nanabox-guest-files.exe' }
            Arm64 { Join-Path $PSScriptRoot 'arm64\nanabox-guest-files.exe' }
            default { throw "Unsupported guest filesystem architecture: $filesystemArch" }
        }
    }
    $filesystemSource = Get-Item -LiteralPath $FilesystemExecutable -Force
    if ($filesystemSource.PSIsContainer -or ($filesystemSource.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Provide a regular guest filesystem server executable.'
    }
    $FilesystemExecutable = $filesystemSource.FullName
    if (-not (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'InstallWindowsGuestFilesystem.ps1') -PathType Leaf)) {
        throw 'The guest filesystem installer is missing.'
    }
}
if (-not $NativeExecutable) {
    $architecture = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    $NativeExecutable = if ($architecture -eq 'Arm64') {
        Join-Path $PSScriptRoot 'arm64\nanabox-guest-tool.exe'
    } elseif ($architecture -eq 'X64') {
        Join-Path $PSScriptRoot 'nanabox-guest-tool.exe'
    } else { throw "Unsupported Windows guest architecture: $architecture" }
}
$NativeExecutable = (Resolve-Path -LiteralPath $NativeExecutable).Path
& $NativeExecutable --self-test
if ($LASTEXITCODE -ne 0) { throw 'Native GuestTool self-test failed.' }

function Initialize-ProtectedDirectory([string]$Path,[switch]$UserExecute) {
    $admins = [System.Security.Principal.SecurityIdentifier]::new('S-1-5-32-544')
    $system = [System.Security.Principal.SecurityIdentifier]::new('S-1-5-18')
    $exists = Test-Path -LiteralPath $Path
    if ($exists) {
        $item = Get-Item -LiteralPath $Path -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Unsafe service directory: $Path"
        }
        $owner = (Get-Acl -LiteralPath $Path).GetOwner([System.Security.Principal.SecurityIdentifier])
        if ($owner -ne $admins -and $owner -ne $system) {
            throw "Directory must be owned by Administrators or SYSTEM: $Path"
        }
    } else {
        New-Item -ItemType Directory -Path $Path | Out-Null
    }
    $acl = [System.Security.AccessControl.DirectorySecurity]::new()
    $acl.SetAccessRuleProtection($true,$false)
    $acl.SetOwner($admins)
    foreach ($sid in @($admins,$system)) {
        $rule = [System.Security.AccessControl.FileSystemAccessRule]::new(
            $sid,'FullControl','ContainerInherit, ObjectInherit','None','Allow')
        $acl.AddAccessRule($rule)
    }
    if ($UserExecute) {
        $users = [System.Security.Principal.SecurityIdentifier]::new('S-1-5-32-545')
        $acl.AddAccessRule([System.Security.AccessControl.FileSystemAccessRule]::new(
            $users,'ReadAndExecute','ContainerInherit, ObjectInherit','None','Allow'))
    }
    Set-Acl -LiteralPath $Path -AclObject $acl
}

$taskName = 'NanaBox Guest Network Service'
$nativeDir = Join-Path $env:ProgramFiles 'NanaBox GuestTool'
Initialize-ProtectedDirectory $nativeDir -UserExecute:$EnableUnicodeInput
$nativeTarget = Join-Path $nativeDir 'nanabox-guest-tool.exe'
$nativeArgs = '--service'
if ($EnableFileExchange) {
    $exchange = Join-Path $env:ProgramData 'NanaBox Guest Exchange'
    Initialize-ProtectedDirectory $exchange
    $nativeArgs += ' --exchange-root "{0}"' -f $exchange
}
if ($AllowClockSet) { $nativeArgs += ' --allow-clock-set' }
if ($EnableUnicodeInput) { $nativeArgs += ' --allow-unicode-input' }
if ($EnableCheckpointQuiesce) { $nativeArgs += ' --allow-checkpoint-quiesce' }

$networkService = Get-Service -Name 'NanaBoxGuestNetwork' -ErrorAction SilentlyContinue
if ($networkService -and $networkService.Status -ne 'Stopped') {
    Stop-Service -Name 'NanaBoxGuestNetwork'
    (Get-Service -Name 'NanaBoxGuestNetwork').WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))
}
$task = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
if ($null -ne $task -and $task.State -eq 'Running') {
    Stop-ScheduledTask -TaskName $taskName
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while ((Get-ScheduledTask -TaskName $taskName).State -eq 'Running') {
        if ([DateTime]::UtcNow -ge $deadline) { throw 'Previous guest service did not stop' }
        Start-Sleep -Milliseconds 200
    }
}
$nativeService = Get-Service -Name 'NanaBoxGuestTool' -ErrorAction SilentlyContinue
if ($nativeService -and $nativeService.Status -ne 'Stopped') {
    Stop-Service -Name 'NanaBoxGuestTool'
    (Get-Service -Name 'NanaBoxGuestTool').WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))
}
if (Test-Path -LiteralPath $nativeTarget) {
    if ((Get-Item -LiteralPath $nativeTarget -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Unsafe native GuestTool path.'
    }
}
Copy-Item -LiteralPath $NativeExecutable -Destination $nativeTarget -Force
$serviceImage = '"' + $nativeTarget + '" ' + $nativeArgs
if ($nativeService) {
    & sc.exe config NanaBoxGuestTool binPath= $serviceImage start= auto
} else {
    & sc.exe create NanaBoxGuestTool binPath= $serviceImage start= auto DisplayName= 'NanaBox GuestTool'
}
if ($LASTEXITCODE -ne 0) { throw 'Native GuestTool service registration failed.' }
& sc.exe failure NanaBoxGuestTool reset= 86400 actions= restart/5000/restart/10000/restart/30000
if ($LASTEXITCODE -ne 0) { throw 'Native GuestTool recovery configuration failed.' }
if ($task) { Unregister-ScheduledTask -TaskName $taskName -Confirm:$false }
$networkImage = '"' + $nativeTarget + '" --service --network'
if ($EnableDnsTunnel) { $networkImage += ' --dns-tunnel' }
if ($networkService) {
    & sc.exe config NanaBoxGuestNetwork binPath= $networkImage start= auto
} else {
    & sc.exe create NanaBoxGuestNetwork binPath= $networkImage start= auto DisplayName= 'NanaBox Guest Network'
}
if ($LASTEXITCODE -ne 0) { throw 'Native network service registration failed.' }
& sc.exe failure NanaBoxGuestNetwork reset= 86400 actions= restart/5000/restart/10000/restart/30000
if ($LASTEXITCODE -ne 0) { throw 'Native network service recovery configuration failed.' }
Start-Service -Name 'NanaBoxGuestNetwork'
(Get-Service -Name 'NanaBoxGuestNetwork').WaitForStatus('Running',[TimeSpan]::FromSeconds(30))
Start-Service -Name 'NanaBoxGuestTool'
(Get-Service -Name 'NanaBoxGuestTool').WaitForStatus('Running',[TimeSpan]::FromSeconds(30))
Write-Host 'NanaBox guest service installed and started.'
if ($EnableGuestFilesystem) {
    & (Join-Path $PSScriptRoot 'InstallWindowsGuestFilesystem.ps1') -Executable $FilesystemExecutable -AllowWrite:$AllowGuestFilesystemWrite
}
