[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$projectPath = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
$project = [xml](Get-Content -LiteralPath $projectPath -Raw)
$jsonVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $jsonVersionNode -or [string]::IsNullOrWhiteSpace($jsonVersionNode.InnerText)) {
    throw 'Mile.Json PackageReference version was not found in NanaBox.vcxproj.'
}
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersionNode.InnerText 'Source\Native'))
foreach ($input in @(
    $projectPath,
    (Join-Path $jsonInclude 'Mile.Json.h'),
    (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'),
    (Join-Path $repository 'NanaBox\RuntimeControlClient.cpp'),
    (Join-Path $repository 'NanaBox\RuntimeControlProtocol.h'),
    (Join-Path $repository 'NanaBox\AbsolutePath.cpp'),
    (Join-Path $repository 'NanaBox\AbsolutePath.h'),
    (Join-Path $PSScriptRoot 'RuntimeControlClient.Tests.cpp')
)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required standalone client test input not found: $input" }
}

$client = Join-Path $repository 'NanaBox\RuntimeControlClient.cpp'
$absolutePath = Join-Path $repository 'NanaBox\AbsolutePath.cpp'
$source = Join-Path $PSScriptRoot 'RuntimeControlClient.Tests.cpp'
$exe = Join-Path $OutputDirectory 'RuntimeControlClient.Tests.exe'
$testObj = Join-Path $OutputDirectory 'RuntimeControlClient.Tests.obj'
$clientObj = Join-Path $OutputDirectory 'RuntimeControlClient.obj'
$absoluteObj = Join-Path $OutputDirectory 'AbsolutePath.obj'
$includeArgs = @("/I$(Join-Path $repository 'NanaBox')", "/I$jsonInclude")
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 @includeArgs /c $source "/Fo$testObj"
    if ($LASTEXITCODE -ne 0) { throw "RuntimeControl client test harness compile failed: $LASTEXITCODE" }
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 @includeArgs /c $client "/Fo$clientObj"
    if ($LASTEXITCODE -ne 0) { throw "RuntimeControl client compile failed: $LASTEXITCODE" }
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 @includeArgs /c $absolutePath "/Fo$absoluteObj"
    if ($LASTEXITCODE -ne 0) { throw "AbsolutePath compile failed: $LASTEXITCODE" }
    & link.exe /nologo $testObj $clientObj $absoluteObj "/OUT:$exe" Advapi32.lib Ole32.lib User32.lib WindowsApp.lib
    if ($LASTEXITCODE -ne 0) { throw "RuntimeControl client test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "RuntimeControl client tests failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-runtime-control-client-tests.cmd'
    $quotedIncludes = @((Join-Path $repository 'NanaBox'), $jsonInclude | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 $quotedIncludes /c "$source" /Fo"$testObj"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 $quotedIncludes /c "$client" /Fo"$clientObj"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 $quotedIncludes /c "$absolutePath" /Fo"$absoluteObj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$testObj" "$clientObj" "$absoluteObj" /OUT:"$exe" Advapi32.lib Ole32.lib User32.lib WindowsApp.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "RuntimeControl client tests failed: $LASTEXITCODE" }
}
Write-Output "Standalone RuntimeControl client tests passed. Output: $OutputDirectory"
