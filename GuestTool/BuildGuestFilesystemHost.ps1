#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('x64', 'ARM64')][string]$Architecture = 'x64',
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$WinFspSdkDirectory,
    [string]$MSBuildPath,
    [uint32]$NetworkType
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
for ($current = $OutputDirectory; $current; ) {
    if (Test-Path -LiteralPath $current) {
        if ((Get-Item -LiteralPath $current -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw 'The package output path cannot traverse a junction or symbolic link.'
        }
    }
    $parent = [IO.Directory]::GetParent($current)
    if ($null -eq $parent) { break }
    $current = $parent.FullName
}
if (Test-Path -LiteralPath $OutputDirectory) {
    if (-not (Test-Path -LiteralPath $OutputDirectory -PathType Container) -or
        @(Get-ChildItem -LiteralPath $OutputDirectory -Force).Count -ne 0) {
        throw 'Choose a new or empty package output directory; existing files are never replaced.'
    }
}
# Validate the same frontend headers/import library before the expensive native
# application build. A runtime-only WinFsp installation is not a developer SDK.
$WinFspSdkDirectory = & (Join-Path $PSScriptRoot 'BuildWindowsPlan9.ps1') -Architecture $Architecture.ToLowerInvariant() -WinFspSdkDirectory $WinFspSdkDirectory -ValidateOnly
if (-not $MSBuildPath) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'Install Visual Studio C++ build tools first.' }
    $MSBuildPath = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild\Current\Bin\MSBuild.exe' | Select-Object -First 1
}
if (-not $MSBuildPath -or -not (Test-Path -LiteralPath $MSBuildPath -PathType Leaf)) { throw 'MSBuild was not found.' }
$project = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
& $MSBuildPath $project /restore /t:Build /p:Configuration=Release "/p:Platform=$Architecture" /p:PreferredToolArchitecture=x64 /nologo /v:minimal
if ($LASTEXITCODE -ne 0) { throw "Native host build failed: $LASTEXITCODE" }
$binaries = Join-Path $repository "Output\Binaries\Release\$Architecture"
foreach ($file in @('NanaBox.exe', 'NanaBox.DesktopHost.exe', 'NanaBox.pri')) {
    if (-not (Test-Path -LiteralPath (Join-Path $binaries $file) -PathType Leaf)) { throw "Required build output is missing: $file" }
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
# Build into the fresh package, rather than accidentally distributing an old
# frontend executable left beside the source tree.
$frontendArguments = @{Architecture=$Architecture.ToLowerInvariant(); OutputDirectory=$OutputDirectory}
if ($WinFspSdkDirectory) { $frontendArguments.WinFspSdkDirectory = $WinFspSdkDirectory }
& (Join-Path $PSScriptRoot 'BuildWindowsPlan9.ps1') @frontendArguments
& (Join-Path $PSScriptRoot 'BuildGuestFilesystemSession.ps1') -Architecture $Architecture.ToLowerInvariant() -OutputDirectory $OutputDirectory
if (-not (Test-Path -LiteralPath (Join-Path $OutputDirectory 'nanabox-plan9-winfsp.exe') -PathType Leaf)) {
    throw 'The frontend builder did not produce the required executable.'
}
Copy-Item -LiteralPath (Join-Path $binaries 'NanaBox.exe') -Destination $OutputDirectory
Copy-Item -LiteralPath (Join-Path $binaries 'NanaBox.DesktopHost.exe') -Destination $OutputDirectory
Copy-Item -LiteralPath (Join-Path $binaries 'NanaBox.pri') -Destination (Join-Path $OutputDirectory 'resources.pri')
$style = Join-Path $binaries 'Mile.Xaml.Styles.SunValley.xbf'
if (Test-Path -LiteralPath $style -PathType Leaf) { Copy-Item -LiteralPath $style -Destination $OutputDirectory }
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'RegisterGuestFilesystemMount.ps1') -Destination $OutputDirectory
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'RegisterGuestFilesystemNamespace.ps1') -Destination $OutputDirectory
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'InstallGuestFilesystemHost.ps1') -Destination $OutputDirectory
if ($NetworkType) {
    $namespaceArguments = @{OutputDirectory=$OutputDirectory;Architecture=$Architecture.ToLowerInvariant();NetworkType=$NetworkType}
    if ($WinFspSdkDirectory) { $namespaceArguments.WinFspSdkDirectory=$WinFspSdkDirectory }
    & (Join-Path $PSScriptRoot 'BuildGuestFilesystemNetworkProvider.ps1') @namespaceArguments
}
Copy-Item -LiteralPath (Join-Path $repository 'Documents\GuestFilesystemNamespace.md') -Destination $OutputDirectory
Copy-Item -LiteralPath (Join-Path $repository 'Documents\GuestFilesystemDesktop.md') -Destination $OutputDirectory
Copy-Item -LiteralPath (Join-Path $repository 'Documents\GuestFilesystemHostMaintenance.md') -Destination $OutputDirectory
Copy-Item -LiteralPath (Join-Path $repository 'Documents\GuestFilesystem.md') -Destination (Join-Path $OutputDirectory 'GuestFilesystem.md')
Copy-Item -LiteralPath (Join-Path $repository 'License.md') -Destination $OutputDirectory
Copy-Item -LiteralPath (Join-Path $repository 'Documents\GuestFilesystemThirdPartyNotices.md') -Destination $OutputDirectory
[xml]$projectMetadata = Get-Content -LiteralPath $project -Raw
$packageCache = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
foreach ($dependency in $projectMetadata.SelectNodes("//*[local-name()='PackageReference']")) {
    $id = [string]$dependency.Include
    $version = [string]$dependency.Version
    if ($id -notmatch '^Mile\.[A-Za-z0-9.]+$') { continue }
    if ($version -notmatch '^[A-Za-z0-9.+-]+$') { throw 'Invalid dependency version while collecting package notices.' }
    $license = Join-Path $packageCache ($id.ToLowerInvariant() + '\' + $version + '\License.md')
    if (-not (Test-Path -LiteralPath $license -PathType Leaf)) { throw "A required dependency notice is missing: $id" }
    Copy-Item -LiteralPath $license -Destination (Join-Path $OutputDirectory ($id + '.License.md'))
}
# Relative names and content hashes only. Never package runtime catalogs,
# credentials, guest configurations, logs or developer installation paths.
$allowed = @('NanaBox.exe','NanaBox.DesktopHost.exe','resources.pri','nanabox-plan9-winfsp.exe','NanaBox.GuestFilesystem.Session.exe',
    'Mile.Xaml.Styles.SunValley.xbf','RegisterGuestFilesystemMount.ps1','RegisterGuestFilesystemNamespace.ps1','InstallGuestFilesystemHost.ps1',
    'GuestFilesystemNamespace.md','GuestFilesystemDesktop.md','GuestFilesystemHostMaintenance.md','GuestFilesystem.md','License.md','GuestFilesystemThirdPartyNotices.md')
$allowed += @($projectMetadata.SelectNodes("//*[local-name()='PackageReference']") | ForEach-Object {
    if ([string]$_.Include -match '^Mile\.[A-Za-z0-9.]+$') { [string]$_.Include + '.License.md' }
})
if ($NetworkType) { $allowed += @('NanaBox.GuestFilesystem.NetworkProvider.dll','GuestFilesystemNamespace.package.json') }
$packageEntries = @(Get-ChildItem -LiteralPath $OutputDirectory -Force)
if (@($packageEntries | Where-Object { $_.PSIsContainer -or ($_.Attributes -band [IO.FileAttributes]::ReparsePoint) }).Count) {
    throw 'The package contains an unexpected directory or link; no package manifest was published.'
}
$packageFiles = @($packageEntries)
if (@($packageFiles | Where-Object { $_.Name -cnotin $allowed }).Count) {
    throw 'The package contains an unexpected file; no package manifest was published.'
}
$files = @($packageFiles | Sort-Object Name | ForEach-Object {
    [ordered]@{Name=$_.Name; Size=$_.Length; SHA256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash}
})
$manifest = [ordered]@{Version=1; Architecture=$Architecture; NamespaceProviderIncluded=[bool]$NetworkType; Requires=@('Windows Hyper-V', 'WinFsp runtime'); Files=$files}
$manifest | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $OutputDirectory 'package.json') -Encoding utf8BOM
Write-Output $OutputDirectory
