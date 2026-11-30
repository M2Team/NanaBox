[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$MileJsonIncludeDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-GuestFilesystemAccessTests-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!"' + "`r`n" + ']') {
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

$nativeIncludeDirectory = Join-Path $repository 'NanaBox'
$settingsSource = Join-Path $PSScriptRoot 'GuestFilesystemAccessSettingsTests.cpp'
$parserSource = Join-Path $repository 'NanaBox\NanaBox.Configuration.Parser.cpp'
$parserTestSource = Join-Path $PSScriptRoot 'GuestFilesystemAccessParserTests.cpp'
$mileJsonSource = Join-Path $MileJsonIncludeDirectory 'Mile.Json.cpp'
foreach ($path in @(
    $settingsSource, $parserSource, $parserTestSource, $mileJsonSource,
    (Join-Path $MileJsonIncludeDirectory 'Mile.Json.h')
)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required parser test input not found: $path" }
}

$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

function Invoke-NativeTest([string]$Name, [string[]]$Sources) {
    $executable = Join-Path $OutputDirectory "$Name.exe"
    $pdb = Join-Path $OutputDirectory "$Name.pdb"
    $arguments = @(
        # Match the application's v143 C++20 setting. C++/WinRT configuration
        # headers must use standard coroutines, not the retired C++17 TS path.
        '/nologo', '/std:c++20', '/EHsc', '/W4', '/utf-8', '/DUNICODE', '/D_UNICODE',
        "/I$nativeIncludeDirectory", "/I$MileJsonIncludeDirectory"
    ) + $Sources + @("/Fd$pdb", "/Fe$executable")

    if ($clCommand) {
        Push-Location $OutputDirectory
        try {
            & $clCommand.Source @arguments
            if ($LASTEXITCODE -ne 0) { throw "$Name build failed: $LASTEXITCODE" }
            & $executable
            if ($LASTEXITCODE -ne 0) { throw "$Name tests failed: $LASTEXITCODE" }
        } finally {
            Pop-Location
        }
        return
    }

    $batch = Join-Path $OutputDirectory "$Name-build.cmd"
    $includeArgs = '/I"' + $nativeIncludeDirectory + '" /I"' + $MileJsonIncludeDirectory + '"'
    $sourceArgs = ($Sources | ForEach-Object { '"' + $_ + '"' }) -join ' '
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE $includeArgs $sourceArgs /Fd"$pdb" /Fe"$executable"
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "$Name build or tests failed: $LASTEXITCODE" }
}

Invoke-NativeTest 'GuestFilesystemAccessSettingsTests' @($settingsSource)
Invoke-NativeTest 'GuestFilesystemAccessParserTests' @($parserSource, $mileJsonSource, $parserTestSource)
Write-Output "Guest filesystem access settings and NativeParser tests passed. Output: $OutputDirectory"
