#requires -Version 7.0
#requires -RunAsAdministrator
[CmdletBinding()]
param(
    [ValidateSet('Register','Retire')][string]$Action = 'Register',
    [Parameter(Mandatory)][string]$FrontendExecutable,
    [Parameter(Mandatory)][string]$HostExecutable,
    [Parameter(Mandatory)][guid]$ManagedId,
    [Parameter(Mandatory)][string]$UserSid,
    [string]$RuntimeRoot = (Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'NanaBox\Runtime'),
    [string]$ServiceName = 'NanaBox.Runtime',
    [guid]$ProfileId = [guid]::NewGuid()
)

$ErrorActionPreference = 'Stop'
if ($ManagedId -eq [guid]::Empty -or $ProfileId -eq [guid]::Empty) { throw 'Nonempty managed and profile identifiers are required.' }
if ($ServiceName -notmatch '^NanaBox\.Runtime(?:\.Test-[A-Za-z0-9.-]+)?$' -or $ServiceName.Length -gt 128) {
    throw 'Invalid runtime service name.'
}
$sid = [Security.Principal.SecurityIdentifier]::new($UserSid)
if ($sid.Value -ne $UserSid -or $UserSid -notmatch '^S-1-(5-21|12-1)-') { throw 'An individual approved Windows account SID is required.' }
foreach ($name in @('FrontendExecutable', 'HostExecutable', 'RuntimeRoot')) {
    $value = Get-Variable -Name $name -ValueOnly
    if ($value.IndexOf([char]0) -ge 0 -or $value -match '[\r\n]') { throw 'Invalid installation path.' }
    Set-Variable -Name $name -Value ([IO.Path]::GetFullPath($value))
}
if (-not (Test-Path -LiteralPath $FrontendExecutable -PathType Leaf) -or
    -not (Test-Path -LiteralPath $HostExecutable -PathType Leaf)) { throw 'Install the protected frontend and native host first.' }

function Assert-ProtectedFile([string]$Path, [string]$Extension = '.exe') {
    $trusted = @('S-1-5-18', 'S-1-5-32-544', 'S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
    $sidType = [Security.Principal.SecurityIdentifier]
    $root = [IO.Path]::GetPathRoot($Path)
    if ($Path -notmatch '^[A-Za-z]:\\' -or $Path.Substring(2).Contains(':') -or [IO.Path]::GetExtension($Path) -ine $Extension -or
        $Extension -notin @('.exe','.ps1') -or
        [IO.DriveInfo]::new($root).DriveType -ne [IO.DriveType]::Fixed) { throw 'A protected local installed file is required.' }
    $current = $Path
    $depth = 0
    while ($current) {
        $item = Get-Item -LiteralPath $current -Force
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            (($depth -eq 0) -eq $item.PSIsContainer)) { throw 'Unsafe executable installation path.' }
        $acl = Get-Acl -LiteralPath $current
        if ($acl.GetOwner($sidType).Value -notin $trusted) { throw 'Untrusted executable installation owner.' }
        $mutation = [Security.AccessControl.FileSystemRights]'WriteData, WriteExtendedAttributes, WriteAttributes, Delete, DeleteSubdirectoriesAndFiles, ChangePermissions, TakeOwnership'
        if ($depth -le 1) { $mutation = $mutation -bor [Security.AccessControl.FileSystemRights]::AppendData }
        foreach ($rule in $acl.GetAccessRules($true, $true, $sidType)) {
            if ($rule.AccessControlType -eq 'Allow' -and
                -not ($rule.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
                ($rule.FileSystemRights -band $mutation) -and $rule.IdentityReference.Value -notin $trusted) {
                throw 'The executable installation permits untrusted modification.'
            }
        }
        if (++$depth -gt 128) { throw 'The executable installation is too deep.' }
        $parent = [IO.Directory]::GetParent($current)
        if ($null -eq $parent) { break }
        $current = $parent.FullName
    }
}
function Assert-ProtectedExecutable([string]$Path) { Assert-ProtectedFile $Path '.exe' }
# Both programs run elevated here, so authenticate their installation before
# the first process starts. The frontend repeats native handle-based checks
# before publishing Launcher records or granting an actual filesystem lease.
Assert-ProtectedExecutable $FrontendExecutable
Assert-ProtectedExecutable $HostExecutable

function Invoke-InstalledProgram([string]$Image, [string[]]$Arguments) {
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $Image
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WorkingDirectory = [IO.Path]::GetDirectoryName($Image)
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($argument in $Arguments) { $start.ArgumentList.Add($argument) }
    $process = [Diagnostics.Process]::new()
    try {
        $process.StartInfo = $start
        if (-not $process.Start()) { throw 'The installed program could not start.' }
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(30000)) {
            # Only this exact owned child is terminated. A partial registry
            # pair is retained and its identifier is reported for recovery.
            $process.Kill()
            if (-not $process.WaitForExit(5000)) {
                throw "The installed program has not confirmed exit after timeout. Track process ID $($process.Id) before profile recovery."
            }
            throw 'The installed program exceeded its operation timeout.'
        }
        $null = $stdout.GetAwaiter().GetResult()
        $null = $stderr.GetAwaiter().GetResult()
        if ($process.ExitCode -ne 0) { throw ('The installed program failed: 0x{0:X8}' -f $process.ExitCode) }
    } finally { $process.Dispose() }
}

# Ask the native catalog reader to establish protected storage ownership. Do
# not parse a configuration file as approval or accept a caller-provided mode.
function Read-ApprovedEntry {
    # Never place elevated native-action requests in the interactive user's
    # writable TEMP directory. Create a protected directory atomically below
    # the machine's protected Program Files parent.
    $parent = [Environment]::GetFolderPath('ProgramFiles')
    $trusted = @('S-1-5-18', 'S-1-5-32-544', 'S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
    $parentItem = Get-Item -LiteralPath $parent -Force
    $parentAcl = Get-Acl -LiteralPath $parent
    $sidType = [Security.Principal.SecurityIdentifier]
    if (($parentItem.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        $parentAcl.GetOwner($sidType).Value -notin $trusted) { throw 'The machine installation parent is untrusted.' }
    $mutation = [Security.AccessControl.FileSystemRights]'Write, Delete, DeleteSubdirectoriesAndFiles, ChangePermissions, TakeOwnership'
    foreach ($rule in $parentAcl.GetAccessRules($true, $true, $sidType)) {
        if ($rule.AccessControlType -eq 'Allow' -and -not ($rule.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
            ($rule.FileSystemRights -band $mutation) -and $rule.IdentityReference.Value -notin $trusted) {
            throw 'The machine installation parent permits untrusted modification.'
        }
    }
    $temporary = Join-Path $parent ('NanaBox-Profile-' + [guid]::NewGuid().ToString('N'))
    $security = [Security.AccessControl.DirectorySecurity]::new()
    $security.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)')
    [IO.FileSystemAclExtensions]::Create([IO.DirectoryInfo]::new($temporary), $security)
    $requestPath = Join-Path $temporary 'request.json'
    $responsePath = Join-Path $temporary 'response.json'
    try {
        @{Action='List'; Root=$RuntimeRoot; ServiceName=$ServiceName} |
            ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $requestPath -Encoding utf8BOM
        Invoke-InstalledProgram $HostExecutable @('--runtime-service-action', $requestPath, $responsePath)
        $catalog = Get-Content -LiteralPath $responsePath -Raw | ConvertFrom-Json
        if ($catalog.Success -ne $true) { throw 'The protected runtime catalog could not be read.' }
        $entries = @($catalog.Machines | Where-Object { [guid]$_.Id -eq $ManagedId })
        if ($entries.Count -ne 1) { throw 'The managed virtual machine must have exactly one protected registration.' }
        $approval = $entries[0].GuestFilesystemApproval
        if ($approval.Access.Enabled -ne $true -or $approval.Revision -le 0 -or
            $UserSid -cnotin @($approval.Access.AuthorizedUserSids)) {
            throw 'This Windows account has no active host approval for the managed virtual machine.'
        }
        return $approval
    } finally {
        # Delete only the two exact temporary files created by this invocation.
        foreach ($file in @($requestPath, $responsePath)) {
            if (Test-Path -LiteralPath $file -PathType Leaf) { Remove-Item -LiteralPath $file -Force }
        }
        try { Remove-Item -LiteralPath $temporary -ErrorAction Stop }
        catch { Write-Warning 'The protected request directory was retained because cleanup failed.' }
    }
}

$namespaceScript = Join-Path $PSScriptRoot 'RegisterGuestFilesystemNamespace.ps1'
$namespaceGuard = $null
if ($ServiceName -ceq 'NanaBox.Runtime') {
    # This sibling is elevated code. Validate its leaf and every ancestor,
    # then deny write/delete sharing until all publication/retirement ends.
    # Never execute a new administrator script from writable source checkout.
    Assert-ProtectedFile $namespaceScript '.ps1'
    $namespaceGuard = [IO.File]::Open($namespaceScript,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
}
try {
if ($Action -eq 'Retire') {
    if (-not $PSBoundParameters.ContainsKey('ProfileId')) { throw 'Retirement requires the existing explicit ProfileId.' }
    if ($namespaceGuard) {
        & $namespaceScript -Action RetireProfile -ManagedId $ManagedId -ProfileId $ProfileId -UserSid $UserSid
    }
    Invoke-InstalledProgram $FrontendExecutable @('--hosted-retire', $ProfileId.ToString('D'))
    [pscustomobject]@{Version=1;Success=$true;ProfileId=$ProfileId.ToString('D');ManagedId=$ManagedId.ToString('D');UserSid=$UserSid;Retired=$true;NamespacePublished=$false;Mounted=$false}
    return
}
$before = Read-ApprovedEntry
# Official WinFsp registration APIs, via the typed native frontend, verify the
# executable/ancestor ACLs and publish a separate pair for this exact account.
# A fresh pair never replaces another profile or stops an existing mount.
try {
    Invoke-InstalledProgram $FrontendExecutable @('--hosted-register', $ProfileId.ToString('D'),
        $ManagedId.ToString('D'), $RuntimeRoot, $ServiceName, $UserSid, $HostExecutable)
} catch {
    # Native registration retains owned half-pairs with closed start gates if
    # publication fails. Always preserve the recovery identifier for the admin.
    throw "Mount profile registration failed. Recovery profile: $($ProfileId.ToString('D')). Retire any owned partial pair through --hosted-retire before retrying."
}
try {
    $after = Read-ApprovedEntry
    if ($before.Revision -ne $after.Revision -or
        ($before.Access | ConvertTo-Json -Depth 8 -Compress) -cne ($after.Access | ConvertTo-Json -Depth 8 -Compress)) {
        throw 'Host approval changed while preparing the mount profile.'
    }
    if ($namespaceGuard) {
        & $namespaceScript -Action PublishProfile -ManagedId $ManagedId -ProfileId $ProfileId -UserSid $UserSid
    }
} catch {
    # The broker independently checks live approval, including during this
    # interval. Retire through the official API; never force-delete busy keys.
    try {
        if ($namespaceGuard) { & $namespaceScript -Action RetireProfile -ManagedId $ManagedId -ProfileId $ProfileId -UserSid $UserSid }
        Invoke-InstalledProgram $FrontendExecutable @('--hosted-retire', $ProfileId.ToString('D'))
    }
    catch { throw "Profile requires administrative retirement: $($ProfileId.ToString('D')). No registry keys were force-deleted." }
    throw
}
[pscustomobject]@{
    Version = 1
    Success = $true
    ProfileId = $ProfileId.ToString('D')
    ManagedId = $ManagedId.ToString('D')
    UserSid = $UserSid
    ApprovalRevision = $after.Revision
    Alias = $after.Access.Alias
    ReadOnly = $after.Access.ReadOnly
    Mounted = $false
    NamespacePublished = [bool]$namespaceGuard
}
} finally { if ($namespaceGuard) { $namespaceGuard.Dispose() } }
