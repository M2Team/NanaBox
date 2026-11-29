#Requires -Version 7.0
#Requires -RunAsAdministrator
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][ValidateNotNullOrEmpty()][string]$Executable,
    [string]$OutputDirectory = (Join-Path $env:TEMP 'NanaBox.RuntimeStorageTrust')
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$Executable = (Resolve-Path -LiteralPath $Executable -ErrorAction Stop).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$runDirectory = Join-Path $OutputDirectory ('StorageTrust-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path (Join-Path $runDirectory 'Requests'),(Join-Path $runDirectory 'Results') -Force | Out-Null
$requestDirectory = Join-Path $runDirectory 'Requests'
$resultDirectory = Join-Path $runDirectory 'Results'
$reportPath = Join-Path $runDirectory 'storage-trust-report.json'
$serviceName = $null
$serviceInstalled = $false
$results = [Collections.Generic.List[object]]::new()

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class NanaBoxRuntimeTrustTestNative {
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    public static extern bool CreateHardLink(string fileName, string existingFileName, IntPtr securityAttributes);
}
'@

function Write-Audit([string]$Message) {
    Add-Content -LiteralPath (Join-Path $runDirectory 'runtime-storage-trust.log') -Value ('{0:o} {1}' -f [DateTime]::UtcNow,$Message) -Encoding UTF8
}
function Invoke-Action([string]$Action,[string]$Root,[hashtable]$Extra=@{},[switch]$AllowFailure) {
    $requestPath = Join-Path $requestDirectory ($Action + '-' + [guid]::NewGuid().ToString('N') + '.json')
    $resultPath = Join-Path $resultDirectory ([IO.Path]::GetFileNameWithoutExtension($requestPath) + '.json')
    $request = @{ Action=$Action; Root=$Root; ServiceName=$script:serviceName }
    foreach ($key in $Extra.Keys) { $request[$key] = $Extra[$key] }
    [IO.File]::WriteAllText($requestPath,($request | ConvertTo-Json -Depth 20 -Compress),[Text.UTF8Encoding]::new($true))
    $startInfo = [Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $Executable
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    $startInfo.ArgumentList.Add('--runtime-service-action')
    $startInfo.ArgumentList.Add($requestPath)
    $startInfo.ArgumentList.Add($resultPath)
    $process = [Diagnostics.Process]::Start($startInfo)
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    $timeout = if ($Action -eq 'RemoveService') { 720000 } else { 90000 }
    if (-not $process.WaitForExit($timeout)) { $process.Kill(); throw "$Action timed out after $timeout ms." }
    $exitCode = $process.ExitCode
    $nativeOutput = @($stdout.GetAwaiter().GetResult(),$stderr.GetAwaiter().GetResult()) | Where-Object { $_ }
    if ($nativeOutput) { Write-Audit "Action $Action exit=$exitCode output=$($nativeOutput -join ' | ')" }
    if (-not (Test-Path -LiteralPath $resultPath -PathType Leaf)) { throw "Action $Action omitted its result artifact (exit $exitCode)." }
    $result = Get-Content -LiteralPath $resultPath -Raw | ConvertFrom-Json -ErrorAction Stop
    if (($exitCode -ne 0 -or $result.Success -eq $false) -and -not $AllowFailure) {
        throw "$Action failed (exit=$exitCode HRESULT=$($result.HResult)): $($result.Message)"
    }
    return $result
}
function Wait-Service([string]$Name,[string]$Expected,[int]$Seconds=60) {
    $deadline = [DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        $service = Get-Service -Name $Name -ErrorAction SilentlyContinue
        $state = if ($service) { [string]$service.Status } else { 'Absent' }
        if ($state -eq $Expected) { return $service }
        Start-Sleep -Milliseconds 250
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Test service $Name did not reach $Expected (last state=$state)."
}
function Set-DirectorySddl([string]$Path,[string]$Owner,[switch]$AllowUsers) {
    $rules = '(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)'
    if ($AllowUsers) { $rules += '(A;OICI;GA;;;BU)' }
    $acl = [Security.AccessControl.DirectorySecurity]::new()
    $acl.SetSecurityDescriptorSddlForm("O:${Owner}G:BAD:P$rules")
    Set-Acl -LiteralPath $Path -AclObject $acl
}
function Set-FileSddl([string]$Path) {
    $acl = [Security.AccessControl.FileSecurity]::new()
    $acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)')
    Set-Acl -LiteralPath $Path -AclObject $acl
}
function Get-StorageSnapshot([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    $acl = Get-Acl -LiteralPath $Path
    $snapshot = [ordered]@{
        Exists = $true
        Attributes = [string]$item.Attributes
        Owner = $acl.GetOwner([Security.Principal.SecurityIdentifier]).Value
        Sddl = $acl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::All)
        Files = @()
    }
    if ($item.PSIsContainer -and -not ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        $snapshot.Files = @(Get-ChildItem -LiteralPath $Path -Force -File | Sort-Object Name | ForEach-Object {
            [ordered]@{ Name=$_.Name; Hash=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash;
                Attributes=[string]$_.Attributes; Sddl=(Get-Acl -LiteralPath $_.FullName).GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::All) }
        })
    }
    return ($snapshot | ConvertTo-Json -Depth 10 -Compress)
}
function Assert-Unchanged([string]$Path,[string]$Before,[string]$Label) {
    $after = Get-StorageSnapshot $Path
    if ($after -cne $Before) { throw "$Label changed protected storage while rejecting the request." }
}
function New-TrustedTestRoot([string]$Path,[switch]$AllowUsers) {
    New-Item -ItemType Directory -Path $Path -Force | Out-Null
    Set-DirectorySddl $Path 'BA' -AllowUsers:$AllowUsers
}
function Assert-InstallRejected([string]$Name,[string]$Root,[string]$Snapshot,[string]$ExpectedText) {
    $script:serviceName = $Name
    $result = Invoke-Action 'Install' $Root -AllowFailure
    if ($result.Success -ne $false -or $result.Message -notmatch [regex]::Escape($ExpectedText)) {
        throw "Install $Name did not reject as expected: $($result.Message)"
    }
    if (Get-Service -Name $Name -ErrorAction SilentlyContinue) { throw "Rejected Install $Name registered an SCM service." }
    if ($Snapshot) { Assert-Unchanged $Root $Snapshot $Name }
    $results.Add([pscustomobject]@{ Test=$Name; Outcome='rejected'; Message=$result.Message })
}
function New-HardLink([string]$Link,[string]$Existing) {
    if (-not [NanaBoxRuntimeTrustTestNative]::CreateHardLink($Link,$Existing,[IntPtr]::Zero)) {
        throw "Could not create a private hardlink fixture for $Link."
    }
}
function Get-ServiceFingerprint([string]$Name) {
    $service = Get-CimInstance -ClassName Win32_Service -Filter "Name='$Name'"
    if (-not $service) { throw "Could not query owned test service $Name." }
    $security = & "$env:WINDIR\System32\sc.exe" sdshow $Name 2>&1
    if ($LASTEXITCODE -ne 0) { throw "Could not query the security descriptor for test service $Name." }
    return ([ordered]@{ Name=$service.Name; PathName=$service.PathName; StartName=$service.StartName;
        ServiceType=$service.ServiceType; StartMode=$service.StartMode; SecurityDescriptor=($security -join '').Trim() } | ConvertTo-Json -Compress)
}
function New-TestScmService([string]$Name,[string]$BinaryPath,[string]$Account='LocalSystem',[switch]$SharedProcess) {
    $scArguments = @('create',$Name,'binPath=',$BinaryPath,'start=','demand')
    if ($SharedProcess) { $scArguments += @('type=','share') }
    if ($Account -ne 'LocalSystem') { $scArguments += @('obj=',$Account,'password=','') }
    & "$env:WINDIR\System32\sc.exe" @scArguments | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "Could not create isolated test-only SCM fixture $Name." }
    $null = Wait-Service $Name 'Stopped' 30
}
function Set-TestScmBinaryPath([string]$Name,[string]$BinaryPath) {
    & "$env:WINDIR\System32\sc.exe" config $Name "binPath= $BinaryPath" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "Could not update isolated test-only SCM fixture $Name." }
}
function Assert-ForeignServiceRejected([string]$Name,[string]$Root,[string]$BinaryPath,[string]$ExpectedMessage,
    [string]$Account='LocalSystem',[switch]$SharedProcess,[string]$BinaryForSnapshot) {
    New-TestScmService $Name $BinaryPath $Account -SharedProcess:$SharedProcess
    $serviceBefore = Get-ServiceFingerprint $Name
    $binaryBefore = if ($BinaryForSnapshot) { Get-StorageSnapshot $BinaryForSnapshot } else { $null }
    $script:serviceName = $Name
    $result = Invoke-Action 'Install' $Root -AllowFailure
    if ($result.Success -ne $false -or $result.Message -notmatch [regex]::Escape($ExpectedMessage)) {
        throw "Foreign SCM fixture $Name was not rejected as expected: $($result.Message)"
    }
    if (Test-Path -LiteralPath $Root) { throw "Foreign SCM rejection created runtime storage: $Root" }
    if ((Get-ServiceFingerprint $Name) -cne $serviceBefore) { throw "Foreign SCM rejection changed registration/config/ACL for $Name." }
    if ($BinaryForSnapshot) { Assert-Unchanged $BinaryForSnapshot $binaryBefore "Foreign service binary $Name" }
    $removeResult = Invoke-Action 'RemoveService' $Root -AllowFailure
    if ($removeResult.Success -ne $false -or $removeResult.Message -notmatch [regex]::Escape($ExpectedMessage)) {
        throw "RemoveService did not reject foreign SCM fixture ${Name}: $($removeResult.Message)"
    }
    if ((Get-ServiceFingerprint $Name) -cne $serviceBefore) { throw "Rejected RemoveService changed registration/config/ACL for $Name." }
    if ($BinaryForSnapshot) { Assert-Unchanged $BinaryForSnapshot $binaryBefore "Foreign service binary after RemoveService $Name" }
    $results.Add([pscustomobject]@{ Test="foreign-scm-$Name"; Outcome='Install-and-Remove-rejected'; RegistrationUnchanged=$true; BinaryUnchanged=[bool]$BinaryForSnapshot })
    & "$env:WINDIR\System32\sc.exe" delete $Name | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "Could not remove isolated test-only SCM fixture $Name." }
    $null = Wait-Service $Name 'Absent' 30
}

try {
    # Invalid owner and ACL probes run before any SCM installation.
    $cases = Join-Path $runDirectory 'Rejected'
    New-Item -ItemType Directory -Path $cases | Out-Null
    $ownerRoot = Join-Path $cases 'UntrustedOwner'
    New-Item -ItemType Directory -Path $ownerRoot | Out-Null
    Set-DirectorySddl $ownerRoot 'S-1-5-32-545'
    [IO.File]::WriteAllText((Join-Path $ownerRoot 'sentinel.txt'),'owner-sentinel')
    $ownerBefore = Get-StorageSnapshot $ownerRoot
    Assert-InstallRejected ('NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')) $ownerRoot $ownerBefore 'protected Administrators/SYSTEM owner'

    $usersRoot = Join-Path $cases 'UsersAcl'
    New-TrustedTestRoot $usersRoot -AllowUsers
    [IO.File]::WriteAllText((Join-Path $usersRoot 'sentinel.txt'),'acl-sentinel')
    $usersBefore = Get-StorageSnapshot $usersRoot
    Assert-InstallRejected ('NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')) $usersRoot $usersBefore 'grants access outside Administrators/SYSTEM'

    $reparseTarget = Join-Path $cases 'ReparseTarget'
    New-TrustedTestRoot $reparseTarget
    [IO.File]::WriteAllText((Join-Path $reparseTarget 'sentinel.txt'),'reparse-target')
    $reparseBefore = Get-StorageSnapshot $reparseTarget
    $reparseRoot = Join-Path $cases 'ReparseRoot'
    New-Item -ItemType Junction -Path $reparseRoot -Target $reparseTarget | Out-Null
    Assert-InstallRejected ('NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')) $reparseRoot $null 'reparse'
    if (-not ((Get-Item -LiteralPath $reparseRoot -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Rejected root reparse point was changed.' }
    Assert-Unchanged $reparseTarget $reparseBefore 'Reparse target'
    $results.Add([pscustomobject]@{ Test='reparse-root'; Outcome='rejected'; TargetUnchanged=$true })

    foreach ($artifact in @('service.json','catalog.json')) {
        $root = Join-Path $cases ('Hardlink-' + [IO.Path]::GetFileNameWithoutExtension($artifact))
        $hardlinkServiceName = 'NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')
        New-TrustedTestRoot $root
        $marker = Join-Path $root 'service.json'
        [IO.File]::WriteAllText($marker,(@{Version=1;ServiceName=$hardlinkServiceName} | ConvertTo-Json -Compress),[Text.UTF8Encoding]::new($false))
        Set-FileSddl $marker
        if ($artifact -eq 'catalog.json') {
            [IO.File]::WriteAllText((Join-Path $root 'catalog.json'),'{}',[Text.UTF8Encoding]::new($false))
            Set-FileSddl (Join-Path $root 'catalog.json')
        }
        $linkedPath = Join-Path $root $artifact
        $sentinel = Join-Path $cases ($artifact + '.hardlink-source')
        $bytes = if ($artifact -eq 'service.json') { [IO.File]::ReadAllBytes($marker) } else { [IO.File]::ReadAllBytes($linkedPath) }
        [IO.File]::WriteAllBytes($sentinel,$bytes)
        Set-FileSddl $sentinel
        Remove-Item -LiteralPath $linkedPath -Force
        New-HardLink $linkedPath $sentinel
        $before = Get-StorageSnapshot $root
        $sentinelBefore = Get-StorageSnapshot $sentinel
        Assert-InstallRejected $hardlinkServiceName $root $before 'hard links'
        Assert-Unchanged $sentinel $sentinelBefore "$artifact hardlink source"
        $results.Add([pscustomobject]@{ Test="hardlink-$artifact"; Outcome='rejected'; TargetUnchanged=$true })
    }

    # Conflicting same-name SCM registrations are rejected before Store.Initialize.
    $foreignDirectory = Join-Path $runDirectory 'ForeignImage'
    New-Item -ItemType Directory -Path $foreignDirectory | Out-Null
    $foreignBinary = Join-Path $foreignDirectory 'NanaBox.exe'
    [IO.File]::WriteAllBytes($foreignBinary,[byte[]](0x4e,0x42,0x58,0x00))
    Set-FileSddl $foreignBinary
    $foreignRoot = Join-Path $cases 'ForeignServiceRoot'
    $foreignName = 'NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')
    $foreignImage = '"' + $foreignBinary + '" --runtime-service "' + $foreignRoot + '" ' + $foreignName
    Assert-ForeignServiceRejected $foreignName $foreignRoot $foreignImage 'executable is outside this installation' -BinaryForSnapshot $foreignBinary

    $argumentRoot = Join-Path $cases 'WrongArgumentsRoot'
    $argumentName = 'NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')
    $argumentImage = '"' + $foreignBinary + '" --runtime-service "' + $argumentRoot + '" ' + $argumentName + ' --unexpected'
    Assert-ForeignServiceRejected $argumentName $argumentRoot $argumentImage 'does not belong to this installation' -BinaryForSnapshot $foreignBinary

    $accountRoot = Join-Path $cases 'WrongAccountRoot'
    $accountName = 'NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')
    $accountImage = '"' + $foreignBinary + '" --runtime-service "' + $accountRoot + '" ' + $accountName
    Assert-ForeignServiceRejected $accountName $accountRoot $accountImage 'different service registration' -Account 'NT AUTHORITY\LocalService' -BinaryForSnapshot $foreignBinary

    $typeRoot = Join-Path $cases 'WrongTypeRoot'
    $typeName = 'NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')
    $typeImage = '"' + $foreignBinary + '" --runtime-service "' + $typeRoot + '" ' + $typeName
    Assert-ForeignServiceRejected $typeName $typeRoot $typeImage 'different service registration' -SharedProcess -BinaryForSnapshot $foreignBinary

    # Positive isolated service path: installer creates the protected root; no VM is registered or launched.
    $serviceName = 'NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')
    $protectedRoot = Join-Path $runDirectory 'Protected'
    $install = Invoke-Action 'Install' $protectedRoot
    $serviceInstalled = $true
    $null = Wait-Service $serviceName 'Running'
    if (-not (Test-Path -LiteralPath $protectedRoot -PathType Container)) { throw 'Install did not create the protected root.' }
    $rootAcl = Get-Acl -LiteralPath $protectedRoot
    $rootOwner = $rootAcl.GetOwner([Security.Principal.SecurityIdentifier]).Value
    if ($rootOwner -notin @('S-1-5-18','S-1-5-32-544') -or -not $rootAcl.AreAccessRulesProtected) {
        throw 'Installed service root lacks a trusted owner or protected DACL.'
    }
    $rootSddl = $rootAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::All)
    $trustees = @([regex]::Matches($rootSddl,'\(A;[^;]*;[^;]*;;;([^)]*)\)') | ForEach-Object { $_.Groups[1].Value })
    if (@($trustees | Sort-Object -Unique).Count -ne 2 -or 'SY' -notin $trustees -or 'BA' -notin $trustees) {
        throw "Installed service root grants an unexpected principal: $rootSddl"
    }
    $listed = Invoke-Action 'List' $protectedRoot
    if ($null -eq $listed.Machines -or @($listed.Machines).Count -ne 0) { throw 'Fresh service List was not empty.' }
    $markerBeforeUpgrade = Get-StorageSnapshot (Join-Path $protectedRoot 'service.json')
    $catalogBeforeUpgrade = Get-StorageSnapshot (Join-Path $protectedRoot 'catalog.json')
    Invoke-Action 'Install' $protectedRoot | Out-Null
    $null = Wait-Service $serviceName 'Running'
    Assert-Unchanged (Join-Path $protectedRoot 'service.json') $markerBeforeUpgrade 'service marker after Install upgrade'
    Assert-Unchanged (Join-Path $protectedRoot 'catalog.json') $catalogBeforeUpgrade 'catalog after Install upgrade'
    $results.Add([pscustomobject]@{ Test='trusted-install-upgrade-list'; Outcome='passed'; Owner=$rootOwner; DaclProtected=$true; Machines=0 })

    # A worker log hardlink is rejected before CreateProcess; this deliberately never starts a guest VM.
    $configPath = Join-Path $runDirectory 'SyntheticRuntime.7b'
    $configName = 'NanaBox.Runtime.StorageTrust.Test-' + [guid]::NewGuid().ToString('N')
    $config = @{NanaBox=@{Type='VirtualMachine';Version=2;Name=$configName;GuestType='Linux';ProcessorCount=1;MemorySize=512;SecureBoot=$false;
        Gpu=@{AssignmentMode='Disabled'};NetworkAdapters=@();ScsiDevices=@();ScsiControllers=@(0..3 | ForEach-Object { @{Id=[guid]::NewGuid().ToString();Name="Controller $_"} })}}
    [IO.File]::WriteAllText($configPath,($config | ConvertTo-Json -Depth 20),[Text.UTF8Encoding]::new($true))
    $registration = Invoke-Action 'Register' $protectedRoot @{ ConfigurationPath=$configPath; Policy=@{StartAction='Nothing';StopAction='TurnOff';StartDelaySeconds=0;StopTimeoutSeconds=10;ForceOnTimeout=$true} }
    $machineId = [string]$registration.Id
    if (-not $machineId) { throw 'Synthetic registration did not return an Id.' }

    # Replace only the isolated test service's SCM ImagePath with our private fake image.
    # Start/Stop/Policy must reject before changing the catalog, and the original path is
    # restored in finally before any product cleanup is attempted.
    $serviceConfigBeforeTamper = Get-CimInstance -ClassName Win32_Service -Filter "Name='$serviceName'"
    if (-not $serviceConfigBeforeTamper -or -not $serviceConfigBeforeTamper.PathName) { throw 'Could not read the installed test service ImagePath.' }
    $originalImagePath = [string]$serviceConfigBeforeTamper.PathName
    $catalogPath = Join-Path $protectedRoot 'catalog.json'
    $catalogBytesBeforeTamper = [IO.File]::ReadAllBytes($catalogPath)
    $catalogSnapshotBeforeTamper = Get-StorageSnapshot $catalogPath
    try {
        $fakeImageForOwnedService = '"' + $foreignBinary + '" --runtime-service "' + $protectedRoot + '" ' + $serviceName
        Set-TestScmBinaryPath $serviceName $fakeImageForOwnedService
        $tamperedServiceFingerprint = Get-ServiceFingerprint $serviceName
        $actions = @(
            @{ Action='Start'; Extra=@{ Id=$machineId } },
            @{ Action='Stop'; Extra=@{ Id=$machineId } },
            @{ Action='Policy'; Extra=@{ Id=$machineId; Policy=@{ StartAction='Start'; StopAction='Shutdown'; StartDelaySeconds=5; StopTimeoutSeconds=20; ForceOnTimeout=$false } } }
        )
        foreach ($actionCase in $actions) {
            $denied = Invoke-Action $actionCase.Action $protectedRoot $actionCase.Extra -AllowFailure
            if ($denied.Success -ne $false -or $denied.Message -notmatch 'service registration|installation') {
                throw "$($actionCase.Action) accepted a same-name service with a foreign ImagePath: $($denied.Message)"
            }
            if ((Get-ServiceFingerprint $serviceName) -cne $tamperedServiceFingerprint) {
                throw "$($actionCase.Action) changed the tampered test service registration."
            }
            Assert-Unchanged $catalogPath $catalogSnapshotBeforeTamper "catalog after rejected $($actionCase.Action)"
            if ([Convert]::ToBase64String($catalogBytesBeforeTamper) -cne [Convert]::ToBase64String([IO.File]::ReadAllBytes($catalogPath))) {
                throw "$($actionCase.Action) changed catalog.json bytes while rejecting the foreign service."
            }
        }
        $results.Add([pscustomobject]@{ Test='foreign-image-start-stop-policy'; Outcome='rejected'; CatalogUnchanged=$true; RegistrationUnchanged=$true })
    } finally {
        Set-TestScmBinaryPath $serviceName $originalImagePath
        if ((Get-CimInstance -ClassName Win32_Service -Filter "Name='$serviceName'").PathName -cne $originalImagePath) {
            throw 'Could not restore the isolated test service ImagePath before cleanup.'
        }
    }
    $workerLog = Join-Path $protectedRoot ("worker-$machineId.log")
    $logSource = Join-Path $cases 'worker-log-hardlink-source.log'
    [IO.File]::WriteAllText($logSource,'preserve-log-source')
    Set-FileSddl $logSource
    New-HardLink $workerLog $logSource
    $workerLogBefore = Get-StorageSnapshot $workerLog
    $sourceBefore = Get-StorageSnapshot $logSource
    Invoke-Action 'Start' $protectedRoot @{ Id=$machineId } | Out-Null
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    $machine = $null
    do {
        $state = Invoke-Action 'List' $protectedRoot
        $machine = @($state.Machines) | Where-Object { $_.Id -eq $machineId } | Select-Object -First 1
        if ($machine -and $machine.Phase -eq 'Stopped' -and $machine.LastError) { break }
        Start-Sleep -Milliseconds 250
    } while ([DateTime]::UtcNow -lt $deadline)
    if (-not $machine -or $machine.Phase -ne 'Stopped' -or [int]$machine.ProcessId -ne 0 -or $machine.LastError -notmatch 'hard links') {
        throw "Hardlinked worker log was not rejected before a worker started: $(ConvertTo-Json $machine -Compress)"
    }
    Assert-Unchanged $workerLog $workerLogBefore 'Hardlinked worker log'
    Assert-Unchanged $logSource $sourceBefore 'Worker log hardlink source'
    Remove-Item -LiteralPath $workerLog -Force
    $serviceLogOnly = @(Get-CimInstance -ClassName Win32_Process | Where-Object {
        $_.ExecutablePath -and $_.ExecutablePath.StartsWith((Join-Path $protectedRoot 'Host-'),[StringComparison]::OrdinalIgnoreCase) -and
        [IO.Path]::GetFileName($_.ExecutablePath) -ieq 'NanaBox.exe'
    })
    if ($serviceLogOnly.Count -ne 1) { throw "Expected only the isolated runtime service process; found $($serviceLogOnly.Count) test-root NanaBox process(es)." }
    $results.Add([pscustomobject]@{ Test='hardlink-worker-log'; Outcome='rejected-before-worker'; Phase=$machine.Phase; WorkerPid=[int]$machine.ProcessId; LastError=$machine.LastError })

    Invoke-Action 'RemoveService' $protectedRoot | Out-Null
    $null = Wait-Service $serviceName 'Absent' 30
    $serviceInstalled = $false
    $results.Add([pscustomobject]@{ Test='trusted-remove'; Outcome='passed'; ServiceAbsent=$true; VmWorkerCreated=$false })
    $report = [ordered]@{ Executable=$Executable; ServiceName=$serviceName; ProtectedRoot=$protectedRoot; VmTouched=$false; Success=$true; Results=@($results) }
    $report | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $reportPath -Encoding UTF8
    Write-Audit 'All runtime storage trust probes passed; no guest worker was started.'
    Write-Output "PASS: Runtime storage trust gates verified. Report: $reportPath"
} catch {
    $errorText = $_.ToString()
    Write-Audit "FAILED: $errorText"
    [ordered]@{ Executable=$Executable; ServiceName=$serviceName; ProtectedRoot=$protectedRoot; VmTouched=$false; Success=$false; Error=$errorText; Results=@($results) } |
        ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $reportPath -Encoding UTF8
    throw
} finally {
    if ($serviceInstalled -and $serviceName) {
        try {
            if (Get-Service -Name $serviceName -ErrorAction SilentlyContinue) {
                Invoke-Action 'RemoveService' $protectedRoot | Out-Null
                $null = Wait-Service $serviceName 'Absent' 45
            }
        } catch { Write-Audit "CLEANUP FAILED: $_" }
    }
}
