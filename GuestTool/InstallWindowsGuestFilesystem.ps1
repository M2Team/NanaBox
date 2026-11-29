# Run inside the Windows guest as administrator, after installing GuestTool.
[CmdletBinding()]
param(
    [string]$Executable,
    [string]$ExportRoot,
    [switch]$AllowWrite
)
$ErrorActionPreference = 'Stop'

function ConvertTo-NativeArgument([string]$Value) {
    if ($Value.IndexOf([char]0) -ge 0) { throw 'Arguments cannot contain NUL.' }
    # CommandLineToArgvW quoting: double backslashes before quotes and at the end.
    '"' + [regex]::Replace([regex]::Replace($Value, '(\\*)"', '$1$1\"'), '(\\+)$', '$1$1') + '"'
}

function Assert-ProtectedDirectory([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Unsafe service directory: $Path"
    }
    $acl = Get-Acl -LiteralPath $Path
    $sidType = [Security.Principal.SecurityIdentifier]
    $trusted = @('S-1-5-18', 'S-1-5-32-544')
    if ($acl.GetOwner($sidType).Value -notin $trusted) { throw 'Untrusted service directory owner.' }
    $mutation = [Security.AccessControl.FileSystemRights]'Write, Delete, DeleteSubdirectoriesAndFiles, ChangePermissions, TakeOwnership'
    foreach ($rule in $acl.GetAccessRules($true, $true, $sidType)) {
        if ($rule.AccessControlType -eq 'Allow' -and
            ($rule.FileSystemRights -band $mutation) -and
            $rule.IdentityReference.Value -notin $trusted) {
            throw 'The service directory permits untrusted modification.'
        }
    }
}

if (-not (Get-Service -Name NanaBoxGuestTool -ErrorAction SilentlyContinue)) {
    throw 'Install NanaBox GuestTool in this guest first.'
}
if (-not $Executable) {
    $arch = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    $Executable = switch ($arch) {
        X64 { Join-Path $PSScriptRoot 'nanabox-guest-files.exe' }
        Arm64 { Join-Path $PSScriptRoot 'arm64\nanabox-guest-files.exe' }
        default { throw "Unsupported guest architecture: $arch" }
    }
}
$source = Get-Item -LiteralPath $Executable -Force
if ($source.PSIsContainer -or ($source.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
    throw 'The guest filesystem executable must be a regular file.'
}
if ($ExportRoot) {
    $root = Get-Item -LiteralPath $ExportRoot -Force
    if ($root.PSProvider.Name -ne 'FileSystem' -or -not $root.PSIsContainer -or
        ($root.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'ExportRoot must be an existing guest filesystem directory.'
    }
    $ExportRoot = $root.FullName
}
$directory = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox GuestTool'
Assert-ProtectedDirectory $directory
$target = Join-Path $directory 'nanabox-guest-files.exe'
if (Test-Path -LiteralPath $target) {
    $existing = Get-Item -LiteralPath $target -Force
    if ($existing.PSIsContainer -or ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Unsafe guest filesystem executable destination.'
    }
}
$serviceName = 'NanaBoxGuestFiles'
$service = Get-Service -Name $serviceName -ErrorAction SilentlyContinue
if ($service) {
    $registration = Get-CimInstance Win32_Service -Filter "Name='NanaBoxGuestFiles'"
    $expected = (ConvertTo-NativeArgument $target) + ' '
    if (-not $registration -or -not $registration.PathName.StartsWith($expected, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The service name is already registered with a different executable.'
    }
}
$image = (ConvertTo-NativeArgument $target) + ' -service'
if ($ExportRoot) { $image += ' -root ' + (ConvertTo-NativeArgument $ExportRoot) }
else { $image += ' -all-roots' }
if ($AllowWrite) { $image += ' -allow-write' }

if (-not ('NanaBox.GuestFilesystem.Setup.Native' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
namespace NanaBox.GuestFilesystem.Setup {
    public static class Native {
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool MoveFileEx(string source, string destination, uint flags);
    }
}
'@
}
$staged = Join-Path $directory ('.guest-files-' + [Guid]::NewGuid().ToString('N') + '.tmp')
try {
    $inputStream = [IO.File]::OpenRead($source.FullName)
    try {
        $outputStream = [IO.FileStream]::new($staged, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
        try { $inputStream.CopyTo($outputStream); $outputStream.Flush($true) }
        finally { $outputStream.Dispose() }
    } finally { $inputStream.Dispose() }
    $fileAcl = [Security.AccessControl.FileSecurity]::new()
    $fileAcl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)')
    Set-Acl -LiteralPath $staged -AclObject $fileAcl
    if ($service -and $service.Status -ne 'Stopped') {
        Stop-Service -Name $serviceName
        (Get-Service -Name $serviceName).WaitForStatus('Stopped', [TimeSpan]::FromSeconds(30))
    }
    # Replace the directory entry rather than opening an existing destination
    # for writing; an existing hard link cannot redirect the binary copy.
    if (-not [NanaBox.GuestFilesystem.Setup.Native]::MoveFileEx($staged, $target, 9)) {
        throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error())
    }
    # Pass the image as a structured string, avoiding legacy PowerShell native
    # argument escaping changing the quoted executable path on Windows 5.1.
    if ($service) {
        $changed = Invoke-CimMethod -InputObject $registration -MethodName Change -Arguments @{ PathName = $image; StartMode = 'Automatic' } -ErrorAction Stop
        if (-not $changed -or $changed.ReturnValue -ne 0) { throw 'Guest filesystem service update failed.' }
    } else {
        New-Service -Name $serviceName -BinaryPathName $image -StartupType Automatic -DisplayName 'NanaBox Guest Filesystem' -ErrorAction Stop | Out-Null
    }
    & sc.exe failure $serviceName reset= 86400 actions= restart/5000/restart/10000/restart/30000
    if ($LASTEXITCODE -ne 0) { throw 'Guest filesystem recovery configuration failed.' }
    Start-Service -Name $serviceName
    (Get-Service -Name $serviceName).WaitForStatus('Running', [TimeSpan]::FromSeconds(30))
} finally {
    if (Test-Path -LiteralPath $staged) { Remove-Item -LiteralPath $staged -Force }
}
