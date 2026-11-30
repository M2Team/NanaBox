[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$source = Join-Path $PSScriptRoot 'RuntimeStorageTrust.Tests.cpp'
$header = Join-Path $repository 'NanaBox\RuntimeStorageTrust.h'
foreach ($input in @($source,$header)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required storage trust test input not found: $input" }
}
$exe = Join-Path $OutputDirectory 'RuntimeStorageTrust.Tests.exe'
$obj = Join-Path $OutputDirectory 'RuntimeStorageTrust.Tests.obj'
$include = Join-Path $repository 'NanaBox'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 "/I$include" /c $source "/Fo$obj"
    if ($LASTEXITCODE -ne 0) { throw "RuntimeStorageTrust test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj "/OUT:$exe" Advapi32.lib Ole32.lib WindowsApp.lib
    if ($LASTEXITCODE -ne 0) { throw "RuntimeStorageTrust test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "RuntimeStorageTrust tests failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-runtime-storage-trust-tests.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /I"$include" /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe" Advapi32.lib Ole32.lib WindowsApp.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "RuntimeStorageTrust tests failed: $LASTEXITCODE" }
}
Write-Output "RuntimeStorageTrust standalone checks passed. Output: $OutputDirectory"
