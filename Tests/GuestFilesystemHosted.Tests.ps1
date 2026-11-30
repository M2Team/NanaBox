[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source = Join-Path $PSScriptRoot 'GuestFilesystemHosted.Tests.cpp'
$guestTool = Join-Path $repository 'GuestTool'
$header = Join-Path $guestTool 'GuestFilesystemHosted.h'
foreach ($input in @($source, $header, (Join-Path $guestTool 'GuestFilesystemBootstrap.h'), (Join-Path $guestTool 'WinFspGuestProfile.h'),
        (Join-Path $guestTool 'WinFspLauncher.h'), (Join-Path $guestTool 'WddmMapping.h'))) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required hosted parser test input not found: $input" }
}
$exe = Join-Path $OutputDirectory 'GuestFilesystemHosted.Tests.exe'
$obj = Join-Path $OutputDirectory 'GuestFilesystemHosted.Tests.obj'
$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($cl) {
    & $cl.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 "/I$guestTool" $source "/Fo$obj" "/Fe$exe" /link Advapi32.lib Ole32.lib User32.lib
    if ($LASTEXITCODE -ne 0) { throw "Hosted parser test build failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Hosted parser tests failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-hosted-parser-tests.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /I"$guestTool" "$source" /Fo"$obj" /Fe"$exe" /link Advapi32.lib Ole32.lib User32.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Hosted parser test build or test failed: $LASTEXITCODE" }
}
Write-Output "GuestFilesystemHosted parser and fail-closed tests passed. Output: $OutputDirectory"
