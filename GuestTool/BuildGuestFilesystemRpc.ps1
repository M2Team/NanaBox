param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateSet('x64', 'arm64')][string]$Architecture = 'x64',
    [switch]$GenerateOnly
)
$ErrorActionPreference = 'Stop'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$source = Join-Path $PSScriptRoot 'GuestFilesystemRpc.idl'
foreach ($value in @($OutputDirectory, $source)) {
    if ($value -match '[%!"\r\n]') { throw 'RPC build paths contain characters unsafe for an MSVC batch invocation.' }
}
$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'MSVC and the Windows SDK are required to generate the local RPC stubs.' }
$environment = if ($Architecture -eq 'arm64') { 'vcvarsamd64_arm64.bat' } else { 'vcvars64.bat' }
$vcvars = Join-Path $vs "VC\Auxiliary\Build\$environment"
if (-not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'The selected MSVC target toolchain is unavailable.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$batch = Join-Path $OutputDirectory 'generate-rpc.cmd'
$compile = if ($GenerateOnly) { '' } else {
@"
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /c /std:c++17 /EHsc /W4 /O2 /MT /GS /guard:cf /I"$OutputDirectory" /I"$PSScriptRoot" "$PSScriptRoot\GuestFilesystemRpcClient.cpp" "$PSScriptRoot\GuestFilesystemRpcMemory.cpp" "$PSScriptRoot\GuestFilesystemRpcServer.cpp"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /c /W3 /O2 /MT /GS /guard:cf /I"$OutputDirectory" "$OutputDirectory\NanaBox.GuestFilesystemRpc_c.c" "$OutputDirectory\NanaBox.GuestFilesystemRpc_s.c"
if errorlevel 1 exit /b %errorlevel%
lib /nologo /out:"$OutputDirectory\NanaBox.GuestFilesystemRpc.lib" GuestFilesystemRpcClient.obj GuestFilesystemRpcMemory.obj GuestFilesystemRpcServer.obj NanaBox.GuestFilesystemRpc_c.obj NanaBox.GuestFilesystemRpc_s.obj
if errorlevel 1 exit /b %errorlevel%
"@
}
$content = @"
@echo off
chcp 65001 >nul
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
midl /nologo /env $Architecture /robust /Oicf /acf "$PSScriptRoot\GuestFilesystemRpc.acf" /client stub /server stub /prefix client NbgfsClient_ /prefix server NbgfsServer_ /h NanaBox.GuestFilesystemRpc.h /cstub NanaBox.GuestFilesystemRpc_c.c /sstub NanaBox.GuestFilesystemRpc_s.c /out "$OutputDirectory" "$source"
if errorlevel 1 exit /b %errorlevel%
$compile
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($batch, $content, [Text.UTF8Encoding]::new($false))
& cmd.exe /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "Local RPC stub generation failed: $LASTEXITCODE" }
