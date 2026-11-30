#requires -Version 7.0
#requires -RunAsAdministrator
[CmdletBinding()]
param([string]$PackageDirectory = $PSScriptRoot)
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess) { throw 'Use native 64-bit PowerShell on the host.' }
$PackageDirectory = (Resolve-Path -LiteralPath $PackageDirectory).Path
$manifest = Get-Content -LiteralPath (Join-Path $PackageDirectory 'package.json') -Raw | ConvertFrom-Json
$architecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString().ToLowerInvariant()
if ($manifest.Version -ne 1 -or $manifest.Architecture.ToLowerInvariant() -cne $architecture -or @($manifest.Files).Count -gt 64) {
    throw 'The guest filesystem host package does not match this host architecture.'
}
$allowed = @('NanaBox.exe','NanaBox.DesktopHost.exe','NanaBox.GuestFilesystem.Session.exe','resources.pri','nanabox-plan9-winfsp.exe',
    'Mile.Xaml.Styles.SunValley.xbf','RegisterGuestFilesystemMount.ps1','RegisterGuestFilesystemNamespace.ps1','InstallGuestFilesystemHost.ps1',
    'NanaBox.GuestFilesystem.NetworkProvider.dll','GuestFilesystemNamespace.package.json',
    'GuestFilesystemNamespace.md','GuestFilesystemDesktop.md','GuestFilesystemHostMaintenance.md','GuestFilesystem.md','License.md','GuestFilesystemThirdPartyNotices.md')
$required = @('NanaBox.exe','NanaBox.DesktopHost.exe','NanaBox.GuestFilesystem.Session.exe','nanabox-plan9-winfsp.exe','resources.pri','License.md')
$selected = @{}
foreach ($file in $manifest.Files) {
    $name = [string]$file.Name
    if ($name -notin $allowed -and $name -notmatch '^Mile\.[A-Za-z0-9.]+\.License\.md$') { throw 'The package contains an unexpected component name.' }
    if ($name -ne [IO.Path]::GetFileName($name) -or $name.Contains(':') -or $selected.ContainsKey($name) -or $file.SHA256 -notmatch '^[a-fA-F0-9]{64}$') {
        throw 'The package contains an invalid or duplicate component.'
    }
    $source = Join-Path $PackageDirectory $name
    $item = Get-Item -LiteralPath $source -Force
    if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        $item.Length -ne $file.Size -or (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ine $file.SHA256) {
        throw 'A package component failed its integrity check.'
    }
    $selected[$name] = $file
}
foreach ($name in $required) { if (-not $selected.ContainsKey($name)) { throw "A required host component is missing: $name" } }
$trusted = @('S-1-5-18','S-1-5-32-544','S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
function Assert-ProtectedPath([string]$Path) {
    $current=[IO.Path]::GetFullPath($Path); $depth=0
    while ($current) {
        $item=Get-Item -LiteralPath $current -Force
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'The host installation cannot traverse links or junctions.' }
        $acl=Get-Acl -LiteralPath $current
        if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $trusted) { throw 'The host installation has an untrusted owner.' }
        $mutation=[Security.AccessControl.FileSystemRights]'WriteData,WriteExtendedAttributes,WriteAttributes,Delete,DeleteSubdirectoriesAndFiles,ChangePermissions,TakeOwnership'
        if ($depth -le 1) { $mutation=$mutation -bor [Security.AccessControl.FileSystemRights]::AppendData }
        foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
            if ($ace.AccessControlType -eq 'Allow' -and -not ($ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
                ($ace.FileSystemRights -band $mutation) -and $ace.IdentityReference.Value -notin $trusted) { throw 'The host installation permits untrusted modification.' }
        }
        if (++$depth -gt 128) { throw 'The host installation path is too deep.' }
        $parent=[IO.Directory]::GetParent($current); if (-not $parent) { break }; $current=$parent.FullName
    }
}
$base = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox\GuestFilesystemHost'
$version = 'Host-' + ([string]$selected['NanaBox.exe'].SHA256).Substring(0,24).ToLowerInvariant()
$destination = Join-Path $base $version
foreach ($directory in @((Split-Path -Parent $base),$base,$destination)) {
    if (-not (Test-Path -LiteralPath $directory)) {
        $acl=[Security.AccessControl.DirectorySecurity]::new()
        $acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)')
        [IO.FileSystemAclExtensions]::Create([IO.DirectoryInfo]::new($directory),$acl)
    }
    Assert-ProtectedPath $directory
}
foreach ($name in $selected.Keys) {
    $target=Join-Path $destination $name; $file=$selected[$name]
    if (Test-Path -LiteralPath $target) {
        Assert-ProtectedPath $target
        if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ine $file.SHA256) { throw 'A different component occupies this protected package version.' }
        continue
    }
    $source=[IO.File]::OpenRead((Join-Path $PackageDirectory $name))
    try {
        $output=[IO.File]::Open($target,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try { $source.CopyTo($output) } finally { $output.Dispose() }
    } finally { $source.Dispose() }
    Assert-ProtectedPath $target
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ine $file.SHA256) { throw 'An installed component failed its integrity check.' }
}
$hostImage=Join-Path $destination 'NanaBox.exe'; Assert-ProtectedPath $hostImage
$start=[Diagnostics.ProcessStartInfo]::new(); $start.FileName=$hostImage; $start.UseShellExecute=$false; $start.CreateNoWindow=$true
$start.WorkingDirectory=$destination; $start.ArgumentList.Add('--guest-files-install-support')
$process=[Diagnostics.Process]::Start($start)
try {
    if (-not $process.WaitForExit(30000)) { throw 'Host component registration exceeded its budget. Inspect the exact child before retrying.' }
    if ($process.ExitCode -ne 0) { throw "Host component registration failed: $($process.ExitCode)" }
} finally { $process.Dispose() }
Write-Output 'Protected host components installed. Use NanaBox guest filesystem settings to approve accounts and manage desktop access.'
