[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$Source = Join-Path $PSScriptRoot 'GuestFilesystemProtocolTests.cpp'
$Executable = Join-Path $OutputDirectory 'GuestFilesystemProtocolTests.exe'
$Object = Join-Path $OutputDirectory 'GuestFilesystemProtocolTests.obj'
$Arguments = @(
    '/nologo'
    '/std:c++17'
    '/EHsc'
    '/W4'
    '/WX'
    "/Fo$Object"
    "/Fe$Executable"
    $Source
    '/link'
    'ws2_32.lib'
)

$Compiler = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($Compiler) {
    & $Compiler.Source @Arguments
    $CompileExitCode = $LASTEXITCODE
}
else {
    $VsWhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $VsWhere)) {
        throw 'cl.exe was not found and vswhere.exe is unavailable; run from a Visual Studio Developer PowerShell.'
    }
    $VsInstall = & $VsWhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $VsInstall) { throw 'No Visual Studio C++ x64 toolchain was found.' }
    $VcVars = Join-Path $VsInstall 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path -LiteralPath $VcVars)) { throw "Visual Studio x64 environment script missing: $VcVars" }

    # Run vcvars and cl in one isolated cmd process; keep all outputs in the
    # caller-supplied temporary directory rather than the repository.
    $Quote = { param([string]$Value) '"' + $Value.Replace('"', '""') + '"' }
    $CommandFile = Join-Path $OutputDirectory 'build-guest-filesystem-protocol.cmd'
    $CompileLine = 'cl /nologo /std:c++17 /EHsc /W4 /WX /Fo' + (& $Quote $Object) +
        ' /Fe' + (& $Quote $Executable) + ' ' + (& $Quote $Source) + ' /link ws2_32.lib'
    $CommandText = '@echo off' + "`r`n" +
        'call ' + (& $Quote $VcVars) + ' >nul' + "`r`n" +
        'if errorlevel 1 exit /b 20' + "`r`n" +
        $CompileLine + "`r`n" +
        'exit /b %ERRORLEVEL%' + "`r`n"
    [IO.File]::WriteAllText($CommandFile, $CommandText, [Text.Encoding]::ASCII)
    $StartInfo = [Diagnostics.ProcessStartInfo]::new($env:ComSpec)
    $StartInfo.UseShellExecute = $false
    $StartInfo.ArgumentList.Add('/d')
    $StartInfo.ArgumentList.Add('/c')
    $StartInfo.ArgumentList.Add($CommandFile)
    $Process = [Diagnostics.Process]::Start($StartInfo)
    $Process.WaitForExit()
    $CompileExitCode = $Process.ExitCode
}

if ($CompileExitCode -ne 0) {
    throw "Protocol test compilation failed with exit code $CompileExitCode."
}

& $Executable
if ($LASTEXITCODE -ne 0) {
    throw "Protocol tests failed with exit code $LASTEXITCODE."
}
