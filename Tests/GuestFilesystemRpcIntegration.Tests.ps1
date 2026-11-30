[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$guestTool = Join-Path $repository 'GuestTool'
$serverBuild = Join-Path $OutputDirectory 'rpc-library'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$serverBuild = [IO.Path]::GetFullPath($serverBuild)
foreach ($path in @($OutputDirectory, $serverBuild)) {
    if ($path -match '[%!"' + "`r`n" + ']') { throw 'RPC test paths contain characters unsafe for an MSVC batch invocation.' }
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$buildScript = Join-Path $guestTool 'BuildGuestFilesystemRpc.ps1'
$source = Join-Path $PSScriptRoot 'GuestFilesystemRpcIntegration.cpp'
$library = Join-Path $serverBuild 'NanaBox.GuestFilesystemRpc.lib'
foreach ($path in @($buildScript, $source)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required RPC test input not found: $path" }
}
& $buildScript -OutputDirectory $serverBuild -Architecture x64
if ($LASTEXITCODE -ne 0) { throw "Generated RPC library build failed: $LASTEXITCODE" }
if (-not (Test-Path -LiteralPath $library -PathType Leaf)) { throw 'Generated RPC client/server library was not found.' }

$executable = Join-Path $OutputDirectory 'GuestFilesystemRpcIntegration.exe'
$object = Join-Path $OutputDirectory 'GuestFilesystemRpcIntegration.obj'
$guestToolInclude = $guestTool
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

if ($clCommand) {
    $arguments = @('/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/utf-8', '/MT', "/I$serverBuild", "/I$guestToolInclude",
        $source, "/Fo$object", "/Fe$executable", '/link', $library, 'Rpcrt4.lib', 'Ws2_32.lib', 'Advapi32.lib', 'Ole32.lib')
    & $clCommand.Source @arguments
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemRpc integration test build failed: $LASTEXITCODE" }
    & $executable
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemRpc integration test failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-test.cmd'
    $batchContent = @"
@echo off
chcp 65001 >nul
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /MT /I"$serverBuild" /I"$guestToolInclude" "$source" /Fo"$object" /Fe"$executable" /link "$library" Rpcrt4.lib Ws2_32.lib Advapi32.lib Ole32.lib
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@
    $batchContent = [regex]::Replace($batchContent, "`r?`n", "`r`n")
    [IO.File]::WriteAllText($batch, $batchContent, [Text.UTF8Encoding]::new($false))
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemRpc integration build or test failed: $LASTEXITCODE" }
}
Write-Output "GuestFilesystemRpc local transport and socket handoff tests passed. Output: $OutputDirectory"
