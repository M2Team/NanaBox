[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$MileJsonIncludeDirectory
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-GuestFilesystemUsers-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source = Join-Path $PSScriptRoot 'GuestFilesystemUsersTests.cpp'
$includeDirectories = @((Join-Path $repository 'NanaBox'), (Join-Path $repository 'GuestTool'))
foreach ($path in @($source) + $includeDirectories) {
    if (-not (Test-Path -LiteralPath $path)) { throw "Required test input not found: $path" }
}
if ([string]::IsNullOrWhiteSpace($MileJsonIncludeDirectory)) {
    $packageRoot = if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
    $packageRoot = Join-Path $packageRoot 'mile.json'
    $header = Get-ChildItem -LiteralPath $packageRoot -Filter 'Mile.Json.h' -File -Recurse -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $header) { throw 'Mile.Json.h was not found. Restore the NanaBox NuGet package or pass -MileJsonIncludeDirectory.' }
    $MileJsonIncludeDirectory = $header.DirectoryName
}
if (-not (Test-Path -LiteralPath (Join-Path $MileJsonIncludeDirectory 'Mile.Json.h') -PathType Leaf)) {
    throw 'MileJsonIncludeDirectory does not contain Mile.Json.h.'
}
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$exe = Join-Path $OutputDirectory 'GuestFilesystemUsersTests.exe'
$obj = Join-Path $OutputDirectory 'GuestFilesystemUsersTests.obj'
$linkLibraries = @('Advapi32.lib', 'Netapi32.lib')
if ($clCommand) {
    $arguments = @('/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/utf-8') +
        $includeDirectories.ForEach({ "/I$_" }) + @("/I$MileJsonIncludeDirectory", $source, "/Fo$obj", "/Fe$exe", '/link') + $linkLibraries
    & $clCommand.Source @arguments
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemUsers test build failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-tests.cmd'
    $includeArgs = ($includeDirectories + @($MileJsonIncludeDirectory) | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 $includeArgs "$source" /Fo"$obj" /Fe"$exe" /link Advapi32.lib Netapi32.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemUsers tests failed: $LASTEXITCODE" }
}
if ($clCommand) {
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemUsers tests failed: $LASTEXITCODE" }
}
Write-Output "GuestFilesystemUsers tests passed. Output: $OutputDirectory"
