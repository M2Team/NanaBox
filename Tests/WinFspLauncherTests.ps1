[CmdletBinding()]
param(
    [string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-WinFspLauncher-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n]") { throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$fakeSource = Join-Path $PSScriptRoot 'WinFspLauncherFake.cpp'
$testSource = Join-Path $PSScriptRoot 'WinFspLauncherTests.cpp'
$headerDirectory = Join-Path $repository 'GuestTool'
foreach ($required in @($fakeSource, $testSource, (Join-Path $headerDirectory 'WinFspLauncher.h'))) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) { throw "Required test input not found: $required" }
}
$fakeDll = Join-Path $OutputDirectory 'WinFspLauncherFake.dll'
$testExe = Join-Path $OutputDirectory 'WinFspLauncherTests.exe'
$fakeObj = Join-Path $OutputDirectory 'WinFspLauncherFake.obj'
$testObj = Join-Path $OutputDirectory 'WinFspLauncherTests.obj'
$fakeLib = Join-Path $OutputDirectory 'WinFspLauncherFake.lib'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 ("/I$headerDirectory") ("/Fo$fakeObj") /LD $fakeSource ("/Fe$fakeDll") /link Advapi32.lib ("/IMPLIB:$fakeLib")
    if ($LASTEXITCODE -ne 0) { throw "Fake DLL build failed: $LASTEXITCODE" }
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 ("/I$headerDirectory") ("/Fo$testObj") $testSource ("/Fe$testExe") /link Advapi32.lib Ole32.lib Netapi32.lib
    if ($LASTEXITCODE -ne 0) { throw "Test executable build failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-tests.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /I"$headerDirectory" /Fo"$fakeObj" /LD "$fakeSource" /Fe"$fakeDll" /link Advapi32.lib /IMPLIB:"$fakeLib"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /I"$headerDirectory" /Fo"$testObj" "$testSource" /Fe"$testExe" /link Advapi32.lib Ole32.lib Netapi32.lib
if errorlevel 1 exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "MSVC build failed: $LASTEXITCODE" }
}
& $testExe $fakeDll
if ($LASTEXITCODE -ne 0) { throw "WinFspLauncher tests failed: $LASTEXITCODE" }
Write-Output "WinFspLauncher fake API tests passed. Output: $OutputDirectory"
