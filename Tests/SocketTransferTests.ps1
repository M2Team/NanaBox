[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$rpcOutput = Join-Path $OutputDirectory 'rpc-generated'
$rpcBuilder = Join-Path $repository 'GuestTool\BuildGuestFilesystemRpc.ps1'
$source = Join-Path $PSScriptRoot 'SocketTransferTests.cpp'
$guestTool = Join-Path $repository 'GuestTool'
foreach ($input in @($rpcBuilder, $source, (Join-Path $guestTool 'SocketTransfer.h'),
        (Join-Path $guestTool 'GuestFilesystemRpcPeer.h'), (Join-Path $guestTool 'GuestFilesystemRpcClient.h'))) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required test input not found: $input" }
}

& $rpcBuilder -OutputDirectory $rpcOutput -GenerateOnly
if ($LASTEXITCODE -ne 0) { throw "MIDL header generation failed: $LASTEXITCODE" }
$generatedHeader = Join-Path $rpcOutput 'NanaBox.GuestFilesystemRpc.h'
if (-not (Test-Path -LiteralPath $generatedHeader -PathType Leaf)) { throw 'MIDL did not generate the RPC interface header.' }

$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$exe = Join-Path $OutputDirectory 'SocketTransferTests.exe'
$obj = Join-Path $OutputDirectory 'SocketTransferTests.obj'
$includeArgs = @("/I$guestTool", "/I$rpcOutput")
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 @includeArgs $source "/Fo$obj" "/Fe$exe" /link Advapi32.lib Rpcrt4.lib Ws2_32.lib
    if ($LASTEXITCODE -ne 0) { throw "SocketTransfer test build failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-socket-transfer-tests.cmd'
    $quotedIncludes = ($guestTool, $rpcOutput | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 $quotedIncludes "$source" /Fo"$obj" /Fe"$exe" /link Advapi32.lib Rpcrt4.lib Ws2_32.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "SocketTransfer tests failed: $LASTEXITCODE" }
}
if ($clCommand) {
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "SocketTransfer tests failed: $LASTEXITCODE" }
}
Write-Output "SocketTransfer tests passed. Output: $OutputDirectory"
