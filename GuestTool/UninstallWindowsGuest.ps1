# Run as administrator in the Windows guest.
$ErrorActionPreference = 'Stop'
$filesystem = Get-Service -Name 'NanaBoxGuestFiles' -ErrorAction SilentlyContinue
if ($filesystem) {
    $filesystemDirectory = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox GuestTool'
    $filesystemTarget = Join-Path $filesystemDirectory 'nanabox-guest-files.exe'
    $filesystemItem = Get-Item -LiteralPath $filesystemDirectory -Force
    if (-not $filesystemItem.PSIsContainer -or ($filesystemItem.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Unsafe guest filesystem installation directory.'
    }
    $filesystemAcl = Get-Acl -LiteralPath $filesystemDirectory
    $filesystemOwner = $filesystemAcl.GetOwner([Security.Principal.SecurityIdentifier]).Value
    if ($filesystemOwner -notin @('S-1-5-18', 'S-1-5-32-544')) { throw 'Untrusted guest filesystem directory owner.' }
    $filesystemMutation = [Security.AccessControl.FileSystemRights]'Write, Delete, DeleteSubdirectoriesAndFiles, ChangePermissions, TakeOwnership'
    foreach ($rule in $filesystemAcl.GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier])) {
        if ($rule.AccessControlType -eq 'Allow' -and ($rule.FileSystemRights -band $filesystemMutation) -and
            $rule.IdentityReference.Value -notin @('S-1-5-18', 'S-1-5-32-544')) {
            throw 'The guest filesystem directory permits untrusted modification.'
        }
    }
    $filesystemRegistration = Get-CimInstance Win32_Service -Filter "Name='NanaBoxGuestFiles'"
    if (-not $filesystemRegistration -or -not $filesystemRegistration.PathName.StartsWith(('"' + $filesystemTarget + '" '), [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The guest filesystem service belongs to another executable.'
    }
    if (Test-Path -LiteralPath $filesystemTarget) {
        $filesystemBinary = Get-Item -LiteralPath $filesystemTarget -Force
        if ($filesystemBinary.PSIsContainer -or ($filesystemBinary.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'Unsafe guest filesystem executable.'
        }
    }
    if ($filesystem.Status -ne 'Stopped') {
        Stop-Service -Name 'NanaBoxGuestFiles'
        (Get-Service -Name 'NanaBoxGuestFiles').WaitForStatus('Stopped', [TimeSpan]::FromSeconds(30))
    }
    & sc.exe delete NanaBoxGuestFiles
    if ($LASTEXITCODE -ne 0) { throw 'Guest filesystem service deletion failed.' }
    if (Test-Path -LiteralPath $filesystemTarget) { Remove-Item -LiteralPath $filesystemTarget -Force }
}
$network = Get-Service -Name 'NanaBoxGuestNetwork' -ErrorAction SilentlyContinue
if ($network) {
    if ($network.Status -ne 'Stopped') {
        Stop-Service -Name 'NanaBoxGuestNetwork'
        (Get-Service -Name 'NanaBoxGuestNetwork').WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))
    }
    & sc.exe delete NanaBoxGuestNetwork
    if ($LASTEXITCODE -ne 0) { throw 'Native network service deletion failed.' }
}
$native = Get-Service -Name 'NanaBoxGuestTool' -ErrorAction SilentlyContinue
if ($native) {
    if ($native.Status -ne 'Stopped') {
        Stop-Service -Name 'NanaBoxGuestTool'
        (Get-Service -Name 'NanaBoxGuestTool').WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))
    }
    & sc.exe delete NanaBoxGuestTool
    if ($LASTEXITCODE -ne 0) { throw 'Native GuestTool service deletion failed.' }
}
$nativeDir = Join-Path $env:ProgramFiles 'NanaBox GuestTool'
if (Test-Path -LiteralPath $nativeDir) {
    $item = Get-Item -LiteralPath $nativeDir -Force
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unsafe native GuestTool directory.' }
    $nativeFile = Join-Path $nativeDir 'nanabox-guest-tool.exe'
    if (Test-Path -LiteralPath $nativeFile) { Remove-Item -LiteralPath $nativeFile -Force }
    if (-not (Get-ChildItem -LiteralPath $nativeDir -Force)) { Remove-Item -LiteralPath $nativeDir }
}
$taskName = 'NanaBox Guest Network Service'
$task = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
if ($null -ne $task) {
    if ($task.State -eq 'Running') {
        Stop-ScheduledTask -TaskName $taskName
        $deadline = [DateTime]::UtcNow.AddSeconds(30)
        while ((Get-ScheduledTask -TaskName $taskName).State -eq 'Running') {
            if ([DateTime]::UtcNow -ge $deadline) { throw 'Guest service did not stop' }
            Start-Sleep -Milliseconds 200
        }
    }
    Unregister-ScheduledTask -TaskName $taskName -Confirm:$false
}
$dir = Join-Path $env:ProgramFiles $taskName
if (Test-Path -LiteralPath $dir) {
    $item = Get-Item -LiteralPath $dir -Force
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Unsafe installation directory: $dir"
    }
    $script = Join-Path $dir 'gns.py'
    if (Test-Path -LiteralPath $script) { Remove-Item -LiteralPath $script -Force }
    if (@(Get-ChildItem -LiteralPath $dir -Force).Count -eq 0) { Remove-Item -LiteralPath $dir }
}
Write-Host 'Guest service removed. Exchanged files remain in ProgramData\NanaBox Guest Exchange.'
