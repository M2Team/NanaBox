[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$MileJsonIncludeDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-GuestFilesystemManagement-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$projectPath = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$packageVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
if ([string]::IsNullOrWhiteSpace($MileJsonIncludeDirectory)) {
    $packageRoot = if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) {
        $env:NUGET_PACKAGES
    } else {
        Join-Path $env:USERPROFILE '.nuget\packages'
    }
    $MileJsonIncludeDirectory = Join-Path $packageRoot "mile.json\$packageVersion\Source\Native"
}

$source = Join-Path $PSScriptRoot 'GuestFilesystemManagementTests.cpp'
$nativeIncludeDirectory = Join-Path $repository 'NanaBox'
foreach ($path in @($source, (Join-Path $MileJsonIncludeDirectory 'Mile.Json.h'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required management test input not found: $path" }
}
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$executable = Join-Path $OutputDirectory 'GuestFilesystemManagementTests.exe'
$object = Join-Path $OutputDirectory 'GuestFilesystemManagementTests.obj'
$pdb = Join-Path $OutputDirectory 'GuestFilesystemManagementTests.pdb'
if ($clCommand) {
    $arguments = @('/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/utf-8', '/DUNICODE', '/D_UNICODE',
        "/I$nativeIncludeDirectory", "/I$MileJsonIncludeDirectory", $source, "/Fo$object", "/Fd$pdb", "/Fe$executable")
    & $clCommand.Source @arguments
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemManagement test build failed: $LASTEXITCODE" }
    & $executable
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemManagement tests failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-tests.cmd'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$nativeIncludeDirectory" /I"$MileJsonIncludeDirectory" "$source" /Fo"$object" /Fd"$pdb" /Fe"$executable"
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemManagement build or tests failed: $LASTEXITCODE" }
}
Write-Output "GuestFilesystemManagement tests passed. Output: $OutputDirectory"
