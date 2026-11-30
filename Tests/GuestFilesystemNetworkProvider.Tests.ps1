#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$WinFspSdkDirectory
)
$ErrorActionPreference='Stop'
$repository=Split-Path -Parent $PSScriptRoot
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
if($OutputDirectory -match '[%!"\r\n]'){throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.'}
New-Item -ItemType Directory -Path $OutputDirectory -Force|Out-Null

# This Microsoft sample provider type is for isolated build/API tests only.
# The suite never calls MPR registration or changes host network configuration.
$testNetworkType=[uint32]0x00250000
$buildArguments=@{
    OutputDirectory=(Join-Path $OutputDirectory 'provider')
    Architecture='x64'
    NetworkType=$testNetworkType
}
if($WinFspSdkDirectory){$buildArguments.WinFspSdkDirectory=$WinFspSdkDirectory}
& (Join-Path $repository 'GuestTool\BuildGuestFilesystemNetworkProvider.ps1') @buildArguments
if($LASTEXITCODE -ne 0){throw "Network provider build failed: $LASTEXITCODE"}
$provider=Join-Path $buildArguments.OutputDirectory 'NanaBox.GuestFilesystem.NetworkProvider.dll'

$cl=Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars=$null
if(-not $cl){
    $vswhere=Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if(-not(Test-Path -LiteralPath $vswhere -PathType Leaf)){throw 'MSVC was not found on PATH and vswhere.exe is unavailable.'}
    $vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if(-not $vs){throw 'The x64 C++ toolchain was not found.'}
    $vsvars=Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    if(-not(Test-Path -LiteralPath $vsvars -PathType Leaf)){throw 'The x64 Visual Studio environment script was not found.'}
}
$source=Join-Path $PSScriptRoot 'GuestFilesystemNetworkProvider.Tests.cpp'
$exe=Join-Path $OutputDirectory 'GuestFilesystemNetworkProvider.Tests.exe'
$obj=Join-Path $OutputDirectory 'GuestFilesystemNetworkProvider.Tests.obj'
if($cl){
    & $cl.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE $source "/Fo$obj" "/Fe$exe" Advapi32.lib
    if($LASTEXITCODE -ne 0){throw "Provider export test compile failed: $LASTEXITCODE"}
}else{
    $batch=Join-Path $OutputDirectory 'build-provider-tests.cmd'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE "$source" /Fo"$obj" /Fe:"$exe" Advapi32.lib
exit /b %errorlevel%
"@|Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if($LASTEXITCODE -ne 0){throw "Provider export test compile failed: $LASTEXITCODE"}
}
& $exe $provider
if($LASTEXITCODE -ne 0){throw "Provider export tests failed: $LASTEXITCODE"}
Write-Output "Network provider development-only API tests passed. Output: $OutputDirectory"
