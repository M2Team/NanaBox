param(
    [ValidateSet('windows','linux')][string]$TargetOS = 'windows',
    [ValidateSet('amd64','arm64')][string]$Architecture = 'amd64',
    [string]$GoExecutable = 'go',
    [string]$OutputDirectory = $PSScriptRoot
)
$ErrorActionPreference = 'Stop'
$GoExecutable = (Get-Command $GoExecutable -ErrorAction Stop).Source
$module = Join-Path $PSScriptRoot 'FilesystemServer'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$filename = if ($TargetOS -eq 'windows') { 'nanabox-guest-files.exe' } else { 'nanabox-guest-files' }
$target = Join-Path $OutputDirectory $filename
$previous = @{}
foreach ($key in @('GOOS','GOARCH','CGO_ENABLED','GOTOOLCHAIN')) {
    $previous[$key] = [Environment]::GetEnvironmentVariable($key, 'Process')
}
try {
    $env:GOOS = $TargetOS
    $env:GOARCH = $Architecture
    $env:CGO_ENABLED = '0'
    $env:GOTOOLCHAIN = 'local'
    & $GoExecutable -C $module build -mod=readonly -trimpath -o $target .
    if ($LASTEXITCODE -ne 0) { throw "Guest filesystem server compilation failed: $TargetOS/$Architecture" }
} finally {
    foreach ($key in $previous.Keys) {
        [Environment]::SetEnvironmentVariable($key, $previous[$key], 'Process')
    }
}
