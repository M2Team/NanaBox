#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('x64','arm64')][string]$Architecture = 'x64',
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'MSVC and the Windows SDK are required.' }
$environment = if ($Architecture -eq 'arm64') { 'vcvarsamd64_arm64.bat' } else { 'vcvars64.bat' }
$vc = Join-Path $vs "VC\Auxiliary\Build\$environment"
$temporaryRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$temporary = Join-Path $temporaryRoot ('NanaBoxGuestVssBuild-' + [guid]::NewGuid().ToString('N'))
foreach ($path in @($OutputDirectory,$PSScriptRoot,$vc,$temporary)) {
    if ($path -match '[%!"\r\n]') { throw 'Build paths contain characters unsafe for MSVC.' }
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
New-Item -ItemType Directory -Path $temporary | Out-Null
$exe = Join-Path $OutputDirectory 'nanabox-guest-vss.exe'
$batch = Join-Path $temporary 'build.cmd'
$cet = if ($Architecture -eq 'x64') { '/CETCOMPAT' } else { '' }
$content = @"
@echo off
call "$vc" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$temporary"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /utf-8 /O2 /MT /GS /guard:cf /DUNICODE /D_UNICODE "$PSScriptRoot\GuestCheckpointVssProvider.cpp" /Fe:"$exe" /link /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /DEPENDENTLOADFLAG:0x800 $cet VssApi.lib Ole32.lib Advapi32.lib Uuid.lib
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($batch,$content,[Text.UTF8Encoding]::new($false))
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "Guest VSS provider build failed: $LASTEXITCODE" }
$resolved = [IO.Path]::GetFullPath($temporary)
if (-not $resolved.StartsWith($temporaryRoot,[StringComparison]::OrdinalIgnoreCase) -or
    [IO.Path]::GetFileName($resolved) -notmatch '^NanaBoxGuestVssBuild-[a-f0-9]{32}$') { throw 'Refusing cleanup outside the exact VSS build directory.' }
Remove-Item -LiteralPath $resolved -Recurse -Force
Write-Output $exe
