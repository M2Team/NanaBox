[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$guestTool = Join-Path $repository 'GuestTool'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$rpcOutput = Join-Path $OutputDirectory 'rpc-library'
$rpcBuilder = Join-Path $guestTool 'BuildGuestFilesystemRpc.ps1'
$source = Join-Path $PSScriptRoot 'GuestFilesystemRpcServer.Tests.cpp'
$library = Join-Path $rpcOutput 'NanaBox.GuestFilesystemRpc.lib'
foreach ($input in @($rpcBuilder, $source, (Join-Path $guestTool 'GuestFilesystemRpcServer.h'),
        (Join-Path $guestTool 'GuestFilesystemDecoderToken.h'))) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required RPC server test input not found: $input" }
}

& $rpcBuilder -OutputDirectory $rpcOutput -Architecture x64
if ($LASTEXITCODE -ne 0) { throw "RPC server library build failed: $LASTEXITCODE" }
if (-not (Test-Path -LiteralPath $library -PathType Leaf)) { throw 'RPC server library was not generated.' }

$exe = Join-Path $OutputDirectory 'GuestFilesystemRpcServer.Tests.exe'
$obj = Join-Path $OutputDirectory 'GuestFilesystemRpcServer.Tests.obj'
$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($cl) {
    & $cl.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 "/I$guestTool" "/I$rpcOutput" $source "/Fo$obj" "/Fe$exe" /link $library Advapi32.lib Ole32.lib Rpcrt4.lib Ws2_32.lib
    if ($LASTEXITCODE -ne 0) { throw "RPC server test build failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "RPC server tests failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-rpc-server-tests.cmd'
    $content = @"
@echo off
chcp 65001 >nul
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /I"$guestTool" /I"$rpcOutput" "$source" /Fo"$obj" /Fe"$exe" /link "$library" Advapi32.lib Ole32.lib Rpcrt4.lib Ws2_32.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@
    $content = [regex]::Replace($content, "`r?`n", "`r`n")
    [IO.File]::WriteAllText($batch, $content, [Text.UTF8Encoding]::new($false))
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "RPC server test build or test failed: $LASTEXITCODE" }
}
Write-Output "GuestFilesystemRpcServer fake-manager tests passed. Output: $OutputDirectory"
