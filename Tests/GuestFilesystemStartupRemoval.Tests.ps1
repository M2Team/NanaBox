[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference='Stop'
$repository=Split-Path -Parent $PSScriptRoot
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source=Join-Path $PSScriptRoot 'GuestFilesystemStartupRemoval.Tests.cpp'
$include=Join-Path $repository 'GuestTool'
foreach($input in @($source,(Join-Path $include 'GuestFilesystemWinFspStartupRemoval.h'))){if(-not(Test-Path -LiteralPath $input -PathType Leaf)){throw "Required startup removal test input missing: $input"}}
$exe=Join-Path $OutputDirectory 'GuestFilesystemStartupRemoval.Tests.exe'
$obj=Join-Path $OutputDirectory 'GuestFilesystemStartupRemoval.Tests.obj'
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if(-not(Test-Path -LiteralPath $vswhere -PathType Leaf)){throw 'MSVC was not found; vswhere.exe is unavailable.'}
$vcvars=& $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat'|Select-Object -First 1
if(-not $vcvars -or -not(Test-Path -LiteralPath $vcvars -PathType Leaf)){throw 'No Visual Studio x64 C++ toolchain was found.'}
$batch=Join-Path $OutputDirectory 'build-guestfs-startup-removal-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /I"$include" /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" Advapi32.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@|Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
if($LASTEXITCODE -ne 0){throw "Guest filesystem startup removal tests failed: $LASTEXITCODE"}
Write-Output "Guest filesystem startup removal tests passed. Output: $OutputDirectory"
