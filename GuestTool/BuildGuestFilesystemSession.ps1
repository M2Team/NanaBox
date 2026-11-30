#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateSet('x64','arm64')][string]$Architecture = 'x64'
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$native = Join-Path $repository 'NanaBox'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
[xml]$project = Get-Content -LiteralPath (Join-Path $native 'NanaBox.vcxproj') -Raw
$version = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$packages = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$json = Join-Path $packages "mile.json\$version\Source\Native"
$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'MSVC and the Windows SDK are required.' }
$environment = if ($Architecture -eq 'arm64') { 'vcvarsamd64_arm64.bat' } else { 'vcvars64.bat' }
$vc = Join-Path $vs "VC\Auxiliary\Build\$environment"
$temporaryRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$temporary = Join-Path $temporaryRoot ('NanaBoxGuestSessionBuild-' + [guid]::NewGuid().ToString('N'))
foreach ($path in @($OutputDirectory,$PSScriptRoot,$native,$json,$vc,$temporary)) {
    if ($path -match '[%!"\r\n]') { throw 'Build paths contain characters unsafe for MSVC.' }
}
if (-not (Test-Path -LiteralPath (Join-Path $json 'Mile.Json.h') -PathType Leaf)) { throw 'Restore the NanaBox project dependencies first.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
New-Item -ItemType Directory -Path $temporary | Out-Null
$exe = Join-Path $OutputDirectory 'NanaBox.GuestFilesystem.Session.exe'
$batch = Join-Path $temporary 'build.cmd'
$cet = if ($Architecture -eq 'x64') { '/CETCOMPAT' } else { '' }
$content = @"
@echo off
call "$vc" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$temporary"
if errorlevel 1 exit /b %errorlevel%
midl /nologo /env $Architecture /robust /Oicf /acf "$native\GuestFilesystemInventory.acf" /client stub /server none /prefix client NbgfiClient_ /h NanaBox.GuestFilesystemInventory.h /cstub NanaBox.GuestFilesystemInventory_c.c /out "$temporary" "$native\GuestFilesystemInventory.idl"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /c /std:c++17 /EHsc /utf-8 /W4 /O2 /MT /GS /guard:cf /DUNICODE /D_UNICODE /I"$temporary" /I"$native" /I"$json" "$PSScriptRoot\GuestFilesystemSessionAgent.cpp" "$native\GuestFilesystemInventoryRpcClient.cpp" "$PSScriptRoot\GuestFilesystemRpcMemory.cpp"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /c /W3 /O2 /MT /GS /guard:cf /I"$temporary" NanaBox.GuestFilesystemInventory_c.c
if errorlevel 1 exit /b %errorlevel%
link /nologo /OUT:"$exe" /SUBSYSTEM:WINDOWS /ENTRY:wWinMainCRTStartup /MANIFEST:EMBED /MANIFESTUAC:"level='asInvoker' uiAccess='false'" /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /DEPENDENTLOADFLAG:0x800 $cet GuestFilesystemSessionAgent.obj GuestFilesystemInventoryRpcClient.obj GuestFilesystemRpcMemory.obj NanaBox.GuestFilesystemInventory_c.obj WindowsApp.lib Ole32.lib OleAut32.lib Advapi32.lib Rpcrt4.lib Bcrypt.lib User32.lib Shell32.lib Uuid.lib
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($batch,$content,[Text.UTF8Encoding]::new($false))
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "Guest filesystem session build failed: $LASTEXITCODE" }
$resolved = [IO.Path]::GetFullPath($temporary)
if (-not $resolved.StartsWith($temporaryRoot,[StringComparison]::OrdinalIgnoreCase) -or
    [IO.Path]::GetFileName($resolved) -notmatch '^NanaBoxGuestSessionBuild-[a-f0-9]{32}$') { throw 'Refusing cleanup outside the exact session build directory.' }
Remove-Item -LiteralPath $resolved -Recurse -Force
Write-Output $exe
