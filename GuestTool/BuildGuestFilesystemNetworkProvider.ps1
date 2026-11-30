#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateSet('x64','arm64')][string]$Architecture = 'x64',
    [Parameter(Mandatory)][ValidateRange(65536,4294901760)][uint32]$NetworkType,
    [string]$WinFspSdkDirectory
)
$ErrorActionPreference = 'Stop'
# NetworkType is the Microsoft-assigned provider type, not SMB, WinFsp, or
# WNNC_NET_RDR2SAMPLE. There is deliberately no invented/default identifier.
if (($NetworkType -band 0xffff) -ne 0) { throw 'Supply the assigned provider type with a zero subtype.' }
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$winfsp = if ($WinFspSdkDirectory) { [IO.Path]::GetFullPath($WinFspSdkDirectory) } else {
    (Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\WOW6432Node\WinFsp' -Name InstallDir).InstallDir
}
$native = Join-Path $repository 'NanaBox'
[xml]$project = Get-Content -LiteralPath (Join-Path $native 'NanaBox.vcxproj') -Raw
$version = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$packages = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$json = Join-Path $packages "mile.json\$version\Source\Native"
$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'MSVC and Windows SDK are required.' }
$environment = if ($Architecture -eq 'arm64') { 'vcvarsamd64_arm64.bat' } else { 'vcvars64.bat' }
$vc = Join-Path $vs "VC\Auxiliary\Build\$environment"
foreach ($path in @($OutputDirectory,$PSScriptRoot,$native,$json,$winfsp,$vc)) {
    if ($path -match '[%!"\r\n]') { throw 'Build paths contain characters unsafe for an MSVC batch invocation.' }
}
foreach ($path in @($vc,(Join-Path $json 'Mile.Json.h'),(Join-Path $winfsp 'inc\winfsp\winfsp.h'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing build input: $path" }
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$temporaryRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$intermediate = Join-Path $temporaryRoot ('NanaBoxNamespaceBuild-' + [guid]::NewGuid().ToString('N'))
if ($intermediate -match '[%!"\r\n]') { throw 'The temporary build path is unsafe for MSVC.' }
New-Item -ItemType Directory -Path $intermediate | Out-Null
$dll = Join-Path $OutputDirectory 'NanaBox.GuestFilesystem.NetworkProvider.dll'
$cet = if ($Architecture -eq 'x64') { '/CETCOMPAT' } else { '' }
$batch = Join-Path $intermediate 'build.cmd'
$content = @"
@echo off
call "$vc" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$intermediate"
if errorlevel 1 exit /b %errorlevel%
midl /nologo /env $Architecture /robust /Oicf /acf "$native\GuestFilesystemInventory.acf" /client stub /server none /prefix client NbgfiClient_ /h NanaBox.GuestFilesystemInventory.h /cstub NanaBox.GuestFilesystemInventory_c.c /out "$intermediate" "$native\GuestFilesystemInventory.idl"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /c /std:c++17 /EHsc /utf-8 /W4 /O2 /MT /GS /guard:cf /DUNICODE /D_UNICODE /DNANABOX_NETWORK_TYPE=$NetworkType /I"$intermediate" /I"$native" /I"$json" /I"$winfsp\inc" "$PSScriptRoot\GuestFilesystemNetworkProvider.cpp" "$native\GuestFilesystemInventoryRpcClient.cpp" "$PSScriptRoot\GuestFilesystemRpcMemory.cpp"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /c /W3 /O2 /MT /GS /guard:cf /I"$intermediate" NanaBox.GuestFilesystemInventory_c.c
if errorlevel 1 exit /b %errorlevel%
link /nologo /DLL /OUT:"$dll" /IMPLIB:"$intermediate\NanaBox.GuestFilesystem.NetworkProvider.lib" /DEF:"$PSScriptRoot\GuestFilesystemNetworkProvider.def" /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /DEPENDENTLOADFLAG:0x800 $cet GuestFilesystemNetworkProvider.obj GuestFilesystemInventoryRpcClient.obj GuestFilesystemRpcMemory.obj NanaBox.GuestFilesystemInventory_c.obj WindowsApp.lib Ole32.lib Advapi32.lib Rpcrt4.lib Bcrypt.lib
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($batch,$content,[Text.UTF8Encoding]::new($false))
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "Network provider build failed: $LASTEXITCODE" }
[ordered]@{Version=1;Architecture=$Architecture;NetworkType=$NetworkType;Name=[IO.Path]::GetFileName($dll);SHA256=(Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $OutputDirectory 'GuestFilesystemNamespace.package.json') -Encoding utf8BOM
# Compiler objects and command scripts never enter the distributable package.
$resolvedIntermediate = [IO.Path]::GetFullPath($intermediate)
if (-not $resolvedIntermediate.StartsWith($temporaryRoot,[StringComparison]::OrdinalIgnoreCase) -or
    [IO.Path]::GetFileName($resolvedIntermediate) -notmatch '^NanaBoxNamespaceBuild-[a-f0-9]{32}$') {
    throw 'Refusing cleanup outside the exact temporary build directory.'
}
Remove-Item -LiteralPath $resolvedIntermediate -Recurse -Force
Write-Output $dll
