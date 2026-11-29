function Start-NanaBoxUITestProcess([string]$Executable, [string]$Arguments) {
    # Keep a hidden runner's startup state away from the interactive GUI.
    # On older hosts Start-Process can hide the GUI on UIA resize even with
    # -WindowStyle Normal. Explicit Shell launch keeps the actual fixture
    # visible without opening a helper console or terminal window.
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = (Resolve-Path -LiteralPath $Executable).Path
    $start.Arguments = $Arguments
    $start.UseShellExecute = $true
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Normal
    return [Diagnostics.Process]::Start($start)
}

# Native dialog discovery must not traverse the blocked XAML automation provider.
if (-not ('NanaBoxNativeDialogs' -as [type])) {
    Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class NanaBoxNativeDialogs {
    private delegate bool WindowCallback(IntPtr window, IntPtr data);
    [DllImport("user32.dll")] private static extern bool EnumWindows(WindowCallback callback, IntPtr data);
    [DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr window, WindowCallback callback, IntPtr data);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern int GetClassName(IntPtr window, StringBuilder name, int count);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr window);
    [StructLayout(LayoutKind.Sequential)] public struct Rect {
        public int Left, Top, Right, Bottom;
        public int Width { get { return Right - Left; } }
        public int Height { get { return Bottom - Top; } }
    }
    [StructLayout(LayoutKind.Sequential)] private struct MonitorInfo { public int Size; public Rect Monitor, Work; public uint Flags; }
    [DllImport("user32.dll")] private static extern IntPtr MonitorFromWindow(IntPtr window, uint flags);
    [DllImport("user32.dll", SetLastError=true)] private static extern bool GetMonitorInfo(IntPtr monitor, ref MonitorInfo info);
    [DllImport("user32.dll")] private static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll", SetLastError=true)] private static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll", EntryPoint="GetWindowLongW")] private static extern int GetWindowLong(IntPtr window, int index);
    [DllImport("dwmapi.dll")] private static extern int DwmGetWindowAttribute(IntPtr window, int attribute, out int value, int size);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll")] private static extern int GetDlgCtrlID(IntPtr window);
    [DllImport("user32.dll")] private static extern IntPtr GetWindow(IntPtr window, uint command);
    [DllImport("user32.dll", SetLastError=true)] private static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
    private static string ClassName(IntPtr window) {
        var name = new StringBuilder(256);
        GetClassName(window, name, name.Capacity);
        return name.ToString();
    }
    public static IntPtr[] Windows(int pid, bool ownedOnly) {
        var windows = new List<IntPtr>();
        EnumWindows(delegate(IntPtr window, IntPtr unused) {
            uint owner;
            GetWindowThreadProcessId(window, out owner);
            if (owner == (uint)pid && IsWindowVisible(window) &&
                !ClassName(window).Equals("Mile.Xaml.CoreWindowHostWindow", StringComparison.OrdinalIgnoreCase) &&
                !ClassName(window).Equals("Windows.UI.Core.CoreWindow", StringComparison.OrdinalIgnoreCase) &&
                (!ownedOnly || GetWindow(window, 4) != IntPtr.Zero))
                windows.Add(window);
            return true;
        }, IntPtr.Zero);
        return windows.ToArray();
    }
    public static IntPtr MainWindow(int pid) {
        // XAML also creates visible, unowned infrastructure windows. Prefer
        // the actual content window, never a CoreWindow or transient popup.
        foreach (var window in Windows(pid, false)) {
            if (GetWindow(window, 4) == IntPtr.Zero && ClassName(window).Equals("Mile.Xaml.ContentWindow", StringComparison.OrdinalIgnoreCase))
                return window;
        }
        foreach (var window in Windows(pid, false)) {
            if (GetWindow(window, 4) == IntPtr.Zero &&
                !ClassName(window).Equals("Xaml_WindowedPopupClass", StringComparison.OrdinalIgnoreCase) &&
                (GetWindowLong(window,-16) & 0x40000000) == 0)
                return window;
        }
        return IntPtr.Zero;
    }
    public static bool RequestClose(IntPtr window) {
        return IsWindow(window) && PostMessage(window, 0x0010, IntPtr.Zero, IntPtr.Zero);
    }
    public static string DescribeWindow(IntPtr window) {
        Rect outer, client;
        GetWindowRect(window, out outer);
        GetClientRect(window, out client);
        uint pid;
        GetWindowThreadProcessId(window, out pid);
        int cloaked;
        int dwm = DwmGetWindowAttribute(window, 14, out cloaked, 4);
        return String.Format(System.Globalization.CultureInfo.InvariantCulture,
            "HWND=0x{0:X}; PID={1}; Class={2}; Owner=0x{3:X}; Visible={4}; Enabled={5}; Outer={6},{7},{8},{9}; Client={10},{11},{12},{13}; Style=0x{14:X8}; ExStyle=0x{15:X8}; DPI={16}; Cloaked={17}; DwmHRESULT=0x{18:X8}",
            window.ToInt64(),pid,ClassName(window),GetWindow(window,4).ToInt64(),IsWindowVisible(window),IsWindowEnabled(window),
            outer.Left,outer.Top,outer.Right,outer.Bottom,client.Left,client.Top,client.Right,client.Bottom,
            unchecked((uint)GetWindowLong(window,-16)),unchecked((uint)GetWindowLong(window,-20)),GetDpiForWindow(window),cloaked,unchecked((uint)dwm));
    }
    public static Rect PhysicalWorkArea(IntPtr window) {
        // UIA BoundingRectangle and Transform use physical pixels. Forms.Screen
        // can cache DPI-virtualized coordinates before UIA initializes the thread.
        var previous = SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            var info = new MonitorInfo();
            info.Size = Marshal.SizeOf(typeof(MonitorInfo));
            if (!GetMonitorInfo(MonitorFromWindow(window,2),ref info))
                throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
            return info.Work;
        } finally { if (previous != IntPtr.Zero) SetThreadDpiAwarenessContext(previous); }
    }
    public static void ResizeWithinWorkArea(IntPtr window, int width, int height) {
        // UIA Transform.Resize can hide the XAML host on older Windows builds.
        // Resize the real native window instead, as a normal window drag does.
        // Keep physical dimensions consistent even after Forms/UIA initialize.
        var previous = SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            var work = PhysicalWorkArea(window);
            Rect outer;
            if (!IsWindowVisible(window) || !GetWindowRect(window, out outer))
                throw new InvalidOperationException("The test window must be visible before resizing.");
            if (width <= 0 || height <= 0 || width > work.Width || height > work.Height)
                throw new ArgumentOutOfRangeException("The requested test size does not fit the monitor work area.");
            int x = Math.Max(work.Left, Math.Min(work.Right - width, outer.Left + (outer.Width - width) / 2));
            int y = Math.Max(work.Top, Math.Min(work.Bottom - height, outer.Top + (outer.Height - height) / 2));
            if (!SetWindowPos(window, IntPtr.Zero, x, y, width, height, 0x0004 | 0x0010))
                throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
            if (!IsWindowVisible(window))
                throw new InvalidOperationException("The native test resize hid the window.");
        } finally { if (previous != IntPtr.Zero) SetThreadDpiAwarenessContext(previous); }
    }
    public static IntPtr ClickDialogButton(int pid, int id) {
        foreach (var window in Windows(pid, true)) {
            if (ClassName(window) != "#32770") continue;
            IntPtr button = IntPtr.Zero;
            EnumChildWindows(window, delegate(IntPtr child, IntPtr unused) {
                if (GetDlgCtrlID(child) == id && IsWindowVisible(child) &&
                    IsWindowEnabled(child) && ClassName(child).Equals("Button", StringComparison.OrdinalIgnoreCase)) {
                    button = child;
                    return false;
                }
                return true;
            }, IntPtr.Zero);
            if (button != IntPtr.Zero && PostMessage(window, 0x0111, new IntPtr(id), button))
                return window;
        }
        return IntPtr.Zero;
    }
}
'@
}
function Invoke-NativeDialogButton([int]$processId,[int]$buttonId) {
    $deadline = [DateTime]::UtcNow.AddSeconds(40)
    do {
        $dialog = [NanaBoxNativeDialogs]::ClickDialogButton($processId,$buttonId)
        if ($dialog -ne [IntPtr]::Zero) {
            while ([NanaBoxNativeDialogs]::IsWindow($dialog) -and [DateTime]::UtcNow -lt $deadline) {
                Start-Sleep -Milliseconds 100
            }
            if ([NanaBoxNativeDialogs]::IsWindow($dialog)) { throw "Native dialog did not close: $buttonId" }
            return
        }
        # ID 2 is used by the file/folder picker cancellation checks. Do not
        # enter XAML UIA while its handler is blocked in IFileDialog::Show:
        # doing so can time out before the native dialog has finished opening.
        if ($buttonId -eq 2) {
            Start-Sleep -Milliseconds 100
            continue
        }
        # Current confirmations are ContentDialog controls inside the owner's XAML root.
        Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
        $modernCondition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty,'ModernConfirmationDialog')
        foreach ($handle in [NanaBoxNativeDialogs]::Windows($processId,$false)) {
            if (-not [NanaBoxNativeDialogs]::IsWindowEnabled($handle)) { continue }
            try {
                $window = [System.Windows.Automation.AutomationElement]::FromHandle($handle)
                $modern = $window.FindFirst([System.Windows.Automation.TreeScope]::Subtree,$modernCondition)
                # Older XAML providers can expose the dialog as an ancestor of
                # its buttons while omitting it from FindFirst(Subtree).
                $target = if ($buttonId -eq 6) { 'PrimaryButton' } else { 'CloseButton' }
                if ($null -eq $modern -or $modern.Current.IsOffscreen) {
                    $targetCondition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty,$target)
                    foreach ($candidate in $window.FindAll([System.Windows.Automation.TreeScope]::Descendants,$targetCondition)) {
                        if ($candidate.Current.IsOffscreen -or -not $candidate.Current.IsEnabled) { continue }
                        $ancestor = $candidate
                        for ($depth=0; $depth -lt 32 -and $null -ne $ancestor; $depth++) {
                            if ($ancestor.Current.AutomationId -eq 'ModernConfirmationDialog' -and $ancestor.Current.ProcessId -eq $processId) {
                                $candidate.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
                                return
                            }
                            $ancestor = [System.Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($ancestor)
                        }
                    }
                    continue
                }
                $condition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty,$target)
                $button = $modern.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$condition)
                if ($null -eq $button) {
                    $names = if ($buttonId -eq 6) { @('Continue','继续') } else { @('Cancel','取消','Close','关闭') }
                    foreach ($candidate in $modern.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)) {
                        if ($candidate.Current.ControlType -eq [System.Windows.Automation.ControlType]::Button -and $candidate.Current.Name -in $names) { $button=$candidate; break }
                    }
                }
                if ($null -eq $button) { continue }
                $button.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
                return
            } catch [System.Windows.Automation.ElementNotAvailableException] {}
        }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Confirmation dialog button unavailable: $buttonId (process $processId)"
}
function Invoke-OwnedDialogControl([int]$processId,[string]$id) {
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    $condition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty,$id)
    do {
        foreach ($handle in [NanaBoxNativeDialogs]::Windows($processId,$true)) {
            if (-not [NanaBoxNativeDialogs]::IsWindowEnabled($handle)) { continue }
            try {
                $window = [System.Windows.Automation.AutomationElement]::FromHandle($handle)
                $element = $window.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$condition)
                if ($null -eq $element) { continue }
                $element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
                return
            } catch [System.Windows.Automation.ElementNotAvailableException] {}
        }
        Start-Sleep -Milliseconds 200
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Owned dialog control unavailable: $id"
}

# Invoke a control whose handler waits for a modal dialog, while the caller
# locates and confirms the dialog using UI Automation.
function Invoke-ModalAction([int]$processId,[string]$id,[scriptblock]$Confirm) {
    Write-Host "Invoke modal action: $id"
    $job = Start-Job -ArgumentList $processId,$id -ScriptBlock {
        param([int]$targetProcessId,[string]$automationId)
        $ErrorActionPreference = 'Stop'
        Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
        $root = [System.Windows.Automation.AutomationElement]::RootElement
        $pidCondition = New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::ProcessIdProperty, $targetProcessId)
        $idCondition = New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::AutomationIdProperty, $automationId)
        $deadline = [DateTime]::UtcNow.AddSeconds(20)
        do {
            foreach ($window in $root.FindAll([System.Windows.Automation.TreeScope]::Children,$pidCondition)) {
                $element = $window.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$idCondition)
                if ($null -eq $element) { continue }
                $scroll = $null
                if ($element.TryGetCurrentPattern([System.Windows.Automation.ScrollItemPattern]::Pattern,[ref]$scroll)) {
                    $scroll.ScrollIntoView()
                }
                $element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
                return
            }
            Start-Sleep -Milliseconds 200
        } while ([DateTime]::UtcNow -lt $deadline)
        throw "Modal action control unavailable: $automationId"
    }
    try {
        & $Confirm
        if (-not (Wait-Job -Job $job -Timeout 30)) {
            throw "Modal action did not complete after confirmation: $id"
        }
        Receive-Job -Job $job -ErrorAction Stop
        if ($job.State -ne 'Completed') {
            throw "Modal action failed: $id ($($job.State))"
        }
    } finally {
        Remove-Job -Job $job -Force
    }
}


# Capture the actual XAML window surface, including when another window overlaps it.
# Desktop CopyFromScreen is unreliable in minimized/disconnected RDP sessions.
function Save-NanaBoxWindowScreenshot([string]$Executable, [IntPtr]$WindowHandle, [string]$Path) {
    if ($WindowHandle -eq [IntPtr]::Zero) { throw 'No window handle for capture' }
    $errorLog = $Path + '.capture-error.txt'
    [IO.File]::WriteAllText(($Path+'.window.txt'),[NanaBoxNativeDialogs]::DescribeWindow($WindowHandle))
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = $Executable
    $start.Arguments = '--test-capture-window ' + $WindowHandle.ToInt64() + ' "' + $Path + '"'
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardError = $true
    $capture = [System.Diagnostics.Process]::Start($start)
    [IO.File]::WriteAllText(($Path+'.capture-process.txt'),('PID='+$capture.Id+'; Executable='+$start.FileName+'; Arguments='+$start.Arguments))
    try {
        $errorRead = $capture.StandardError.ReadToEndAsync()
        if (-not $capture.WaitForExit(20000)) {
            $dumpTool = [Environment]::GetEnvironmentVariable('NANABOX_CAPTURE_HANG_DUMP_TOOL','Process')
            if ($dumpTool) {
                try {
                $dumpStart = New-Object Diagnostics.ProcessStartInfo
                $dumpStart.FileName = (Resolve-Path -LiteralPath $dumpTool).Path
                $dumpStart.Arguments = '-accepteula -ma ' + $capture.Id + ' "' + $Path + '.hang.dmp"'
                $dumpStart.UseShellExecute = $false
                $dumpStart.CreateNoWindow = $true
                $dumpStart.RedirectStandardOutput = $true
                $dumpStart.RedirectStandardError = $true
                $dump = [Diagnostics.Process]::Start($dumpStart)
                try {
                    $dumpOutput = $dump.StandardOutput.ReadToEndAsync()
                    $dumpError = $dump.StandardError.ReadToEndAsync()
                    if (-not $dump.WaitForExit(15000)) { $dump.Kill(); $dump.WaitForExit() }
                    [IO.File]::WriteAllText(($Path+'.dump-output.txt'),$dumpOutput.GetAwaiter().GetResult()+$dumpError.GetAwaiter().GetResult())
                } finally { $dump.Dispose() }
                } catch { Write-Warning ('Capture hang dump failed: ' + $_.Exception.Message) }
            }
            try { $capture.Kill() } catch {}
            $null = $capture.WaitForExit(5000)
            [IO.File]::WriteAllText($errorLog,('Native window capture timed out. '+$errorRead.GetAwaiter().GetResult()))
            throw 'Native window capture timed out'
        }
        $details = $errorRead.GetAwaiter().GetResult()
        [IO.File]::WriteAllText($errorLog,$details,(New-Object Text.UTF8Encoding($false)))
        $exitCode = $capture.ExitCode
        if ($exitCode -ne 0 -or -not (Test-Path -LiteralPath $Path)) {
            throw "Native window capture failed ($exitCode): $details"
        }
    } finally { $capture.Dispose() }
}

# The test process atomically replaces report files. Permit both concurrent
# reads/writes and delete-sharing so a polling reader cannot block ReplaceFileW.
function Read-NanaBoxUITestReport([string]$Path) {
    $stream = [IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
    try {
        $reader = New-Object IO.StreamReader($stream,[Text.Encoding]::UTF8,$true)
        try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}
