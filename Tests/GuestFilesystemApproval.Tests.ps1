[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$MileJsonIncludeDirectory,
    [string]$RuntimeExecutable
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-GuestFilesystemApproval-' + [guid]::NewGuid().ToString('N'))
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

$source = Join-Path $PSScriptRoot 'GuestFilesystemApprovalTests.cpp'
$nativeIncludeDirectory = Join-Path $repository 'NanaBox'
foreach ($path in @($source, (Join-Path $MileJsonIncludeDirectory 'Mile.Json.h'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required approval test input not found: $path" }
}
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$executable = Join-Path $OutputDirectory 'GuestFilesystemApprovalTests.exe'
$object = Join-Path $OutputDirectory 'GuestFilesystemApprovalTests.obj'
$pdb = Join-Path $OutputDirectory 'GuestFilesystemApprovalTests.pdb'
if ($clCommand) {
    $arguments = @('/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/utf-8', '/DUNICODE', '/D_UNICODE',
        "/I$nativeIncludeDirectory", "/I$MileJsonIncludeDirectory", $source, "/Fo$object", "/Fd$pdb", "/Fe$executable")
    & $clCommand.Source @arguments
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemApproval test build failed: $LASTEXITCODE" }
    & $executable
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemApproval tests failed: $LASTEXITCODE" }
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
    if ($LASTEXITCODE -ne 0) { throw "GuestFilesystemApproval build or tests failed: $LASTEXITCODE" }
}
if (-not [string]::IsNullOrWhiteSpace($RuntimeExecutable)) {
    $RuntimeExecutable = [IO.Path]::GetFullPath($RuntimeExecutable)
    if (-not (Test-Path -LiteralPath $RuntimeExecutable -PathType Leaf)) { throw 'RuntimeExecutable was not found.' }
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'The API gate smoke must run as a non-administrator token.'
    }
    foreach ($action in @('ApproveGuestFilesystemAccess', 'RevokeGuestFilesystemAccess')) {
        $catalogRoot = Join-Path $OutputDirectory ($action + '-catalog-must-not-exist')
        if (Test-Path -LiteralPath $catalogRoot) { throw 'The private test catalog path already exists.' }
        $requestPath = Join-Path $OutputDirectory ($action + '-request.json')
        $resultPath = Join-Path $OutputDirectory ($action + '-result.json')
        $request = [ordered]@{
            Action = $action
            ServiceName = 'NanaBox.Runtime.Test-ApprovalGate'
            Root = $catalogRoot
            Id = '0f4c2e9a-b80d-4bce-8f0b-e3bbf97ed62a'
            ExpectedRevision = 0
        }
        if ($action -eq 'ApproveGuestFilesystemAccess') {
            $request.Access = @{
                Enabled = $true
                ReadOnly = $true
                Alias = 'ApprovalGateProbe'
                AuthorizedUserSids = @('S-1-5-21-111-222-333-1001')
            }
        }
        $jsonText = ConvertTo-Json -InputObject $request -Depth 8
        [IO.File]::WriteAllText($requestPath, $jsonText, [Text.UTF8Encoding]::new($true))
        $start = [Diagnostics.ProcessStartInfo]::new()
        $start.FileName = $RuntimeExecutable
        $start.WorkingDirectory = $OutputDirectory
        $start.UseShellExecute = $false
        $start.CreateNoWindow = $true
        $start.ArgumentList.Add('--runtime-service-action')
        $start.ArgumentList.Add($requestPath)
        $start.ArgumentList.Add($resultPath)
        $process = [Diagnostics.Process]::Start($start)
        try {
            if (-not $process.WaitForExit(20000)) {
                $process.Kill()
                if (-not $process.WaitForExit(5000)) { throw "Owned runtime action child PID $($process.Id) did not exit after timeout." }
                throw 'Runtime action gate smoke timed out.'
            }
            if (-not (Test-Path -LiteralPath $resultPath -PathType Leaf)) { throw "Runtime action $action did not write a result." }
            $response = Get-Content -LiteralPath $resultPath -Raw | ConvertFrom-Json
            if ($response.Success -ne $false -or [uint64]$response.HResult -ne 2147942405) {
                $hr = if ($null -ne $response.HResult) { [uint64]$response.HResult } else { 0 }
                throw "Runtime action $action was not rejected at the administrator gate (HRESULT=$hr)."
            }
            if (Test-Path -LiteralPath $catalogRoot) { throw "Runtime action $action created a catalog despite denial." }
        } finally {
            $process.Dispose()
        }
    }
    Write-Output 'Runtime action API gates passed: standard user denied and private catalog paths remain absent.'
} else {
    Write-Output 'Runtime action API integration not run; pass -RuntimeExecutable to test the admin gate.'
}
Write-Output "GuestFilesystemApproval tests passed. Output: $OutputDirectory"
