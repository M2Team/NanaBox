$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$installer = Join-Path $repo 'GuestTool\InstallWindowsGuestFilesystem.ps1'
$registerHost = Join-Path $repo 'GuestTool\RegisterHost.ps1'
$validation = Join-Path $env:TEMP ('NanaBoxGuestInstallTest-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $validation | Out-Null
# Runners can expose TEMP through an 8.3 alias. Use the same provider-resolved
# spelling as the installer so command-line quoting and reparse mocks compare
# canonical paths, rather than a short alias with its long-name equivalent.
$validation = (Get-Item -LiteralPath $validation).FullName

class InstallHarnessService {
    [string]$Name
    [string]$Status
    InstallHarnessService([string]$name, [string]$status) { $this.Name = $name; $this.Status = $status }
    [void] WaitForStatus([string]$status, [timespan]$timeout) { $this.Status = $status }
}
class InstallHarnessAcl {
    [string]$Owner
    [object[]]$Rules
    InstallHarnessAcl([string]$owner, [object[]]$rules) { $this.Owner = $owner; $this.Rules = $rules }
    [object] GetOwner([type]$sidType) { return [Security.Principal.SecurityIdentifier]::new($this.Owner) }
    [object[]] GetAccessRules([bool]$includeExplicit, [bool]$includeInherited, [type]$sidType) { return $this.Rules }
}
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class InstallHarnessNative {
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    [return: MarshalAs(UnmanagedType.Bool)] public static extern bool CreateHardLink(string fileName, string existingFileName, IntPtr securityAttributes);
    [DllImport("shell32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern IntPtr CommandLineToArgvW(string commandLine, out int argc);
    [DllImport("kernel32.dll")] public static extern IntPtr LocalFree(IntPtr memory);
}
'@

function global:Get-Service {
    param([string]$Name, [string]$ErrorAction)
    if ($global:HarnessServiceStatuses -and $global:HarnessServiceStatuses.ContainsKey($Name)) {
        return [InstallHarnessService]::new($Name, $global:HarnessServiceStatuses[$Name])
    }
    if ($Name -eq 'NanaBoxGuestTool' -and $global:HarnessToolInstalled) { return [InstallHarnessService]::new($Name, 'Running') }
    if ($Name -eq 'NanaBoxGuestFiles' -and $global:HarnessFilesInstalled) { return [InstallHarnessService]::new($Name, $global:HarnessFilesStatus) }
    return $null
}
function global:Get-ScheduledTask { param([string]$TaskName, [string]$ErrorAction) return $null }
function global:Get-CimInstance {
    param([string]$ClassName, [string]$Filter)
    if ($global:HarnessCimPath) { return [pscustomobject]@{ PathName = $global:HarnessCimPath } }
    return $null
}
function global:Get-Item {
    param([string]$LiteralPath, [switch]$Force)
    $item = Microsoft.PowerShell.Management\Get-Item -LiteralPath $LiteralPath -Force:$Force
    if ($global:HarnessReparsePaths -contains $item.FullName) {
        return [pscustomobject]@{ FullName = $item.FullName; Name = $item.Name; PSIsContainer = $item.PSIsContainer;
            Attributes = ($item.Attributes -bor [IO.FileAttributes]::ReparsePoint); PSProvider = $item.PSProvider }
    }
    return $item
}
function global:Get-Acl {
    param([string]$LiteralPath)
    return [InstallHarnessAcl]::new($global:HarnessOwner, $global:HarnessRules)
}
function global:Set-Acl {
    param([string]$LiteralPath, $AclObject)
    $global:HarnessSetAcl += [pscustomobject]@{
        Path = $LiteralPath
        Sddl = $AclObject.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::All)
    }
}
function global:New-Service {
    param([string]$Name, [string]$BinaryPathName, [string]$StartupType, [string]$DisplayName, [string]$ErrorAction)
    $global:HarnessNewServiceCall = [pscustomobject]@{ Name=$Name; BinaryPathName=$BinaryPathName; StartupType=$StartupType; DisplayName=$DisplayName }
    if (-not $global:HarnessServiceStatuses) { $global:HarnessServiceStatuses = @{} }
    $global:HarnessServiceStatuses[$Name] = 'Stopped'
}
function global:Invoke-CimMethod {
    param($InputObject, [string]$MethodName, [hashtable]$Arguments, [string]$ErrorAction)
    $global:HarnessCimChangeCall = [pscustomobject]@{ MethodName=$MethodName; Arguments=$Arguments }
    if ($null -eq $global:HarnessCimReturnValue) { return $null }
    return [pscustomobject]@{ ReturnValue=[int]$global:HarnessCimReturnValue }
}
function global:Stop-Service {
    param([string]$Name)
    $global:HarnessStops++
    if ($global:HarnessServiceStatuses) { $global:HarnessServiceStatuses[$Name] = 'Stopped' }
}
function global:Start-Service {
    param([string]$Name)
    $global:HarnessStarts++
    $global:HarnessFilesInstalled = $true
    $global:HarnessFilesStatus = 'Running'
    if (-not $global:HarnessServiceStatuses) { $global:HarnessServiceStatuses = @{} }
    $global:HarnessServiceStatuses[$Name] = 'Running'
}
function global:sc.exe {
    $global:HarnessScCalls += ,([string[]]$args)
    $global:LASTEXITCODE = 0
}

function Reset-InstallHarness {
    if (Test-Path -LiteralPath $global:HarnessProgramFiles) {
        Remove-Item -LiteralPath $global:HarnessProgramFiles -Recurse -Force
    }
    $global:HarnessDirectory = Join-Path $global:HarnessProgramFiles 'NanaBox GuestTool'
    New-Item -ItemType Directory -Path $global:HarnessDirectory -Force | Out-Null
    $global:HarnessToolInstalled = $true
    $global:HarnessFilesInstalled = $false
    $global:HarnessFilesStatus = 'Stopped'
    $global:HarnessServiceStatuses = @{ NanaBoxGuestTool = 'Running' }
    $global:HarnessCimPath = $null
    $global:HarnessCimReturnValue = 0
    $global:HarnessCimChangeCall = $null
    $global:HarnessNewServiceCall = $null
    $global:HarnessOwner = 'S-1-5-18'
    $global:HarnessRules = @()
    $global:HarnessReparsePaths = @()
    $global:HarnessSetAcl = @()
    $global:HarnessStops = 0
    $global:HarnessStarts = 0
    $global:HarnessScCalls = @()
}

function Invoke-ExpectedFailure([scriptblock]$Action, [string]$Name) {
    $failed = $false
    try { & $Action } catch { $failed = $true }
    if (-not $failed) { throw "Expected rejection did not occur: $Name" }
}

try {
    $parseErrors = $null
    [System.Management.Automation.Language.Parser]::ParseFile($installer, [ref]$null, [ref]$parseErrors) | Out-Null
    if ($parseErrors.Count) { throw "Installer PowerShell AST parse failed: $($parseErrors -join '; ')" }
    [System.Management.Automation.Language.Parser]::ParseFile($registerHost, [ref]$null, [ref]$parseErrors) | Out-Null
    if ($parseErrors.Count) { throw "RegisterHost AST parse failed: $($parseErrors -join '; ')" }
    $installerAst = [System.Management.Automation.Language.Parser]::ParseFile($installer, [ref]$null, [ref]$parseErrors)
    $registerAst = [System.Management.Automation.Language.Parser]::ParseFile($registerHost, [ref]$null, [ref]$parseErrors)
    $requiredInstallerCommands = @('Get-Service', 'Get-CimInstance', 'Get-Item', 'Get-Acl', 'Set-Acl', 'Stop-Service', 'Start-Service')
    $foundCommands = @($installerAst.FindAll({ param($n) $n -is [System.Management.Automation.Language.CommandAst] }, $true) |
        ForEach-Object { $_.GetCommandName() })
    foreach ($name in $requiredInstallerCommands) { if ($name -notin $foundCommands) { throw "Installer AST lost expected command: $name" } }
    if (-not ($installerAst.Extent.Text.Contains('[IO.FileMode]::CreateNew')) -or
        -not ($installerAst.Extent.Text.Contains('MoveFileEx($staged, $target, 9)'))) {
        throw 'Installer must stage with CreateNew and atomically replace only the target directory entry.'
    }

    $copy = Join-Path $validation 'InstallWindowsGuestFilesystem.ps1'
    $text = [IO.File]::ReadAllText($installer)
    $text = $text.Replace("[Environment]::GetFolderPath('ProgramFiles')", '$env:NANABOX_TEST_PROGRAMFILES')
    [IO.File]::WriteAllText($copy, $text, [Text.UTF8Encoding]::new($false))
    $global:HarnessProgramFiles = Join-Path $validation 'ProgramFiles'
    $env:NANABOX_TEST_PROGRAMFILES = $global:HarnessProgramFiles
    $sourceDir = Join-Path $validation 'source with spaces'
    New-Item -ItemType Directory -Path $sourceDir | Out-Null
    $global:HarnessSource = Join-Path $sourceDir 'nanabox-guest-files.exe'
    [IO.File]::WriteAllBytes($global:HarnessSource, [byte[]](1,2,3,4,5))

    # Default registration is read-only and does not enable write access.
    Reset-InstallHarness
    & $copy -Executable $global:HarnessSource
    $defaultImage = [string]$global:HarnessNewServiceCall.BinaryPathName
    if (-not $global:HarnessNewServiceCall -or $defaultImage -notmatch '-all-roots' -or $defaultImage -match '-allow-write') {
        throw 'Default service image is not all-roots read-only.'
    }
    if ($global:HarnessSetAcl.Count -ne 1 -or
        $global:HarnessSetAcl[0].Sddl -notmatch 'O:BA.*D:P\(A;;FA;;;SY\)\(A;;FA;;;BA\)') {
        throw "Staged guest filesystem binary did not receive the expected SYSTEM/Administrators ACL: $($global:HarnessSetAcl | ConvertTo-Json -Compress)"
    }

    # Explicit export path and write mode preserve native command-line quoting.
    Reset-InstallHarness
    $exportRoot = Join-Path $validation 'export root with spaces'
    New-Item -ItemType Directory -Path $exportRoot | Out-Null
    & $copy -Executable $global:HarnessSource -ExportRoot $exportRoot -AllowWrite
    $writeImage = [string]$global:HarnessNewServiceCall.BinaryPathName
    $expectedImage = '"' + (Join-Path $global:HarnessDirectory 'nanabox-guest-files.exe') + '" -service -root "' + $exportRoot + '" -allow-write'
    if ($writeImage -cne $expectedImage -or $global:HarnessNewServiceCall.StartupType -ne 'Automatic') { throw "Unexpected native service command line: $writeImage" }

    # Existing service updates use structured WMI arguments; failed Change results never start it.
    Reset-InstallHarness
    $target = Join-Path $global:HarnessDirectory 'nanabox-guest-files.exe'
    [IO.File]::WriteAllBytes($target,[byte[]](1,1))
    $global:HarnessFilesInstalled = $true
    $global:HarnessServiceStatuses['NanaBoxGuestFiles'] = 'Stopped'
    $global:HarnessCimPath = '"' + $target + '" -service -all-roots'
    & $copy -Executable $global:HarnessSource -ExportRoot $exportRoot -AllowWrite
    if ($global:HarnessCimChangeCall.MethodName -ne 'Change' -or
        $global:HarnessCimChangeCall.Arguments.PathName -cne $expectedImage -or
        $global:HarnessCimChangeCall.Arguments.StartMode -ne 'Automatic') { throw 'Existing service did not receive the structured PathName/StartMode update.' }
    foreach ($returnCode in @(5,$null)) {
        Reset-InstallHarness
        $target = Join-Path $global:HarnessDirectory 'nanabox-guest-files.exe'
        [IO.File]::WriteAllBytes($target,[byte[]](1,1))
        $global:HarnessFilesInstalled = $true
        $global:HarnessServiceStatuses['NanaBoxGuestFiles'] = 'Stopped'
        $global:HarnessCimPath = '"' + $target + '" -service -all-roots'
        $global:HarnessCimReturnValue = $returnCode
        Invoke-ExpectedFailure { & $copy -Executable $global:HarnessSource } "Change return $returnCode"
        if ($global:HarnessStarts) { throw "Service started after failed Change return $returnCode." }
    }

    # A service name owned by another executable is refused before mutation.
    Reset-InstallHarness
    $global:HarnessFilesInstalled = $true
    $global:HarnessCimPath = '"C:\Foreign\service.exe" -service'
    Invoke-ExpectedFailure { & $copy -Executable $global:HarnessSource } 'foreign service executable'
    if ($global:HarnessScCalls.Count -or $global:HarnessStarts -or $global:HarnessStops) { throw 'Foreign service rejection happened after service mutation.' }

    # Reject untrusted ownership, mutability, and reparse-point service directories.
    Reset-InstallHarness
    $global:HarnessOwner = 'S-1-5-21-11-22-33-1001'
    Invoke-ExpectedFailure { & $copy -Executable $global:HarnessSource } 'untrusted owner'
    Reset-InstallHarness
    $global:HarnessRules = @([pscustomobject]@{ AccessControlType = 'Allow'; FileSystemRights = [Security.AccessControl.FileSystemRights]'Write'; IdentityReference = [pscustomobject]@{ Value = 'S-1-5-21-11-22-33-1001' } })
    Invoke-ExpectedFailure { & $copy -Executable $global:HarnessSource } 'untrusted directory ACL'
    Reset-InstallHarness
    $global:HarnessReparsePaths = @($global:HarnessDirectory)
    Invoke-ExpectedFailure { & $copy -Executable $global:HarnessSource } 'reparse service directory'

    # Reject reparse source, target, and ExportRoot paths.
    Reset-InstallHarness
    $global:HarnessReparsePaths = @($global:HarnessSource)
    Invoke-ExpectedFailure { & $copy -Executable $global:HarnessSource } 'reparse source'
    Reset-InstallHarness
    $target = Join-Path $global:HarnessDirectory 'nanabox-guest-files.exe'
    [IO.File]::WriteAllBytes($target, [byte[]](9,9,9))
    $global:HarnessReparsePaths = @($target)
    Invoke-ExpectedFailure { & $copy -Executable $global:HarnessSource } 'reparse target'
    Reset-InstallHarness
    $exportRoot = Join-Path $validation 'reparse export'
    New-Item -ItemType Directory -Path $exportRoot | Out-Null
    $global:HarnessReparsePaths = @($exportRoot)
    Invoke-ExpectedFailure { & $copy -Executable $global:HarnessSource -ExportRoot $exportRoot } 'reparse export root'

    # Replacing a hard-linked target changes only the target name, never another link.
    Reset-InstallHarness
    $target = Join-Path $global:HarnessDirectory 'nanabox-guest-files.exe'
    $sentinel = Join-Path $validation 'non-target-hardlink.txt'
    [IO.File]::WriteAllText($sentinel, 'preserve-this-file')
    if (-not [InstallHarnessNative]::CreateHardLink($target, $sentinel, [IntPtr]::Zero)) {
        throw 'Could not create the private hard-link fixture.'
    }
    $global:HarnessFilesInstalled = $true
    $global:HarnessCimPath = '"' + $target + '" -service -all-roots'
    & $copy -Executable $global:HarnessSource
    if ([IO.File]::ReadAllText($sentinel) -cne 'preserve-this-file') { throw 'Atomic target replacement overwrote a non-target hard link.' }
    if ([Convert]::ToBase64String([IO.File]::ReadAllBytes($target)) -cne [Convert]::ToBase64String([IO.File]::ReadAllBytes($global:HarnessSource))) {
        throw 'The service target was not replaced by the staged source.'
    }

    # Exercise the integrated Windows guest installer only from transformed private copies.
    $hostInstaller = Join-Path $repo 'GuestTool\InstallWindowsGuest.ps1'
    $hostAst = [System.Management.Automation.Language.Parser]::ParseFile($hostInstaller, [ref]$null, [ref]$parseErrors)
    if ($parseErrors.Count) { throw "Windows guest installer AST parse failed: $($parseErrors -join '; ')" }
    $hostCopy = Join-Path $validation 'InstallWindowsGuest.ps1'
    $hostText = [IO.File]::ReadAllText($hostInstaller)
    $hostText = $hostText.Replace('& $NativeExecutable --self-test', '$global:HarnessSelfTests++; $global:LASTEXITCODE = 0')
    $handoffCall = "& (Join-Path `$PSScriptRoot 'InstallWindowsGuestFilesystem.ps1') -Executable `$FilesystemExecutable -AllowWrite:`$AllowGuestFilesystemWrite"
    if (-not $hostText.Contains($handoffCall)) { throw 'Could not locate filesystem installer handoff in the host installer.' }
    $handoffStub = '$global:HarnessFilesystemHandoff = [pscustomobject]@{ Executable = $FilesystemExecutable; AllowWrite = [bool]$AllowGuestFilesystemWrite; ServicesRunning = ($global:HarnessServiceStatuses[''NanaBoxGuestTool''] -eq ''Running'' -and $global:HarnessServiceStatuses[''NanaBoxGuestNetwork''] -eq ''Running'') }'
    $hostText = $hostText.Replace($handoffCall, $handoffStub)
    $hostText = $hostText.Replace('$env:ProgramFiles', '$env:NANABOX_TEST_PROGRAMFILES')
    [IO.File]::WriteAllText($hostCopy, $hostText, [Text.UTF8Encoding]::new($false))
    [IO.File]::WriteAllText((Join-Path $validation 'InstallWindowsGuestFilesystem.ps1'), 'mock placeholder')
    $nativeSource = Join-Path $validation 'nanabox-guest-tool.exe'
    [IO.File]::WriteAllBytes($nativeSource, [byte[]](4,3,2,1))
    Reset-InstallHarness
    $global:HarnessServiceStatuses = @{ NanaBoxGuestTool = 'Stopped'; NanaBoxGuestNetwork = 'Stopped' }
    $global:HarnessFilesystemHandoff = $null
    $global:HarnessSelfTests = 0
    Invoke-ExpectedFailure { & $hostCopy -NativeExecutable $nativeSource -AllowGuestFilesystemWrite } 'write option without filesystem enable'
    if ($global:HarnessSelfTests -or $global:HarnessScCalls.Count) { throw 'Disabled filesystem option reached service operations.' }
    & $hostCopy -NativeExecutable $nativeSource -EnableGuestFilesystem -FilesystemExecutable $global:HarnessSource -AllowGuestFilesystemWrite
    if ($global:HarnessSelfTests -ne 1 -or -not $global:HarnessFilesystemHandoff -or
        $global:HarnessFilesystemHandoff.Executable -cne $global:HarnessSource -or
        -not $global:HarnessFilesystemHandoff.AllowWrite -or -not $global:HarnessFilesystemHandoff.ServicesRunning) {
        throw 'Integrated guest installer did not validate and hand off the filesystem options after core service startup.'
    }
    Remove-Item -LiteralPath (Join-Path $validation 'InstallWindowsGuestFilesystem.ps1') -Force
    Reset-InstallHarness
    $global:HarnessServiceStatuses = @{ NanaBoxGuestTool = 'Stopped'; NanaBoxGuestNetwork = 'Stopped' }
    $global:HarnessSelfTests = 0
    Invoke-ExpectedFailure { & $hostCopy -NativeExecutable $nativeSource -EnableGuestFilesystem -FilesystemExecutable $global:HarnessSource } 'missing filesystem installer'
    if ($global:HarnessSelfTests -or $global:HarnessScCalls.Count) { throw 'Integrated installer changed core services before rejecting a missing filesystem installer.' }
    [IO.File]::WriteAllText((Join-Path $validation 'InstallWindowsGuestFilesystem.ps1'), 'mock placeholder')
    Reset-InstallHarness
    $global:HarnessServiceStatuses = @{ NanaBoxGuestTool = 'Stopped'; NanaBoxGuestNetwork = 'Stopped' }
    $global:HarnessSelfTests = 0
    $global:HarnessFilesystemHandoff = $null
    $global:HarnessReparsePaths = @($global:HarnessSource)
    Invoke-ExpectedFailure { & $hostCopy -NativeExecutable $nativeSource -EnableGuestFilesystem -FilesystemExecutable $global:HarnessSource } 'integrated reparse executable'
    if ($global:HarnessSelfTests -or $global:HarnessScCalls.Count) { throw 'Integrated installer mutated core services before rejecting a reparse executable.' }

    # Uninstaller checks only the filesystem service and its protected binary, preserving export data.
    $uninstall = Join-Path $repo 'GuestTool\UninstallWindowsGuest.ps1'
    $uninstallAst = [System.Management.Automation.Language.Parser]::ParseFile($uninstall, [ref]$null, [ref]$parseErrors)
    if ($parseErrors.Count) { throw "Guest uninstaller AST parse failed: $($parseErrors -join '; ')" }
    $uninstallCopy = Join-Path $validation 'UninstallWindowsGuest.ps1'
    $uninstallText = [IO.File]::ReadAllText($uninstall).Replace("[Environment]::GetFolderPath('ProgramFiles')", '$env:NANABOX_TEST_PROGRAMFILES').Replace('$env:ProgramFiles', '$env:NANABOX_TEST_PROGRAMFILES')
    [IO.File]::WriteAllText($uninstallCopy, $uninstallText, [Text.UTF8Encoding]::new($false))
    Reset-InstallHarness
    $global:HarnessDirectory = Join-Path $global:HarnessProgramFiles 'NanaBox GuestTool'
    New-Item -ItemType Directory -Path $global:HarnessDirectory -Force | Out-Null
    $target = Join-Path $global:HarnessDirectory 'nanabox-guest-files.exe'
    [IO.File]::WriteAllBytes($target, [byte[]](7,7,7))
    $global:HarnessServiceStatuses = @{ NanaBoxGuestFiles = 'Running' }
    $global:HarnessCimPath = '"' + $target + '" -service -all-roots'
    $exportSentinel = Join-Path $validation 'export-must-remain.txt'
    [IO.File]::WriteAllText($exportSentinel, 'preserve')
    & $uninstallCopy
    if (Test-Path -LiteralPath $target) { throw 'Guest filesystem uninstaller did not remove its binary.' }
    if ([IO.File]::ReadAllText($exportSentinel) -cne 'preserve') { throw 'Guest filesystem uninstaller touched export data.' }
    if (-not ($global:HarnessScCalls | Where-Object { $_[0] -eq 'delete' -and $_ -contains 'NanaBoxGuestFiles' })) {
        throw 'Guest filesystem service deletion was not requested through the mock.'
    }
    Reset-InstallHarness
    $global:HarnessDirectory = Join-Path $global:HarnessProgramFiles 'NanaBox GuestTool'
    New-Item -ItemType Directory -Path $global:HarnessDirectory -Force | Out-Null
    $target = Join-Path $global:HarnessDirectory 'nanabox-guest-files.exe'
    [IO.File]::WriteAllBytes($target, [byte[]](8,8,8))
    $global:HarnessServiceStatuses = @{ NanaBoxGuestFiles = 'Running' }
    $global:HarnessCimPath = '"C:\Foreign\service.exe" -service'
    Invoke-ExpectedFailure { & $uninstallCopy } 'foreign service uninstall refusal'
    if ($global:HarnessStops -or $global:HarnessScCalls.Count -or -not (Test-Path -LiteralPath $target)) {
        throw 'Uninstaller mutated or stopped a foreign service before rejecting it.'
    }
    foreach ($case in @('untrusted-owner', 'untrusted-acl', 'reparse-directory', 'reparse-binary')) {
        Reset-InstallHarness
        $global:HarnessDirectory = Join-Path $global:HarnessProgramFiles 'NanaBox GuestTool'
        New-Item -ItemType Directory -Path $global:HarnessDirectory -Force | Out-Null
        $target = Join-Path $global:HarnessDirectory 'nanabox-guest-files.exe'
        [IO.File]::WriteAllBytes($target, [byte[]](6,6,6))
        $global:HarnessServiceStatuses = @{ NanaBoxGuestFiles = 'Running' }
        $global:HarnessCimPath = '"' + $target + '" -service -all-roots'
        if ($case -eq 'untrusted-owner') { $global:HarnessOwner = 'S-1-5-21-11-22-33-1001' }
        if ($case -eq 'untrusted-acl') {
            $global:HarnessRules = @([pscustomobject]@{ AccessControlType = 'Allow'; FileSystemRights = [Security.AccessControl.FileSystemRights]'Delete'; IdentityReference = [pscustomobject]@{ Value = 'S-1-5-21-11-22-33-1001' } })
        }
        if ($case -eq 'reparse-directory') { $global:HarnessReparsePaths = @($global:HarnessDirectory) }
        if ($case -eq 'reparse-binary') { $global:HarnessReparsePaths = @($target) }
        Invoke-ExpectedFailure { & $uninstallCopy } "uninstaller $case"
        if ($global:HarnessStops -or $global:HarnessScCalls.Count -or -not (Test-Path -LiteralPath $target)) {
            throw "Uninstaller mutated service or binary before rejecting $case."
        }
    }

    # Validate CommandLineToArgvW quoting independently, including embedded quotes and trailing slashes.
    $quoteFunction = $installerAst.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'ConvertTo-NativeArgument' }, $true)
    . ([scriptblock]::Create($quoteFunction.Extent.Text))
    foreach ($value in @('C:\path with spaces\', 'quote"inside', 'trailing\\')) {
        $quoted = ConvertTo-NativeArgument $value
        $count = 0
        # CommandLineToArgvW treats argv[0] specially; prefix a dummy executable
        # so the tested value is parsed with the normal argument rules.
        $argv = [InstallHarnessNative]::CommandLineToArgvW('helper.exe ' + $quoted, [ref]$count)
        try {
            $roundTrip = [Runtime.InteropServices.Marshal]::PtrToStringUni([Runtime.InteropServices.Marshal]::ReadIntPtr($argv, [IntPtr]::Size))
            if ($count -ne 2 -or $roundTrip -cne $value) { throw "Native argument quoting failed for '$value' => $quoted => '$roundTrip'." }
        } finally { [void][InstallHarnessNative]::LocalFree($argv) }
    }

    # Mock all registry-provider calls while checking the static host service GUID inventory.
    $global:HarnessRegistryWrites = @()
    $global:HarnessForeignGuid = $null
    function global:Test-Path { param([string]$LiteralPath) return ($global:HarnessForeignGuid -and $LiteralPath.EndsWith($global:HarnessForeignGuid, [StringComparison]::OrdinalIgnoreCase)) }
    function global:Get-ItemProperty { param([string]$LiteralPath, [string]$Name, [string]$ErrorAction) return [pscustomobject]@{ ElementName = 'Foreign service' } }
    function global:New-Item { param([string]$Path, [switch]$Force) $global:HarnessRegistryWrites += "key:$Path"; return $null }
    function global:New-ItemProperty { param([string]$Path, [string]$Name, [string]$Value, [string]$PropertyType, [switch]$Force) $global:HarnessRegistryWrites += "value:${Path}:$Value" }
    & $registerHost
    $registered = @($global:HarnessRegistryWrites | Where-Object { $_ -like 'value:*' })
    if ($registered.Count -ne 7) { throw "Expected seven mocked service registrations, got $($registered.Count)." }
    $registeredKeys = @($global:HarnessRegistryWrites | Where-Object { $_ -like 'key:*' })
    if ($registeredKeys.Count -ne 7) { throw "Expected seven mocked service keys, got $($registeredKeys.Count)." }
    $guids = @([regex]::Matches($registerAst.Extent.Text, '\{[0-9a-fA-F-]{36}\}') | ForEach-Object Value)
    if (@($guids | Sort-Object -Unique).Count -ne 7) { throw 'RegisterHost GUIDs are not seven unique static identifiers.' }
    if ($guids -notcontains '{00006b43-facb-11e6-bd58-64006a7986d3}') { throw 'RegisterHost is missing the guest filesystem write service GUID.' }
    foreach ($foreignGuid in $guids) {
        $global:HarnessRegistryWrites = @()
        $global:HarnessForeignGuid = $foreignGuid
        Invoke-ExpectedFailure { & $registerHost } "foreign host service GUID $foreignGuid"
        if ($global:HarnessRegistryWrites.Count) { throw "RegisterHost wrote registry entries after detecting foreign GUID $foreignGuid." }
    }

    'PASS: AST, mocked Windows install/uninstall integration, RO/RW image arguments, export-root quoting, foreign-service refusal, owner/ACL/reparse guards, CreateNew/atomic hard-link replacement, and mocked host GUID registration.'
} finally {
    Remove-Item Env:\NANABOX_TEST_PROGRAMFILES -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $validation -Recurse -Force -ErrorAction SilentlyContinue
}
