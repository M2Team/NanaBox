#Requires -Version 7.0
#Requires -RunAsAdministrator
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][ValidateNotNullOrEmpty()][string]$Executable,
    [string]$OutputDirectory = (Join-Path $env:TEMP 'NanaBox.RuntimeServiceIntegration')
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = [Security.Principal.WindowsPrincipal]::new($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'RuntimeServiceIntegration.ps1 must be run from an elevated Administrator token.'
}
$Executable = (Resolve-Path -LiteralPath $Executable -ErrorAction Stop).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$serviceName = 'NanaBox.Runtime.Test-' + [guid]::NewGuid().ToString('N')
$runDirectory = Join-Path $OutputDirectory $serviceName
if (Test-Path -LiteralPath $runDirectory) { throw "Refusing to reuse a prior run directory: $runDirectory" }
$protectedRoot = Join-Path $runDirectory 'Protected'
$sourceDirectory = Join-Path $runDirectory 'Source'
$requestDirectory = Join-Path $runDirectory 'Requests'
$resultDirectory = Join-Path $runDirectory 'Results'
$logPath = Join-Path $runDirectory 'runtime-service-integration.log'
$machineId = $null
$serviceInstallAttempted = $false
$workerProcessIds = New-Object 'System.Collections.Generic.HashSet[int]'
$failure = $null
$cleanupFailures = New-Object 'System.Collections.Generic.List[string]'

function Write-Audit([string]$Message) {
    $line = '{0:o} {1}' -f [DateTime]::UtcNow,$Message
    Add-Content -LiteralPath $logPath -Value $line -Encoding UTF8
}
function Invoke-RuntimeAction([string]$Action,[hashtable]$Extra=@{},[switch]$AllowFailure) {
    $requestPath = Join-Path $requestDirectory ($Action + '-' + [guid]::NewGuid().ToString('N') + '.json')
    $resultPath = Join-Path $resultDirectory ([IO.Path]::GetFileNameWithoutExtension($requestPath) + '.json')
    $request = @{Action=$Action;Root=$protectedRoot;ServiceName=$serviceName}
    foreach ($key in $Extra.Keys) { $request[$key] = $Extra[$key] }
    $json = $request | ConvertTo-Json -Depth 20 -Compress
    [IO.File]::WriteAllText($requestPath,$json,[Text.UTF8Encoding]::new($true))
    Write-Audit "Action $Action request=$requestPath"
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
    $stdoutTask = $process.StandardOutput.ReadToEndAsync()
    $stderrTask = $process.StandardError.ReadToEndAsync()
    $timeout = if ($Action -eq 'RemoveService') { 720000 } else { 90000 }
    if (-not $process.WaitForExit($timeout)) { $process.Kill(); throw "Action $Action CLI timed out after $timeout ms." }
    $exitCode = $process.ExitCode
    $nativeOutput = @($stdoutTask.GetAwaiter().GetResult(),$stderrTask.GetAwaiter().GetResult()) | Where-Object { -not [string]::IsNullOrWhiteSpace($_) }
    if ($nativeOutput.Count) { Add-Content -LiteralPath $logPath -Value ('CLI output: ' + ($nativeOutput -join [Environment]::NewLine)) -Encoding UTF8 }
    if (-not (Test-Path -LiteralPath $resultPath -PathType Leaf)) { throw "Action $Action did not produce a result file (exit $exitCode)." }
    $result = Get-Content -LiteralPath $resultPath -Raw | ConvertFrom-Json -ErrorAction Stop
    if (($exitCode -ne 0 -or $result.Success -eq $false) -and -not $AllowFailure) {
        throw "Action $Action failed (exit $exitCode, HRESULT=$($result.HResult)): $($result.Message)"
    }
    return $result
}
function Get-RuntimeMachines {
    $result = Invoke-RuntimeAction 'List'
    if ($null -eq $result.Machines) { throw 'Runtime List response did not include Machines.' }
    return @($result.Machines)
}
function Wait-MachinePhase([string]$Id,[string]$ExpectedPhase,[int]$TimeoutSeconds=90) {
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    do {
        $machine = Get-RuntimeMachines | Where-Object { $_.Id -eq $Id } | Select-Object -First 1
        if ($machine -and $machine.Phase -eq $ExpectedPhase) { return $machine }
        Start-Sleep -Milliseconds 500
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Machine $Id did not reach phase $ExpectedPhase within $TimeoutSeconds seconds."
}
function Get-TestService {
    return Get-CimInstance -ClassName Win32_Service | Where-Object { $_.Name -ceq $serviceName } | Select-Object -First 1
}
function Wait-ServiceState([string]$Expected,[int]$TimeoutSeconds=90) {
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    do {
        $service = Get-TestService
        $actual = if ($service) { [string]$service.State } else { 'Absent' }
        if ($actual -eq $Expected) { return $service }
        Start-Sleep -Milliseconds 500
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Service $serviceName did not reach $Expected within $TimeoutSeconds seconds. Last state: $actual"
}
function Wait-ServiceRecovery([int]$PriorProcessId,[int]$TimeoutSeconds=90) {
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    do {
        $service = Get-TestService
        if ($service -and $service.State -eq 'Running' -and [int]$service.ProcessId -gt 0 -and [int]$service.ProcessId -ne $PriorProcessId) {
            return $service
        }
        Start-Sleep -Milliseconds 500
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Service $serviceName did not recover to Running with a new PID within $TimeoutSeconds seconds."
}
function Assert-OwnedServiceProcess($Service,[int[]]$KnownWorkerPids) {
    if (-not $Service -or $Service.Name -cne $serviceName -or [int]$Service.ProcessId -le 0) {
        throw 'Expected the unique test service to be running with a process ID.'
    }
    $pidToCheck = [int]$Service.ProcessId
    if ($KnownWorkerPids -contains $pidToCheck) { throw "Refusing service PID $pidToCheck because it is also a recorded VM worker PID." }
    $fullRoot = [IO.Path]::GetFullPath($protectedRoot).TrimEnd('\')
    if (-not $Service.PathName.Contains($fullRoot,[StringComparison]::OrdinalIgnoreCase) -or
        -not $Service.PathName.Contains('--runtime-service',[StringComparison]::OrdinalIgnoreCase) -or
        -not $Service.PathName.Contains($serviceName,[StringComparison]::OrdinalIgnoreCase)) {
        throw 'SCM service command line does not match this test service and protected root.'
    }
    $process = Get-CimInstance -ClassName Win32_Process -Filter "ProcessId=$pidToCheck"
    if (-not $process -or -not $process.ExecutablePath.StartsWith(($fullRoot + '\Host-'),[StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetFileName($process.ExecutablePath) -ine 'NanaBox.exe') {
        throw "Service PID $pidToCheck does not resolve to this test root's Host NanaBox.exe."
    }
    return $pidToCheck
}
function Test-WorkerExited([int]$ProcessId,[int]$TimeoutSeconds=30) {
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    do {
        $process = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue
        if (-not $process -or $process.HasExited) { return $true }
        Start-Sleep -Milliseconds 500
    } while ([DateTime]::UtcNow -lt $deadline)
    return $false
}
function Add-CleanupFailure([string]$Message) {
    [void]$cleanupFailures.Add($Message)
    Write-Audit "CLEANUP FAILED: $Message"
}
function Assert-TestResourcesClean([bool]$ServicePresent,[bool]$WorkerAlive) {
    $problems = New-Object 'System.Collections.Generic.List[string]'
    if ($ServicePresent) { [void]$problems.Add('the unique SCM service remains installed') }
    if ($WorkerAlive) { [void]$problems.Add('a recorded VM worker process remains alive') }
    if ($problems.Count) { throw ('Cleanup verification failed: ' + ($problems -join '; ')) }
}

New-Item -ItemType Directory -Path $sourceDirectory,$protectedRoot,$requestDirectory,$resultDirectory -Force | Out-Null
$configPath = Join-Path $sourceDirectory 'SyntheticRuntime.7b'
$configName = 'NanaBox.RuntimeIntegration.Test-' + [guid]::NewGuid().ToString('N')
$configData = @{NanaBox=@{
    Type='VirtualMachine';Version=2;Name=$configName;GuestType='Linux';ProcessorCount=1;MemorySize=512;SecureBoot=$false;
    Gpu=@{AssignmentMode='Disabled'};NetworkAdapters=@();ScsiDevices=@();
    ScsiControllers=@(0..3 | ForEach-Object { @{Id=[guid]::NewGuid().ToString();Name="Controller $_"} })
}}
$configJson = $configData | ConvertTo-Json -Depth 20
[IO.File]::WriteAllText($configPath,$configJson,[Text.UTF8Encoding]::new($true))
try {
    Write-Audit "Starting isolated runtime-service test: ServiceName=$serviceName Root=$protectedRoot"
    Write-Audit "Executable=$Executable Configuration=$configPath"
    $serviceInstallAttempted = $true
    Invoke-RuntimeAction 'Install' | Out-Null
    $null = Wait-ServiceState 'Running' 60

    $policy = @{StartAction='Nothing';StopAction='TurnOff';StartDelaySeconds=0;StopTimeoutSeconds=10;ForceOnTimeout=$true}
    $registration = Invoke-RuntimeAction 'Register' @{ConfigurationPath=$configPath;Policy=$policy}
    $machineId = [string]$registration.Id
    if (-not $machineId) { throw 'Register response did not include machine Id.' }
    Write-Audit "Registered synthetic machine Id=$machineId with Nothing/TurnOff policy."

    $caseVariantPath = Join-Path $sourceDirectory 'SyntheticRuntime-CaseVariant.7b'
    $caseVariantData = @{NanaBox=@{}}
    foreach ($key in $configData.NanaBox.Keys) { $caseVariantData.NanaBox[$key] = $configData.NanaBox[$key] }
    $caseVariantData.NanaBox.Name = $configName.ToUpperInvariant()
    $caseVariant = $caseVariantData | ConvertTo-Json -Depth 20
    [IO.File]::WriteAllText($caseVariantPath,$caseVariant,[Text.UTF8Encoding]::new($true))
    $duplicateResult = Invoke-RuntimeAction 'Register' @{ConfigurationPath=$caseVariantPath;Policy=$policy} -AllowFailure
    if ($duplicateResult.Success -ne $false -or $duplicateResult.Message -ne 'A virtual machine with this name is already registered.') {
        throw "Case-only duplicate registration failed for an unexpected reason: $($duplicateResult.Message)"
    }
    $afterDuplicate = Get-RuntimeMachines
    if ($afterDuplicate.Count -ne 1 -or $afterDuplicate[0].Id -ne $machineId) {
        throw 'Rejected case-only duplicate changed the runtime catalog.'
    }
    Write-Audit 'Case-only duplicate name was rejected; catalog still contains exactly the original VM.'

    Invoke-RuntimeAction 'Start' @{Id=$machineId} | Out-Null
    $firstRun = Wait-MachinePhase $machineId 'Running'
    $firstWorkerPid = [int]$firstRun.ProcessId
    $firstRuntimeId = [string]$firstRun.RuntimeId
    if ($firstWorkerPid -le 0 -or [string]::IsNullOrWhiteSpace($firstRuntimeId)) { throw 'Running List entry lacks worker ProcessId or RuntimeId.' }
    [void]$workerProcessIds.Add($firstWorkerPid)
    Write-Audit "Nothing/TurnOff start reached Running: worker=$firstWorkerPid RuntimeId=$firstRuntimeId."

    Invoke-RuntimeAction 'Stop' @{Id=$machineId} | Out-Null
    $stopped = Wait-MachinePhase $machineId 'Stopped'
    if ([int]$stopped.ProcessId -ne 0) { throw "Stopped machine still reports ProcessId=$($stopped.ProcessId)." }
    Write-Audit 'Nothing/TurnOff stop reached Stopped.'

    $restartPolicy = @{StartAction='StartIfRunning';StopAction='TurnOff';StartDelaySeconds=3;StopTimeoutSeconds=20;ForceOnTimeout=$true}
    Invoke-RuntimeAction 'Policy' @{Id=$machineId;Policy=$restartPolicy} | Out-Null
    Invoke-RuntimeAction 'Start' @{Id=$machineId} | Out-Null
    $beforeGracefulRestart = Wait-MachinePhase $machineId 'Running'
    $gracefulWorkerPid = [int]$beforeGracefulRestart.ProcessId
    if ($gracefulWorkerPid -le 0) { throw 'VM did not run before Stop-Service/Start-Service test.' }
    [void]$workerProcessIds.Add($gracefulWorkerPid)
    $knownWorkerSnapshot = @($workerProcessIds | ForEach-Object { [int]$_ })
    $null = Assert-OwnedServiceProcess (Get-TestService) $knownWorkerSnapshot

    Stop-Service -Name $serviceName -Force -ErrorAction Stop
    $null = Wait-ServiceState 'Stopped' 45
    Start-Service -Name $serviceName -ErrorAction Stop
    $null = Wait-ServiceState 'Running' 45
    $delayTimer = [Diagnostics.Stopwatch]::StartNew()
    $afterGracefulRestart = Wait-MachinePhase $machineId 'Running' 90
    $delayTimer.Stop()
    if ($delayTimer.Elapsed.TotalSeconds -lt 2.5) {
        throw "StartIfRunning delay was too short: $([math]::Round($delayTimer.Elapsed.TotalSeconds,2)) seconds; expected approximately 3 seconds."
    }
    $adoptionWorkerPid = [int]$afterGracefulRestart.ProcessId
    $adoptionRuntimeId = [string]$afterGracefulRestart.RuntimeId
    if ($adoptionWorkerPid -le 0 -or [string]::IsNullOrWhiteSpace($adoptionRuntimeId)) { throw 'Restored running machine lacks worker PID or RuntimeId.' }
    [void]$workerProcessIds.Add($adoptionWorkerPid)
    Write-Audit "Stop-Service/Start-Service restored Running after $([math]::Round($delayTimer.Elapsed.TotalSeconds,2))s; worker=$adoptionWorkerPid RuntimeId=$adoptionRuntimeId."

    $serviceBeforeCrash = Get-TestService
    $knownWorkerSnapshot = @($workerProcessIds | ForEach-Object { [int]$_ })
    $servicePidBeforeCrash = Assert-OwnedServiceProcess $serviceBeforeCrash $knownWorkerSnapshot
    $currentWorkers = @(Get-RuntimeMachines | ForEach-Object { [int]$_.ProcessId } | Where-Object { $_ -gt 0 })
    if ($currentWorkers -contains $servicePidBeforeCrash) { throw 'Refusing to terminate a PID reported as a VM worker.' }
    Write-Audit "Terminating only verified SCM host PID $servicePidBeforeCrash; worker=$adoptionWorkerPid RuntimeId=$adoptionRuntimeId."
    Stop-Process -Id $servicePidBeforeCrash -Force -ErrorAction Stop

    $serviceAfterRecovery = Wait-ServiceRecovery $servicePidBeforeCrash 90
    $knownWorkerSnapshot = @($workerProcessIds | ForEach-Object { [int]$_ })
    $servicePidAfterRecovery = Assert-OwnedServiceProcess $serviceAfterRecovery $knownWorkerSnapshot
    if ($servicePidAfterRecovery -eq $servicePidBeforeCrash) { throw "SCM recovery did not create a new service host PID ($servicePidAfterRecovery)." }
    $adopted = Wait-MachinePhase $machineId 'Running' 60
    if ([int]$adopted.ProcessId -ne $adoptionWorkerPid -or [string]$adopted.RuntimeId -ne $adoptionRuntimeId) {
        throw "SCM adoption changed worker identity: expected PID=$adoptionWorkerPid RuntimeId=$adoptionRuntimeId; got PID=$($adopted.ProcessId) RuntimeId=$($adopted.RuntimeId)."
    }
    Write-Audit "SCM failure recovery/adoption passed: service PID $servicePidBeforeCrash -> $servicePidAfterRecovery; worker PID=$adoptionWorkerPid and RuntimeId=$adoptionRuntimeId unchanged."
    Write-Audit 'All runtime-service functional assertions passed; verifying cleanup.'
} catch {
    $failure = $_
    Write-Audit "TEST FAILED: $failure"
} finally {
    $serviceRemains = $false
    if ($serviceInstallAttempted) {
        try {
            $service = Get-TestService
            if ($service) {
                if ($service.State -ne 'Running') {
                    Start-Service -Name $serviceName -ErrorAction Stop
                    $null = Wait-ServiceState 'Running' 60
                }
                if ($machineId) {
                    try { Invoke-RuntimeAction 'Policy' @{Id=$machineId;Policy=@{StartAction='Nothing';StopAction='TurnOff';StartDelaySeconds=0;StopTimeoutSeconds=10;ForceOnTimeout=$true}} | Out-Null }
                    catch { Add-CleanupFailure "Could not restore Nothing/TurnOff policy: $_" }
                    try {
                        Invoke-RuntimeAction 'Stop' @{Id=$machineId} | Out-Null
                        $null = Wait-MachinePhase $machineId 'Stopped' 45
                    } catch { Add-CleanupFailure "Could not stop the test VM: $_" }
                }
                Invoke-RuntimeAction 'RemoveService' | Out-Null
                $null = Wait-ServiceState 'Absent' 30
                if (Get-TestService) { throw 'Service still exists after RemoveService.' }
                Write-Audit 'The test service was removed; the protected runtime root and diagnostics were retained.'
            } else {
                Write-Audit 'The test service is absent; no removal action was needed.'
            }
        } catch { Add-CleanupFailure "Could not remove the unique test service cleanly: $_" }
        try { $serviceRemains = [bool](Get-TestService) }
        catch { Add-CleanupFailure "Could not verify that the unique test service is absent: $_" }
    }
    $workerRemains = $false
    foreach ($workerPid in $workerProcessIds) {
        if (-not (Test-WorkerExited $workerPid 30)) { $workerRemains = $true }
    }
    try { Assert-TestResourcesClean $serviceRemains $workerRemains }
    catch { Add-CleanupFailure $_.Exception.Message }
}
if ($failure -and $cleanupFailures.Count) { throw "$failure`nCleanup failures: $($cleanupFailures -join '; ')" }
if ($failure) { throw $failure }
if ($cleanupFailures.Count) { throw "Cleanup failure(s): $($cleanupFailures -join '; ')" }
Write-Audit 'All runtime-service integration checks passed and cleanup verified.'
Write-Output "PASS: Runtime service integration checks completed. Diagnostics: $runDirectory"
