param(
    [Parameter(Mandatory=$true)][string]$Executable,
    [string]$OutputDirectory = (Join-Path $env:TEMP ('NanaBox-UI-' + [guid]::NewGuid())),
    [switch]$HostIntegration,
    [switch]$VisualOnly,
    [switch]$VisualVariants,
    [switch]$SkipScreenshots,
    [switch]$PauseForDebugger,
    [string]$CrashDumpTool,
    [string]$VisualStartAt = 'TabGeneral',
    [switch]$TraceLayout,
    [switch]$PolicyFocused,
    [switch]$HostManagementFocused,
    [switch]$MacAddressFocused,
    [switch]$VmmsFocused,
    [switch]$GuestFilesystemAccessFocused,
    [switch]$GuestFilesystemHostCardVisualOnly,
    [switch]$GuestFilesystemHostApprovalFocused,
    [ValidateSet('Windows','Linux')][string]$VisualGuest = 'Linux'
)
$ErrorActionPreference = 'Stop'
if ($VisualOnly -and $SkipScreenshots) { throw 'Visual review cannot skip screenshots.' }
if (@($PolicyFocused,$HostManagementFocused,$MacAddressFocused,$VmmsFocused,$GuestFilesystemAccessFocused,$GuestFilesystemHostCardVisualOnly,$GuestFilesystemHostApprovalFocused).Where({$_}).Count -gt 1) {
    throw 'Only one focused settings sequence can run at a time.'
}
. (Join-Path $PSScriptRoot 'ModalUI.ps1')
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
$Executable = (Resolve-Path $Executable).Path
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$config = Join-Path $OutputDirectory 'ui-test.7b'
$initialSettings = @{NanaBox=@{Type='VirtualMachine';Version=1;Name='UI automation';GuestType='Windows';ProcessorCount=2;MemorySize=2048;Gpu=@{AssignmentMode='Disabled'}}}
if (-not $VisualOnly -and -not $HostIntegration) {
    # Exercise forward-compatible policy preservation in the mock editor.
    $initialSettings.NanaBox.Policies = @('UnknownFuturePolicy')
}
if ($MacAddressFocused) {
    if ($VisualOnly -or $HostIntegration) { throw 'MAC editor focus mode uses the mock backend only.' }
    $initialSettings.NanaBox.NetworkAdapters = @(
        @{Connected=$false;EndpointId=[guid]::NewGuid().ToString();MacAddress='00-15-5D-20-30-41'},
        @{Connected=$false;EndpointId=[guid]::NewGuid().ToString();MacAddress=''})
}
if ($GuestFilesystemAccessFocused) {
    $initialSettings.NanaBox.GuestFilesystemAccess = @{
        Enabled=$false; ReadOnly=$true; Alias=''; AuthorizedUserSids=@()
    }
}
if ($GuestFilesystemHostApprovalFocused) {
    $currentSid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $initialSettings.NanaBox.GuestFilesystemAccess = @{
        Enabled=$true; ReadOnly=$true; Alias='HostApprovalTest'; AuthorizedUserSids=@($currentSid)
    }
}
if ($VisualOnly) {
    if ($HostIntegration) { throw 'Visual review uses the mock backend only.' }
    $shareRoot = Join-Path $OutputDirectory 'Sample projects'
    New-Item -ItemType Directory -Path $shareRoot -Force | Out-Null
    $initialSettings.NanaBox.Name = 'Development workstation'
    $initialSettings.NanaBox.GuestType = $VisualGuest
    $initialSettings.NanaBox.ProcessorCount = 4
    $initialSettings.NanaBox.MemorySize = 8192
    if ($VisualVariants) { $initialSettings.NanaBox.Gpu = @{AssignmentMode='List';SelectedDevices=@('UI-test-GPU')} }
    $initialSettings.NanaBox.NetworkAdapters = @(
        @{Connected=$true;EndpointId=[guid]::NewGuid().ToString();MacAddress='00-15-5D-12-34-01'},
        @{Connected=$false;EndpointId=[guid]::NewGuid().ToString();MacAddress='00-15-5D-12-34-02'})
    $initialSettings.NanaBox.ScsiDevices = @(
        @{Type='VirtualDisk';Path=(Join-Path $OutputDirectory 'System.vhdx')},
        @{Type='VirtualDisk';Path=(Join-Path $OutputDirectory 'Projects.vhdx')})
    $initialSettings.NanaBox.Plan9Shares = @(
        @{Name='Projects';Path=$shareRoot;Port=564;ReadOnly=$false;AutoMount=$true;LinuxMetadata=$true},
        @{Name='Archives';Path=$shareRoot;Port=565;ReadOnly=$true;AutoMount=$false})
    $initialSettings.NanaBox.VirtualSmbShares = @(@{Name='Shared files';Path=$shareRoot;ReadOnly=$true;AutoMount=$true})
}
$initial = $initialSettings | ConvertTo-Json -Depth 10
[IO.File]::WriteAllText($config,$initial,(New-Object Text.UTF8Encoding($true)))

$mode = if ($HostIntegration) { '--edit-config-integration-test' } else { '--edit-config-test' }
$launchArguments = $mode + ' "' + $config + '"'
if ($GuestFilesystemAccessFocused) {
    $existingWindows = @(Get-Process -Name NanaBox -ErrorAction SilentlyContinue | ForEach-Object {
        'PID={0}; Title={1}; MainWindow=0x{2:X}; Start={3:o}' -f $_.Id,$_.MainWindowTitle,$_.MainWindowHandle,$_.StartTime
    })
    $context = @("Executable=$Executable", "Arguments=$launchArguments", "Config=$config", 'Existing NanaBox processes:') + $existingWindows
    [IO.File]::WriteAllLines((Join-Path $OutputDirectory 'launch-context.txt'),$context,[Text.UTF8Encoding]::new($false))
}
$previousLayoutTraceFlag = [Environment]::GetEnvironmentVariable('NANABOX_TEST_TRACE_LAYOUT','Process')
try {
    if ($TraceLayout) { [Environment]::SetEnvironmentVariable('NANABOX_TEST_TRACE_LAYOUT','1','Process') }
    $process = Start-NanaBoxUITestProcess $Executable $launchArguments
} finally {
    [Environment]::SetEnvironmentVariable('NANABOX_TEST_TRACE_LAYOUT',$previousLayoutTraceFlag,'Process')
}
if ($GuestFilesystemAccessFocused) {
    Add-Content -LiteralPath (Join-Path $OutputDirectory 'launch-context.txt') -Value ('Child PID={0}; HasExited={1}; ExitCode={2}; MainWindow=0x{3:X}; Title={4}' -f
        $process.Id,$process.HasExited,$(if ($process.HasExited) { $process.ExitCode } else { '<running>' }),$process.MainWindowHandle,$process.MainWindowTitle)
}
$dumpMonitor = $null
$visualManifest = New-Object 'System.Collections.Generic.List[object]'
$root = [System.Windows.Automation.AutomationElement]::RootElement
$pidCondition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, [int]$process.Id)
$desc = [System.Windows.Automation.TreeScope]::Descendants
$children = [System.Windows.Automation.TreeScope]::Children
function Find-Control([string]$Id, [switch]$Optional) {
    $until = [DateTime]::UtcNow.AddSeconds(25)
    do {
        if ($process.HasExited) { throw "NanaBox exited: $($process.ExitCode)" }
        $condition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty, $Id)
        foreach ($handle in [NanaBoxNativeDialogs]::Windows($process.Id,$false)) {
            try {
                $w = [System.Windows.Automation.AutomationElement]::FromHandle($handle)
                $e = $w.FindFirst($desc,$condition)
                if ($null -ne $e) { return $e }
            } catch [System.Windows.Automation.ElementNotAvailableException] {
                # XAML can replace the content HWND while a navigation refresh is in flight.
                # Ignore this stale snapshot and let the bounded lookup retry.
            }
        }
        if ($Optional) { return $null }
        Start-Sleep -Milliseconds 200
    } while ([DateTime]::UtcNow -lt $until)
    $process.Refresh()
    Write-Warning ("UI lookup failed: Id={0}; PID={1}; Exited={2}; Executable={3}" -f $Id,$process.Id,$process.HasExited,$Executable)
    foreach ($handle in [NanaBoxNativeDialogs]::Windows($process.Id,$false)) {
        Write-Warning ([NanaBoxNativeDialogs]::DescribeWindow($handle))
    }
    throw "UI control unavailable: $Id"
}
function Pattern($element, $pattern) {
    $result = $null
    if (-not $element.TryGetCurrentPattern($pattern,[ref]$result)) {
        throw "Automation pattern unavailable: $($element.Current.AutomationId) / $pattern"
    }
    return $result
}
function Scroll($e) {
    $s = $null
    if ($e.TryGetCurrentPattern([System.Windows.Automation.ScrollItemPattern]::Pattern,[ref]$s)) { $s.ScrollIntoView() }
}
function Invoke-Control([string]$id) {
    Write-Host "Invoke: $id"
    $e = Find-Control $id
    Scroll $e
    (Pattern $e ([System.Windows.Automation.InvokePattern]::Pattern)).Invoke()
}
function Set-Text([string]$id,[string]$value) {
    $e = Find-Control $id
    Scroll $e
    (Pattern $e ([System.Windows.Automation.ValuePattern]::Pattern)).SetValue($value)
    if ((Get-Text $id) -cne $value) { throw "Value not accepted: $id" }
}
function Get-Text([string]$id) {
    return (Pattern (Find-Control $id) ([System.Windows.Automation.ValuePattern]::Pattern)).Current.Value
}
function Set-Range([string]$id,[double]$value) {
    $control = Find-Control ($id+'Slider')
    Scroll $control
    $range = Pattern $control ([System.Windows.Automation.RangeValuePattern]::Pattern)
    $range.SetValue($value)
    $until = [DateTime]::UtcNow.AddSeconds(3)
    do {
        $actual = Get-Text ($id+'TextBox')
        if ([math]::Abs([double]$actual - $value) -lt 0.00001) { return }
        Start-Sleep -Milliseconds 50
    } while ([DateTime]::UtcNow -lt $until)
    throw "Slider and numeric field did not synchronize: $id"
}
function Set-Check([string]$id,[bool]$value) {
    $p = Pattern (Find-Control $id) ([System.Windows.Automation.TogglePattern]::Pattern)
    for ($n=0; $n -lt 3; $n++) {
        if (($p.Current.ToggleState -eq [System.Windows.Automation.ToggleState]::On) -eq $value) { return }
        $p.Toggle()
    }
    throw "Toggle failed: $id"
}
function Select-Tab([string]$id) {
    $parentId = switch -Regex ($id) {
        '^DeviceGpu' { 'TabGpu'; break }
        '^DeviceStorage' { 'TabStorage'; break }
        '^DeviceNetwork' { 'TabNetwork'; break }
        '^(Device(Plan9|Smb)|TabGuestMounts)' { 'TabShares'; break }
        '^TabGuest(Clock|Files|FilesystemAccess)$' { 'TabGuestTools'; break }
        '^TabSession(Redirection|Display)$' { 'TabSession'; break }
        '^TabHost(Switches|Firewall)$' { 'TabHostManagement'; break }
        '^(HostSwitchCreate|HostSwitch_)' { 'TabHostSwitches'; break }
        '^Tab(Advanced|Security|Firmware)$' { 'TabGeneral'; break }
    }
    if ($parentId) {
        $parent = Find-Control $parentId
        Scroll $parent
        $expand = $null
        if ($parent.TryGetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern,[ref]$expand) -and
            $expand.Current.ExpandCollapseState -eq [System.Windows.Automation.ExpandCollapseState]::Collapsed) {
            $expand.Expand()
        }
    }
    $e = Find-Control $id
    Scroll $e
    $expectedHeading = $e.Current.Name
    (Pattern $e ([System.Windows.Automation.SelectionItemPattern]::Pattern)).Select()
    $until = [DateTime]::UtcNow.AddSeconds(8)
    do {
        $heading = Find-Control 'SectionHeading' -Optional
        if ($null -ne $heading -and $heading.Current.Name -eq $expectedHeading) { return }
        Start-Sleep -Milliseconds 80
    } while ([DateTime]::UtcNow -lt $until)
    throw "Selected settings section did not appear: $id"
}
function Select-Choice([string]$id,[string]$choice) {
    $e = Find-Control $id
    Scroll $e
    $expand = Pattern $e ([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
    $expand.Expand()
    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    $item = $null
    $scroll = $null
    $canScroll = $e.TryGetCurrentPattern([System.Windows.Automation.ScrollPattern]::Pattern,[ref]$scroll) -and
        $scroll.Current.VerticallyScrollable
    $nextPercent = if ($canScroll) { [Math]::Max(0,$scroll.Current.VerticalScrollPercent) } else { 100 }
    do {
        if ($process.HasExited) { throw "NanaBox exited while opening choice $choice (exit $($process.ExitCode))" }
        $item = Find-Control $choice -Optional
        if ($null -eq $item) {
            if ($canScroll -and $nextPercent -lt 100) {
                $step = [Math]::Max(5,$scroll.Current.VerticalViewSize * 0.75)
                $nextPercent = [Math]::Min(100,$nextPercent + $step)
                $scroll.SetScrollPercent(-1,$nextPercent)
            }
            Start-Sleep -Milliseconds 100
        }
    } while ($null -eq $item -and [DateTime]::UtcNow -lt $deadline)
    if ($null -eq $item) {
        $itemType = New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
            [System.Windows.Automation.ControlType]::ListItem)
        $candidates = New-Object 'System.Collections.Generic.List[string]'
        $scrollables = New-Object 'System.Collections.Generic.List[string]'
        $scrollPattern = [System.Windows.Automation.ScrollPattern]::Pattern
        foreach ($window in $root.FindAll($children,$pidCondition)) {
            $windowElement = [System.Windows.Automation.AutomationElement]::FromHandle($window.Current.NativeWindowHandle)
            $windowScroll = $null
            if ($windowElement.TryGetCurrentPattern($scrollPattern,[ref]$windowScroll) -and $windowScroll.Current.VerticallyScrollable) {
                $scrollables.Add(('Window Id={0};Name={1};Percent={2}' -f $windowElement.Current.AutomationId,$windowElement.Current.Name,$windowScroll.Current.VerticalScrollPercent))
            }
            foreach ($candidate in $window.FindAll($desc,$itemType)) {
                $candidates.Add(('Id={0};Name={1};Offscreen={2}' -f
                    $candidate.Current.AutomationId,$candidate.Current.Name,$candidate.Current.IsOffscreen))
            }
            foreach ($candidate in $window.FindAll($desc,[System.Windows.Automation.Condition]::TrueCondition)) {
                $scroll = $null
                try {
                    if ($candidate.TryGetCurrentPattern($scrollPattern,[ref]$scroll) -and $scroll.Current.VerticallyScrollable) {
                        $scrollables.Add(('Id={0};Name={1};Percent={2};ViewSize={3}' -f
                            $candidate.Current.AutomationId,$candidate.Current.Name,$scroll.Current.VerticalScrollPercent,$scroll.Current.VerticalViewSize))
                    }
                } catch [System.Windows.Automation.ElementNotAvailableException] {}
            }
        }
        [IO.File]::WriteAllLines((Join-Path $OutputDirectory 'missing-combo-choice-items.txt'),
            $candidates,[Text.UTF8Encoding]::new($false))
        [IO.File]::WriteAllLines((Join-Path $OutputDirectory 'missing-combo-choice-scrollables.txt'),
            $scrollables,[Text.UTF8Encoding]::new($false))
        throw "ComboBox choice unavailable after bounded wait: $id / $choice; candidate item evidence: missing-combo-choice-items.txt"
    }
    Scroll $item
    (Pattern $item ([System.Windows.Automation.SelectionItemPattern]::Pattern)).Select()
    if ($expand.Current.ExpandCollapseState -eq [System.Windows.Automation.ExpandCollapseState]::Expanded) { $expand.Collapse() }
}
function Invoke-MenuFlyoutElement($element) {
    Scroll $element
    $pattern = $null
    if ($element.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern,[ref]$pattern)) { $pattern.Invoke(); return }
    $pattern = $null
    if ($element.TryGetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern,[ref]$pattern)) { $pattern.Select(); return }
    $pattern = $null
    if ($element.TryGetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern,[ref]$pattern)) {
        if ($pattern.Current.ToggleState -ne [System.Windows.Automation.ToggleState]::On) { $pattern.Toggle() }
        return
    }
    throw "MenuFlyout item has no supported action pattern: $($element.Current.AutomationId)"
}
function Select-MenuFlyoutChoice([string]$buttonId,[string]$itemId) {
    Invoke-Control $buttonId
    Invoke-MenuFlyoutElement (Find-Control $itemId)
}
function Select-MenuFlyoutItemByName([string]$buttonId,[string]$namePattern) {
    Invoke-Control $buttonId
    $until = [DateTime]::UtcNow.AddSeconds(10)
    $type = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty,[System.Windows.Automation.ControlType]::MenuItem)
    do {
        if ($process.HasExited) { throw "NanaBox exited while opening menu $buttonId (exit $($process.ExitCode))" }
        try {
            foreach ($window in [NanaBoxNativeDialogs]::Windows($process.Id,$false)) {
                $rootWindow = [System.Windows.Automation.AutomationElement]::FromHandle($window)
                foreach ($item in $rootWindow.FindAll($desc,$type)) {
                    if ($item.Current.Name -match $namePattern) {
                        $itemName = $item.Current.Name
                        Invoke-MenuFlyoutElement $item
                        return $itemName
                    }
                }
            }
        } catch [System.Windows.Automation.ElementNotAvailableException] {
            # MenuFlyout presenters can recreate their elements between query and invoke.
        }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $until)
    throw "MenuFlyout item unavailable: $buttonId / $namePattern"
}
function Set-PropertyValue([string]$id,$value) {
    if ($null -eq $value) {
        Select-Choice ($id+'_Type') ($id+'_Type_Empty')
    } elseif ($value -is [System.Management.Automation.PSCustomObject] -or $value -is [System.Collections.IDictionary]) {
        Select-Choice ($id+'_Type') ($id+'_Type_Object')
        Set-PropertyChildren $id $value
    } elseif ($value -is [array]) {
        Select-Choice ($id+'_Type') ($id+'_Type_List')
        Set-PropertyChildren $id $value
    } elseif ($value -is [bool]) {
        Select-Choice ($id+'_Type') ($id+'_Type_Boolean')
        Set-Check ($id+'_Value') $value
    } elseif ($value -is [double] -or $value -is [decimal] -or $value -is [single]) {
        Select-Choice ($id+'_Type') ($id+'_Type_Decimal')
        Set-Text ($id+'_Value') ([string]$value)
    } elseif ($value -is [ValueType]) {
        Select-Choice ($id+'_Type') ($id+'_Type_Integer')
        Set-Text ($id+'_Value') ([string]$value)
    } else {
        Select-Choice ($id+'_Type') ($id+'_Type_Text')
        Set-Text ($id+'_Value') ([string]$value)
    }
}
function Set-PropertyChildren([string]$id,$value) {
    $index = 0
    if ($value -is [array]) {
        foreach ($entry in $value) {
            Invoke-Control ($id+'_Add')
            Set-PropertyValue ($id+'_'+$index) $entry
            $index++
        }
    } else {
        foreach ($property in $value.PSObject.Properties) {
            Invoke-Control ($id+'_Add')
            $child = $id+'_'+$index
            Set-Text ($child+'_Name') $property.Name
            Set-PropertyValue $child $property.Value
            $index++
        }
    }
}
function Set-StructuredProperties([string]$id,[string]$data) {
    Invoke-Control ($id+'_Clear')
    Set-PropertyChildren $id ($data | ConvertFrom-Json)
}
function Wait-Result([string]$id,[scriptblock]$predicate,[int]$seconds=90) {
    $until = [DateTime]::UtcNow.AddSeconds($seconds)
    $lastReport = ''
    do {
        if ($process.HasExited) { throw "NanaBox exited while waiting for $id (exit $($process.ExitCode))" }
        try {
            $report = "$config.$id.result"
            if (-not (Test-Path -LiteralPath $report)) { Start-Sleep -Milliseconds 100; continue }
            $raw = Read-NanaBoxUITestReport $report
            $lastReport = $raw
            $result = $raw | ConvertFrom-Json
            if ($null -ne $result -and (& $predicate $result)) { return $result }
        } catch {}
        Start-Sleep -Milliseconds 250
    } while ([DateTime]::UtcNow -lt $until)
    $stack = Get-PSCallStack
    $callSite = if ($stack.Count -gt 1) { $stack[1].Position.ToString() } else { '<unknown call site>' }
    throw "Operation did not return the expected result: $id; call site: $callSite; last report: $lastReport"
}
function Select-ByName([string]$id,[string]$prefix,[switch]$Optional) {
    $until = [DateTime]::UtcNow.AddSeconds(15)
    $p = $null
    $type = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty,[System.Windows.Automation.ControlType]::ListItem)
    do {
        try {
            $e = Find-Control $id
            Scroll $e
            $p = Pattern $e ([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
            if ($p.Current.ExpandCollapseState -ne [System.Windows.Automation.ExpandCollapseState]::Expanded) { $p.Expand() }
            foreach ($w in $root.FindAll($children,$pidCondition)) {
                foreach ($item in $w.FindAll($desc,$type)) {
                    if ($item.Current.AutomationId.StartsWith(($id+'_'),[StringComparison]::Ordinal) -and
                        $item.Current.Name.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) {
                        Scroll $item
                        (Pattern $item ([System.Windows.Automation.SelectionItemPattern]::Pattern)).Select()
                        if ($p.Current.ExpandCollapseState -eq [System.Windows.Automation.ExpandCollapseState]::Expanded) { $p.Collapse() }
                        return $true
                    }
                }
            }
        } catch [System.Windows.Automation.ElementNotAvailableException] {
            # ComboBox popups can rebuild their virtualized list items between enumeration and Select.
        }
        Start-Sleep -Milliseconds 200
    } while ([DateTime]::UtcNow -lt $until)
    if ($null -ne $p -and $p.Current.ExpandCollapseState -eq [System.Windows.Automation.ExpandCollapseState]::Expanded) { $p.Collapse() }
    if ($Optional) { return $false }
    throw "ComboBox item unavailable: $id / $prefix"
}
function Confirm-Change([string]$id) {
    Invoke-ModalAction $process.Id $id { Invoke-NativeDialogButton $process.Id 6 }
}
function Assert-Equal($actual,$expected,[string]$description) {
    if ($actual -ne $expected) { throw "$description : expected [$expected], got [$actual]" }
}
function Assert-Hidden([string]$id) {
    $e = Find-Control $id -Optional
    if ($null -ne $e -and -not $e.Current.IsOffscreen) { throw "Irrelevant field is visible: $id" }
}
function Assert-Missing([string]$id) {
    if ($null -ne (Find-Control $id -Optional)) { throw "Unexpected control: $id" }
}
function Find-TextByName([string]$Pattern) {
    $textCondition = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
        [System.Windows.Automation.ControlType]::Text)
    foreach ($handle in [NanaBoxNativeDialogs]::Windows($process.Id,$false)) {
        try {
            $window = [System.Windows.Automation.AutomationElement]::FromHandle($handle)
            foreach ($text in $window.FindAll($desc,$textCondition)) {
                if ($text.Current.Name -match $Pattern) { return $text }
            }
        } catch [System.Windows.Automation.ElementNotAvailableException] { }
    }
    return $null
}
function Save-Config {
    $old = (Get-Item -LiteralPath $config).LastWriteTimeUtc
    Invoke-Control 'ApplyButton'
    $deadline = [DateTime]::UtcNow.AddSeconds(20)
    do {
        if ((Get-Item -LiteralPath $config).LastWriteTimeUtc -gt $old) {
            try { return (Get-Content -LiteralPath $config -Raw | ConvertFrom-Json).NanaBox } catch {}
        }
        Start-Sleep -Milliseconds 200
    } while ([DateTime]::UtcNow -lt $deadline)
    throw 'Configuration was not saved'
}
function Capture([string]$name) {
    if ($SkipScreenshots) { return }
    Start-Sleep -Milliseconds 350
    $windowHandle = [NanaBoxNativeDialogs]::MainWindow($process.Id)
    if ($windowHandle -eq [IntPtr]::Zero) { throw 'No visible native NanaBox window for capture' }
    $path = Join-Path $OutputDirectory ($name+'.png')
    Save-NanaBoxWindowScreenshot $Executable $windowHandle $path
    $metadata = [IO.File]::ReadAllText($path+'.window.txt')
    if ($metadata -notmatch '\bPID=(\d+)\b' -or [int]$Matches[1] -ne $process.Id) {
        throw "Captured HWND does not belong to the test process $($process.Id): $metadata"
    }
}
try {
    if ($VmmsFocused) {
        if ($VisualOnly -or $HostIntegration) { throw 'VMMS focused diagnostics use the mock backend only.' }
        Select-Tab 'TabVmms'
        Invoke-Control 'HcsInventoryButton'
        $null = Wait-Result 'VmmsResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcsInventory'}
        Invoke-Control 'VmmsListButton'
        $null = Wait-Result 'VmmsResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'VmmsList'}
        Select-Choice 'VmmsActionComboBox' 'VmmsCreate'
        Set-Text 'VmmsNameTextBox' 'Focused VMMS UI test'
        Select-Choice 'VmmsGenerationComboBox' 'VmmsGeneration2'
        Set-Text 'VmmsMemoryTextBox' '1024'
        Confirm-Change 'VmmsExecuteButton'
        $created = Wait-Result 'VmmsResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'VmmsCreate'}
        $null = Select-ByName 'VmmsMachinesComboBox' 'Focused VMMS UI test ('
        Select-Choice 'VmmsActionComboBox' 'VmmsDiskAttach'
        Set-Text 'VmmsDevicePathTextBox' 'C:\Test.vhdx'
        Set-Text 'VmmsControllerLocationTextBox' '2'
        Confirm-Change 'VmmsExecuteButton'
        $attached = Wait-Result 'VmmsResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'VmmsDiskAttach'}
        Select-Choice 'VmmsActionComboBox' 'VmmsDiskQoS'
        $combo = Find-Control 'VmmsDevicesComboBox'
        Scroll $combo
        $expand = Pattern $combo ([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
        $expand.Expand()
        $items = New-Object 'System.Collections.Generic.List[string]'
        $itemType = New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
            [System.Windows.Automation.ControlType]::ListItem)
        foreach ($window in $root.FindAll($children,$pidCondition)) {
            foreach ($item in $window.FindAll($desc,$itemType)) {
                if ($item.Current.AutomationId.StartsWith('VmmsDevicesComboBox_',[StringComparison]::Ordinal)) {
                    $items.Add(('Id={0};Name={1};Offscreen={2}' -f $item.Current.AutomationId,$item.Current.Name,$item.Current.IsOffscreen))
                }
            }
        }
        [IO.File]::WriteAllLines((Join-Path $OutputDirectory 'vmms-device-items.txt'),$items,[Text.UTF8Encoding]::new($false))
        if ($expand.Current.ExpandCollapseState -eq [System.Windows.Automation.ExpandCollapseState]::Expanded) { $expand.Collapse() }
        if (-not ($items | Where-Object { $_ -like '*Name=C:\Test.vhdx (*' })) {
            $resultPath = $config + '.VmmsResultTextBox.result'
            throw "VMMS disk attach succeeded but its device item was absent from UIA. See vmms-device-items.txt and $resultPath"
        }
        Write-Host 'Focused VMMS mock attached a disk and exposed its device choice to UIA; no host VMMS API was used.'
        return
    }
    if ($VisualOnly) {
        $null = Find-Control 'NameTextBox'
        $window = [System.Windows.Automation.AutomationElement]::FromHandle([NanaBoxNativeDialogs]::MainWindow($process.Id))
        $scale = [NanaBoxNativeDialogs]::GetDpiForWindow([NanaBoxNativeDialogs]::MainWindow($process.Id)) / 96.0
        if ($scale -le 0) { throw 'Cannot query visual review DPI' }
        [NanaBoxNativeDialogs]::ResizeWithinWorkArea([NanaBoxNativeDialogs]::MainWindow($process.Id),[int](940 * $scale),[int](720 * $scale))
        $reviewPages = @('General','Security','Firmware','Advanced','Gpu','Storage','Network','Shares','Session','SessionRedirection','SessionDisplay','Serial','GuestTools','GuestMounts','GuestClock','GuestFiles','HostManagement','HostSwitches','HostFirewall','Vmms','Hcn') | ForEach-Object { @{Id=('Tab'+$_);Section=$_} }
        $reviewPages += @(
            @{Id='DeviceStorage0';Section='Storage'}, @{Id='DeviceStorage1';Section='Storage'},
            @{Id='DeviceNetwork0';Section='Network'}, @{Id='DeviceNetwork1';Section='Network'},
            @{Id='DevicePlan90';Section='Shares'}, @{Id='DevicePlan91';Section='Shares'},
            @{Id='DeviceSmb0';Section='Shares'})
        if ($VisualVariants) {
            # Enumerate every actual action form without running its mutation.
            # Only the explicit read-only mock operations below are invoked.
            [xml]$layout = [IO.File]::ReadAllText((Join-Path (Split-Path -Parent $PSScriptRoot) 'NanaBox\VirtualMachineSettingsPage.xaml'))
            $namespaces = New-Object Xml.XmlNamespaceManager($layout.NameTable)
            $namespaces.AddNamespace('x','http://schemas.microsoft.com/winfx/2006/xaml')
            foreach ($form in @(
                @{Navigation='TabVmms';Section='Vmms';Control='VmmsActionComboBox'},
                @{Navigation='TabHcn';Section='Hcn';Control='HcnKindComboBox'})) {
                $picker = $layout.SelectSingleNode("//*[@x:Name='$($form.Control)']",$namespaces)
                foreach ($item in $picker.ChildNodes) {
                    if ($item.LocalName -ne 'ComboBoxItem') { continue }
                    $choice = $item.GetAttribute('AutomationProperties.AutomationId')
                    if (-not $choice) { throw "Visual action has no automation ID: $($form.Control)" }
                    $reviewPages += @{Id=$form.Navigation;Section=$form.Section;Variant=$choice;ChoiceControl=$form.Control;Choice=$choice}
                }
            }
            $reviewPages += @(
                @{Id='DeviceGpu0';Section='Gpu';Variant='expert';Toggle='GpuAdapterExpertCheckBox'},
                @{Id='DeviceNetwork0';Section='Network';Variant='expert';Toggle='NetworkAdapterExpertCheckBox'},
                @{Id='DeviceSmb0';Section='Shares';Variant='options';Toggle='VirtualSmbShowOptions'},
                @{Id='TabNetwork';Section='Network';Variant='mirrored';Toggle='MirroredNetworkingCheckBox'},
                @{Id='TabHostManagement';Section='HostManagement';Variant='nat';ChoiceControl='NetworkModeComboBox';Choice='NetworkModeNat'},
                @{Id='TabHostManagement';Section='HostManagement';Variant='custom';Toggle='NetworkExpertCheckBox'},
                @{Id='TabGuestTools';Section='GuestTools';Variant='heartbeat';Invoke='GuestHeartbeatButton';Result='GuestToolsResult'},
                @{Id='TabGuestTools';Section='GuestTools';Variant='information';Invoke='GuestInformationButton';Result='GuestToolsResult'},
                @{Id='TabGuestTools';Section='GuestTools';Variant='error';Invoke='GuestDiagnosticsButton';Result='GuestToolsResult'},
                @{Id='TabGuestClock';Section='GuestTools';Variant='offset';Invoke='GuestClockQueryButton';Result='GuestToolsResult'},
                @{Id='TabGuestMounts';Section='GuestTools';Variant='mounts';Invoke='GuestPlan9Button';Result='GuestToolsResult'},
                @{Id='TabHostSwitches';Section='HostManagement';Variant='list';Invoke='SwitchListButton';Result='HostManagementResult'},
                @{Id='TabHostFirewall';Section='HostManagement';Variant='list';Invoke='CreatorListButton';Result='HostManagementResult'},
                @{Id='TabVmms';Section='Vmms';Variant='inventory';Invoke='VmmsListButton';Result='VmmsResultTextBox'})
        }
        $startIndex = -1
        for ($index = 0; $index -lt $reviewPages.Count; $index++) {
            if ($reviewPages[$index].Id -eq $VisualStartAt) { $startIndex = $index; break }
        }
        if ($startIndex -lt 0) { throw "Unknown visual navigation start: $VisualStartAt" }
        $reviewPages = @($reviewPages | Select-Object -Skip $startIndex)
        foreach ($reviewPage in $reviewPages) {
            $section = $reviewPage.Section
            if ($section -in @('GuestMounts','GuestClock','GuestFiles')) { $section = 'GuestTools' }
            if ($section -in @('SessionRedirection','SessionDisplay')) { $section = 'Session' }
            if ($section -in @('HostSwitches','HostFirewall')) { $section = 'HostManagement' }
            Select-Tab $reviewPage.Id
            if ($reviewPage.ChoiceControl) { Select-Choice $reviewPage.ChoiceControl $reviewPage.Choice }
            if ($reviewPage.Toggle) { Set-Check $reviewPage.Toggle $true }
            if ($reviewPage.Invoke) {
                $resultPath = $config + '.' + $reviewPage.Result + '.result'
                $previousWrite = if (Test-Path -LiteralPath $resultPath) { (Get-Item -LiteralPath $resultPath).LastWriteTimeUtc } else { [DateTime]::MinValue }
                Invoke-Control $reviewPage.Invoke
                $deadline = [DateTime]::UtcNow.AddSeconds(15)
                do {
                    if ((Test-Path -LiteralPath $resultPath) -and (Get-Item -LiteralPath $resultPath).LastWriteTimeUtc -gt $previousWrite) { break }
                    if ([DateTime]::UtcNow -ge $deadline) { throw "Visual mock operation did not finish: $($reviewPage.Invoke)" }
                    Start-Sleep -Milliseconds 100
                } while ($true)
            }
            $viewer = Find-Control ('Section'+$section)
            $scroll = $null
            $canScroll = $viewer.TryGetCurrentPattern([System.Windows.Automation.ScrollPattern]::Pattern,[ref]$scroll)
            if ($canScroll -and $scroll.Current.VerticallyScrollable) { $scroll.SetScrollPercent(-1,0) }
            Start-Sleep -Milliseconds 250
            $reachedBottom = $false
            for ($page = 0; $page -lt 30; $page++) {
                $variantSuffix = if ($reviewPage.Variant) { '-' + $reviewPage.Variant } else { '' }
                $captureName = 'visual-'+$VisualGuest+'-'+$reviewPage.Id+$variantSuffix+'-'+$page.ToString('00')
                Capture $captureName
                $visualManifest.Add(@{Navigation=$reviewPage.Id;Variant=$reviewPage.Variant;Section=$section;Image=($captureName+'.png');
                    ScrollPercent=$(if ($canScroll) { $scroll.Current.VerticalScrollPercent } else { 0 })})
                if ($CrashDumpTool -and $reviewPage.Id -eq 'TabGeneral' -and $page -eq 0) {
                    $dumpStart = New-Object Diagnostics.ProcessStartInfo
                    $dumpStart.FileName = (Resolve-Path -LiteralPath $CrashDumpTool).Path
                    $dumpStart.Arguments = '-accepteula -ma -e -n 1 ' + $process.Id + ' "' + (Join-Path $OutputDirectory 'ScrollCrash-full.dmp') + '"'
                    $dumpStart.UseShellExecute = $false
                    $dumpStart.CreateNoWindow = $true
                    $dumpStart.RedirectStandardOutput = $true
                    $dumpStart.RedirectStandardError = $true
                    $dumpMonitor = [Diagnostics.Process]::Start($dumpStart)
                    $dumpOutput = $dumpMonitor.StandardOutput.ReadToEndAsync()
                    $dumpError = $dumpMonitor.StandardError.ReadToEndAsync()
                    Start-Sleep -Seconds 2
                    if ($dumpMonitor.HasExited) { throw "Crash monitor did not attach: $($dumpError.GetAwaiter().GetResult())" }
                }
                if ($PauseForDebugger -and $reviewPage.Id -eq 'TabGeneral' -and $page -eq 0) {
                    # Attach only after the first visible page is verified. Attaching
                    # while XAML initializes can interfere with automation discovery.
                    $ready = Join-Path $OutputDirectory 'debug-ready.json'
                    @{ProcessId=$process.Id;Executable=$Executable} | ConvertTo-Json | Set-Content -LiteralPath $ready -Encoding UTF8
                    $deadline = [DateTime]::UtcNow.AddSeconds(45)
                    while (-not (Test-Path -LiteralPath ($ready+'.continue'))) {
                        if ($process.HasExited) { throw "NanaBox exited while waiting for debugger: $($process.ExitCode)" }
                        if ([DateTime]::UtcNow -ge $deadline) { throw 'Debugger attachment was not acknowledged within 45 seconds' }
                        Start-Sleep -Milliseconds 200
                    }
                }
                if (-not $canScroll -or -not $scroll.Current.VerticallyScrollable -or $scroll.Current.VerticalScrollPercent -ge 99.9) {
                    $reachedBottom = $true
                    break
                }
                $previous = $scroll.Current.VerticalScrollPercent
                $viewSize = $scroll.Current.VerticalViewSize
                $step = if ($viewSize -lt 100) { [Math]::Max(5,80 * $viewSize / (100 - $viewSize)) } else { 100 }
                $target = [Math]::Min(100,$previous + $step)
                $scroll.SetScrollPercent(-1,$target)
                $deadline = [DateTime]::UtcNow.AddSeconds(3)
                do {
                    Start-Sleep -Milliseconds 100
                    $actual = $scroll.Current.VerticalScrollPercent
                } while ($actual -le ($previous + 0.01) -and [DateTime]::UtcNow -lt $deadline)
                if ($actual -le ($previous + 0.01)) { throw "Visual review could not scroll: $section; previous=$previous actual=$actual target=$target viewSize=$viewSize" }
            }
            if (-not $reachedBottom) { throw "Visual review reached its viewport limit before the bottom: $($reviewPage.Id)" }
        }
        Write-Host "Captured settings sections and scroll pages starting at $VisualStartAt for $VisualGuest using the mock backend."
        return
    }
    if ($PolicyFocused) {
        Select-Tab 'TabAdvanced'
        $unknownPolicyId = 'CompatibilityPolicy_UnknownFuturePolicy'
        $unknownPolicy = Pattern (Find-Control $unknownPolicyId) ([System.Windows.Automation.TogglePattern]::Pattern)
        Assert-Equal $unknownPolicy.Current.ToggleState ([System.Windows.Automation.ToggleState]::On) 'Unknown policy initially preserved'
        Set-Check $unknownPolicyId $false
        Set-Check $unknownPolicyId $true
        Assert-Equal $unknownPolicy.Current.ToggleState ([System.Windows.Automation.ToggleState]::On) 'Unknown policy removal canceled'
        Set-Check 'CompatibilityPolicy_LegacyGpaLayout' $true
        Capture 'policy-selections'
        Scroll (Find-Control $unknownPolicyId)
        $policyScroll = Pattern (Find-Control 'SectionAdvanced') ([System.Windows.Automation.ScrollPattern]::Pattern)
        if ($policyScroll.Current.VerticallyScrollable) { $policyScroll.SetScrollPercent(-1,100) }
        Start-Sleep -Milliseconds 250
        Capture 'policy-unknown-retained'

        $configurationBeforePolicyConflict = [IO.File]::ReadAllText($config)
        Set-Check 'CompatibilityPolicy_ForceLegacyHcl' $true
        Set-Check 'CompatibilityPolicy_ForceCurrentHcl' $true
        Invoke-Control 'ApplyButton'
        $policyConflictStatus = ''
        $policyConflictDeadline = [DateTime]::UtcNow.AddSeconds(8)
        do {
            $policyConflictStatus = Get-Text 'ConfigurationStatusTextBox'
            if ($policyConflictStatus -match 'HCL') { break }
            Start-Sleep -Milliseconds 100
        } while ([DateTime]::UtcNow -lt $policyConflictDeadline)
        if ($policyConflictStatus -notmatch 'HCL') { throw "HCL policy conflict was not reported: $policyConflictStatus" }
        Assert-Equal ([IO.File]::ReadAllText($config)) $configurationBeforePolicyConflict 'Rejected HCL conflict does not write configuration'
        Capture 'policy-hcl-conflict-rejected'
        Set-Check 'CompatibilityPolicy_ForceLegacyHcl' $false
        Set-Check 'CompatibilityPolicy_ForceCurrentHcl' $false

        $savedPolicies = Save-Config
        Assert-Equal ($savedPolicies.Policies -join ',') 'LegacyGpaLayout,UnknownFuturePolicy' 'Compatibility policies saved'
        Invoke-Control 'ReloadButton'
        Select-Tab 'TabAdvanced'
        Assert-Equal (Pattern (Find-Control 'CompatibilityPolicy_LegacyGpaLayout') ([System.Windows.Automation.TogglePattern]::Pattern)).Current.ToggleState ([System.Windows.Automation.ToggleState]::On) 'Legacy GPA policy reloaded'
        Assert-Equal (Pattern (Find-Control $unknownPolicyId) ([System.Windows.Automation.TogglePattern]::Pattern)).Current.ToggleState ([System.Windows.Automation.ToggleState]::On) 'Unknown policy reloaded'
        Capture 'policy-saved-reloaded'
        Scroll (Find-Control $unknownPolicyId)
        $policyScroll = Pattern (Find-Control 'SectionAdvanced') ([System.Windows.Automation.ScrollPattern]::Pattern)
        if ($policyScroll.Current.VerticallyScrollable) { $policyScroll.SetScrollPercent(-1,100) }
        Start-Sleep -Milliseconds 250
        Capture 'policy-saved-reloaded-bottom'

        Set-Check $unknownPolicyId $false
        Capture 'policy-unknown-removal-pending'
        $removedPolicies = Save-Config
        Assert-Equal ($removedPolicies.Policies -join ',') 'LegacyGpaLayout' 'Unknown policy removal saved'
        Invoke-Control 'ReloadButton'
        Select-Tab 'TabAdvanced'
        Assert-Missing $unknownPolicyId
        Assert-Equal (Pattern (Find-Control 'CompatibilityPolicy_LegacyGpaLayout') ([System.Windows.Automation.TogglePattern]::Pattern)).Current.ToggleState ([System.Windows.Automation.ToggleState]::On) 'Known policy retained after unknown removal'
        Capture 'policy-unknown-removed-reloaded'
        Write-Host 'Compatibility policy mock test passed; no host policy was applied.'
        return
    }
    if ($GuestFilesystemHostCardVisualOnly -or $GuestFilesystemHostApprovalFocused) {
        $mainWindow = [IntPtr]::Zero
        $windowDeadline = [DateTime]::UtcNow.AddSeconds(12)
        do {
            if ($process.HasExited) { break }
            $process.Refresh()
            $mainWindow = [NanaBoxNativeDialogs]::MainWindow($process.Id)
            if ($mainWindow -ne [IntPtr]::Zero) { break }
            Start-Sleep -Milliseconds 150
        } while ([DateTime]::UtcNow -lt $windowDeadline)
        if ($mainWindow -eq [IntPtr]::Zero) {
            $process.Refresh()
            $candidateWindows = @([NanaBoxNativeDialogs]::Windows($process.Id,$false) | ForEach-Object { [NanaBoxNativeDialogs]::DescribeWindow($_) })
            [IO.File]::WriteAllLines((Join-Path $OutputDirectory 'window-startup-diagnostics.txt'),@(
                ('Child PID={0}; HasExited={1}; ExitCode={2}; MainWindow=0x{3:X}' -f $process.Id,$process.HasExited,$(if ($process.HasExited) { $process.ExitCode } else { '<running>' }),$process.MainWindowHandle)
            ) + $candidateWindows,[Text.UTF8Encoding]::new($false))
            throw 'No eligible visible native main window; see window-startup-diagnostics.txt'
        }
        $dpiScale = [NanaBoxNativeDialogs]::GetDpiForWindow($mainWindow) / 96.0
        if ($dpiScale -le 0) { throw "Cannot query DPI for native main HWND 0x$($mainWindow.ToInt64().ToString('X'))" }
        [NanaBoxNativeDialogs]::ResizeWithinWorkArea($mainWindow,[int](940 * $dpiScale),[int](720 * $dpiScale))
        Select-Tab 'TabGuestFilesystemAccess'
        Capture 'filesystem-host-card-initial'
        foreach ($pair in @(
            @('Host authorization|宿主授权','host authorization heading'),
            @('Check authorization|检查授权','authorization refresh link'),
            @('Check the host authorization|先检查宿主授权','unchecked authorization status'),
            @('Manage authorization|管理授权','authorization menu button')
        )) {
            if ($null -eq (Find-TextByName ("(?i)("+$pair[0]+")"))) { throw "Localized $($pair[1]) text was not found" }
        }
        if ((Find-Control 'GuestFilesystemHostActions').Current.Name -notmatch '(?i)(Manage authorization|管理授权)') {
            throw 'Authorization management button label was not localized'
        }
        Write-Host 'Host authorization card and localized static labels rendered.'
        if ($GuestFilesystemHostCardVisualOnly) {
            Invoke-Control 'GuestFilesystemHostActions'
            $approveItem = Find-Control 'GuestFilesystemHostApprove'
            $revokeItem = Find-Control 'GuestFilesystemHostRevoke'
            if ($approveItem.Current.Name -notmatch '(?i)(Approve current access request|批准当前访问请求)') { throw "Approval flyout label was not localized: $($approveItem.Current.Name)" }
            if ($revokeItem.Current.Name -notmatch '(?i)(Revoke access|撤销访问)') { throw "Revocation flyout label was not localized: $($revokeItem.Current.Name)" }
            if ($approveItem.Current.IsEnabled -or $revokeItem.Current.IsEnabled) { throw 'Authorization actions must remain disabled until host state is refreshed' }
            Write-Host 'Host authorization flyout labels rendered and remained disabled before refresh; no runtime action was invoked.'
            return
        }
    }
    if ($GuestFilesystemHostApprovalFocused) {
        Invoke-Control 'GuestFilesystemHostRefresh'
        $refreshDeadline = [DateTime]::UtcNow.AddSeconds(8)
        $refreshStatus = ''
        do {
            $refreshStatus = (Find-Control 'GuestFilesystemHostStatus').Current.Name
            if ($refreshStatus -match '(?i)(authorization revision loaded|已读取宿主注册和授权版本)') { break }
            if ($process.HasExited) { throw "NanaBox exited during synthetic host refresh (exit $($process.ExitCode))" }
            Start-Sleep -Milliseconds 100
        } while ([DateTime]::UtcNow -lt $refreshDeadline)
        if ($refreshStatus -notmatch '(?i)(authorization revision loaded|已读取宿主注册和授权版本)') { throw "Synthetic catalog refresh did not update status: $refreshStatus" }
        Capture 'filesystem-host-card-refreshed'
        Invoke-Control 'GuestFilesystemHostActions'
        $approveItem = Find-Control 'GuestFilesystemHostApprove'
        $revokeItem = Find-Control 'GuestFilesystemHostRevoke'
        if ($approveItem.Current.Name -notmatch '(?i)(Approve current access request|批准当前访问请求)') { throw "Approval flyout label was not localized: $($approveItem.Current.Name)" }
        if ($revokeItem.Current.Name -notmatch '(?i)(Revoke access|撤销访问)') { throw "Revocation flyout label was not localized: $($revokeItem.Current.Name)" }
        if (-not $approveItem.Current.IsEnabled -or $revokeItem.Current.IsEnabled) { throw 'Refreshed authorization actions have incorrect enabled states' }
        Invoke-ModalAction $process.Id 'GuestFilesystemHostApprove' { Invoke-NativeDialogButton $process.Id 7 }
        if ((Find-Control 'GuestFilesystemHostStatus').Current.Name -notmatch '(?i)(authorization revision loaded|已读取宿主注册和授权版本)') {
            throw 'Canceling approval changed the authorization state'
        }
        Invoke-Control 'GuestFilesystemHostActions'
        if (-not (Find-Control 'GuestFilesystemHostApprove').Current.IsEnabled) { throw 'Canceling approval disabled the current request' }
        if ((Find-Control 'GuestFilesystemHostRevoke').Current.IsEnabled) { throw 'Canceling approval unexpectedly enabled revoke' }
        Invoke-ModalAction $process.Id 'GuestFilesystemHostApprove' { Invoke-NativeDialogButton $process.Id 6 }
        $approvedStatus = (Find-Control 'GuestFilesystemHostStatus').Current.Name
        if ($approvedStatus -notmatch '(?i)(request approved|请求已批准)') { throw "Synthetic approval status was not updated: $approvedStatus" }
        Capture 'filesystem-host-card-approved'
        Invoke-Control 'GuestFilesystemHostActions'
        $revokeItem = Find-Control 'GuestFilesystemHostRevoke'
        if (-not $revokeItem.Current.IsEnabled) { throw 'Revocation flyout action was not enabled after approval' }
        Invoke-ModalAction $process.Id 'GuestFilesystemHostRevoke' { Invoke-NativeDialogButton $process.Id 6 }
        $revokedStatus = (Find-Control 'GuestFilesystemHostStatus').Current.Name
        if ($revokedStatus -notmatch '(?i)(authorization revoked|授权已撤销)') { throw "Synthetic revocation status was not updated: $revokedStatus" }
        Capture 'filesystem-host-card-revoked'
        Write-Host 'Synthetic host authorization UI passed; approval data stayed in memory and no real service or VM was touched.'
        return
    }
    if ($GuestFilesystemAccessFocused) {
        $mainWindow = [IntPtr]::Zero
        $windowDeadline = [DateTime]::UtcNow.AddSeconds(12)
        do {
            if ($process.HasExited) { break }
            $process.Refresh()
            $mainWindow = [NanaBoxNativeDialogs]::MainWindow($process.Id)
            if ($mainWindow -ne [IntPtr]::Zero) { break }
            Start-Sleep -Milliseconds 150
        } while ([DateTime]::UtcNow -lt $windowDeadline)
        if ($mainWindow -eq [IntPtr]::Zero) {
            $process.Refresh()
            $candidateWindows = @([NanaBoxNativeDialogs]::Windows($process.Id,$false) | ForEach-Object { [NanaBoxNativeDialogs]::DescribeWindow($_) })
            $diagnostic = @(
                ('Child PID={0}; HasExited={1}; ExitCode={2}; ProcessMainWindow=0x{3:X}; Title={4}' -f
                    $process.Id,$process.HasExited,$(if ($process.HasExited) { $process.ExitCode } else { '<running>' }),$process.MainWindowHandle,$process.MainWindowTitle),
                ('Visible filtered HWND count={0}' -f $candidateWindows.Count)
            ) + $candidateWindows
            [IO.File]::WriteAllLines((Join-Path $OutputDirectory 'window-startup-diagnostics.txt'),$diagnostic,[Text.UTF8Encoding]::new($false))
            throw 'No eligible visible native main window; see window-startup-diagnostics.txt'
        }
        $dpiScale = [NanaBoxNativeDialogs]::GetDpiForWindow($mainWindow) / 96.0
        if ($dpiScale -le 0) { throw "Cannot query DPI for native main HWND 0x$($mainWindow.ToInt64().ToString('X'))" }
        [NanaBoxNativeDialogs]::ResizeWithinWorkArea($mainWindow,[int](940 * $dpiScale),[int](720 * $dpiScale))
        Select-Tab 'TabGuestFilesystemAccess'

        $enabledToggle = Pattern (Find-Control 'GuestFilesystemAccessEnabled') ([System.Windows.Automation.TogglePattern]::Pattern)
        Assert-Equal $enabledToggle.Current.ToggleState ([System.Windows.Automation.ToggleState]::Off) 'Guest filesystem access defaults disabled'
        $permissionPicker = Find-Control 'GuestFilesystemAccessMode'
        $permissionSelection = Pattern $permissionPicker ([System.Windows.Automation.SelectionPattern]::Pattern)
        $selectedPermission = @($permissionSelection.Current.GetSelection())
        if ($selectedPermission.Count -ne 1 -or $selectedPermission[0].Current.Name -notmatch '(?i)(Read.only|只读)') {
            throw 'Guest filesystem access does not default to read-only'
        }
        if ($null -eq (Find-TextByName '(?i)(does not open|不会开放|不会启用)')) {
            throw 'Guest filesystem access approval boundary is not explained'
        }
        foreach ($id in @('GuestFilesystemAccessMode','GuestFilesystemAccessAlias','GuestFilesystemAccessUserPicker')) {
            if ((Find-Control $id).Current.IsEnabled) { throw "Filesystem access preference remained enabled while access is off: $id" }
        }
        if ((Find-Control 'GuestFilesystemAccessRemoveUser').Current.IsEnabled) { throw 'Remove-user action should start disabled' }
        Assert-Missing 'GuestFilesystemAccessSidTextBox'
        Capture 'filesystem-access-default-readonly-disabled'

        Set-Check 'GuestFilesystemAccessEnabled' $true
        Set-Text 'GuestFilesystemAccessAlias' 'ProjectFiles'
        Assert-Equal (Find-Control 'GuestFilesystemAccessPreview').Current.Name '\\vm$\ProjectFiles' 'UNC alias preview'
        Capture 'filesystem-access-alias-preview'

        # The account resolver runs asynchronously. Its default selection should
        # be a readable account label, while the stored policy keeps the SID.
        $accountDeadline = [DateTime]::UtcNow.AddSeconds(20)
        $pickerSelection = @()
        do {
            $pickerSelection = @((Pattern (Find-Control 'GuestFilesystemAccessUserPicker') ([System.Windows.Automation.SelectionPattern]::Pattern)).Current.GetSelection())
            if ($pickerSelection.Count -gt 0 -and (Find-Control 'GuestFilesystemAccessAddUser').Current.IsEnabled) { break }
            if ($process.HasExited) { throw "NanaBox exited while loading filesystem accounts (exit $($process.ExitCode))" }
            Start-Sleep -Milliseconds 100
        } while ([DateTime]::UtcNow -lt $accountDeadline)
        if ($pickerSelection.Count -ne 1) { throw 'No Windows account was available in the selector' }
        $accountName = [string]$pickerSelection[0].Current.Name
        if ([string]::IsNullOrWhiteSpace($accountName) -or $accountName -match '^S-\d-') { throw 'Account picker did not show a human-readable account name' }
        Capture 'filesystem-access-account-picker'

        $userList = Find-Control 'GuestFilesystemAccessUsers'
        $listItemCondition = New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
            [System.Windows.Automation.ControlType]::ListItem)
        $getSelectedUsers = {
            $list = Find-Control 'GuestFilesystemAccessUsers'
            @($list.FindAll($desc,$listItemCondition))
        }
        Assert-Equal (@(& $getSelectedUsers).Count) 0 'No users initially authorized'
        if (-not (Find-Control 'GuestFilesystemAccessAddUser').Current.IsEnabled) { throw 'Add-user action is disabled before choosing an account' }
        Invoke-Control 'GuestFilesystemAccessAddUser'
        $selectedUsers = @(& $getSelectedUsers)
        Assert-Equal $selectedUsers.Count 1 'One account added'
        if ($selectedUsers[0].Current.Name -cne $accountName) { throw 'The account picker did not add its readable selection' }
        if (-not (Find-Control 'GuestFilesystemAccessRemoveUser').Current.IsEnabled) { throw 'Remove-user action did not enable for a selected account' }
        if ((Find-Control 'GuestFilesystemAccessAddUser').Current.IsEnabled) { throw 'Duplicate account remained addable' }
        Capture 'filesystem-access-added-deduplicated'

        # Saving while access is disabled must preserve the user's choices but
        # must not claim that a broker or guest service has approved access.
        Set-Check 'GuestFilesystemAccessEnabled' $false
        foreach ($id in @('GuestFilesystemAccessMode','GuestFilesystemAccessAlias','GuestFilesystemAccessUserPicker')) {
            if ((Find-Control $id).Current.IsEnabled) { throw "Filesystem preference remained enabled after disabling access: $id" }
        }
        Capture 'filesystem-access-disabled-with-selection'
        $disabledSaved = Save-Config
        Assert-Equal $disabledSaved.GuestFilesystemAccess.Enabled $false 'Disabled preference saved as disabled'
        Assert-Equal $disabledSaved.GuestFilesystemAccess.ReadOnly $true 'Read-only preference saved'
        Assert-Equal $disabledSaved.GuestFilesystemAccess.Alias 'ProjectFiles' 'Disabled preference alias saved'
        Assert-Equal @($disabledSaved.GuestFilesystemAccess.AuthorizedUserSids).Count 1 'Disabled preference account saved'
        $savedSid = [string]$disabledSaved.GuestFilesystemAccess.AuthorizedUserSids[0]
        if ($savedSid -notmatch '^S-(1-5-21|1-12-1)-[0-9-]+$') { throw "Saved account identity is not a supported SID: $savedSid" }
        Invoke-Control 'ReloadButton'
        Select-Tab 'TabGuestFilesystemAccess'
        if ($enabledToggle.Current.ToggleState -ne [System.Windows.Automation.ToggleState]::Off) { throw 'Disabled preference became enabled after reload' }
        Assert-Equal (Get-Text 'GuestFilesystemAccessAlias') 'ProjectFiles' 'Disabled preference alias reloaded'
        if ((Find-Control 'GuestFilesystemAccessUserPicker').Current.IsEnabled) { throw 'Account picker enabled after reloading disabled preference' }
        $selectedUsers = @(& $getSelectedUsers)
        Assert-Equal $selectedUsers.Count 1 'Disabled preference account reloaded'
        if ($selectedUsers[0].Current.Name -cne $accountName) { throw 'Saved account did not resolve to its readable name after reload' }
        if ((Find-Control 'GuestFilesystemAccessAddUser').Current.IsEnabled) { throw 'Reloaded account could be added twice' }
        if ((Find-Control 'GuestFilesystemAccessRemoveUser').Current.IsEnabled) { throw 'Remove action should stay disabled until a saved row is selected' }
        Capture 'filesystem-access-disabled-saved-reloaded'

        Set-Check 'GuestFilesystemAccessEnabled' $true
        if ((Find-Control 'GuestFilesystemAccessRemoveUser').Current.IsEnabled) { throw 'Remove action should remain disabled until a saved row is selected' }
        (Pattern $selectedUsers[0] ([System.Windows.Automation.SelectionItemPattern]::Pattern)).Select()
        if (-not (Find-Control 'GuestFilesystemAccessRemoveUser').Current.IsEnabled) { throw 'Selecting a saved account did not enable removal' }
        Capture 'filesystem-access-remove-enabled'
        Invoke-Control 'GuestFilesystemAccessRemoveUser'
        Assert-Equal (@(& $getSelectedUsers).Count) 0 'Account removed from list'
        if ((Find-Control 'GuestFilesystemAccessRemoveUser').Current.IsEnabled) { throw 'Remove action remained enabled after removing the last account' }
        Capture 'filesystem-access-remove-disabled'
        Set-Check 'GuestFilesystemAccessEnabled' $false
        $removedSaved = Save-Config
        Assert-Equal @($removedSaved.GuestFilesystemAccess.AuthorizedUserSids).Count 0 'Account removal saved'
        Invoke-Control 'ReloadButton'
        Select-Tab 'TabGuestFilesystemAccess'
        Assert-Equal (@(& $getSelectedUsers).Count) 0 'Removed account absent after reload'
        Capture 'filesystem-access-account-removed-reloaded'

        # Re-add one readable account, enable the preference and choose RW to
        # exercise all persisted fields. No guest mount or host action is run.
        Set-Check 'GuestFilesystemAccessEnabled' $true
        $accountDeadline = [DateTime]::UtcNow.AddSeconds(20)
        do {
            $pickerSelection = @((Pattern (Find-Control 'GuestFilesystemAccessUserPicker') ([System.Windows.Automation.SelectionPattern]::Pattern)).Current.GetSelection())
            if ($pickerSelection.Count -gt 0 -and (Find-Control 'GuestFilesystemAccessAddUser').Current.IsEnabled) { break }
            Start-Sleep -Milliseconds 100
        } while ([DateTime]::UtcNow -lt $accountDeadline)
        if ($pickerSelection.Count -ne 1) { throw 'Account selector did not recover after reload' }
        Invoke-Control 'GuestFilesystemAccessAddUser'
        Select-Choice 'GuestFilesystemAccessMode' 'GuestFilesystemAccessReadWrite'
        Set-Check 'GuestFilesystemAccessEnabled' $true
        if (-not (Find-Control 'GuestFilesystemAccessAlias').Current.IsEnabled) { throw 'Filesystem settings did not enable when requested' }
        Capture 'filesystem-access-enabled-readwrite'
        $enabledSaved = Save-Config
        Assert-Equal $enabledSaved.GuestFilesystemAccess.Enabled $true 'Enabled preference saved'
        Assert-Equal $enabledSaved.GuestFilesystemAccess.ReadOnly $false 'Read-write preference saved'
        Assert-Equal $enabledSaved.GuestFilesystemAccess.Alias 'ProjectFiles' 'Enabled preference alias saved'
        Assert-Equal @($enabledSaved.GuestFilesystemAccess.AuthorizedUserSids).Count 1 'Enabled preference account saved'
        Invoke-Control 'ReloadButton'
        Select-Tab 'TabGuestFilesystemAccess'
        Assert-Equal (Pattern (Find-Control 'GuestFilesystemAccessEnabled') ([System.Windows.Automation.TogglePattern]::Pattern)).Current.ToggleState ([System.Windows.Automation.ToggleState]::On) 'Enabled preference reloaded'
        Assert-Equal (Get-Text 'GuestFilesystemAccessAlias') 'ProjectFiles' 'Enabled alias reloaded'
        $permissionSelection = @((Pattern (Find-Control 'GuestFilesystemAccessMode') ([System.Windows.Automation.SelectionPattern]::Pattern)).Current.GetSelection())
        if ($permissionSelection.Count -ne 1 -or $permissionSelection[0].Current.Name -notmatch '(?i)(Read and write|读取和写入)') {
            throw 'Read-write permission did not reload'
        }
        Assert-Equal @(& $getSelectedUsers).Count 1 'Enabled preference account reloaded'
        Capture 'filesystem-access-enabled-reloaded'
        Write-Host 'Guest filesystem access preference UI passed in the mock editor; no broker, host, VM, or guest mount was invoked.'
        return
    }
    if ($HostManagementFocused) {
        if ($HostIntegration -or $VisualOnly) { throw 'Host management focus mode uses the mock backend only.' }
        Select-Tab 'TabHostManagement'
        Capture 'host-focused-management'
        Select-Tab 'TabHostSwitches'
        Capture 'host-focused-switch-overview'
        Invoke-Control 'SwitchListButton'
        $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'SwitchList'}

        Select-Tab 'HostSwitchCreate'
        Capture 'host-focused-switch-create-internal'
        Select-Choice 'ManagedSwitchTypeComboBox' 'ManagedSwitchTypeComboBoxExternal'
        Capture 'host-focused-switch-create-external'
        Invoke-Control 'AdapterListButton'
        $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'AdapterList'}
        Capture 'host-focused-adapters-loaded'
        Select-Choice 'ManagedSwitchTypeComboBox' 'ManagedSwitchTypeComboBoxInternal'
        Set-Text 'ManagedSwitchNameTextBox' ('UI-test-' + [guid]::NewGuid().ToString('N'))
        $switchName = Get-Text 'ManagedSwitchNameTextBox'
        Invoke-Control 'SwitchCreateButton'
        $createdSwitch = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Name -eq ('NanaBox.Managed.' + $switchName)}
        Capture 'host-focused-switch-created'
        Select-Tab 'HostSwitchCreate'
        Set-Text 'ManagedSwitchNameTextBox' $switchName
        Invoke-Control 'SwitchCreateButton'
        $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -eq $false -and $v.Error -like '*already exists*'}

        Select-Tab 'TabHostSwitches'
        Invoke-Control 'SwitchListButton'
        $switchInventory = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'SwitchList' -and @($v.Items | Where-Object Name -eq ('NanaBox.Managed.' + $switchName)).Count -eq 1}
        $switchNode = @($switchInventory.Items | Where-Object Name -eq ('NanaBox.Managed.' + $switchName))[0]
        Select-Tab ('HostSwitch_' + $switchNode.Id)
        Capture 'host-focused-switch-selected'
        Confirm-Change 'SwitchDeleteButton'
        $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and (($v.Operation -eq 'SwitchList' -and @($v.Items | Where-Object Name -eq ('NanaBox.Managed.' + $switchName)).Count -eq 0) -or ($v.Operation -eq 'HostNicList' -and @($v.Switches | Where-Object Name -eq ('NanaBox.Managed.' + $switchName)).Count -eq 0))}
        Select-Tab 'TabHostSwitches'
        Invoke-Control 'SwitchListButton'
        $remainingSwitches = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'SwitchList' -and @($v.Items).Count -eq 0}
        Capture 'host-focused-switch-deleted'

        $name = 'UI-test-' + [guid]::NewGuid().ToString('N')
        $managed = 'NanaBox.Managed.' + $name
        Select-Tab 'TabHostFirewall'
        Invoke-Control 'CreatorListButton'
        $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'CreatorList'}
        Set-Text 'FirewallCreatorNameTextBox' $name
        Invoke-Control 'CreatorRegisterButton'
        $registered = Wait-Result 'HostManagementResult' {param($v) $v.Name -eq $managed -and $v.Id}
        $creator = [string]$registered.Id
        $null = Select-ByName 'FirewallCreatorsComboBox' $managed
        Invoke-Control 'FirewallInspectButton'
        $null = Wait-Result 'HostManagementResult' {param($v) $null -ne $v.Settings}
        Invoke-Control 'UseCreatorButton'
        Select-Tab 'TabNetwork'
        Set-Check 'MirroredNetworkingCheckBox' $true
        Assert-Equal (Get-Text 'MirroredFirewallCreatorTextBox') $creator 'Focused mock firewall creator selected'
        Set-Text 'MirroredFirewallCreatorTextBox' '06b34f94-82ae-4ad9-9f35-3a2a7da8508c'
        Select-Tab 'TabHostFirewall'
        Select-Choice 'FirewallInboundComboBox' 'FirewallInboundComboBoxAllow'
        Select-Choice 'FirewallOutboundComboBox' 'FirewallOutboundComboBoxBlock'
        Confirm-Change 'FirewallConfigureButton'
        $firewallSettings = Wait-Result 'HostManagementResult' {param($v) @($v.Settings | Where-Object { $_.DefaultInboundAction -eq 'Allow' -and $_.DefaultOutboundAction -eq 'Block' }).Count -eq 1}
        Set-Text 'FirewallRuleNameTextBox' 'UI-test-rule'
        Select-Choice 'FirewallDirectionComboBox' 'FirewallDirectionComboBoxInbound'
        Select-Choice 'FirewallActionComboBox' 'FirewallActionComboBoxAllow'
        Select-Choice 'FirewallProtocolComboBox' 'FirewallProtocolComboBoxTCP'
        Set-Text 'FirewallPortsTextBox' '18080'
        Invoke-Control 'RuleCreateButton'
        $firewallRule = Wait-Result 'HostManagementResult' {param($v) @($v.Rules | Where-Object Name -eq 'UI-test-rule').Count -eq 1}
        $null = Select-ByName 'FirewallRulesComboBox' 'UI-test-rule'
        Invoke-Control 'RuleDisableButton'
        $null = Wait-Result 'HostManagementResult' {param($v) @($v.Rules | Where-Object {$_.Name -eq 'UI-test-rule' -and $_.Enabled -eq 'False'}).Count -eq 1}
        $null = Select-ByName 'FirewallRulesComboBox' 'UI-test-rule'
        Invoke-Control 'RuleEnableButton'
        $null = Wait-Result 'HostManagementResult' {param($v) @($v.Rules | Where-Object {$_.Name -eq 'UI-test-rule' -and $_.Enabled -eq 'True'}).Count -eq 1}
        $null = Select-ByName 'FirewallRulesComboBox' 'UI-test-rule'
        Confirm-Change 'RuleDeleteButton'
        $null = Wait-Result 'HostManagementResult' {param($v) $null -ne $v.Rules -and @($v.Rules | Where-Object Name -eq 'UI-test-rule').Count -eq 0}
        Write-Host 'Focused host switch and firewall mock sequence passed; no host APIs were used.'
        return
    }
    if ($MacAddressFocused) {
        Select-Tab 'TabNetwork'
        Select-Tab 'DeviceNetwork0'
        $legacyStaticMode = Find-Control 'NetworkAdapterMacModeLabel'
        if ($legacyStaticMode.Current.Name -notmatch '(Static|静态)') { throw "Legacy fixed MAC was not displayed as static: $($legacyStaticMode.Current.Name)" }
        if ((Pattern (Find-Control 'NetworkAdapterMacAddressLabel') ([System.Windows.Automation.ValuePattern]::Pattern)).Current.IsReadOnly) { throw 'Legacy fixed MAC address is not editable' }
        Capture 'mac-legacy-fixed-static'
        Select-Tab 'DeviceNetwork1'
        $legacyDynamicMode = Find-Control 'NetworkAdapterMacModeLabel'
        if ($legacyDynamicMode.Current.Name -notmatch '(Dynamic|动态)') { throw "Legacy empty MAC was not displayed as dynamic: $($legacyDynamicMode.Current.Name)" }
        if (-not (Pattern (Find-Control 'NetworkAdapterMacAddressLabel') ([System.Windows.Automation.ValuePattern]::Pattern)).Current.IsReadOnly) { throw 'Legacy empty MAC dynamic address is editable' }
        Capture 'mac-legacy-empty-dynamic'
        $legacySaved = Save-Config
        Assert-Equal $legacySaved.Version 1 'Untouched legacy MAC configuration version'
        Assert-Equal $legacySaved.NetworkAdapters[0].MacAddress '00-15-5D-20-30-41' 'Legacy fixed MAC retained'
        Assert-Equal $legacySaved.NetworkAdapters[0].MacAddressMode $null 'Untouched legacy fixed MAC mode remains implicit'
        Assert-Equal $legacySaved.NetworkAdapters[1].MacAddressMode $null 'Untouched legacy empty MAC mode remains implicit'
        Invoke-Control 'ReloadButton'
        Select-Tab 'DeviceNetwork0'
        if ((Find-Control 'NetworkAdapterMacModeLabel').Current.Name -notmatch '(Static|静态)') { throw 'Legacy static mode changed after reload' }
        Select-Tab 'DeviceNetwork1'
        if ((Find-Control 'NetworkAdapterMacModeLabel').Current.Name -notmatch '(Dynamic|动态)') { throw 'Legacy empty dynamic mode changed after reload' }

        Select-Tab 'TabNetwork'
        Invoke-Control 'AddNetworkAdapterButton'
        Select-Tab 'DeviceNetwork2'
        $dynamicMode = Find-Control 'NetworkAdapterMacModeLabel'
        if ($dynamicMode.Current.Name -notmatch '(Dynamic|动态)') { throw "New adapter did not default to dynamic MAC: $($dynamicMode.Current.Name)" }
        if (-not (Pattern (Find-Control 'NetworkAdapterMacAddressLabel') ([System.Windows.Automation.ValuePattern]::Pattern)).Current.IsReadOnly) { throw 'New dynamic MAC address is editable' }
        Capture 'mac-new-dynamic'
        $dynamicSaved = Save-Config
        Assert-Equal $dynamicSaved.Version 4 'New dynamic MAC upgrades configuration version'
        Assert-Equal $dynamicSaved.NetworkAdapters[2].MacAddressMode 'Dynamic' 'New adapter explicit dynamic mode saved'
        if (-not [string]::IsNullOrEmpty([string]$dynamicSaved.NetworkAdapters[2].MacAddress)) { throw 'New dynamic adapter unexpectedly has a fixed address' }

        Select-MenuFlyoutChoice 'NetworkAdapterMacModeLabel' 'NetworkAdapterMacMode_Static'
        $staticMode = Find-Control 'NetworkAdapterMacModeLabel'
        if ($staticMode.Current.Name -notmatch '(Static|静态)') { throw "Static MAC mode selection did not update its label: $($staticMode.Current.Name)" }
        if ((Pattern (Find-Control 'NetworkAdapterMacAddressLabel') ([System.Windows.Automation.ValuePattern]::Pattern)).Current.IsReadOnly) { throw 'Static MAC address remains read-only' }
        Set-Text 'NetworkAdapterMacAddressLabel' 'not-a-mac'
        Capture 'mac-static-invalid'
        $unchangedConfiguration = [IO.File]::ReadAllBytes($config)
        $statusBeforeInvalidMac = Get-Text 'ConfigurationStatusTextBox'
        Invoke-Control 'ApplyButton'
        Start-Sleep -Milliseconds 250
        $invalidMacStatus = Get-Text 'ConfigurationStatusTextBox'
        if ($invalidMacStatus -ceq $statusBeforeInvalidMac) { throw 'Invalid static MAC did not update the configuration status' }
        if ($invalidMacStatus -notmatch '(?i)(MAC|地址|hexadecimal|unicast)') { throw "Invalid static MAC error was not described: $invalidMacStatus" }
        Capture 'mac-static-invalid-rejected'
        $afterInvalid = [IO.File]::ReadAllBytes($config)
        if ([Convert]::ToBase64String($afterInvalid) -cne [Convert]::ToBase64String($unchangedConfiguration)) { throw 'Invalid static MAC wrote configuration data' }

        Set-Text 'NetworkAdapterMacAddressLabel' '00-15-5D-12-34-78'
        Capture 'mac-static-valid'
        $staticSaved = Save-Config
        Assert-Equal $staticSaved.Version 4 'Static MAC configuration version'
        Assert-Equal $staticSaved.NetworkAdapters[2].MacAddressMode 'Static' 'Static mode saved'
        Assert-Equal $staticSaved.NetworkAdapters[2].MacAddress '00-15-5D-12-34-78' 'Static MAC normalized and saved'
        Invoke-Control 'ReloadButton'
        Select-Tab 'DeviceNetwork2'
        if ((Find-Control 'NetworkAdapterMacModeLabel').Current.Name -notmatch '(Static|静态)') { throw 'Static MAC mode did not reload' }
        Assert-Equal (Get-Text 'NetworkAdapterMacAddressLabel') '00-15-5D-12-34-78' 'Static MAC reloaded'
        if ((Pattern (Find-Control 'NetworkAdapterMacAddressLabel') ([System.Windows.Automation.ValuePattern]::Pattern)).Current.IsReadOnly) { throw 'Reloaded static MAC is read-only' }
        $savedConfiguration = Get-Content -LiteralPath $config -Raw | ConvertFrom-Json
        Assert-Equal $savedConfiguration.NanaBox.NetworkAdapters[0].MacAddressMode $null 'Legacy fixed MAC still remains implicit'
        Assert-Equal $savedConfiguration.NanaBox.NetworkAdapters[1].MacAddressMode $null 'Legacy empty MAC still remains implicit'
        Capture 'mac-static-reloaded'

        $mirrorButton = Find-Control 'NetworkPortMirroringLabel'
        if ($mirrorButton.Current.Name -notmatch '(None|无)') { throw "New NIC mirror default is wrong: $($mirrorButton.Current.Name)" }
        Capture 'mac-mirror-none'
        $sourceItem = Select-MenuFlyoutItemByName 'NetworkPortMirroringLabel' '(Source|源)'
        if ((Find-Control 'NetworkPortMirroringLabel').Current.Name -notmatch '(Source|源)') { throw 'Mirror source choice did not update the button label' }
        Capture 'mac-mirror-source'
        $destinationItem = Select-MenuFlyoutItemByName 'NetworkPortMirroringLabel' '(Destination|目标)'
        if ((Find-Control 'NetworkPortMirroringLabel').Current.Name -notmatch '(Destination|目标)') { throw 'Mirror destination choice did not update the button label' }
        Capture 'mac-mirror-destination'
        $noneItem = Select-MenuFlyoutItemByName 'NetworkPortMirroringLabel' '(None|无)'
        if ((Find-Control 'NetworkPortMirroringLabel').Current.Name -notmatch '(None|无)') { throw 'Mirror None choice did not restore its button label' }
        Capture 'mac-mirror-restored'
        Write-Host 'Focused MAC mode and mirror menu mock checks passed; no VM or host operation was performed.'
        return
    }
    $status = Get-Text 'ConfigurationStatusTextBox'
    if ($status -match 'VirtualMachineSettingsPage/|^\[') { throw "Unresolved settings resource: $status" }
    $window = [System.Windows.Automation.AutomationElement]::FromHandle([NanaBoxNativeDialogs]::MainWindow($process.Id))
    $work = [NanaBoxNativeDialogs]::PhysicalWorkArea([NanaBoxNativeDialogs]::MainWindow($process.Id))
    $initialBounds = $window.Current.BoundingRectangle
    if ($initialBounds.Left -lt ($work.Left-8) -or $initialBounds.Top -lt ($work.Top-8) -or
        $initialBounds.Right -gt ($work.Right+8) -or $initialBounds.Bottom -gt ($work.Bottom+8)) {
        throw 'Initial settings window extends beyond the monitor work area'
    }
    $transform = Pattern $window ([System.Windows.Automation.TransformPattern]::Pattern)
    if (-not $transform.Current.CanResize) { throw 'Settings window is not resizable' }
    # UI Automation sizes are physical pixels; the test cases specify XAML DIPs.
    $dpiScale = [NanaBoxNativeDialogs]::GetDpiForWindow([NanaBoxNativeDialogs]::MainWindow($process.Id)) / 96.0
    if ($dpiScale -le 0) { throw 'Cannot query the test window DPI' }
    [NanaBoxNativeDialogs]::ResizeWithinWorkArea([NanaBoxNativeDialogs]::MainWindow($process.Id),[int](680 * $dpiScale),[int](520 * $dpiScale))
    Start-Sleep -Milliseconds 400
    foreach ($section in @('TabGeneral','TabGpu','TabStorage','TabNetwork','TabShares','TabSession','TabSessionRedirection','TabSessionDisplay','TabSerial','TabGuestTools','TabHostManagement','TabHostSwitches','TabHostFirewall','TabVmms','TabHcn','TabSecurity','TabFirmware','TabAdvanced')) {
        Select-Tab $section
        $item = Find-Control $section
        $bounds = $item.Current.BoundingRectangle
        $navigationBounds = (Find-Control 'SettingsNavigation').Current.BoundingRectangle
        if ($item.Current.IsOffscreen -or $bounds.Left -lt ($navigationBounds.Left-2) -or $bounds.Right -gt ($navigationBounds.Right+2)) {
            throw "Navigation item is clipped in a small window: $section"
        }
        if ([string]::IsNullOrWhiteSpace($item.Current.Name) -or $item.Current.Name -match 'VirtualMachineSettingsPage/|^\[') { throw "Unresolved navigation label: $section" }
    }
    Select-Tab 'TabNetwork'
    Capture 'network-small-window'
    [NanaBoxNativeDialogs]::ResizeWithinWorkArea([NanaBoxNativeDialogs]::MainWindow($process.Id),[int](900 * $dpiScale),[int](700 * $dpiScale))
    Start-Sleep -Milliseconds 400
    foreach ($section in @('TabGeneral','TabGpu','TabStorage','TabNetwork','TabShares','TabSession','TabSessionRedirection','TabSessionDisplay','TabSerial','TabGuestTools','TabHostManagement','TabHostSwitches','TabHostFirewall','TabVmms','TabHcn','TabSecurity','TabFirmware','TabAdvanced')) {
        Select-Tab $section
        Capture $section
    }
    Select-Tab 'TabGeneral'
    foreach ($id in @('ProcessorCountTextBox','MemorySizeTextBox')) {
        $field = Find-Control $id
        if ($field.Current.BoundingRectangle.Width -lt 96) { throw "Numeric field is too narrow: $id" }
    }
    if (-not $HostIntegration) {
        Invoke-Control 'OpenButton'
        $opened = Wait-Result 'ConfigurationStatusTextBox' {param($v) $v.Success -and $v.Operation -eq 'OpenConfiguration'}
        Assert-Equal $opened.Path $config 'Opened configuration path'
        Invoke-Control 'ReferenceButton'
        $null = Wait-Result 'ConfigurationStatusTextBox' {param($v) $v.Success -and $v.Operation -eq 'Reference'}
    }
    Select-Tab 'TabSession'
    Assert-Equal (Find-Control 'ClipboardWindowsUnicodeCheckBox').Current.IsEnabled $true 'Windows Unicode control enabled'
    Set-Check 'ClipboardWindowsUnicodeCheckBox' $true
    $windowsSaved = Save-Config
    Assert-Equal $windowsSaved.Keyboard.ClipboardWindowsUnicode $true 'Windows Unicode saved'
    Invoke-Control 'ReloadButton'
    Select-Tab 'TabSession'
    Assert-Equal (Pattern (Find-Control 'ClipboardWindowsUnicodeCheckBox') ([System.Windows.Automation.TogglePattern]::Pattern)).Current.ToggleState ([System.Windows.Automation.ToggleState]::On) 'Windows Unicode reloaded'
    Select-Tab 'TabGeneral'
    Select-Choice 'GuestTypeComboBox' 'GuestLinux'
    Set-Text 'NameTextBox' 'UI automation saved'
    Set-Range 'ProcessorCount' 4
    Set-Range 'MemorySize' 4096
    Set-Range 'ProcessorLimit' 75
    Set-Text 'ProcessorLimitTextBox' '75.125'
    $cpuRange = Pattern (Find-Control 'ProcessorLimitSlider') ([System.Windows.Automation.RangeValuePattern]::Pattern)
    if ([math]::Abs($cpuRange.Current.Value - 75.125) -gt 0.00001) { throw 'Precise CPU limit did not update the slider' }
    Set-Range 'ProcessorLimit' 75
    Set-Range 'ProcessorWeight' 250
    Set-Check 'MemoryOvercommitCheckBox' $true
    Set-Check 'DeferredCommitCheckBox' $true
    Set-Text 'StorageIopsMaximumTextBox' '1000'
    Set-Text 'StorageBandwidthMaximumTextBox' '10485760'
    Select-Tab 'TabSecurity'
    Set-Check 'SecureBootCheckBox' $true
    Set-Check 'TpmCheckBox' $true
    Set-Check 'VirtualizationExtensionsCheckBox' $true
    Select-Tab 'TabGuestTools'
    if (-not $HostIntegration) {
        Invoke-Control 'GuestHeartbeatButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'Heartbeat' -and $v.Data.Alive}
        Select-Tab 'TabGuestMounts'
        Invoke-Control 'GuestPlan9Button'
        $result = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'Plan9Shares'}
        Assert-Equal $result.Data.Shares[0].MountPoint '/media/Projects' 'Plan9 guest mount point'
        Assert-Equal $result.Data.Shares[0].Mounted $true 'Plan9 mount status'
        Set-Text 'GuestPlan9NameTextBox' 'Projects'
        Invoke-Control 'GuestPlan9UnmountButton'
        $result = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'Plan9Unmount'}
        Assert-Equal $result.Data.Shares[0].Mounted $false 'Plan9 unmounted'
        Set-Text 'GuestPlan9PathTextBox' '/mnt/Projects'
        Invoke-Control 'GuestPlan9MountButton'
        $result = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'Plan9Mount'}
        Assert-Equal $result.Data.Shares[0].MountPoint '/mnt/Projects' 'Plan9 custom mount point'
        Assert-Equal $result.Data.Shares[0].Mounted $true 'Plan9 mounted'
        Select-Tab 'TabGeneral'
        Select-Choice 'GuestTypeComboBox' 'GuestWindows'
        Select-Tab 'TabGuestTools'
        Select-Tab 'TabGuestMounts'
        Invoke-Control 'GuestPlan9Button'
        $result = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'VirtualSmbShares'}
        Assert-Equal $result.Data.Backend 'VirtualSmb' 'Native Windows share backend'
        Assert-Equal $result.Data.VirtualSmbShares[0].Target 'C:\ProgramData\NanaBox Guest Shares\Projects' 'Windows share mount point'
        Assert-Equal $result.Data.Plan9Enabled $true 'Windows Plan 9 capability'
        Set-Text 'GuestPlan9NameTextBox' 'Projects'
        Invoke-Control 'GuestPlan9UnmountButton'
        $result = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'Plan9Unmount'}
        Assert-Equal $result.Data.Shares[0].Mounted $false 'Windows Plan 9 unmounted'
        Set-Text 'GuestPlan9PathTextBox' 'C:\ProgramData\NanaBox Guest 9P\Custom'
        Invoke-Control 'GuestPlan9MountButton'
        $result = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'Plan9Mount'}
        Assert-Equal $result.Data.Shares[0].MountPoint 'C:\ProgramData\NanaBox Guest 9P\Custom' 'Windows Plan 9 custom mount point'
        Assert-Equal $result.Data.Shares[0].Mounted $true 'Windows Plan 9 mounted'
        Invoke-Control 'GuestVsmbUnmountButton'
        $result = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'VirtualSmbUnmount'}
        Assert-Equal $result.Data.VirtualSmbShares[0].Mounted $false 'VSMB unmounted'
        Assert-Equal $result.Data.VirtualSmbShares[0].Suppressed $true 'VSMB automatic mounting suppressed'
        Invoke-Control 'GuestVsmbMountButton'
        $result = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'VirtualSmbMount'}
        Assert-Equal $result.Data.VirtualSmbShares[0].Mounted $true 'VSMB remounted'
        Select-Tab 'TabGeneral'
        Select-Choice 'GuestTypeComboBox' 'GuestLinux'
        Select-Tab 'TabGuestTools'
        Assert-Missing 'GuestVsmbMountButton'
        Assert-Missing 'GuestVsmbUnmountButton'
        Select-Tab 'TabGuestTools'
        Invoke-Control 'GuestInformationButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'GuestInformation' -and $v.Data.HostName -eq 'mock-guest'}
        Invoke-Control 'GuestDiagnosticsButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) -not $v.Success -and $v.ResourceType -eq 'Diagnostics' -and $v.Error -like '*Injected guest query failure*'}
        Invoke-Control 'GuestHeartbeatButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'Heartbeat' -and $v.Data.Alive}
        Select-Tab 'TabGuestClock'
        Invoke-Control 'GuestClockQueryButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'TimeQuery' -and $v.Data.GuestOffsetMilliseconds -eq 123}
        Invoke-ModalAction $process.Id 'GuestClockSyncButton' { Invoke-NativeDialogButton $process.Id 6 }
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'TimeSync' -and $v.Data.UnixMilliseconds -eq 1800000000123}
        $uploadPath = Join-Path $OutputDirectory 'guest-upload.bin'
        $downloadPath = Join-Path $OutputDirectory 'guest-download.bin'
        [IO.File]::WriteAllBytes($uploadPath, [byte[]](0,255,128,32,0,42))
        Select-Tab 'TabGuestFiles'
        Set-Text 'GuestFileNameTextBox' 'exchange.bin'
        Set-Text 'GuestFilePathTextBox' $uploadPath
        Set-Check 'GuestFileOverwriteCheckBox' $false
        Invoke-ModalAction $process.Id 'GuestBrowseUploadButton' { Invoke-NativeDialogButton $process.Id 2 }
        Invoke-Control 'GuestUploadButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'FileUpload' -and $v.Data.Size -eq 6}
        Invoke-Control 'GuestUploadButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -eq $false -and $v.ResourceType -eq 'FileUpload'}
        Set-Text 'GuestFilePathTextBox' $downloadPath
        Invoke-ModalAction $process.Id 'GuestBrowseDownloadButton' { Invoke-NativeDialogButton $process.Id 2 }
        Invoke-Control 'GuestDownloadButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'FileDownload' -and $v.Data.Size -eq 6}
        Assert-Equal (Get-FileHash -LiteralPath $downloadPath).Hash (Get-FileHash -LiteralPath $uploadPath).Hash 'Guest file transfer content'
        Invoke-Control 'GuestDownloadButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -eq $false -and $v.ResourceType -eq 'FileDownload'}
        Set-Check 'GuestFileOverwriteCheckBox' $true
        Invoke-ModalAction $process.Id 'GuestDownloadButton' { Invoke-NativeDialogButton $process.Id 6 }
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -and $v.ResourceType -eq 'FileDownload'}
        Assert-Equal (Get-FileHash -LiteralPath $downloadPath).Hash (Get-FileHash -LiteralPath $uploadPath).Hash 'Guest file replacement'
        Set-Check 'GuestFileOverwriteCheckBox' $false
        Set-Text 'GuestFileNameTextBox' 'cancel-test.bin'
        Set-Text 'GuestFilePathTextBox' $uploadPath
        Invoke-Control 'GuestUploadButton'
        Invoke-Control 'GuestCancelButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -eq $false -and $v.ResourceType -eq 'FileUpload' -and $v.Cancelled}
    } else {
        Invoke-Control 'GuestHeartbeatButton'
        $null = Wait-Result 'GuestToolsResult' {param($v) $v.Success -eq $false -and $v.Error}
    }
    Select-Tab 'TabSerial'
    Invoke-Control 'GenerateCom1'
    $pipe1 = Get-Text 'ComPort1TextBox'
    if ($pipe1 -notlike '\\.\pipe\NanaBox-*') { throw "Invalid pipe: $pipe1" }
    Invoke-Control 'CheckCom1'
    if (-not (Get-Text 'SerialPipeStatusTextBox')) { throw 'COM1 status was not reported' }
    Invoke-Control 'GenerateCom2'
    $pipe2 = Get-Text 'ComPort2TextBox'
    if ($pipe2 -notlike '\\.\pipe\NanaBox-*' -or $pipe1 -eq $pipe2) { throw 'COM2 pipe must be unique' }
    Invoke-Control 'CheckCom2'
    if (-not (Get-Text 'SerialPipeStatusTextBox')) { throw 'COM2 status was not reported' }
    Invoke-Control 'ClearCom2'
    Assert-Equal (Get-Text 'ComPort2TextBox') '' 'COM2 disconnected'
    Invoke-Control 'GenerateCom2'
    $pipe2 = Get-Text 'ComPort2TextBox'

    Select-Tab 'TabGpu'
    Select-Choice 'AssignmentModeComboBox' 'ChoiceListItem'
    Invoke-Control 'AddGpuDeviceButton'
    Set-Check 'GpuAdapterExpertCheckBox' $true
    Set-Text 'GpuDeviceDeviceInterfaceLabel' 'UI-test-GPU'
    Set-Text 'GpuDevicePartitionIdLabel' '65535'
    $null = Find-Control 'HostGpuLabel'
    Set-Check 'EnableHostDriverStoreCheckBox' $true

    Select-Tab 'TabHostManagement'
    $null = Find-Control 'HostNetworksComboBox'
    $null = Find-Control 'InspectNetwork'
    $null = Find-Control 'DeleteNetwork'
    $null = Find-Control 'CreateNetwork'
    $null = Find-Control 'SummaryNetworkPropertiesTextBox'
    if ((Find-Control 'DetailsNetworkPropertiesTextBox').Current.IsOffscreen) { Scroll (Find-Control 'DetailsNetworkPropertiesTextBox') }
    Assert-Equal ((Pattern (Find-Control 'DetailsNetworkPropertiesTextBox') ([System.Windows.Automation.TogglePattern]::Pattern)).Current.ToggleState) ([System.Windows.Automation.ToggleState]::Off) 'Technical details hidden by default'
    Set-Check 'DetailsNetworkPropertiesTextBox' $true
    $property = Find-Control 'OperationPropertyLabel'
    if ([string]::IsNullOrWhiteSpace($property.Current.Name) -or $property.Current.Name -like '*TreeViewNode*') {
        throw "Technical details did not display a readable property: $($property.Current.Name)"
    }
    Capture 'network-property-details'
    Set-Check 'DetailsNetworkPropertiesTextBox' $false
    Select-Tab 'TabNetwork'
    Invoke-Control 'NetworkPreflightButton'
    $diagnostics = Wait-Result 'NetworkDiagnosticsTextBox' {param($v) $v.Mode -eq 'HostPreflight'}
    if ($null -eq $diagnostics.ApiAvailable -or $null -eq $diagnostics.WslDependencyAvailable -or $null -eq $diagnostics.HcnReachable) { throw 'Incomplete host diagnostic result' }
    Invoke-Control 'NetworkCopyButton'
    if (-not $HostIntegration) {
        Invoke-Control 'NetworkStatusButton'
        $null = Wait-Result 'NetworkDiagnosticsTextBox' {param($v) $v.Success -and $v.Mode -eq 'VmNetwork' -and -not $v.RetryRequested}
        Invoke-Control 'NetworkRetryButton'
        $null = Wait-Result 'NetworkDiagnosticsTextBox' {param($v) $v.Success -and $v.Mode -eq 'VmNetwork' -and $v.RetryRequested}
    } else {
        if ((Find-Control 'NetworkStatusButton').Current.IsEnabled -or (Find-Control 'NetworkRetryButton').Current.IsEnabled) { throw 'Offline network controls must be disabled' }
    }
    $hidden = Find-Control 'MirroredAutoReservePortsCheckBox' -Optional
    if ($null -ne $hidden -and -not $hidden.Current.IsOffscreen) { throw 'Disabled mirrored networking exposes dependent settings' }
    Set-Check 'MirroredNetworkingCheckBox' $true
    Set-Check 'MirroredAutoReservePortsCheckBox' $false
    Set-Check 'MirroredDnsTunnelingCheckBox' $true
    Set-Check 'MirroredBindCoordinationCheckBox' $true
    Set-Check 'MirroredLoopbackCheckBox' $true
    Set-Check 'MirroredHostAddressLoopbackCheckBox' $true
    Set-Text 'MirroredFirewallCreatorTextBox' '06b34f94-82ae-4ad9-9f35-3a2a7da8508c'
    Set-Text 'MirroredTcpPortsTextBox' '8080'
    Set-Text 'MirroredUdpPortsTextBox' '5353'
    Set-Text 'MirroredIgnoredPortsTextBox' '53'
    Invoke-Control 'AddNetworkAdapterButton'
    Select-Tab 'DeviceNetwork0'
    Select-MenuFlyoutChoice 'NetworkAdapterMacModeLabel' 'NetworkAdapterMacMode_Static'
    Set-Check 'NetworkAdapterExpertCheckBox' $true
    Set-Check 'NetworkAdapterConnectedLabel' $true
    Set-Text 'NetworkAdapterMacAddressLabel' '00-15-5D-12-34-56'
    Set-Text 'NetworkIdLabel' '85c8668e-36fe-447f-aae0-ba159a0142a7'
    Set-Text 'FirewallCreatorLabel' '06b34f94-82ae-4ad9-9f35-3a2a7da8508c'
    Set-Text 'NetworkAdapterSuggestedSwitchNameLabel' 'UI-test-legacy'
    Set-Text 'NetworkAdapterSuggestedSwitchSubnetLabel' '192.0.2.0/24'
    $null = Find-Control 'HostNetworkLabel'

    Select-Tab 'TabStorage'
    $diskPath = Join-Path $OutputDirectory 'ui-disk.vhdx'
    Set-Text 'DiskPathTextBox' $diskPath
    Set-Text 'DiskSizeTextBox' '32'
    Invoke-Control 'DiskCreate'
    $disk = Wait-Result 'DiskResultTextBox' { param($v) $v.Success -and $v.Operation -eq 'Create' }
    Assert-Equal $disk.VirtualSize (32MB) 'Created VHDX capacity'
    if (-not (Test-Path $diskPath -PathType Leaf)) { throw 'Virtual disk file missing' }
    Set-Text 'DiskSizeTextBox' '64'
    Invoke-Control 'DiskResize'
    $disk = Wait-Result 'DiskResultTextBox' { param($v) $v.Success -and $v.Operation -eq 'Resize' }
    Assert-Equal $disk.VirtualSize (64MB) 'Expanded VHDX capacity'
    Invoke-Control 'DiskCompact'
    $disk = Wait-Result 'DiskResultTextBox' { param($v) $v.Success -and $v.Operation -eq 'Compact' }
    Assert-Equal $disk.VirtualSize (64MB) 'Compacted VHDX capacity'
    Invoke-Control 'DiskInspect'
    $disk = Wait-Result 'DiskResultTextBox' { param($v) $v.Success -and $v.Operation -eq 'Inspect' }
    Assert-Equal $disk.VirtualSize (64MB) 'Inspected VHDX capacity'
    Remove-Item -LiteralPath $diskPath -Force
    $previousDiskPath = Get-Text 'DiskPathTextBox'
    Invoke-ModalAction $process.Id 'DiskBrowse' { Invoke-NativeDialogButton $process.Id 2 }
    Assert-Equal (Get-Text 'DiskPathTextBox') $previousDiskPath 'Canceled disk selection'
    Invoke-Control 'AddScsiDeviceButton'
    Set-Text 'ScsiDevicePathLabel' 'test.vhdx'
    $null = Find-Control 'ScsiDeviceTypeLabel'
    Invoke-ModalAction $process.Id 'ScsiBrowse' { Invoke-NativeDialogButton $process.Id 2 }
    Assert-Equal (Get-Text 'ScsiDevicePathLabel') 'test.vhdx' 'Canceled SCSI selection'
    Select-Tab 'TabStorage'
    Set-Text 'GuestStateFileTextBox' 'test.vmgs'
    Set-Text 'RuntimeStateFileTextBox' 'test.vmrs'

    Select-Tab 'TabHostSwitches'
    Select-Tab 'HostSwitchCreate'
    Set-Text 'ManagedSwitchNameTextBox' 'UI-test'
    Select-Choice 'ManagedSwitchTypeComboBox' 'ManagedSwitchTypeComboBoxPrivate'
    Select-Tab 'TabHostFirewall'
    Set-Text 'FirewallCreatorNameTextBox' 'UI-test'
    Select-Choice 'FirewallInboundComboBox' 'FirewallInboundComboBoxBlock'
    Select-Choice 'FirewallOutboundComboBox' 'FirewallOutboundComboBoxAllow'
    Set-Check 'FirewallLoopbackCheckBox' $true
    Set-Check 'FirewallMergeCheckBox' $true
    Set-Text 'FirewallRuleNameTextBox' 'UI-test-rule'
    Select-Choice 'FirewallDirectionComboBox' 'FirewallDirectionComboBoxInbound'
    Select-Choice 'FirewallActionComboBox' 'FirewallActionComboBoxAllow'
    Select-Choice 'FirewallProtocolComboBox' 'FirewallProtocolComboBoxTCP'
    Set-Text 'FirewallPortsTextBox' '18080'
    foreach ($id in @('SwitchListButton','SwitchCreateButton','CreatorListButton','CreatorRegisterButton','FirewallInspectButton','UseCreatorButton','FirewallConfigureButton','RuleCreateButton','RuleEnableButton','RuleDisableButton','RuleDeleteButton')) {
        if ($id -eq 'SwitchListButton') { Select-Tab 'TabHostSwitches' }
        elseif ($id -match '^(Switch|Adapter)') { Select-Tab 'HostSwitchCreate' }
        else { Select-Tab 'TabHostFirewall' }
        $null = Find-Control $id
    }
    & {
        $name = 'CI-' + [guid]::NewGuid().ToString('N')
        $managed = 'NanaBox.Managed.' + $name
        $creator = $null
        $networkCreated = $false
        try {
            Select-Tab 'TabHostSwitches'
            Select-Tab 'HostSwitchCreate'
            Select-Choice 'ManagedSwitchTypeComboBox' 'ManagedSwitchTypeComboBoxExternal'
            Invoke-Control 'AdapterListButton'
            $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'AdapterList'}
            Select-Choice 'ManagedSwitchTypeComboBox' 'ManagedSwitchTypeComboBoxInternal'
            Select-Tab 'TabHostSwitches'
            Invoke-Control 'SwitchListButton'
            $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'SwitchList'}
            Select-Tab 'HostSwitchCreate'
            Set-Text 'ManagedSwitchNameTextBox' $name
            Invoke-Control 'SwitchCreateButton'
            $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Name -eq $managed}
            if ($HostIntegration) {
                $switch = Get-VMSwitch | Where-Object Name -eq $managed
                if ($null -eq $switch -or [string]$switch.SwitchType -ne 'Private') { throw 'Switch was not created' }
            } else {
                Select-Tab 'HostSwitchCreate'
                Set-Text 'ManagedSwitchNameTextBox' $name
                Invoke-Control 'SwitchCreateButton'
                $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -eq $false -and $v.Error -like '*already exists*'}
            }
            Select-Tab 'TabHostSwitches'
            Invoke-Control 'SwitchListButton'
            $switchInventory = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'SwitchList' -and @($v.Items | Where-Object Name -eq $managed).Count -eq 1}
            $switchNode = @($switchInventory.Items | Where-Object Name -eq $managed)[0]
            Select-Tab ('HostSwitch_' + $switchNode.Id)
            Confirm-Change 'SwitchDeleteButton'
            $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and (($v.Operation -eq 'SwitchList' -and @($v.Items | Where-Object Name -eq $managed).Count -eq 0) -or ($v.Operation -eq 'HostNicList' -and @($v.Switches | Where-Object Name -eq $managed).Count -eq 0))}
            if ($HostIntegration -and (Get-VMSwitch | Where-Object Name -eq $managed)) { throw 'Switch was not removed' }
            Select-Tab 'TabHostSwitches'
            Invoke-Control 'SwitchListButton'
            $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'SwitchList' -and @($v.Items | Where-Object Name -eq $managed).Count -eq 0}

            Select-Tab 'TabHostFirewall'
            Invoke-Control 'CreatorListButton'
            $null = Wait-Result 'HostManagementResult' {param($v) $v.Success -and $v.Operation -eq 'CreatorList'}
            Set-Text 'FirewallCreatorNameTextBox' $name
            Invoke-Control 'CreatorRegisterButton'
            $registered = Wait-Result 'HostManagementResult' {param($v) $v.Name -eq $managed -and $v.Id}
            $creator = [string]$registered.Id
            if ($HostIntegration) {
                $registeredCreator = Get-NetFirewallHyperVVMCreator | Where-Object { [guid]$_.VMCreatorId -eq [guid]$creator }
                if ($null -eq $registeredCreator) { throw 'Firewall creator registration missing' }
            }
            $null = Select-ByName 'FirewallCreatorsComboBox' $managed
            Invoke-Control 'FirewallInspectButton'
            $null = Wait-Result 'HostManagementResult' {param($v) $null -ne $v.Settings}
            Invoke-Control 'UseCreatorButton'
            Select-Tab 'TabNetwork'
            Assert-Equal (Get-Text 'MirroredFirewallCreatorTextBox') $creator 'Selected firewall creator'
            Set-Text 'MirroredFirewallCreatorTextBox' '06b34f94-82ae-4ad9-9f35-3a2a7da8508c'
            Select-Tab 'TabHostFirewall'
            Select-Choice 'FirewallInboundComboBox' 'FirewallInboundComboBoxAllow'
            Select-Choice 'FirewallOutboundComboBox' 'FirewallOutboundComboBoxBlock'
            Confirm-Change 'FirewallConfigureButton'
            $report = Wait-Result 'HostManagementResult' {param($v) @($v.Settings | Where-Object { $_.DefaultInboundAction -eq 'Allow' -and $_.DefaultOutboundAction -eq 'Block' }).Count -eq 1}
            $setting = $report.Settings[0]
            if ($HostIntegration) { $setting = Get-NetFirewallHyperVVMSetting -Name $creator }
            Assert-Equal ([string]$setting.DefaultInboundAction) 'Allow' 'Firewall inbound default'
            Assert-Equal ([string]$setting.DefaultOutboundAction) 'Block' 'Firewall outbound default'
            Invoke-Control 'RuleCreateButton'
            $report = Wait-Result 'HostManagementResult' {param($v) @($v.Rules | Where-Object Name -eq 'UI-test-rule').Count -eq 1}
            $rule = $report.Rules | Where-Object Name -eq 'UI-test-rule'
            if ($HostIntegration) { $rule = Get-NetFirewallHyperVRule -VMCreatorId $creator | Where-Object DisplayName -eq 'UI-test-rule' }
            if ($null -eq $rule -or $rule.LocalPorts -notcontains '18080') { throw 'Firewall rule missing or incorrect' }
            $null = Select-ByName 'FirewallRulesComboBox' 'UI-test-rule'
            Invoke-Control 'RuleDisableButton'
            $null = Wait-Result 'HostManagementResult' {param($v) @($v.Rules | Where-Object {$_.Name -eq 'UI-test-rule' -and $_.Enabled -eq 'False'}).Count -eq 1}
            $null = Select-ByName 'FirewallRulesComboBox' 'UI-test-rule'
            Invoke-Control 'RuleEnableButton'
            $null = Wait-Result 'HostManagementResult' {param($v) @($v.Rules | Where-Object {$_.Name -eq 'UI-test-rule' -and $_.Enabled -eq 'True'}).Count -eq 1}
            $null = Select-ByName 'FirewallRulesComboBox' 'UI-test-rule'
            Confirm-Change 'RuleDeleteButton'
            $null = Wait-Result 'HostManagementResult' {param($v) $null -ne $v.Rules -and @($v.Rules | Where-Object Name -eq 'UI-test-rule').Count -eq 0}
            if ($HostIntegration -and (Get-NetFirewallHyperVRule -VMCreatorId $creator | Where-Object DisplayName -eq 'UI-test-rule')) { throw 'Firewall rule was not deleted' }

            Select-Tab 'TabHostManagement'
            Set-Text 'NetworkNameTextBox' $name
            Set-Check 'NetworkFirewallCheckBox' $false
            $networkCreated = $true
            Invoke-Control 'CreateNetwork'
            $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Create'}
            $null = Select-ByName 'HostNetworksComboBox' ($managed+' (')
            Invoke-Control 'InspectNetwork'
            $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Inspect' -and $v.Name -eq $managed}
            Confirm-Change 'DeleteNetwork'
            $report = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Delete'}
            Assert-Equal @($report.Networks | Where-Object Name -eq $managed).Count 0 'Deleted network absent from host enumeration'
            Invoke-Control 'RefreshNetworks'
            $report = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Refresh'}
            Assert-Equal @($report.Networks | Where-Object Name -eq $managed).Count 0 'Deleted network absent after refresh'
            if (Select-ByName 'HostNetworksComboBox' ($managed+' (') -Optional) { throw 'Deleted HCN network still appears in the network selector' }
            $networkCreated = $false
            if (-not $HostIntegration) {
                Set-Text 'NetworkNameTextBox' $name
                Select-Choice 'NetworkModeComboBox' 'NetworkModeNat'
                Set-Text 'NetworkNameTextBox' ($name+'-nat')
                Set-Text 'NetworkSubnetTextBox' '192.0.2.1/24'
                Invoke-Control 'CreateNetwork'
                $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) -not $v.Success -and $v.Operation -eq 'Create'}
                Set-Text 'NetworkSubnetTextBox' '192.0.2.0/24'
                Set-Text 'NetworkGatewayTextBox' '192.0.2.1'
                Invoke-Control 'CreateNetwork'
                $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Create'}
                $null = Select-ByName 'HostNetworksComboBox' ($managed+'-nat (')
                Invoke-Control 'InspectNetwork'
                $nat = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Inspect' -and $v.Type -eq 'NAT'}
                Assert-Equal $nat.Ipams[0].Subnets[0].IpAddressPrefix '192.0.2.0/24' 'NAT subnet generated from form'
                Assert-Equal $nat.Ipams[0].Subnets[0].Routes[0].NextHop '192.0.2.1' 'NAT gateway generated from form'
                Confirm-Change 'DeleteNetwork'
                $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Delete'}
                Select-Choice 'NetworkModeComboBox' 'NetworkModeAutomatic'
                Set-Text 'NetworkNameTextBox' $name
                Set-Check 'NetworkExpertCheckBox' $true
                Set-StructuredProperties 'NetworkAdvancedSettingsEditor' '{"Type":"NAT","Name":"unauthorized"}'
                Invoke-Control 'CreateNetwork'
                $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -eq $false -and $v.Operation -eq 'Create'}
                Set-StructuredProperties 'NetworkAdvancedSettingsEditor' '{"Type":"NAT","Flags":64}'
                Invoke-Control 'CreateNetwork'
                $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -eq $false -and $v.Operation -eq 'Create'}
                Set-StructuredProperties 'NetworkAdvancedSettingsEditor' '{"Type":"NAT","SchemaVersion":{"Major":2,"Minor":0},"Subnets":[{"IpAddressPrefix":"192.0.2.0/24"}]}'
                Set-Check 'NetworkFirewallCheckBox' $true
                Invoke-Control 'CreateNetwork'
                $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Create'}
                $null = Select-ByName 'HostNetworksComboBox' ($managed+' (')
                Invoke-Control 'InspectNetwork'
                $created = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Inspect' -and $v.Type -eq 'NAT'}
                if ($created.Subnets[0].IpAddressPrefix -ne '192.0.2.0/24' -or
                    $created.SchemaVersion.Major -ne 2 -or ($created.Flags -band 272) -ne 272) {
                    throw 'Custom HCN network settings were not preserved'
                }
                Confirm-Change 'DeleteNetwork'
                $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Delete'}
            }
        } finally {
            if ($HostIntegration -and $networkCreated -and -not $process.HasExited) {
                try {
                    Select-Tab 'TabHostManagement'
                    Invoke-Control 'RefreshNetworks'
                    $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Refresh'}
                    if (Select-ByName 'HostNetworksComboBox' ($managed+' (') -Optional) {
                        Confirm-Change 'DeleteNetwork'
                        $null = Wait-Result 'NetworkPropertiesTextBox' {param($v) $v.Success -and $v.Operation -eq 'Delete'}
                    }
                } catch { Write-Warning "HCN test network cleanup: $_" }
            }
            if ($HostIntegration) { Get-VMSwitch | Where-Object Name -eq $managed | Remove-VMSwitch -Confirm:$false }
            if ($HostIntegration -and $creator) {
                Get-NetFirewallHyperVRule -VMCreatorId $creator | Where-Object Name -like 'NanaBox.Managed.*' | Remove-NetFirewallHyperVRule -Confirm:$false
                $null = Invoke-CimMethod -Namespace root/standardcimv2 -ClassName MSFT_NetFirewallHyperVVMCreator -MethodName UnregisterHyperVVMCreator -Arguments @{VMCreatorId=$creator}
            }
        }
    }

    if (-not $HostIntegration) {
        Select-Tab 'TabHcn'
        Set-Check 'HcnExpertCheckBox' $false
        Select-Choice 'HcnKindComboBox' 'HcnKindNetwork'
        Set-Text 'HcnNameTextBox' 'Guided network'
        Invoke-Control 'HcnCreate'
        $guidedNetwork = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnCreate'}
        Invoke-Control 'HcnInspect'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnInspect' -and $v.Properties.Type -eq 'ICS'}
        Select-Choice 'HcnKindComboBox' 'HcnKindEndpoint'
        Invoke-Control 'HcnList'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnList' -and $v.Items[0].Kind -eq 'Endpoint'}
        $null = Select-ByName 'HcnParentNetworkComboBox' 'Guided network [managed]'
        Invoke-Control 'HcnCreate'
        $guidedEndpoint = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnCreate' -and $v.Kind -eq 'Endpoint'}
        Select-Choice 'HcnKindComboBox' 'HcnKindNamespace'
        Select-Choice 'HcnNamespaceTypeComboBox' 'HcnNamespaceGuest'
        Invoke-Control 'HcnCreate'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnCreate' -and $v.Kind -eq 'Namespace'}
        Invoke-Control 'HcnInspect'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnInspect' -and $v.Properties.Type -eq 'Guest'}
        Confirm-Change 'HcnDelete'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnDelete'}
        Select-Choice 'HcnKindComboBox' 'HcnKindLoadBalancer'
        Invoke-Control 'HcnList'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnList' -and $v.Items[0].Kind -eq 'LoadBalancer'}
        (Pattern (Find-Control 'HcnEndpointReference') ([System.Windows.Automation.SelectionItemPattern]::Pattern)).Select()
        Set-Text 'HcnFrontendIpTextBox' '192.0.2.100'
        Set-Text 'HcnExternalPortTextBox' '8080'
        Set-Text 'HcnInternalPortTextBox' '80'
        Invoke-Control 'HcnCreate'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnCreate' -and $v.Kind -eq 'LoadBalancer'}
        Invoke-Control 'HcnInspect'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnInspect' -and $v.Properties.PortMappings[0].ExternalPort -eq 8080}
        Confirm-Change 'HcnDelete'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnDelete'}
        Select-Choice 'HcnKindComboBox' 'HcnKindRoute'
        Invoke-Control 'HcnList'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnList' -and $v.Items[0].Kind -eq 'Route'}
        (Pattern (Find-Control 'HcnEndpointReference') ([System.Windows.Automation.SelectionItemPattern]::Pattern)).Select()
        Set-Text 'HcnDestinationTextBox' '192.0.2.0/24'
        Set-Text 'HcnNextHopTextBox' '192.0.2.1'
        Invoke-Control 'HcnCreate'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnCreate' -and $v.Kind -eq 'Route'}
        Invoke-Control 'HcnInspect'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnInspect' -and $v.Properties.Setting[0].DestinationPrefix -eq '192.0.2.0/24'}
        Confirm-Change 'HcnDelete'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnDelete'}
        Select-Choice 'HcnKindComboBox' 'HcnKindEndpoint'
        Invoke-Control 'HcnList'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnList' -and $v.Items[0].Kind -eq 'Endpoint'}
        $null = Select-ByName 'HcnResourceComboBox' ('Endpoint [managed] ('+$guidedEndpoint.Id)
        Confirm-Change 'HcnDelete'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnDelete'}
        Select-Choice 'HcnKindComboBox' 'HcnKindNetwork'
        Invoke-Control 'HcnList'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnList' -and $v.Items[0].Kind -eq 'Network'}
        $null = Select-ByName 'HcnResourceComboBox' ('Guided network [managed] ('+$guidedNetwork.Id)
        Confirm-Change 'HcnDelete'
        $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnDelete'}
        foreach ($kind in @('Network','Endpoint','Namespace','LoadBalancer','Route')) {
            Select-Choice 'HcnKindComboBox' "HcnKind$kind"
            Invoke-Control 'HcnList'
            $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnList'}
            $null = Select-ByName 'HcnResourceComboBox' 'System resource [read-only] ('
            Invoke-Control 'HcnInspect'
            $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnInspect' -and -not $v.Managed}
            Confirm-Change 'HcnDelete'
            $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -eq $false -and $v.Operation -eq 'HcnDelete'}
            Set-Check 'HcnExpertCheckBox' $true
            Set-Text 'HcnNameTextBox' 'Test resource'
            Set-Text 'HcnNetworkIdTextBox' '85c8668e-36fe-447f-aae0-ba159a0142a7'
            $settings = switch ($kind) {
                'Network' { '{"Type":"ICS","SchemaVersion":{"Major":2,"Minor":0}}' }
                'Namespace' { '{"Type":"Host","SchemaVersion":{"Major":2,"Minor":0}}' }
                'LoadBalancer' { '{"HostComputeEndpoints":["85c8668e-36fe-447f-aae0-ba159a0142a7"],"FrontendVIPs":["192.0.2.100"],"PortMappings":[{"Protocol":6,"InternalPort":80,"ExternalPort":80}],"SchemaVersion":{"Major":2,"Minor":0}}' }
                'Route' { '{"HostComputeEndpoints":["85c8668e-36fe-447f-aae0-ba159a0142a7"],"Setting":[{"DestinationPrefix":"192.0.2.0/24","NextHop":"192.0.2.1","NeedEncap":false}],"SchemaVersion":{"Major":2,"Minor":0}}' }
                default { '{"SchemaVersion":{"Major":2,"Minor":0}}' }
            }
            Set-StructuredProperties 'HcnSettingsEditor' $settings
            Invoke-Control 'HcnCreate'
            $created = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnCreate'}
            Invoke-Control 'HcnInspect'
            $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnInspect' -and $v.Managed -and $v.Id -eq $created.Id}
            if ($kind -ne 'Route') {
                $modification = switch ($kind) {
                    'Namespace' { '{"ResourceType":"Endpoint","RequestType":"Add","Settings":{"EndpointId":"85c8668e-36fe-447f-aae0-ba159a0142a7"}}' }
                    'LoadBalancer' { '{"HostComputeEndpoints":["85c8668e-36fe-447f-aae0-ba159a0142a7"],"FrontendVIPs":["192.0.2.101"],"PortMappings":[{"Protocol":6,"InternalPort":80,"ExternalPort":80}],"SchemaVersion":{"Major":2,"Minor":0}}' }
                    default { '{"ResourceType":"Policy","RequestType":"Add","Settings":{"Policies":[]}}' }
                }
                Set-StructuredProperties 'HcnSettingsEditor' $modification
                Confirm-Change 'HcnModify'
                $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnModify'}
                Invoke-Control 'HcnInspect'
                if ($kind -eq 'LoadBalancer') {
                    $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnInspect' -and $v.Properties.FrontendVIPs[0] -eq '192.0.2.101'}
                } else {
                    $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnInspect' -and $v.Properties.RequestType -eq 'Add'}
                }
            } elseif ((Find-Control 'HcnModify').Current.IsEnabled) { throw 'SDN route modification must be disabled' }
            Confirm-Change 'HcnDelete'
            $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnDelete'}
            Invoke-Control 'HcnList'
            $null = Wait-Result 'HcnResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcnList' -and @($v.Items).Count -eq 1}
        }
        Select-Tab 'TabVmms'
        Invoke-Control 'HcsInventoryButton'
        $null = Wait-Result 'VmmsResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcsInventory' -and $v.Items[0].Id -eq 'mock-hcs'}
        Select-Choice 'HcsQueryModeComboBox' 'HcsQueryBasic'
        Invoke-Control 'HcsServicePropertiesButton'
        $null = Wait-Result 'VmmsResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcsServiceProperties' -and $v.Properties.Query.PropertyTypes[0] -eq 'Basic'}
        $null = Select-ByName 'HcsSystemsComboBox' 'mock-hcs'
        Select-Choice 'HcsQueryModeComboBox' 'HcsQueryStatistics'
        Invoke-Control 'HcsSystemPropertiesButton'
        $null = Wait-Result 'VmmsResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'HcsSystemProperties' -and $v.Properties.Id -eq 'mock-hcs' -and $v.Properties.Query.PropertyTypes[0] -eq 'Statistics'}
        Invoke-Control 'VmmsListButton'
        $null = Wait-Result 'VmmsResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'VmmsList'}
        function Invoke-Vmms([string]$action) {
            Select-Choice 'VmmsActionComboBox' $action
            Confirm-Change 'VmmsExecuteButton'
            $result = Wait-Result 'VmmsResultTextBox' {param($v) $v.Operation -eq $action}
            if (-not $result.Success) { throw "VMMS $action failed: $($result.Error)" }
            return $result
        }
        Select-Choice 'VmmsActionComboBox' 'VmmsCreate'
        Assert-Hidden 'VmmsRemoteHostTextBox'
        Assert-Hidden 'VmmsGpuMinVRAMTextBox'
        Set-Text 'VmmsNameTextBox' 'Mock VM'
        Select-Choice 'VmmsGenerationComboBox' 'VmmsGeneration2'
        Set-Text 'VmmsMemoryTextBox' '1024'
        $created = Invoke-Vmms 'VmmsCreate'
        Assert-Equal $created.Details.VM.Name 'Mock VM' 'Created VM'
        $null = Select-ByName 'VmmsMachinesComboBox' 'Mock VM ('
        Invoke-Control 'VmmsInspectButton'
        $null = Wait-Result 'VmmsResultTextBox' {param($v) $v.Success -and $v.Operation -eq 'VmmsInspect'}
        foreach ($operation in @(@('VmmsStart','Running'),@('VmmsPause','Paused'),@('VmmsResume','Running'),@('VmmsSave','Saved'),@('VmmsStart','Running'),@('VmmsRestart','Running'),@('VmmsShutdown','Off'),@('VmmsStart','Running'),@('VmmsPowerOff','Off'))) {
            $result = Invoke-Vmms $operation[0]
            Assert-Equal $result.Details.VM.State $operation[1] $operation[0]
        }
        Select-Choice 'VmmsActionComboBox' 'VmmsRename'
        Set-Text 'VmmsNameTextBox' 'Renamed VM'
        $result = Invoke-Vmms 'VmmsRename'
        Assert-Equal $result.Details.VM.Name 'Renamed VM' 'VM rename'
        Select-Choice 'VmmsActionComboBox' 'VmmsSetProcessor'
        Set-Text 'VmmsProcessorTextBox' '4'
        $result = Invoke-Vmms 'VmmsSetProcessor'
        Assert-Equal $result.Details.VM.ProcessorCount 4 'VM processor count'
        Select-Choice 'VmmsActionComboBox' 'VmmsDynamicMemory'
        Assert-Hidden 'VmmsGenerationComboBox'
        Assert-Hidden 'VmmsGpuMinVRAMTextBox'
        Set-Text 'VmmsMinimumMemoryTextBox' '512'
        Set-Text 'VmmsMemoryTextBox' '1024'
        Set-Text 'VmmsMaximumMemoryTextBox' '4096'
        Set-Range 'VmmsMemoryBuffer' 25
        Set-Range 'VmmsMemoryPriority' 80
        $result = Invoke-Vmms 'VmmsDynamicMemory'
        Assert-Equal $result.Details.VM.DynamicMemoryEnabled $true 'Dynamic memory'
        Assert-Equal $result.Details.VM.MinimumMiB 512 'Minimum memory'
        Assert-Equal $result.Details.VM.MaximumMiB 4096 'Maximum memory'
        Assert-Equal $result.Details.VM.Buffer 25 'Memory buffer'
        Assert-Equal $result.Details.VM.Priority 80 'Memory priority'
        $result = Invoke-Vmms 'VmmsStaticMemory'
        Assert-Equal $result.Details.VM.DynamicMemoryEnabled $false 'Static memory'
        Select-Choice 'VmmsActionComboBox' 'VmmsReplicationEnable'
        Set-Text 'VmmsRemoteHostTextBox' 'replica.example.test'
        Set-Text 'VmmsReplicaPortTextBox' '443'
        Select-Choice 'VmmsReplicaFrequencyComboBox' 'VmmsReplicaFrequency300'
        Set-Range 'VmmsReplicaHistory' 4
        Select-Choice 'VmmsReplicaAuthComboBox' 'VmmsReplicaCertificate'
        Set-Text 'VmmsReplicaCertificateTextBox' ('A' * 40)
        Set-Check 'VmmsReplicaCompressionCheckBox' $false
        $result = Invoke-Vmms 'VmmsReplicationEnable'
        Assert-Equal $result.Details.VM.Replication.Host 'replica.example.test' 'Replica host'
        Assert-Equal $result.Details.VM.Replication.Port 443 'Replica port'
        Assert-Equal $result.Details.VM.Replication.Authentication 'Certificate' 'Replica authentication'
        Assert-Equal $result.Details.VM.Replication.Thumbprint ('A' * 40) 'Certificate'
        Assert-Equal $result.Details.VM.Replication.Frequency 300 'Replica interval'
        Assert-Equal $result.Details.VM.Replication.RecoveryHistory 4 'Replica recovery points'
        Assert-Equal $result.Details.VM.Replication.Compression $false 'Replica compression'
        foreach ($op in @(@('VmmsReplicationStart','Replicating'),@('VmmsReplicationSuspend','Suspended'),@('VmmsReplicationResume','Replicating'))) {
            $result = Invoke-Vmms $op[0]
            Assert-Equal $result.Details.VM.Replication.State $op[1] $op[0]
        }
        $result = Invoke-Vmms 'VmmsReplicationRemove'
        if ($result.Details.VM.Replication) { throw 'Replication relationship still exists' }
        Select-Choice 'VmmsActionComboBox' 'VmmsCpuPolicy'
        Set-Range 'VmmsCpuReserve' 10
        Set-Range 'VmmsCpuMaximum' 75
        Set-Range 'VmmsCpuWeight' 200
        Set-Check 'VmmsCpuNestedCheckBox' $true
        $result = Invoke-Vmms 'VmmsCpuPolicy'
        Assert-Equal $result.Details.VM.CpuPolicy.Maximum 75 'CPU limit'
        Assert-Equal $result.Details.VM.CpuPolicy.Nested $true 'Nested virtualization'
        Select-Choice 'VmmsActionComboBox' 'VmmsGpuAdd'
        $null = Select-ByName 'VmmsGpuSourceComboBox' 'Mock partitionable GPU ('
        Set-Text 'VmmsGpuMinVRAMTextBox' '100'
        Set-Text 'VmmsGpuOptimalVRAMTextBox' '200'
        Set-Text 'VmmsGpuMaxVRAMTextBox' '300'
        Set-Text 'VmmsGpuMinEncodeTextBox' '100'
        Set-Text 'VmmsGpuOptimalEncodeTextBox' '200'
        Set-Text 'VmmsGpuMaxEncodeTextBox' '300'
        Set-Text 'VmmsGpuMinDecodeTextBox' '100'
        Set-Text 'VmmsGpuOptimalDecodeTextBox' '200'
        Set-Text 'VmmsGpuMaxDecodeTextBox' '300'
        Set-Text 'VmmsGpuMinComputeTextBox' '100'
        Set-Text 'VmmsGpuOptimalComputeTextBox' '200'
        Set-Text 'VmmsGpuMaxComputeTextBox' '300'
        $result = Invoke-Vmms 'VmmsGpuAdd'
        $gpu = @($result.Details.Devices | Where-Object Kind -eq Gpu)[0]
        Assert-Equal $gpu.InstancePath 'mock-gpu-path' 'GPU selection'
        Assert-Equal $gpu.Quotas.MinPartitionVRAM '100' 'MinPartitionVRAM'
        Assert-Equal $gpu.Quotas.OptimalPartitionVRAM '200' 'OptimalPartitionVRAM'
        Assert-Equal $gpu.Quotas.MaxPartitionVRAM '300' 'MaxPartitionVRAM'
        Assert-Equal $gpu.Quotas.MinPartitionEncode '100' 'MinPartitionEncode'
        Assert-Equal $gpu.Quotas.OptimalPartitionEncode '200' 'OptimalPartitionEncode'
        Assert-Equal $gpu.Quotas.MaxPartitionEncode '300' 'MaxPartitionEncode'
        Assert-Equal $gpu.Quotas.MinPartitionDecode '100' 'MinPartitionDecode'
        Assert-Equal $gpu.Quotas.OptimalPartitionDecode '200' 'OptimalPartitionDecode'
        Assert-Equal $gpu.Quotas.MaxPartitionDecode '300' 'MaxPartitionDecode'
        Assert-Equal $gpu.Quotas.MinPartitionCompute '100' 'MinPartitionCompute'
        Assert-Equal $gpu.Quotas.OptimalPartitionCompute '200' 'OptimalPartitionCompute'
        Assert-Equal $gpu.Quotas.MaxPartitionCompute '300' 'MaxPartitionCompute'
        Select-Choice 'VmmsActionComboBox' 'VmmsGpuQuotas'
        $null = Select-ByName 'VmmsDevicesComboBox' 'GPU partition adapter ('
        Set-Text 'VmmsGpuMinVRAMTextBox' ''
        Set-Text 'VmmsGpuOptimalVRAMTextBox' '250'
        Set-Text 'VmmsGpuMaxVRAMTextBox' ''
        Set-Text 'VmmsGpuMinEncodeTextBox' ''
        Set-Text 'VmmsGpuOptimalEncodeTextBox' ''
        Set-Text 'VmmsGpuMaxEncodeTextBox' ''
        Set-Text 'VmmsGpuMinDecodeTextBox' ''
        Set-Text 'VmmsGpuOptimalDecodeTextBox' ''
        Set-Text 'VmmsGpuMaxDecodeTextBox' ''
        Set-Text 'VmmsGpuMinComputeTextBox' ''
        Set-Text 'VmmsGpuOptimalComputeTextBox' ''
        Set-Text 'VmmsGpuMaxComputeTextBox' ''
        $result = Invoke-Vmms 'VmmsGpuQuotas'
        $gpu = @($result.Details.Devices | Where-Object Kind -eq Gpu)[0]
        Assert-Equal $gpu.Quotas.OptimalPartitionVRAM '250' 'GPU quota update'
        Assert-Equal $gpu.Quotas.MaxPartitionVRAM '300' 'Preserved GPU quota'
        Select-Choice 'VmmsActionComboBox' 'VmmsGpuRemove'
        $null = Select-ByName 'VmmsDevicesComboBox' 'GPU partition adapter ('
        $result = Invoke-Vmms 'VmmsGpuRemove'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Gpu).Count 0 'GPU partition removed'
        Select-Choice 'VmmsActionComboBox' 'VmmsDiskAttach'
        Set-Text 'VmmsDevicePathTextBox' 'C:\Test.vhdx'
        Set-Text 'VmmsControllerLocationTextBox' '2'
        $result = Invoke-Vmms 'VmmsDiskAttach'
        $disk = @($result.Details.Devices | Where-Object Kind -eq Disk)[0]
        Assert-Equal $disk.Path 'C:\Test.vhdx' 'Attached disk'
        Select-Choice 'VmmsActionComboBox' 'VmmsDiskQoS'
        $null = Select-ByName 'VmmsDevicesComboBox' 'C:\Test.vhdx ('
        Set-Text 'VmmsDiskMinIopsTextBox' '100'
        Set-Text 'VmmsDiskMaxIopsTextBox' '1000'
        $result = Invoke-Vmms 'VmmsDiskQoS'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Disk)[0].MaximumIOPS 1000 'Disk QoS'
        Select-Choice 'VmmsActionComboBox' 'VmmsDiskDetach'
        $null = Select-ByName 'VmmsDevicesComboBox' 'C:\Test.vhdx ('
        $result = Invoke-Vmms 'VmmsDiskDetach'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Disk).Count 0 'Disk detached'
        Select-Choice 'VmmsActionComboBox' 'VmmsDvdAdd'
        Set-Text 'VmmsDevicePathTextBox' 'C:\Test.iso'
        $result = Invoke-Vmms 'VmmsDvdAdd'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Dvd)[0].Path 'C:\Test.iso' 'DVD added'
        Select-Choice 'VmmsActionComboBox' 'VmmsDvdMount'
        $null = Select-ByName 'VmmsDevicesComboBox' 'DVD ('
        Set-Text 'VmmsDevicePathTextBox' ''
        $result = Invoke-Vmms 'VmmsDvdMount'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Dvd)[0].Path '' 'DVD ejected'
        Select-Choice 'VmmsActionComboBox' 'VmmsDvdRemove'
        $null = Select-ByName 'VmmsDevicesComboBox' 'DVD ('
        $result = Invoke-Vmms 'VmmsDvdRemove'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Dvd).Count 0 'DVD removed'
        Select-Choice 'VmmsActionComboBox' 'VmmsNicAdd'
        Set-Text 'VmmsDeviceNameTextBox' 'Test NIC'
        $result = Invoke-Vmms 'VmmsNicAdd'
        Select-Choice 'VmmsActionComboBox' 'VmmsNicConnect'
        $null = Select-ByName 'VmmsDevicesComboBox' 'Test NIC ('
        $null = Select-ByName 'VmmsDeviceSwitchComboBox' 'Test switch ('
        $result = Invoke-Vmms 'VmmsNicConnect'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Nic)[0].SwitchName 'Test switch' 'NIC connected'
        Select-Choice 'VmmsActionComboBox' 'VmmsNicMac'
        $null = Select-ByName 'VmmsDevicesComboBox' 'Test NIC ('
        Set-Text 'VmmsNicMacTextBox' '00155D123456'
        $result = Invoke-Vmms 'VmmsNicMac'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Nic)[0].MacAddress '00155D123456' 'NIC MAC'
        Select-Choice 'VmmsActionComboBox' 'VmmsNicVlan'
        $null = Select-ByName 'VmmsDevicesComboBox' 'Test NIC ('
        Set-Text 'VmmsNicVlanTextBox' '42'
        $result = Invoke-Vmms 'VmmsNicVlan'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Nic)[0].Vlan 42 'NIC VLAN'
        Select-Choice 'VmmsActionComboBox' 'VmmsNicGuard'
        $null = Select-ByName 'VmmsDevicesComboBox' 'Test NIC ('
        Set-Check 'VmmsNicDhcpGuardCheckBox' $true
        Set-Check 'VmmsNicRouterGuardCheckBox' $true
        Set-Check 'VmmsNicSpoofCheckBox' $false
        $result = Invoke-Vmms 'VmmsNicGuard'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Nic)[0].DhcpGuard $true 'NIC DHCP guard'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Nic)[0].RouterGuard $true 'NIC router guard'
        Select-Choice 'VmmsActionComboBox' 'VmmsNicDisconnect'
        $null = Select-ByName 'VmmsDevicesComboBox' 'Test NIC ('
        $result = Invoke-Vmms 'VmmsNicDisconnect'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Nic)[0].SwitchName '' 'NIC disconnected'
        Select-Choice 'VmmsActionComboBox' 'VmmsNicRemove'
        $null = Select-ByName 'VmmsDevicesComboBox' 'Test NIC ('
        $result = Invoke-Vmms 'VmmsNicRemove'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Nic).Count 0 'NIC removed'
        Select-Choice 'VmmsActionComboBox' 'VmmsIntegration'
        $null = Select-ByName 'VmmsDevicesComboBox' 'Heartbeat ('
        Set-Check 'VmmsIntegrationEnabledCheckBox' $false
        $result = Invoke-Vmms 'VmmsIntegration'
        Assert-Equal @($result.Details.Devices | Where-Object Kind -eq Service)[0].Enabled $false 'Integration service disabled'
        Select-Choice 'VmmsActionComboBox' 'VmmsSecureBoot'
        Set-Check 'VmmsSecureBootCheckBox' $true
        Select-Choice 'VmmsSecureBootTemplateComboBox' 'VmmsMicrosoftUEFICertificateAuthority'
        $result = Invoke-Vmms 'VmmsSecureBoot'
        Assert-Equal $result.Details.VM.SecureBoot.Template 'MicrosoftUEFICertificateAuthority' 'Secure Boot template'
        Assert-Equal $result.Details.VM.SecureBoot.Enabled $true 'Secure Boot enabled'
        Select-Choice 'VmmsActionComboBox' 'VmmsAutomaticActions'
        Select-Choice 'VmmsAutomaticStartComboBox' 'VmmsAutomaticStartComboBoxStart'
        Select-Choice 'VmmsAutomaticStopComboBox' 'VmmsAutomaticStopComboBoxShutDown'
        Set-Text 'VmmsAutomaticDelayTextBox' '30'
        $result = Invoke-Vmms 'VmmsAutomaticActions'
        Assert-Equal $result.Details.VM.AutomaticStartAction 'Start' 'Automatic start'
        Assert-Equal $result.Details.VM.AutomaticStartDelay 30 'Start delay'
        Assert-Equal $result.Details.VM.AutomaticStopAction 'ShutDown' 'Automatic stop'
        Select-Choice 'VmmsActionComboBox' 'VmmsCheckpointPolicy'
        Select-Choice 'VmmsCheckpointTypeComboBox' 'VmmsCheckpointTypeComboBoxProductionOnly'
        Set-Check 'VmmsAutomaticCheckpointsCheckBox' $true
        $result = Invoke-Vmms 'VmmsCheckpointPolicy'
        Assert-Equal $result.Details.VM.CheckpointType 'ProductionOnly' 'Checkpoint type'
        Assert-Equal $result.Details.VM.AutomaticCheckpointsEnabled $true 'Automatic checkpoints'
        $result = Invoke-Vmms 'VmmsLocalKeyProtector'
        Assert-Equal $result.Details.VM.HasKeyProtector $true 'Local key protector'
        $result = Invoke-Vmms 'VmmsTpmEnable'
        Assert-Equal $result.Details.VM.TpmEnabled $true 'Virtual TPM enabled'
        $result = Invoke-Vmms 'VmmsTpmDisable'
        Assert-Equal $result.Details.VM.TpmEnabled $false 'Virtual TPM disabled'
        $null = Invoke-Vmms 'VmmsStart'
        $null = Invoke-Vmms 'VmmsSave'
        $result = Invoke-Vmms 'VmmsDeleteSavedState'
        Assert-Equal $result.Details.VM.State 'Off' 'Saved state discarded'
        Select-Choice 'VmmsActionComboBox' 'VmmsCheckpointCreate'
        Set-Text 'VmmsNameTextBox' 'Before changes'
        $result = Invoke-Vmms 'VmmsCheckpointCreate'
        Assert-Equal @($result.Details.Checkpoints).Count 1 'Checkpoint created'
        Select-Choice 'VmmsActionComboBox' 'VmmsCheckpointRename'
        $null = Select-ByName 'VmmsCheckpointsComboBox' 'Before changes ('
        Set-Text 'VmmsNameTextBox' 'Renamed checkpoint'
        $result = Invoke-Vmms 'VmmsCheckpointRename'
        Assert-Equal $result.Details.Checkpoints[0].Name 'Renamed checkpoint' 'Checkpoint renamed'
        Select-Choice 'VmmsActionComboBox' 'VmmsCheckpointExport'
        $null = Select-ByName 'VmmsCheckpointsComboBox' 'Renamed checkpoint ('
        Set-Text 'VmmsPathTextBox' 'C:\Export'
        $result = Invoke-Vmms 'VmmsCheckpointExport'
        Assert-Equal $result.ExportedTo 'C:\Export' 'Checkpoint exported'
        Select-Choice 'VmmsActionComboBox' 'VmmsSetMemory'
        Set-Text 'VmmsMemoryTextBox' '4096'
        $result = Invoke-Vmms 'VmmsSetMemory'
        Assert-Equal $result.Details.VM.MemoryMiB 4096 'VM memory'
        Select-Choice 'VmmsActionComboBox' 'VmmsCheckpointRestore'
        $null = Select-ByName 'VmmsCheckpointsComboBox' 'Renamed checkpoint ('
        $result = Invoke-Vmms 'VmmsCheckpointRestore'
        Assert-Equal $result.Details.VM.MemoryMiB 1024 'Checkpoint restored'
        Select-Choice 'VmmsActionComboBox' 'VmmsCheckpointRemove'
        $null = Select-ByName 'VmmsCheckpointsComboBox' 'Renamed checkpoint ('
        $result = Invoke-Vmms 'VmmsCheckpointRemove'
        Assert-Equal @($result.Details.Checkpoints).Count 0 'Checkpoint removed'
        Select-Choice 'VmmsActionComboBox' 'VmmsExport'
        Set-Text 'VmmsPathTextBox' 'C:\Export'
        $result = Invoke-Vmms 'VmmsExport'
        Assert-Equal $result.ExportedTo 'C:\Export' 'VM export'
        Select-Choice 'VmmsActionComboBox' 'VmmsMoveStorage'
        Set-Text 'VmmsPathTextBox' 'C:\Moved'
        $result = Invoke-Vmms 'VmmsMoveStorage'
        Assert-Equal $result.Details.VM.Path 'C:\Moved' 'VM storage move'
        Select-Choice 'VmmsActionComboBox' 'VmmsMigrate'
        Set-Text 'VmmsRemoteHostTextBox' 'destination.example.test'
        Set-Text 'VmmsRemotePathTextBox' 'D:\VMs\Migrated'
        $result = Invoke-Vmms 'VmmsMigrate'
        Assert-Equal $result.MigratedTo 'destination.example.test' 'Migration destination'
        Assert-Equal $result.MigratedId $created.SelectedId 'Migrated VM'
        Assert-Equal @($result.Items).Count 0 'Migrated VM removed from local inventory'
        Select-Choice 'VmmsActionComboBox' 'VmmsImportRegister'
        Set-Text 'VmmsPathTextBox' 'C:\Export\machine.vmcx'
        $result = Invoke-Vmms 'VmmsImportRegister'
        $firstId = $result.SelectedId
        Select-Choice 'VmmsActionComboBox' 'VmmsImportCopy'
        Set-Text 'VmmsDestinationTextBox' 'C:\Copy'
        $result = Invoke-Vmms 'VmmsImportCopy'
        if ($result.SelectedId -eq $firstId -or @($result.Items).Count -ne 2) { throw 'Imported copy must receive a new VM ID' }
        $null = Invoke-Vmms 'VmmsRemove'
        $null = Select-ByName 'VmmsMachinesComboBox' 'Imported VM ('
        $result = Invoke-Vmms 'VmmsRemove'
        Assert-Equal @($result.Items).Count 0 'Imported VMs removed'
    }
    Select-Tab 'TabSessionRedirection'
    Invoke-Control 'RefreshDriveButton'
    Invoke-Control 'RefreshDeviceButton'
    Select-Tab 'TabSession'
    Set-Check 'RedirectKeyCombinationsCheckBox' $false
    Select-Choice 'ClipboardKeyboardLayoutComboBox' 'ClipboardKeyboardLayoutComboBox_00000407'
    Assert-Equal (Find-Control 'ClipboardWindowsUnicodeCheckBox').Current.IsEnabled $false 'Windows Unicode control disabled for Linux'
    Set-Check 'ClipboardGtkUnicodeCheckBox' $true
    foreach ($id in @('FullScreen','CtrlEsc','AltEsc','AltTab','AltShiftTab','AltSpace','CtrlAltDel','FocusReleaseLeft','FocusReleaseRight')) {
        Select-Choice ($id+'HotkeyComboBox') ($id+'HotkeyComboBox_65')
    }
    Select-Tab 'TabSessionRedirection'
    foreach ($id in @('Audio','AudioCapture','Drives','Printers','Ports','SmartCards','Clipboard','Devices','POSDevices','DynamicDrives','DynamicDevices')) {
        Set-Check ('Redirect'+$id+'CheckBox') $true
    }

    Select-Tab 'TabAdvanced'
    Set-Text 'HcsSchemaMinorTextBox' '5'
    Set-Check 'HcsExtensionsExpertCheckBox' $true
    Set-StructuredProperties 'AdditionalHcsSettingsEditor' '{"Chipset":{"UseUtc":true}}'
    Select-Tab 'TabFirmware'
    foreach ($id in @('BaseBoardSerialNumber','ChassisSerialNumber','ChassisAssetTag','Manufacturer','ProductName','ChipsetVersion','SerialNumber','SKUNumber','Family')) {
        Set-Text ($id+'TextBox') ('Test-'+$id)
    }
    Set-Text 'UUIDTextBox' '12345678-1234-1234-1234-123456789abc'
    Select-Tab 'TabSessionDisplay'
    Set-Text 'HorizontalResolutionTextBox' '1280'
    Set-Text 'VerticalResolutionTextBox' '720'
    Set-Check 'DisableDpiScalingCheckBox' $true
    Set-Check 'DpiOverrideCheckBox' $true
    Set-Range 'DpiScale' 175
    Set-Check 'ContentResizingCheckBox' $false
    Set-Check 'ConnectionBarCheckBox' $false
    Select-Tab 'TabAdvanced'
    $unknownPolicyId = 'CompatibilityPolicy_UnknownFuturePolicy'
    $unknownPolicy = Pattern (Find-Control $unknownPolicyId) ([System.Windows.Automation.TogglePattern]::Pattern)
    Assert-Equal $unknownPolicy.Current.ToggleState ([System.Windows.Automation.ToggleState]::On) 'Unknown policy initially preserved'
    Set-Check $unknownPolicyId $false
    Set-Check $unknownPolicyId $true
    Assert-Equal $unknownPolicy.Current.ToggleState ([System.Windows.Automation.ToggleState]::On) 'Unknown policy removal canceled'
    Set-Check 'CompatibilityPolicy_LegacyGpaLayout' $true

    # Conflicting HCL flags must reject the save and leave the fixture untouched.
    $configurationBeforePolicyConflict = [IO.File]::ReadAllText($config)
    Set-Check 'CompatibilityPolicy_ForceLegacyHcl' $true
    Set-Check 'CompatibilityPolicy_ForceCurrentHcl' $true
    Invoke-Control 'ApplyButton'
    $policyConflictStatus = ''
    $policyConflictDeadline = [DateTime]::UtcNow.AddSeconds(8)
    do {
        $policyConflictStatus = Get-Text 'ConfigurationStatusTextBox'
        if ($policyConflictStatus -match 'HCL') { break }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $policyConflictDeadline)
    if ($policyConflictStatus -notmatch 'HCL') { throw "HCL policy conflict was not reported: $policyConflictStatus" }
    Assert-Equal ([IO.File]::ReadAllText($config)) $configurationBeforePolicyConflict 'Rejected HCL conflict does not write configuration'
    Set-Check 'CompatibilityPolicy_ForceLegacyHcl' $false
    Set-Check 'CompatibilityPolicy_ForceCurrentHcl' $false
    Select-Tab 'TabShares'
    Invoke-Control 'AddPlan9ShareButton'
    Invoke-ModalAction $process.Id 'Plan9Browse' { Invoke-NativeDialogButton $process.Id 2 }
    Set-Text 'Plan9SharePortLabel' '564'
    Set-Text 'Plan9SharePathLabel' 'C:\Temp'
    Set-Text 'Plan9ShareNameLabel' 'test-share'
    Set-Check 'Plan9ShareReadOnlyLabel' $true
    Set-Check 'Plan9AutoMountLabel' $false
    Set-Check 'Plan9LinuxMetadataLabel' $true
    Set-Check 'Plan9CaseSensitiveLabel' $true
    Set-Check 'Plan9UseShareRootIdentityLabel' $true
    Set-Check 'Plan9AllowOptionsLabel' $true
    Set-Check 'Plan9AllowSubPathsLabel' $true
    Set-Check 'Plan9UnlimitedConnectionsLabel' $true
    Set-Text 'Plan9AllowedFilesLabel' 'example.txt'
    Select-Tab 'TabShares'
    Invoke-Control 'AddVirtualSmbShareButton'
    Set-Text 'VirtualSmbSharePathLabel' 'C:\Temp'
    Set-Text 'VirtualSmbShareNameLabel' 'test-smb'
    Set-Check 'VirtualSmbShareReadOnlyLabel' $true
    Set-Check 'VirtualSmbAutoMountLabel' $false
    Set-Check 'VirtualSmbNoDirectmapLabel' $true
    Set-Check 'VirtualSmbShowOptions' $true
    Select-Choice 'VirtualSmbOptionShareReadLabel' 'VirtualSmbOptionShareReadDisabled'
    Select-Choice 'VirtualSmbOptionCacheIoLabel' 'VirtualSmbOptionCacheIoDisabled'
    Select-Choice 'VirtualSmbOptionNonCacheIoLabel' 'VirtualSmbOptionNonCacheIoEnabled'
    Select-Choice 'VirtualSmbOptionNoOplocksLabel' 'VirtualSmbOptionNoOplocksEnabled'
    Select-Choice 'VirtualSmbOptionForceLevelIIOplocksLabel' 'VirtualSmbOptionForceLevelIIOplocksDisabled'
    Select-Choice 'VirtualSmbOptionPseudoOplocksLabel' 'VirtualSmbOptionPseudoOplocksDisabled'
    Select-Choice 'VirtualSmbOptionNoLocksLabel' 'VirtualSmbOptionNoLocksEnabled'
    Select-Choice 'VirtualSmbOptionNoDirnotifyLabel' 'VirtualSmbOptionNoDirnotifyDisabled'
    Select-Choice 'VirtualSmbOptionPseudoDirnotifyLabel' 'VirtualSmbOptionPseudoDirnotifyEnabled'
    Select-Choice 'VirtualSmbOptionUseShareRootIdentityLabel' 'VirtualSmbOptionUseShareRootIdentityDisabled'
    Select-Choice 'VirtualSmbOptionTakeBackupPrivilegeLabel' 'VirtualSmbOptionTakeBackupPrivilegeDisabled'
    Select-Choice 'VirtualSmbOptionSupportCloudFilesLabel' 'VirtualSmbOptionSupportCloudFilesDisabled'
    $saved = Save-Config
    Assert-Equal $saved.Name 'UI automation saved' 'Name'
    Assert-Equal ($saved.Policies -join ',') 'LegacyGpaLayout,UnknownFuturePolicy' 'Compatibility policy save and unknown policy preservation'
    Assert-Equal $saved.HcsSchemaMinor 5 'HCS schema minor version'
    Assert-Equal $saved.AdditionalHcsSettings.Chipset.UseUtc $true 'Advanced HCS properties'
    Assert-Equal $saved.ProcessorCount 4 'CPU'
    Assert-Equal $saved.MemorySize 4096 'Memory'
    Assert-Equal $saved.ProcessorLimit 75000 'CPU limit'
    Assert-Equal $saved.ProcessorWeight 250 'CPU weight'
    Assert-Equal $saved.EnableDeferredCommit $true 'Deferred memory commit'
    Assert-Equal $saved.StorageIopsMaximum 1000 'IOPS limit'
    Assert-Equal $saved.StorageBandwidthMaximum 10485760 'Storage bandwidth limit'
    Assert-Equal $saved.ComPorts.ComPort1 $pipe1 'COM1'
    Assert-Equal $saved.ComPorts.ComPort2 $pipe2 'COM2'
    Assert-Equal $saved.Gpu.AssignmentMode 'List' 'GPU mode'
    Assert-Equal $saved.Gpu.SelectedDevices[0] 'UI-test-GPU' 'Selected GPU'
    Assert-Equal $saved.MirroredNetworking $true 'Mirrored mode'
    Assert-Equal $saved.MirroredAutoReservePorts $false 'Automatic mirrored port reservations'
    Assert-Equal $saved.MirroredDnsTunneling $true 'Mirrored DNS tunneling'
    Assert-Equal $saved.GuestType 'Linux' 'Guest operating system'
    Assert-Equal $saved.MirroredBindCoordination $true 'Synchronous bind coordination'
    Assert-Equal $saved.MirroredLoopback $true 'GELNIC loopback'
    Assert-Equal $saved.MirroredHostAddressLoopback $true 'Host address loopback'
    Assert-Equal $saved.MirroredTcpPorts[0] '8080' 'Mirrored TCP port'
    Assert-Equal $saved.MirroredUdpPorts[0] '5353' 'Mirrored UDP port'
    Assert-Equal $saved.MirroredIgnoredPorts[0] '53' 'Excluded automatic port'
    Assert-Equal $saved.NetworkAdapters[0].NetworkId '85c8668e-36fe-447f-aae0-ba159a0142a7' 'Network'
    Assert-Equal $saved.NetworkAdapters[0].FirewallCreatorId '06b34f94-82ae-4ad9-9f35-3a2a7da8508c' 'Firewall'
    Assert-Equal $saved.ScsiDevices[0].Path 'test.vhdx' 'Disk'
    Assert-Equal $saved.Plan9Shares[0].Name 'test-share' 'Plan9'
    Assert-Equal $saved.Plan9Shares[0].AutoMount $false 'Manual Plan9'
    foreach ($key in @('LinuxMetadata','CaseSensitive','UseShareRootIdentity','AllowOptions','AllowSubPaths','UnlimitedConnections','ReadOnly')) {
        Assert-Equal $saved.Plan9Shares[0].$key $true "Plan9 $key"
    }
    Assert-Equal $saved.Plan9Shares[0].AllowedFiles[0] 'example.txt' 'Plan9 allowed file'
    Assert-Equal $saved.VirtualSmbShares[0].Name 'test-smb' 'SMB'
    Assert-Equal $saved.VirtualSmbShares[0].AutoMount $false 'VSMB manual mounting'
    Assert-Equal $saved.VirtualSmbShares[0].NoDirectmap $true 'VSMB direct mapping disabled'
    Assert-Equal $saved.VirtualSmbShares[0].Options.ShareRead $false 'VSMB ShareRead'
    Assert-Equal $saved.VirtualSmbShares[0].Options.CacheIo $false 'VSMB CacheIo'
    Assert-Equal $saved.VirtualSmbShares[0].Options.NonCacheIo $true 'VSMB NonCacheIo'
    Assert-Equal $saved.VirtualSmbShares[0].Options.NoOplocks $true 'VSMB NoOplocks'
    Assert-Equal $saved.VirtualSmbShares[0].Options.ForceLevelIIOplocks $false 'VSMB ForceLevelIIOplocks'
    Assert-Equal $saved.VirtualSmbShares[0].Options.PseudoOplocks $false 'VSMB PseudoOplocks'
    Assert-Equal $saved.VirtualSmbShares[0].Options.NoLocks $true 'VSMB NoLocks'
    Assert-Equal $saved.VirtualSmbShares[0].Options.NoDirnotify $false 'VSMB NoDirnotify'
    Assert-Equal $saved.VirtualSmbShares[0].Options.PseudoDirnotify $true 'VSMB PseudoDirnotify'
    Assert-Equal $saved.VirtualSmbShares[0].Options.UseShareRootIdentity $false 'VSMB UseShareRootIdentity'
    Assert-Equal $saved.VirtualSmbShares[0].Options.TakeBackupPrivilege $false 'VSMB TakeBackupPrivilege'
    Assert-Equal $saved.VirtualSmbShares[0].Options.SupportCloudFiles $false 'VSMB SupportCloudFiles'
    Assert-Equal $saved.Keyboard.ClipboardKeyboardLayout '00000407' 'Clipboard keyboard layout'
    Assert-Equal $saved.Keyboard.ClipboardGtkUnicode $true 'GTK Unicode input'
    Assert-Equal ([bool]$saved.Keyboard.ClipboardWindowsUnicode) $false 'Windows Unicode disabled for Linux'
    Assert-Equal $saved.VideoMonitor.HorizontalResolution 1280 'Resolution'
    Assert-Equal $saved.VideoMonitor.EnableDpiScalingValueOverride $true 'Display scaling override'
    Assert-Equal $saved.VideoMonitor.OverriddenDpiScalingValue 175 'Display scale'
    Assert-Equal $saved.VideoMonitor.EnableContentResizing $false 'Enhanced-session resizing'
    Assert-Equal $saved.VideoMonitor.ShowFullScreenModeConnectionBar $false 'Full-screen connection bar'
    Invoke-Control 'ReloadButton'
    Select-Tab 'TabSerial'
    Assert-Equal (Get-Text 'ComPort1TextBox') $pipe1 'COM1 reloaded'
    Invoke-Control 'ClearCom1'
    Invoke-Control 'ClearCom2'
    Select-Tab 'TabGpu'
    Select-Tab 'DeviceGpu0'
    Invoke-Control 'GpuRemove'
    Select-Choice 'AssignmentModeComboBox' 'ChoiceMirrorItem'
    Select-Tab 'TabNetwork'
    Set-Check 'MirroredBindCoordinationCheckBox' $false
    Set-Check 'MirroredLoopbackCheckBox' $false
    Set-Check 'MirroredHostAddressLoopbackCheckBox' $false
    Select-Tab 'DeviceNetwork0'
    Invoke-Control 'NetworkRemove'
    Select-Tab 'TabStorage'
    Select-Tab 'DeviceStorage0'
    Invoke-Control 'ScsiRemove'
    Select-Tab 'TabShares'
    Select-Tab 'DevicePlan90'
    Invoke-Control 'Plan9Remove'
    Select-Tab 'DeviceSmb0'
    Invoke-Control 'SmbRemove'
    $saved = Save-Config
    Assert-Equal $saved.Gpu.AssignmentMode 'Mirror' 'All GPUs'
    Assert-Equal $saved.MirroredBindCoordination $null 'Bind coordination disabled'
    Assert-Equal $saved.MirroredLoopback $null 'Loopback disabled'
    Assert-Equal $saved.MirroredHostAddressLoopback $null 'Host address loopback disabled'
    Assert-Equal @($saved.NetworkAdapters | Where-Object {$_}).Count 0 'Network removed'
    Assert-Equal @($saved.ScsiDevices | Where-Object {$_}).Count 0 'Disk removed'
    Assert-Equal @($saved.Plan9Shares | Where-Object {$_}).Count 0 'Share removed'
    Assert-Equal @($saved.VirtualSmbShares | Where-Object {$_}).Count 0 'SMB removed'
    Select-Tab 'TabGeneral'
    Assert-Equal (Get-Text 'NameTextBox') 'UI automation saved' 'Reloaded name'
    Assert-Equal (Get-Text 'ProcessorLimitTextBox') '75' 'Reloaded CPU limit'
    Assert-Equal (Get-Text 'ProcessorWeightTextBox') '250' 'Reloaded CPU weight'
    Assert-Equal (Get-Text 'StorageIopsMaximumTextBox') '1000' 'Reloaded IOPS limit'
    Assert-Equal (Get-Text 'StorageBandwidthMaximumTextBox') '10485760' 'Reloaded bandwidth limit'
    $external = Get-Content -LiteralPath $config -Raw | ConvertFrom-Json
    $external.NanaBox.Name = 'External edit'
    [IO.File]::WriteAllText($config,($external | ConvertTo-Json -Depth 30),(New-Object Text.UTF8Encoding($true)))
    Set-Text 'NameTextBox' 'Stale edit'
    Invoke-Control 'ApplyButton'
    $deadline = [DateTime]::UtcNow.AddSeconds(20)
    do {
        $status = Get-Text 'ConfigurationStatusTextBox'
        if ($status -like '*changed by another editor*') { break }
        Start-Sleep -Milliseconds 200
    } while ([DateTime]::UtcNow -lt $deadline)
    if ($status -notlike '*changed by another editor*') { throw "Conflict was not reported: $status" }
    Assert-Equal (Get-Content -LiteralPath $config -Raw | ConvertFrom-Json).NanaBox.Name 'External edit' 'Concurrent change preserved'
    Invoke-Control 'ReloadButton'
    Assert-Equal (Get-Text 'NameTextBox') 'External edit' 'External change reloaded'
    Set-Text 'NameTextBox' 'Recovered edit'
    Invoke-Control 'ValidateConfigurationButton'
    $validationMessages = @(Get-ChildItem -LiteralPath (Join-Path (Split-Path -Parent $PSScriptRoot) 'NanaBox\Strings') -Recurse -Filter 'VirtualMachineSettingsPage.resw' | ForEach-Object {
        [xml]$resources = [IO.File]::ReadAllText($_.FullName)
        $resources.SelectSingleNode('/root/data[@name="ConfigurationValid"]/value').InnerText
    })
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    do {
        $validationStatus = Get-Text 'ConfigurationStatusTextBox'
        if ($validationStatus -cin $validationMessages) { break }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    if ($validationStatus -cnotin $validationMessages) { throw "Validation result missing: $validationStatus" }
    Assert-Equal (Get-Content -LiteralPath $config -Raw | ConvertFrom-Json).NanaBox.Name 'External edit' 'Validation does not change file'
    $saved = Save-Config
    Assert-Equal $saved.Name 'Recovered edit' 'Save after conflict recovery'
    Write-Host ('Settings UI round trip passed; screenshots skipped: ' + [bool]$SkipScreenshots)
} catch {
    try { Capture 'failure' } catch { Write-Warning $_ }
    throw
} finally {
    if ($VisualOnly) {
        ConvertTo-Json -InputObject @($visualManifest.ToArray()) -Depth 4 | Set-Content -LiteralPath (Join-Path $OutputDirectory 'visual-manifest.json') -Encoding UTF8
    }
    if ($dumpMonitor) {
        if (-not $dumpMonitor.WaitForExit(30000)) {
            $dumpMonitor.Kill()
            $dumpMonitor.WaitForExit()
        }
        [IO.File]::WriteAllText((Join-Path $OutputDirectory 'procdump.stdout.log'),$dumpOutput.GetAwaiter().GetResult())
        [IO.File]::WriteAllText((Join-Path $OutputDirectory 'procdump.stderr.log'),$dumpError.GetAwaiter().GetResult())
        $dumpMonitor.Dispose()
    }
    if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force }
}
