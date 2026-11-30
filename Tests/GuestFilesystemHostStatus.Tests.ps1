[CmdletBinding()]
param(
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-GuestFilesystemHostStatus-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$projectPath = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$packageVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $packageVersionNode -or [string]::IsNullOrWhiteSpace($packageVersionNode.InnerText)) {
    throw 'Mile.Json PackageReference version was not found in NanaBox.vcxproj.'
}
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $packageVersionNode.InnerText 'Source\Native'))
$nativeInclude = Join-Path $repository 'NanaBox'
$guestToolInclude = Join-Path $repository 'GuestTool'
$idl = Join-Path $guestToolInclude 'GuestFilesystemRpc.idl'
$acf = Join-Path $guestToolInclude 'GuestFilesystemRpc.acf'
$generatedInclude = Join-Path $OutputDirectory 'GeneratedRpc'
$source = Join-Path $PSScriptRoot 'GuestFilesystemHostStatus.Tests.cpp'
foreach ($input in @($projectPath, (Join-Path $jsonInclude 'Mile.Json.h'),
        (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'),
        (Join-Path $nativeInclude 'GuestFilesystemHostStatus.h'), $idl, $acf, $source)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required host status test input not found: $input" }
}
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}
New-Item -ItemType Directory -Path $generatedInclude -Force | Out-Null

$windowsKits = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Windows Kits\10\bin'
$midl = Get-ChildItem -LiteralPath $windowsKits -Directory -ErrorAction SilentlyContinue |
    Sort-Object { try { [version]$_.Name } catch { [version]'0.0' } } -Descending |
    ForEach-Object { Join-Path $_.FullName 'x64\midl.exe' } |
    Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
if (-not $midl) { throw 'Windows SDK MIDL compiler was not found.' }
$generatedHeader = Join-Path $generatedInclude 'NanaBox.GuestFilesystemRpc.h'
$midlArgs = @('/nologo','/env','x64','/robust','/Oicf','/acf',$acf,'/client','none','/server','stub',
    '/prefix','client','NbgfsClient_','/prefix','server','NbgfsServer_','/h','NanaBox.GuestFilesystemRpc.h',
    '/sstub','NanaBox.GuestFilesystemRpc_s.c','/out',$generatedInclude,$idl)
$midlBatch = Join-Path $OutputDirectory 'generate-rpc-header.cmd'
$midlArguments = @('/nologo','/env','x64','/robust','/Oicf','/acf',"`"$acf`"",'/client','none','/server','stub',
    '/prefix','client','NbgfsClient_','/prefix','server','NbgfsServer_','/h','NanaBox.GuestFilesystemRpc.h',
    '/sstub','NanaBox.GuestFilesystemRpc_s.c','/out',"`"$generatedInclude`"", "`"$idl`"") -join ' '
if ($vsvars) {
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
"$midl" $midlArguments
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $midlBatch -Encoding ascii
    & $env:ComSpec /d /c $midlBatch
} else {
    & $midl @midlArgs
}
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $generatedHeader -PathType Leaf)) {
    throw "MIDL generation for the required RPC type header failed: $LASTEXITCODE"
}

$exe = Join-Path $OutputDirectory 'GuestFilesystemHostStatus.Tests.exe'
$obj = Join-Path $OutputDirectory 'GuestFilesystemHostStatus.Tests.obj'
$pdb = Join-Path $OutputDirectory 'GuestFilesystemHostStatus.Tests.pdb'
$includeArgs = @("/I$nativeInclude", "/I$guestToolInclude", "/I$generatedInclude", "/I$jsonInclude")
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE @includeArgs `
        /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "Guest filesystem host status test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj "/OUT:$exe" Ole32.lib Advapi32.lib User32.lib WindowsApp.lib Rpcrt4.lib Ws2_32.lib
    if ($LASTEXITCODE -ne 0) { throw "Guest filesystem host status test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Guest filesystem host status tests failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-host-status-tests.cmd'
    $quotedIncludes = $includeArgs -join ' '
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE $quotedIncludes /c "$source" /Fo"$obj" /Fd"$pdb"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe" Ole32.lib Advapi32.lib User32.lib WindowsApp.lib Rpcrt4.lib Ws2_32.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Guest filesystem host status build or tests failed: $LASTEXITCODE" }
}
Write-Output "GuestFilesystemHostStatus tests passed. Output: $OutputDirectory"
