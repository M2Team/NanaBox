#Requires -Version 7.0
#Requires -RunAsAdministrator
param(
    [Parameter(Mandatory)][string]$Executable,
    [string]$OutputDirectory = $env:TEMP
)
$ErrorActionPreference = 'Stop'
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$root = Join-Path $OutputDirectory ('NanaBoxRuntime-' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $root -Force | Out-Null
$config = Join-Path $root 'worker.7b'
$checks = [Collections.Generic.List[string]]::new()
$worker = $null

if (-not ('NanaBoxRuntimeWireProbe' -as [type])) {
    Add-Type @'
using System;
using System.IO;
using System.IO.Pipes;
using System.Text;
public static class NanaBoxRuntimeWireProbe {
    private static string PipeName(string configuration) {
        ulong hash = 14695981039346656037UL;
        unchecked {
            foreach (char ch in Path.GetFullPath(configuration).ToUpperInvariant()) {
                hash ^= (ushort)ch; hash *= 1099511628211UL;
            }
        }
        return "NanaBox.Runtime." + hash.ToString(System.Globalization.CultureInfo.InvariantCulture);
    }
    private static void ReadExact(Stream stream, byte[] buffer) {
        int offset = 0;
        while (offset < buffer.Length) {
            var read = stream.ReadAsync(buffer, offset, buffer.Length - offset);
            if (!read.Wait(10000)) throw new TimeoutException("Runtime response timed out.");
            int count = read.GetAwaiter().GetResult();
            if (count == 0) throw new EndOfStreamException();
            offset += count;
        }
    }
    public static void DisconnectEarly(string configuration) {
        using (var pipe = new NamedPipeClientStream(".", PipeName(configuration), PipeDirection.InOut, PipeOptions.Asynchronous))
            pipe.Connect(10000);
    }
    public static string Exchange(string configuration, string request, int declaredLength) {
        using (var pipe = new NamedPipeClientStream(".", PipeName(configuration), PipeDirection.InOut, PipeOptions.Asynchronous)) {
            pipe.Connect(10000);
            byte[] body = Encoding.UTF8.GetBytes(request);
            byte[] header = BitConverter.GetBytes(declaredLength == 0 ? body.Length : declaredLength);
            pipe.Write(header, 0, header.Length);
            if (body.Length != 0) pipe.Write(body, 0, body.Length);
            byte[] size = new byte[4]; ReadExact(pipe, size);
            int length = BitConverter.ToInt32(size, 0);
            if (length <= 0 || length > 65536) throw new InvalidDataException("Invalid runtime response length.");
            byte[] response = new byte[length]; ReadExact(pipe, response);
            pipe.WriteByte(1);
            return Encoding.UTF8.GetString(response);
        }
    }
}
'@
}

if (-not ('NanaBoxRuntimeProcessProbe' -as [type])) {
    Add-Type @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
public static class NanaBoxRuntimeProcessProbe {
    [DllImport("kernel32.dll", SetLastError=true)]
    private static extern SafeProcessHandle OpenProcess(uint access, bool inheritHandle, int processId);
    [DllImport("kernel32.dll", SetLastError=true)]
    private static extern bool GetProcessTimes(SafeProcessHandle process, out System.Runtime.InteropServices.ComTypes.FILETIME creation, out System.Runtime.InteropServices.ComTypes.FILETIME exit, out System.Runtime.InteropServices.ComTypes.FILETIME kernel, out System.Runtime.InteropServices.ComTypes.FILETIME user);
    public static ulong CreationTime(int processId) {
        using (var process = OpenProcess(0x1000, false, processId)) {
            if (process == null || process.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
            if (!GetProcessTimes(process, out var creation, out _, out _, out _)) throw new Win32Exception(Marshal.GetLastWin32Error());
            return ((ulong)(uint)creation.dwHighDateTime << 32) | (uint)creation.dwLowDateTime;
        }
    }
}
'@
}

function Start-TestChild([string[]]$Arguments, [string]$LogName) {
    $start = [Diagnostics.ProcessStartInfo]::new($Executable)
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WorkingDirectory = $root
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.StandardOutputEncoding = [Text.Encoding]::UTF8
    $start.StandardErrorEncoding = [Text.Encoding]::UTF8
    foreach ($argument in $Arguments) { $start.ArgumentList.Add($argument) }
    $process = [Diagnostics.Process]::Start($start)
    return @{Process=$process;Output=$process.StandardOutput.ReadToEndAsync();Error=$process.StandardError.ReadToEndAsync();Log=$LogName}
}
function Save-ChildLogs($Child) {
    [IO.File]::WriteAllText((Join-Path $root ($Child.Log + '.stdout.log')), $Child.Output.GetAwaiter().GetResult())
    [IO.File]::WriteAllText((Join-Path $root ($Child.Log + '.stderr.log')), $Child.Error.GetAwaiter().GetResult())
}
function Invoke-Control([string]$Action) {
    $report = Join-Path $root ($Action + '.json')
    $child = Start-TestChild @('--runtime-control', $config, $Action, $report) $Action
    try {
        if (-not $child.Process.WaitForExit(45000)) { throw "Runtime client timed out: $Action" }
        Save-ChildLogs $child
        if ($child.Process.ExitCode -ne 0) { throw "Runtime client failed: $Action ($($child.Process.ExitCode))" }
        $response = [IO.File]::ReadAllText($report) | ConvertFrom-Json
        if (-not $response.Success) { throw "Runtime operation rejected: $Action" }
        return $response
    } finally {
        if (-not $child.Process.HasExited) { $child.Process.Kill(); $child.Process.WaitForExit() }
        $child.Process.Dispose()
    }
}
function Assert-Running([string]$Label) {
    $state = Invoke-Control Status
    if ($state.State -ne 'Running' -or $state.RestartPending) { throw "Unexpected runtime state: $Label" }
    if ($null -eq $state.NetworkAdapters -or @($state.NetworkAdapters).Count -ne 0) {
        throw "Zero-NIC runtime status did not report an empty NetworkAdapters array: $Label"
    }
    $checks.Add($Label)
    return $state
}
function Get-ProcessIdentity($State, [string]$Label) {
    if ($null -eq $State.ProcessId -or $null -eq $State.ProcessCreationTime -or $null -eq $State.Generation) {
        throw "Runtime process metadata is incomplete: $Label"
    }
    $processId = [int]$State.ProcessId
    $creationTime = [uint64]$State.ProcessCreationTime
    $generation = [uint64]$State.Generation
    if ($processId -ne $worker.Process.Id) {
        throw "Runtime worker PID changed unexpectedly: $Label (reported $processId, owned $($worker.Process.Id))"
    }
    $actualCreationTime = [NanaBoxRuntimeProcessProbe]::CreationTime($processId)
    if ($creationTime -ne $actualCreationTime) {
        throw "Runtime creation FILETIME mismatch: $Label (reported $creationTime, GetProcessTimes $actualCreationTime)"
    }
    return @{ProcessId=$processId;CreationTime=$creationTime;Generation=$generation}
}
function Assert-SameRuntimeIdentity($State, $Expected, [string]$Label) {
    $actual = Get-ProcessIdentity $State $Label
    if ($actual.ProcessId -ne $Expected.ProcessId -or $actual.CreationTime -ne $Expected.CreationTime -or
        $actual.Generation -ne $Expected.Generation) {
        throw "Runtime identity changed across non-restart operation: $Label (expected pid/time/generation $($Expected.ProcessId)/$($Expected.CreationTime)/$($Expected.Generation), observed $($actual.ProcessId)/$($actual.CreationTime)/$($actual.Generation))"
    }
    $checks.Add($Label + 'IdentityStable')
}

try {
    $configuration = @{NanaBox=@{
        Type='VirtualMachine';Version=2;Name=('NanaBox-RuntimeTest-' + [guid]::NewGuid());
        GuestType='Linux';ProcessorCount=1;MemorySize=512;SecureBoot=$false;
        Gpu=@{AssignmentMode='Disabled'};NetworkAdapters=@();ScsiDevices=@();
        ScsiControllers=@(0..3 | ForEach-Object { @{Id=[guid]::NewGuid().ToString();Name="Controller $_"} })
    }}
    [IO.File]::WriteAllText($config, ($configuration | ConvertTo-Json -Depth 12), [Text.UTF8Encoding]::new($true))
    $worker = Start-TestChild @('--runtime-worker', $config) 'worker'
    @{ProcessId=$worker.Process.Id;SessionId=$worker.Process.SessionId;ConfigurationPath=$config;Executable=$Executable} |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root 'worker-process.json')
    $initialState = Assert-Running 'InitialRunning'
    $initialIdentity = Get-ProcessIdentity $initialState 'InitialRunning'
    $checks.Add('InitialProcessCreationTimeVerified')
    [NanaBoxRuntimeWireProbe]::DisconnectEarly($config)
    Assert-Running 'AfterEarlyDisconnect'
    $nested = '{}'
    1..24 | ForEach-Object { $nested = '{"Child":' + $nested + '}' }
    $cases = @(
        @{Name='UnknownCommand';Text='{"Version":1,"Command":"Unknown"}';Length=0},
        @{Name='DeepMessage';Text=('{"Version":1,"Command":"Status","Nested":' + $nested + '}');Length=0},
        @{Name='OversizedFrame';Text='';Length=65537}
    )
    foreach ($case in $cases) {
        $reply = [NanaBoxRuntimeWireProbe]::Exchange($config, $case.Text, $case.Length) | ConvertFrom-Json
        if ($reply.Success -ne $false) { throw "Invalid request was accepted: $($case.Name)" }
        $reply | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root ($case.Name + '.json'))
        Assert-Running ('After' + $case.Name)
    }
    $paused = Invoke-Control Pause
    if ($paused.State -ne 'Paused') { throw 'Pause failed.' }
    Assert-SameRuntimeIdentity $paused $initialIdentity 'Paused'
    $checks.Add('Paused')
    $resumed = Invoke-Control Resume
    if ($resumed.State -ne 'Running') { throw 'Resume failed.' }
    Assert-SameRuntimeIdentity $resumed $initialIdentity 'Resumed'
    $checks.Add('Resumed')
    $updated = [IO.File]::ReadAllText($config) | ConvertFrom-Json
    $updated.NanaBox.ScsiControllers[0].Name = 'Updated controller'
    [IO.File]::WriteAllText($config, ($updated | ConvertTo-Json -Depth 16), [Text.UTF8Encoding]::new($true))
    $reloaded = Invoke-Control Reload
    if ($reloaded.State -ne 'Running' -or $reloaded.ScsiControllers[0].Name -ne 'Updated controller' -or
        [string]::IsNullOrWhiteSpace($reloaded.RuntimeId)) { throw 'Runtime configuration reload failed.' }
    Assert-SameRuntimeIdentity $reloaded $initialIdentity 'Reloaded'
    $checks.Add('ReloadedMetadata')
    if (-not (Invoke-Control ForceRestart).RestartPending) { throw 'Restart was not requested.' }
    $deadline = [DateTime]::UtcNow.AddSeconds(60)
    do {
        Start-Sleep -Seconds 3
        try { $state = Invoke-Control Status } catch { $state = $null }
        if ($null -ne $state -and $state.State -eq 'Running' -and -not $state.RestartPending) { break }
    } while ([DateTime]::UtcNow -lt $deadline)
    if ($null -eq $state -or $state.State -ne 'Running' -or $state.RestartPending) { throw 'Restart did not complete.' }
    $restartedIdentity = Get-ProcessIdentity $state 'ForceRestart'
    if ($restartedIdentity.ProcessId -ne $initialIdentity.ProcessId -or
        $restartedIdentity.CreationTime -ne $initialIdentity.CreationTime -or
        $restartedIdentity.Generation -le $initialIdentity.Generation) {
        throw "ForceRestart identity is invalid: before pid/time/generation $($initialIdentity.ProcessId)/$($initialIdentity.CreationTime)/$($initialIdentity.Generation), after $($restartedIdentity.ProcessId)/$($restartedIdentity.CreationTime)/$($restartedIdentity.Generation)"
    }
    $checks.Add('ForceRestartGenerationIncrementedSameWorker')
    $checks.Add('Restarted')
    $null = Invoke-Control ForcePowerOff
    if (-not $worker.Process.WaitForExit(30000)) { throw 'Runtime worker did not exit.' }
    if ($worker.Process.ExitCode -ne 0) { throw "Worker failed: $($worker.Process.ExitCode)" }
    $checks.Add('PoweredOffAndExited')
    @{Success=$true;Checks=$checks;Disks=0;NetworkAdapters=0;GpuEnabled=$false;EmptyControllers=4} |
        ConvertTo-Json | Tee-Object -FilePath (Join-Path $root 'result.json')
} catch {
    @{Success=$false;Checks=$checks;Error=$_.Exception.Message} | ConvertTo-Json |
        Set-Content -LiteralPath (Join-Path $root 'result.json')
    throw
} finally {
    if ($null -ne $worker) {
        if (-not $worker.Process.HasExited) {
            try { $null = Invoke-Control ForcePowerOff; $null = $worker.Process.WaitForExit(30000) } catch {}
            if (-not $worker.Process.HasExited) { $worker.Process.Kill(); $worker.Process.WaitForExit() }
        }
        Save-ChildLogs $worker
        $worker.Process.Dispose()
    }
    Write-Host "Runtime integration artifacts: $root"
}
