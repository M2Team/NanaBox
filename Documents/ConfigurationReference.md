# NanaBox Configuration File Reference

## Overview

- File Extension: .7b
- Save Encoding: UTF-8 with BOM as mandatory
- Configuration Format: JSON (JavaScript Object Notation)
- JSON Schema: [ConfigurationSchema.json](ConfigurationSchema.json)

```
{
    "NanaBox": {
        "Type": "VirtualMachine",
        "Version": 1,
        "GuestType": "Windows",
        "Name": "DemoVM",     
        "ProcessorCount": 4,
        "MemorySize": 2048,
        "ComPorts": {
            "UefiConsole": "ComPort1",
            "ComPort1": "\\\\.\\pipe\\vmpipe1",
            "ComPort2": "\\\\.\\pipe\\vmpipe2"
        },
        "Gpu": {
            "AssignmentMode": "List",
            "SelectedDevices": [
                "\\\\?\\PCI#VEN_10DE&DEV_1C82&SUBSYS_11BF1B4C&REV_A1#4&38ab2860&0&0008#{064092b3-625e-43bf-9eb5-dc845897dd59}\\GPUPARAV"
            ]
        },     
        "NetworkAdapters": [
            {
                "Connected": true,
                "MacAddress": "00-15-5D-64-2F-AB",
                "EndpointId": "f2288275-6c30-47d4-bc24-293fa9c9cb12"
            }
        ],
        "ScsiDevices": [
            {
                "Type": "VirtualDisk",
                "Path": "Test.vhdx"
            },
            {
                "Type": "VirtualImage",
                "Path": ""
            }
        ],
        "SecureBoot": true,
        "Tpm": true,
        "GuestStateFile": "Test.vmgs",
        "RuntimeStateFile": "Test.vmrs",
        "SaveStateFile": "Test.SaveState.vmrs",
        "ExposeVirtualizationExtensions": true
    }
}
```

## Reference

- NanaBox (Object)
  - Type (String)
  - Version (Number)
  - GuestType (String)
  - Name (String)
  - ProcessorCount (Number)
  - MemorySize (Number)
  - ComPorts (Object)
    - UefiConsole (String)
    - ComPort1 (String)
    - ComPort2 (String)
  - Gpu (Object)
    - AssignmentMode (String)
    - EnableHostDriverStore (Boolean)
    - SelectedDevices (String or Object Array)
      - DeviceInterface (String, Object Array Only)
      - PartitionId (String, Object Array Only)
  - NetworkAdapters (Object Array)
    - Connected (Boolean)
    - MacAddress (String)
    - EndpointId (String)
    - SuggestedSwitchId (String)
    - SuggestedSwitchName (String)
    - SuggestedSwitchSubnet (String)
  - ScsiDevices (Object Array)
    - Type (String)
    - Path (String)
  - SecureBoot (Boolean)
  - Tpm (Boolean)
  - GuestStateFile (String)
  - RuntimeStateFile (String)
  - SaveStateFile (String)
  - ExposeVirtualizationExtensions (Boolean)
  - Keyboard (Object)
    - RedirectKeyCombinations (Boolean)
    - FullScreenHotkey (Number)
    - CtrlEscHotkey (Number)
    - AltEscHotkey (Number)
    - AltTabHotkey (Number)
    - AltShiftTabHotkey (Number)
    - AltSpaceHotkey (Number)
    - CtrlAltDelHotkey (Number)
    - FocusReleaseLeftHotkey (Number)
    - FocusReleaseRightHotkey (Number)
  - EnhancedSession (Object)
    - RedirectAudio (Boolean)
    - RedirectAudioCapture (Boolean)
    - RedirectDrives (Boolean)
    - RedirectPrinters (Boolean)
    - RedirectPorts (Boolean)
    - RedirectSmartCards (Boolean)
    - RedirectClipboard (Boolean)
    - RedirectDevices (Boolean)
    - RedirectPOSDevices (Boolean)
    - RedirectDynamicDrives (Boolean)
    - RedirectDynamicDevices (Boolean)
    - Drives (String Array)
    - Devices (String Array)
  - ChipsetInformation (Object)
    - BaseBoardSerialNumber (String)
    - ChassisSerialNumber (String)
    - ChassisAssetTag (String)
    - Manufacturer (String)
    - ProductName (String)
    - Version (String)
    - SerialNumber (String)
    - Family (String)
    - UUID (String)
    - SKUNumber (String)
  - VideoMonitor (Object)
    - HorizontalResolution (Number)
    - VerticalResolution (Number)
    - DisableBasicSessionDpiScaling (Boolean)
  - Policies (String Array)
  - Plan9Shares (Object Array)
    - ReadOnly (Boolean)
    - Port (Number)
    - Path (String)
    - Name (String)
  - VirtualSmbShares (Object Array)
    - ReadOnly (Boolean)
    - AutoMount (Boolean)
    - NoDirectmap (Boolean)
    - Options (Object)
    - Path (String)
    - Name (String)

### NanaBox

The parent object for all types of NanaBox Configuration File.

### Type

The type of configuration.

Available values: "VirtualMachine"

### Version

The version of the virtual machine configuration. Versions 1, 2, 3 and 4 are supported.
Saving a configuration with multiple/custom SCSI controllers or nonsequential
device locations uses version 2. Older NanaBox builds that only understand
version 1 reject it instead of silently assigning devices to different addresses.
Legacy single-controller sequential layouts remain version 1. A version 2 file
is not automatically downgraded after later edits. Explicit per-adapter port
policies use version 3 so earlier builds reject the configuration instead of
silently omitting security and traffic policies. Explicit MAC assignment mode
uses version 4 to prevent older builds from treating a dynamic observed address
as a fixed request. The schema requires version 4 when this field is present.
The current loader can also migrate an older declared version containing the
field; the next save writes version 4.

Available values: 1, 2, 3, 4

### GuestType

The guest OS type of virtual machine.

Available values: "Windows", "Linux" and "Unknown"

### Name

The unique name of virtual machine.

Example value: "TestVM"

### ProcessorCount

The processor count of virtual machine, in cores.

Example value: 2

### MemorySize

The memory size of virtual machine, in MB.

Example value: 2048

Note: You can update the memory size at runtime starting with NanaBox 1.1.

### Resource allocation

The following optional settings are applied when creating the virtual machine. Change them while the VM is stopped. A zero limit or weight leaves the corresponding HCS setting unspecified.

| Setting | Meaning | Default |
| --- | --- | --- |
| ProcessorLimit | CPU scheduling limit in units of 1/1000 of one percent (100000 = 100%). | 0 |
| ProcessorWeight | Relative scheduling weight, 1–10000. | 0 |
| AllowMemoryOvercommit | Back guest memory with the Windows pagefile. | true |
| EnableDeferredCommit | Charge memory commit on first access; requires AllowMemoryOvercommit. | false |
| StorageIopsMaximum | Maximum storage I/O operations per second. | 0 |
| StorageBandwidthMaximum | Maximum storage bandwidth in bytes per second. | 0 |

### ComPorts

The COM ports setting object of virtual machine.

#### UefiConsole

The UEFI serial console setting of virtual machine.

Available values: "Disabled", "Default", "ComPort1" and "ComPort2"

#### ComPort1

(Optional) The named pipe path of guest COM1 of virtual machine.

Example value: "\\\\.\\pipe\\vmpipe1"

Note: You can update the named pipe path at runtime starting with NanaBox 1.1.

#### ComPort2

(Optional) The named pipe path of guest COM2 of virtual machine.

Example value: "\\\\.\\pipe\\vmpipe2"

Note: You can update the named pipe path at runtime starting with NanaBox 1.1.

### Gpu

The GPU setting object of virtual machine. You can choose GPU-P (partitioning)
and/or GPU-PV (paravirtualization) modes for every specific GPU instance.

Note: Before NanaBox 1.3 Update 1, you can only use GPU-PV (paravirtualization)
mode for virtual machines.

Note: You can update GPU setting at runtime starting with NanaBox 1.1.

#### AssignmentMode

The GPU assignment mode setting of virtual machine.

Available values: "Disabled", "Default", "List" and "Mirror"

- "Disabled" mode: Do not assign any GPU to the virtual machine.
- "Default" mode: Assign the single default GPU with GPU-PV (paravirtualization)
  mode to virtual machine, which currently is POST GPU.
- "List" mode: Assign the GPU(s)/partition(s) specified in SelectedDevices to
  virtual machine. If SelectedDevices is empty, do not assign GPU to the virtual
  machine.
- "Mirror" mode: Assign all current and future GPUs with GPU-PV
  (paravirtualization) mode to virtual machine.

#### EnableHostDriverStore

(Optional) Set it true if you want to enable readonly Plan 9 and Virtual SMB
shares for several GPU-PV (paravirtualization) related folders from the Host OS.
Linux guests receive the driver FileRepository and lxss/lib shares over Plan 9.
Windows guests receive the Windows driver store shares, without Linux ELF libraries.
Unknown guests retain both transport types for compatibility.

Note: You cannot suspend the virtual machine properly if this option is enabled.

Note: All these shares are transported with Hyper-V Socket.

Note: Available starting with NanaBox 1.2.

Here are the exposed readonly Plan 9 and Virtual SMB shares:

- Access Name: HostDriverStore
  - Available starting with NanaBox 1.2.
  - Deprecated, reserved for compatibility with virtual machines hosted with
    previous NanaBox versions.
  - Host Path: %SystemRoot%\System32\DriverStore
  - Hyper-V Socket Port for Plan 9 share: 50001
  - Virtual SMB share support: N/A
  - Suggested Guest Paths:
    - Windows: %SystemRoot%\System32\HostDriverStore
- Access Name: NanaBox.HostDrivers
  - Available starting with NanaBox 1.5 Update 3.
  - Host Path: %SystemRoot%\System32\DriverStore\FileRepository
  - Hyper-V Socket Port for Plan 9 share: 50001
  - Virtual SMB share support: Available starting with NanaBox 1.6 Update 1.
  - Suggested Guest Paths:
    - Windows: %SystemRoot%\System32\HostDriverStore\FileRepository
    - Linux: /usr/lib/wsl/drivers
- Access Name: NanaBox.HostLxssLib
  - Available starting with NanaBox 1.5 Update 3.
  - Host Path: %SystemRoot%\System32\lxss\lib
  - Hyper-V Socket Port for Plan 9 share: 50001
  - Virtual SMB share support: Available starting with NanaBox 1.6 Update 1.
  - Suggested Guest Paths:
    - Linux: /usr/lib/wsl/lib

#### SelectedDevices

(Optional) The string or object array of selected GPUs used for virtual machine.
Set as the object with "DeviceInterface" and "PartitionId" for the specific GPU
instance if you want to use GPU-P (partitioning) mode, or set as the string
which contains "DeviceInterface" for using GPU-PV (paravirtualization) mode.

Note: Only valid in "List" GPU paravirtualization assignment mode.

Note: Before NanaBox 1.3 Update 1, you can only use GPU-PV (paravirtualization)
mode for virtual machines.

Reference: https://docs.microsoft.com/en-us/windows/win32/hyperv_v2/msvm-partitionablegpu

##### DeviceInterface

The device interface path of the selected GPU used for paravirtualization of
virtual machine.

Example value: "\\\\?\\PCI#VEN_10DE&DEV_1C82&SUBSYS_11BF1B4C&REV_A1#4&38ab2860&0&0008#{064092b3-625e-43bf-9eb5-dc845897dd59}\\GPUPARAV"

##### PartitionId

The partition ID of the selected GPU used for paravirtualization of virtual
machine. It's actually an uint16 value. Set it 65535 for using GPU-PV 
(paravirtualization) mode.

### NetworkAdapters

The network adapters setting object array of virtual machine.

Note: You can add, remove and update network adapters at runtime starting with
NanaBox 1.1.

Note: Starting with NanaBox 1.5 Update 1, NanaBox will use the switch with the
name "NanaBox" and the GUID "85C8668E-36FE-447F-AAE0-BA159A0142A7" created by
NanaBox itself as the default switch, instead of Hyper-V Default Switch to
improve the stability.

#### Connected

Make the current network adapter connected if set it true.

#### MacAddress

(Optional) A fixed address request, or the last observed address in explicit
`Dynamic` mode. `Static` mode requires a nonzero unicast address; six octets with
matching hyphen/colon separators or twelve hexadecimal digits are accepted and
normalized before asking HCN to create the endpoint.

#### MacAddressMode

(Optional, configuration version 4) Choose `Dynamic` or `Static` in the adapter's
MAC address settings. Dynamic mode lets HCN allocate an address whenever a new
endpoint is created; the last observed address remains visible and read-only.
It may change across a cold restart or endpoint recreation. Restoring a saved
VM state requests the recorded address to preserve its device identity.
Static mode requests the entered address and rejects zero or multicast values.

Omitting the field preserves the historical behavior: an empty address requests
allocation once, and a previously saved address is requested on later starts.
Opening and saving an untouched legacy adapter does not introduce this field
or upgrade its configuration version. Newly added adapters default to explicit
dynamic mode. The MAC address of a disconnected adapter is allocated when it
is connected, rather than while editing settings.

Example value: "00-15-5D-64-2F-AB"

#### EndpointId

(Optional) The Endpoint GUID of the current network adapter.

Note: If value not set, NanaBox will generate a new one for it.

Note: This option is used for internal implementation.

Example value: "f2288275-6c30-47d4-bc24-293fa9c9cb12"

#### SuggestedSwitchId (String)

(Optional) The switch GUID suggested for the current network adapter.

Note: Available starting with NanaBox 1.6 Update 1.

Note: This value will not be used if this value is empty, invalid or have the
same GUID as the default switch created by NanaBox itself.

Note: Default behavior is use the default switch.

Example value: "85c8668e-36fe-447f-aae0-ba159a0142a7"

#### SuggestedSwitchName (String)

(Optional) The switch name suggested for the current network adapter.

Note: Available starting with NanaBox 1.6 Update 1.

Note: This value will not be used if this value is invalid or SuggestedSwitchId
is not be used for the current network adapter.

Note: If SuggestedSwitchId is used but this value is empty, NanaBox will use the
"NanaBox_[SuggestedSwitchId]" as the switch name.

Note: Default behavior is use the default switch.

Example value: "Custom Switch"

#### SuggestedSwitchSubnet (String)

(Optional) The switch subnet suggested for the current network adapter.

Note: Available starting with NanaBox 1.6 Update 1.

Note: This value will not be used if this value is empty, invalid, or the
switch used for the current network adapter has been created before.

Note: Default behavior is use the default subnet setting of the switch.

Example value: "172.22.78.0/24"

### ScsiControllers

Optional array of SCSI controllers. Each entry has a persistent string `Id` and
an optional display `Name`. NanaBox generates identifiers when adding controllers
in settings. Up to four controllers are supported, each with 64 device locations.
Renaming a controller changes its display name without changing its identity.

If omitted, the original `NanaBox Scsi Controller` is used for compatibility with
existing configurations. An explicit empty array is allowed when no SCSI devices
are configured. Removing a nonempty controller is rejected by the settings UI.
Adding or removing controllers requires shutting down the virtual machine.

### ScsiDevices

The SCSI devices setting object array of virtual machine.

Note: You can add and update SCSI devices at runtime starting with NanaBox 1.1.

#### ControllerId and Location

`ControllerId` references an entry in `ScsiControllers`. `Location` is the LUN,
an integer from 0 to 63. Each controller/location pair must be unique. Missing
controller references and duplicate identifiers or addresses are rejected.

Legacy devices without these fields receive their original sequential locations
on the default controller. Saving persists those addresses, so removing or
reordering other disks does not renumber the remaining devices. The settings UI
provides controller and available-location selectors. Changing the address of an
already attached device requires shutting down the virtual machine.

#### Type

The type of the current SCSI device.

Available values: "VirtualDisk", "VirtualImage" and "PhysicalDevice"

#### Path

The path of the current SCSI device.

Note: The relative path is supported.

When type is "VirtualDisk", you can use vhdx and vhd files.

When type is "VirtualImage", you can use iso files, and you can make it empty or
not set if you want to make a ejected virtual optical drive.

When type is "PhysicalDevice", you can expose your physical drive to virtual 
machine. you can set it something like "\\\\.\\PhysicalDriveX" where X is an 
integer that represents the particular enumeration of the physical disk on the 
caller's system.

### SecureBoot

(Optional) The Secure Boot setting of virtual machine.

If you want to enable Secure Boot for your virtual machine, please set it true.

### Tpm

(Optional) The Trusted Platform Module (TPM) setting of virtual machine.

If you want to enable Trusted Platform Module (TPM) for your virtual machine,
please set it true.

Note: Available starting with NanaBox 1.2 Update 2.

Note: Only the Trusted Platform Module (TPM) 2.0 is supported.

Note: You need Windows 11 Version 24H2 or later Host OS. (Although Windows
Server 2022 had introduced the related Host Compute System API interfaces,
but it seems doesn't be implemented.)

### GuestStateFile

(Optional) The path of guest state file for virtual machine.

Note: The relative path is supported.

Note: If value not set or file not exist, NanaBox will create a new one for it.

Example value: "TestVM.vmgs"

### RuntimeStateFile

(Optional) The path of runtime state file for virtual machine.

Note: The relative path is supported.

Note: If value not set or file not exist, NanaBox will create a new one for it.

Example value: "TestVM.vmrs"

### SaveStateFile

(Optional) The path of save state file for virtual machine.

Note: The relative path is supported.

Note: This option is used for internal implementation.

Example value: "TestVM.SaveState.vmrs"

### ExposeVirtualizationExtensions

(Optional) Expose the virtualization extensions to the virtual machine if set
it true.

Note: Some processors don't support exposing the virtualization extensions to
the virtual machine.

### Keyboard

(Optional) Keyboard setting object of virtual machine.

For more information about the default keyboard shortcut behavior, please read
https://learn.microsoft.com/en-us/windows/win32/termserv/terminal-services-shortcut-keys.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### ClipboardKeyboardLayout

The clipboard typing button uses physical keyboard scan codes. Select the layout active in the guest: `00000409` (US, default), `00000809` (UK), `00000411` (Japanese), `00000407` (German), `0000040C` (French), or any installed Windows keyboard layout identifier (KLID). `Host` uses the current host layout. The complete text is validated before sending any keys. Printable characters representable by the layout, tabs and line breaks are supported.

#### ClipboardGtkUnicode

Optional, default `false`. Enable for Linux guests when the focused application supports GTK numeric Unicode input. Characters not directly representable by the selected keyboard layout are entered using Ctrl+Shift+U, their hexadecimal Unicode code point and Enter. Supplementary-plane characters are decoded from UTF-16 surrogate pairs. This setting requires a compatible input method, such as GtkIMContextSimple; leave it disabled for firmware consoles, terminals without the input method, and other unsupported applications. See [GTK Unicode input](https://docs.gtk.org/gtk4/class.IMContextSimple.html).

#### ClipboardWindowsUnicode

Optional, default `false`. For Windows guests, install GuestTool with `InstallWindowsGuest.ps1 -EnableUnicodeInput` and enable this setting to use Windows Unicode keyboard input. The active console session is selected in basic mode; enhanced mode requires exactly one active Remote Desktop session. Input is sent to the focused application on the ordinary interactive desktop using the logged-on user's token. Locked sessions, secure desktops and applications that reject injected input are unsupported. The service does not use guest clipboard redirection. Leave this option disabled for pre-login and firmware input.

#### RedirectKeyCombinations

(Optional) Apply key combinations at the virtual machine if set it true, or
apply key combinations to the virtual machine only when the host is running in
full-screen mode.

If you don't want to apply key combinations at the virtual machine, please set
it false.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### FullScreenHotkey

(Optional) Specifies the virtual-key code to add to CTRL+ALT to determine the
hotkey replacement for switching to full-screen mode.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

Note: For more information about virtual-key code, please read 
https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes.

#### CtrlEscHotkey

(Optional) Specifies the virtual-key code to add to ALT to determine the hotkey
replacement for CTRL+ESC.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

Note: You need to use the decimal value of the virtual-key code.

Note: For more information about virtual-key code, please read 
https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes.

#### AltEscHotkey

(Optional) Specifies the virtual-key code to add to ALT to determine the hotkey
replacement for ALT+ESC.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

Note: You need to use the decimal value of the virtual-key code.

Note: For more information about virtual-key code, please read 
https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes.

#### AltTabHotkey

(Optional) Specifies the virtual-key code to add to ALT to determine the hotkey
replacement for ALT+TAB.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

Note: You need to use the decimal value of the virtual-key code.

Note: For more information about virtual-key code, please read 
https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes.

#### AltShiftTabHotkey

(Optional) Specifies the virtual-key code to add to ALT to determine the hotkey
replacement for ALT+SHIFT+TAB.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

Note: You need to use the decimal value of the virtual-key code.

Note: For more information about virtual-key code, please read 
https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes.

#### AltSpaceHotkey

(Optional) Specifies the virtual-key code to add to ALT to determine the hotkey
replacement for ALT+SPACE.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

Note: You need to use the decimal value of the virtual-key code.

Note: For more information about virtual-key code, please read 
https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes.

#### CtrlAltDelHotkey

(Optional) Specifies the virtual-key code to add to CTRL+ALT to determine the
hotkey replacement for CTRL+ALT+DELETE, also called the secure attention
sequence (SAS).

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

Note: You need to use the decimal value of the virtual-key code.

Note: For more information about virtual-key code, please read 
https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes.

#### FocusReleaseLeftHotkey

(Optional) Specifies the virtual-key code to add to Ctrl+Alt to determine the
hotkey replacement for Ctrl+Alt+Left Arrow.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

Note: You need to use the decimal value of the virtual-key code.

Note: For more information about virtual-key code, please read 
https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes.

#### FocusReleaseRightHotkey

(Optional) Specifies the virtual-key code to add to Ctrl+Alt to determine the
hotkey replacement for Ctrl+Alt+Right Arrow.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

Note: You need to use the decimal value of the virtual-key code.

Note: For more information about virtual-key code, please read 
https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes.

### EnhancedSession

(Optional) Enhanced session setting object of virtual machine.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectAudio

(Optional) Redirect sounds from the virtual machine to the host if set it true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectAudioCapture

(Optional) Redirect audio capture from the host to the virtual machine if set it
true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectDrives

(Optional) Redirect all disk drives from the host to the virtual machine if set
it true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectPrinters

(Optional) Redirect all printers from the host to the virtual machine if set it
true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectPorts

(Optional) Redirect all local ports (for example, COM and LPT) from the host to
the virtual machine if set it true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectSmartCards

(Optional) Redirect all smart cards from the host to the virtual machine if set
it true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectClipboard

(Optional) Redirect clipboard from the host to the virtual machine if set it
true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectDevices

(Optional) Redirect all devices from the host to the virtual machine if set it
true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectPOSDevices

(Optional) Redirect all Point of Service devices from the host to the virtual
machine if set it true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectDynamicDrives

(Optional) Redirect all dynamically attached Plug and Play (PnP) drives that are
enumerated while virtual machine running if set it true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### RedirectDynamicDevices

(Optional) Redirect all dynamically attached Plug and Play (PnP) devices that
are enumerated while virtual machine running if set it true.

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### Drives

(Optional) The string array of selected disk drives used for redirection from
the host to the virtual machine.

Example value: "C"

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

#### Devices

(Optional) The string array of selected devices used for redirection from the
host to the virtual machine.

Example value: "USB\\VID_5986&PID_211C&MI_00\\6&218C4A3&0&0000"

Note: Available starting with NanaBox 1.1 and you can modify these settings at
runtime.

### ChipsetInformation

The chipset information object of virtual machine.

Note: Available starting with NanaBox 1.2 Update 4.

#### BaseBoardSerialNumber

The serial number of the baseboard of virtual machine.

Example value: "QTFCOU0000001"

Note: Available starting with NanaBox 1.2 Update 4.

#### ChassisSerialNumber

The serial number of the chassis of virtual machine.

Example value: "QTFCOU0000001"

Note: Available starting with NanaBox 1.2 Update 4.

#### ChassisAssetTag 

The asset tag of the chassis of virtual machine.

Example value: "TestVM"

Note: Available starting with NanaBox 1.2 Update 4.

#### Manufacturer

The manufacturer of virtual machine.

Leave blank to use default vaule: "Microsoft Corporation"

Example value: "NVIDIA"

Note: You need Windows Server 2022 or later Host OS.

Note: Available starting with NanaBox 1.2 Update 4.

#### ProductName

The product name of virtual machine.

Leave blank to use default vaule: "Virtual Machine"

Example value: "DGX-1"

Note: You need Windows Server 2022 or later Host OS.

Note: Available starting with NanaBox 1.2 Update 4.

#### Version

The version of virtual machine.

Leave blank to use default vaule: "Hyper-V UEFI Release v4.1"

Example value: "DGX-1 with V100-32 1.0"

Note: You need Windows Server 2022 or later Host OS.

Note: Available starting with NanaBox 1.2 Update 4.

#### SerialNumber

The serial number of virtual machine.

Leave blank to use default vaule

Example value: "QTFCOU0000001"

Note: You need Windows Server 2022 or later Host OS.

Note: Available starting with NanaBox 1.2 Update 4.

#### Family

The family of virtual machine.

Leave blank to use default vaule: "Virtual Machine"

Example value: "Enterprise Server"

Note: You need Windows Server 2022 or later Host OS.

Note: Available starting with NanaBox 1.2 Update 4.

#### UUID

The universally unique identifier of virtual machine.

Example value: "12345678-abcd-efgh-ijkl-0123456789ab"

Note: You need Windows Server 2022 or later Host OS.

Note: Available starting with NanaBox 1.2 Update 4.

#### SKUNumber

The sku number of virtual machine.

Example value: "TestVM"

Note: You need Windows Server 2022 or later Host OS.

Note: Available starting with NanaBox 1.2 Update 4.

### VideoMonitor

The video monitor setting object of virtual machine.

Note: Available starting with NanaBox 1.5.

#### HorizontalResolution

(Optional) The horizontal resolution of the video monitor of virtual machine.

Example value: 1920

Note: Only the Basic Session Mode is constrainted with this setting.

Note: Available starting with NanaBox 1.5.

#### VerticalResolution

(Optional) The vertical resolution of the video monitor of virtual machine.

Example value: 1080

Note: Only the Basic Session Mode is constrainted with this setting.

Note: Available starting with NanaBox 1.5.

#### DisableBasicSessionDpiScaling

(Optional) Disable the DPI scaling for the Basic Session Mode of virtual
machine if set it true.

Note: Available starting with NanaBox 1.5 Update 2 and you can modify these
settings at runtime.

### Policies

The host compatibility page provides named checkboxes with descriptions for the supported policies; no policy identifiers need to be typed. Leave them unchecked to use host defaults. Existing unknown identifiers are shown separately and retained while selected; NanaBox currently does not apply unknown identifiers. Legacy and current HCL overrides are mutually exclusive. These selections are preserved on older Windows hosts, but the compatibility flags are applied only on Windows 11 24H2 (build 26100) or later. Editing and round-trip tests on an older host do not prove execution of these newer flags.

The string array of policies of virtual machine.

Note: Available starting with NanaBox 1.5.

#### Available Policies starting with NanaBox 1.5

Note: These policies need Windows 11 Version 24H2 or later Host OS.

- LegacyPcrMeasurement
- DisableSha384Pcr
- LegacyRteWidth
- LegacyTrustedLaunchMemoryMap
- LegacyApicSelectionLogic
- LegacyApicManganeseOverride
- LegacyGpaLayout
- ForceLegacyHcl
- ForceCurrentHcl
- UseExtendedMaxVpPerSocketLimit

Example: If you want to do some hacks to boot x86 (64-Bit) Windows XP / Vista /
7 on Hyper-V Generation 2 Virtual Machines with NanaBox and Windows 11 Version
24H2 or later Host OS, you can set the following policies to help you do further
researches.

- LegacyRteWidth
- LegacyApicSelectionLogic
- LegacyApicManganeseOverride
- LegacyGpaLayout

### Plan9Shares

The Plan 9 shares setting object array of virtual machine.

Note: You cannot suspend the virtual machine properly if this option is enabled.

Note: All these shares are transported with Hyper-V Socket.

Note: Available starting with NanaBox 1.5 Update 2.

#### ReadOnly

(Optional) Set it true if you want to make the current Plan 9 share read-only.

Note: Available starting with NanaBox 1.5 Update 2.

#### Port

The Hyper-V Socket port number of the current Plan 9 share.

Example value: 50001

Note: Available starting with NanaBox 1.5 Update 2.

#### Path

The host path of the current Plan 9 share.

Note: The relative path is supported.

Example value: "D:\\Projects"

Note: Available starting with NanaBox 1.5 Update 2.

#### Name

The guest access name of the current Plan 9 share.

Example value: "HostProjects"

Note: If you have set the "EnableHostDriverStore" true, you should not use the
names mentioned in "EnableHostDriverStore" related document for the current Plan
9 share.

Note: Available starting with NanaBox 1.5 Update 2.

### VirtualSmbShares

The Virtual SMB shares setting object array of virtual machine.

Note: You cannot suspend the virtual machine properly if this option is enabled.

Note: Available starting with NanaBox 1.6 Update 1.

#### ReadOnly

(Optional) Set it true if you want to make the current Virtual SMB share read-only.

Note: Available starting with NanaBox 1.6 Update 1.

#### AutoMount

Optional, defaults to true. Automatically mount this share in a Windows guest running the native GuestTool share service. When false, the share remains available for manual mounting.

#### NoDirectmap

Optional, defaults to false. Set to true to disable HCS direct file mapping for this share. This option is independent of read-only access and GuestTool directory mounting.

#### Options

Optional object of Boolean HCS directory-share options. Omit an option to use NanaBox's default. Read-only shares default to shared-read access, cached I/O and pseudo-opportunistic locks. Cloud file support defaults to enabled. Explicit false values override these defaults.

| Option | Effect |
|---|---|
| `ShareRead` | Convert exclusive file opens to shared read access. |
| `CacheIo` | Force cached I/O for file opens. Mutually exclusive with non-cached I/O. |
| `NonCacheIo` | Force non-cached I/O for file opens. Mutually exclusive with cached I/O. |
| `NoOplocks` | Disable SMB opportunistic locks. |
| `ForceLevelIIOplocks` | Disable opportunistic locks other than Level II. |
| `PseudoOplocks` | Enable VSMB pseudo-opportunistic locks. |
| `NoLocks` | Disable byte-range locking; applications relying on locking may be incompatible. |
| `NoDirnotify` | Disable directory change notifications. |
| `PseudoDirnotify` | Enable pseudo-directory change notifications. |
| `UseShareRootIdentity` | Use the identity of the share root when opening files. |
| `TakeBackupPrivilege` | Opt-in: HCS can acquire the backup privilege when opening files. Enable only for trusted guests and exports. |
| `SupportCloudFiles` | Enable the HCS cloud file compatibility option. |

Cached and non-cached I/O are mutually exclusive. Select at most one of disabled, Level II only, or pseudo-opportunistic locks. Disabled and pseudo-directory notifications are mutually exclusive. The read-only defaults adapt to an explicitly selected non-cached or alternative opportunistic lock mode. These options are available in the advanced VSMB share settings.

#### Path

The host path of the current Virtual SMB share.

Note: The relative path is supported.

Example value: "D:\\Projects"

Note: Available starting with NanaBox 1.6 Update 1.

#### Name

The guest access name of the current Virtual SMB share.

Example value: "HostProjects"

Note: If you have set the "EnableHostDriverStore" true, you should not use the
names mentioned in "EnableHostDriverStore" related document for the current
Virtual SMB share.

Note: Available starting with NanaBox 1.6 Update 1.

## Samples

### Typical Windows Virtual Machine

```
{
  "NanaBox": {
    "ComPorts": {
      "UefiConsole": "Disabled"
    },
    "Gpu": {
      "AssignmentMode": "Mirror"
    },
    "GuestStateFile": "TestVM.vmgs",
    "GuestType": "Windows",
    "MemorySize": 4096,
    "Name": "TestVM",
    "NetworkAdapters": [
      {
        "Connected": true,
        "EndpointId": "cd67ed54-c64d-4c98-bc0a-6d5f38ca43ce",
        "MacAddress": "00-15-5D-64-2F-AB"
      }
    ],
    "ProcessorCount": 2,
    "RuntimeStateFile": "TestVM.vmrs",
    "ScsiDevices": [
      {
        "Path": "Windows 11.vhdx",
        "Type": "VirtualDisk"
      },
      {
        "Type": "VirtualImage"
      }
    ],
    "SecureBoot": true,
    "Type": "VirtualMachine",
    "Version": 1
  }
}
```

### Typical Ubuntu Virtual Machine

```
{
  "NanaBox": {
    "ComPorts": {
      "ComPort1": "",
      "ComPort2": "",
      "UefiConsole": "Disabled"
    },
    "Gpu": {
      "AssignmentMode": "Mirror"
    },
    "GuestType": "Linux",
    "MemorySize": 4096,
    "Name": "UbuntuVM",
    "NetworkAdapters": [
      {
        "Connected": true,
        "EndpointId": "594f35de-4d8e-4173-8e9f-00f2b372d2f4",
        "MacAddress": "00-15-5D-47-EB-71"
      }
    ],
    "ProcessorCount": 2,
    "ScsiDevices": [
      {
        "Path": "D:\\NanaBox VM\\UbuntuVM\\UbuntuVM.vhdx",
        "Type": "VirtualDisk"
      },
      {
        "Path": "D:\\Updates\\ubuntu-22.04-desktop-amd64.iso",
        "Type": "VirtualImage"
      }
    ],
    "Type": "VirtualMachine",
    "Version": 1
  }
}
```

### Typical UEFI Application Debugging Virtual Machine

```
{
  "NanaBox": {
    "ComPorts": {
      "ComPort1": "\\\\.\\pipe\\vmpipe1",
      "ComPort2": "\\\\.\\pipe\\vmpipe2",
      "UefiConsole": "ComPort1"
    },
    "Gpu": {
      "AssignmentMode": "Disabled"
    },
    "GuestStateFile": "UefiTestVM.vmgs",
    "GuestType": "Windows",
    "MemorySize": 512,
    "Name": "UefiTestVM",
    "NetworkAdapters": [
      {
        "Connected": true,
        "EndpointId": "d811c915-5421-4e31-afbf-5db608e7ad24",
        "MacAddress": "00-15-5D-47-EB-0D"
      }
    ],
    "ProcessorCount": 1,
    "RuntimeStateFile": "UefiTestVM.vmrs",
    "ScsiDevices": [
      {
        "Path": "D:\\NanaBox VM\\UEFIDebugDisk.vhdx",
        "Type": "VirtualDisk"
      }
    ],
    "Type": "VirtualMachine",
    "Version": 1
  }
}
```

### Typical NVIDIA DGX-1 Virtual Machine (In order to bypass the installation detection of the DGX BaseOS)

```
{
  "NanaBox": {
    "ChipsetInformation": {
      "Family": "Enterprise Server",
      "Manufacturer": "NVIDIA",
      "ProductName": "DGX-1",
      "SerialNumber": "QTFCOU0000001",
      "Version": "DGX-1 with V100-32 1.0"
    },
    "ComPorts": {
      "UefiConsole": "Disabled"
    },
    "Gpu": {
      "AssignmentMode": "List",
      "SelectedDevices": [
        "\\\\?\\PCI#VEN_10DE&DEV_1DB5&SUBSYS_12491215&REV_A1#4&38ab2860&0&0008#{064092b3-625e-43bf-9eb5-dc845897dd59}\\GPUPARAV"
      ]
    },
    "GuestType": "Linux",
    "MemorySize": 16384,
    "Name": "DGX OS",
    "NetworkAdapters": [
      {
        "Connected": true,
        "EndpointId": "594f35de-4d8e-4173-8e9f-00f2b372d2f4",
        "MacAddress": "00-15-5D-47-EB-71"
      }
    ],
    "ProcessorCount": 8,
    "ScsiDevices": [
      {
        "Path": "D:\\NanaBox VM\\DGX OS.vhdx",
        "Type": "VirtualDisk"
      },
      {
        "Path": "D:\\Updates\\DGXOS-5.6.0-2024-04-16-06-58-50.iso",
        "Type": "VirtualImage"
      }
    ],
    "Type": "VirtualMachine",
    "Version": 1
  }
}
```

### Explicit HCN networks

Each network adapter may specify `NetworkId`, the GUID of an existing HCN network. This takes precedence over the suggested switch options. The specified network must exist; opening it never falls back to a different network.

Optionally specify `FirewallCreatorId`, the GUID of a registered Hyper-V firewall VM creator on a firewall-enabled HCN network. NanaBox requests the HCN PortName and Firewall endpoint policies. Configure the creator's rules using Windows Hyper-V firewall tools. Windows and the network must support these policies.

### Mirrored networking

Set `MirroredNetworking` to `true` on a compatible Windows host with the WSL networking dependency installed. Install the NanaBox GuestTool in the guest and configure its mirrored network adapters as dedicated interfaces. HCN provides the host network endpoints; the guest service synchronizes addresses, interface metrics, routes, DNS and ephemeral port ranges. The current synchronization state is shown in the virtual machine window title.

`MirroredAutoReservePorts` defaults to `true`. The service periodically detects guest listening TCP and bound UDP ports and requests their HCN reservations. Set it to `false` to use only explicit reservations. `MirroredTcpPorts` and `MirroredUdpPorts` are arrays of port numbers from 1 to 65535, reserved before the guest starts. Use explicit reservations for services that require a port before the first synchronization cycle. Port conflicts are displayed in the status. Automatic reservation is periodic and does not intercept each bind operation.

`MirroredDnsTunneling` (default `false`) sends DNS queries to the Windows host resolver through Hyper-V sockets. Enable DNS tunneling when installing the guest service as well. See the [guest service guide](../GuestTool/README.md).

`MirroredFirewallCreatorId` optionally selects a registered Hyper-V firewall VM creator GUID. Configure its policy and rules in Host management. A compatible HCN/Hyper-V firewall implementation is required. Saving VM state temporarily removes dynamic mirrored interfaces and releases GPU assignments. On restoration, NanaBox creates mirrored endpoints again and restores the configured GPU assignments; connections using removed interfaces may need to reconnect.

### Display options

`VideoMonitor.EnableDpiScalingValueOverride` enables `OverriddenDpiScalingValue` (100–500 percent). `DisableBasicSessionDpiScaling` takes precedence for Basic Session. With `EnableContentResizing` disabled, the enhanced-session desktop uses `HorizontalResolution` and `VerticalResolution` and scales to fit the window instead of changing the guest desktop resolution. `ShowFullScreenModeConnectionBar` controls the RDP connection bar. Existing configurations retain automatic scaling, desktop resizing, and the connection bar by default.

The Network settings page provides host preflight checks, live mirrored network status, manual synchronization requests, and copying diagnostic reports. The host checks inspect available HCN APIs, the WSL dependency file and network enumeration without creating networks. The live report records the endpoint IDs, MAC addresses, mirrored configuration, guest acknowledgments, last successful synchronization, port reservations and conflicts. `MirroredIgnoredPorts` excludes ports from automatic listener reservation outside the dynamic port range and must not overlap explicitly reserved ports. The connection-specific DNS suffix is synchronized alongside DNS server addresses.


### Native checkpoint policy

`CheckpointSettings` is an optional version-5 configuration object. It contains
`Enabled` (default `true`), `Mode` (`Production` by default),
`FallbackToStandard` (default `true`), `Automatic` (default `false`) and
`Location` (empty by default). The NanaBox checkpoint card in settings edits
these preferences. Apply/save the configuration before opening the manager to
use its saved policy. The manager's Create action may choose a capture type,
but cannot override disabled creation or submit an arbitrary storage path.

Automatic capture runs before a normal VM start while disks are stopped. It
does not start or freeze a guest to create the checkpoint. A checkpoint's normal
continuation and failed-capture execution-state recovery explicitly skip this
automatic action, including while a production freeze lease is active. A failed
automatic transaction prevents startup until its protected journal is recovered.

An empty location keeps bulk files under the protected checkpoint store. A
custom location selects an existing folder on a local fixed volume. Its owner
and ancestor access rules must permit protected storage; links and unsafe
ancestor mutation are rejected. NanaBox creates a protected per-configuration
subdirectory and retains directory handles during the transaction. It never
repairs an untrusted existing directory by propagating an elevated ACL into its
children. Catalogs and operation journals remain in their fixed protected
system location. Changing this preference affects new output files and does
not move or delete older checkpoint files.

Native checkpoint policy, storage switching and automatic startup capture need
their own isolated integration gates. Compilation alone does not prove RAM,
guest consistency, storage recovery or space handling.

### Registered Hyper-V VM management

The Hyper-V VMs tab operates on VMMS-registered virtual machines using the local Hyper-V PowerShell module. The dynamic-memory operation sets minimum, startup and maximum memory, buffer and priority. Migration uses Move-VM and the current host credentials; specify a destination host and optionally an absolute storage path on that host. Shared storage is used when the destination storage path is empty. Configure live migration and authentication on both hosts before starting the operation.

Hyper-V Replica operations configure the destination server, port, Kerberos or certificate authentication, compression, replication frequency and recovery history. Initial replication, suspension, resumption and removal are separate operations. Removing a replication relationship locally does not remove the relationship on the remote host. Configure the Replica server before enabling replication. The inspection result includes replication information. Standalone HCS virtual machines are not VMMS-registered virtual machines.

### Advanced HCS creation properties

Version 5 also provides typed `HcsComputeOptions`, `HcsGuestServices` and each
network adapter's `HcsOptions`, with ordinary controls under Advanced and the
adapter's advanced settings. Omission preserves the previous document and
platform defaults. An optional compute row must be explicitly selected before
its value is emitted. These creation options require a complete shutdown and
startup: live reload refuses a changed creation option before mutating devices,
and a running checkpoint refuses pending creation options before guest freeze.

`HcsComputeOptions.Processor` supports `Reservation`, `MaximumFrequencyMHz`, an
existing `CpuGroupId` and the documented performance-monitoring switches. Its
`Memory` object supports backing page size (`Small`/`Large`), page pinning,
backing-chunk preference, guest hot/cold/discard hints, fault-cluster shifts and
low/high MMIO layout. Existing CPU-group references do not create host groups.

`HcsGuestServices` explicitly includes selected heartbeat, guest shutdown,
time-synchronization and key-value exchange declarations. KVP settings accept
the documented host-information state override, bounded text additions and
removal names. Retained preferences for an unchecked KVP declaration are not
emitted. These choices do not assert live guest integration-component status.

Adapter `HcsOptions` supports an optional stable device `InstanceId`,
`DisableInterruptBatching`, IOV offload weight, requested queue pairs and
interrupt moderation (`Default`, `Adaptive`, `Off`, `Low`, `Medium`, `High`). The
ordinary editor preserves an existing instance identity without requiring a
manually entered GUID. This object is separate from HCN/VMMS `PortSettings`.

The generated HCS schema minor version is raised for the selected documented
fields: backing/monitoring fields start at 2, MMIO at 3, NIC IOV and scheduling
limits at 4, and service declarations, architectural PMU or CPU-group references
at 5. The installed HCS service and hardware still decide support. Typed
configuration does not prove active hardware offload or application on a host.
See [typed option schema](HcsTypedConfiguration.schema.json) and the
[Microsoft schema reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference).

The Advanced tab exposes `HcsSchemaMinor` (the major version is 2, the default minor version is 1) and `AdditionalHcsSettings`, a JSON object merged into the generated HCS `VirtualMachine` document before creation. For example, `{"Chipset":{"UseUtc":true,"IsNumLockDisabled":true}}` adds documented chipset options. Configure the required HCS schema version for the desired feature and consult the [Microsoft HCS schema reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference). NanaBox rejects collisions with fields it manages, including case-insensitive duplicates, and preserves its disk, NIC, display, GPU, guest state, and share provisioning. Additional devices may require separate host resource preparation. The installed host validates whether a requested feature is supported when the VM is created. These advanced properties apply on the next VM creation, not to a running VM.


The Hyper-V VM manager can also configure processor reservation, limit, weight and nested virtualization; attach and detach virtual disks, set per-disk IOPS, add DVD drives and mount or eject ISO files; add, remove and connect network adapters, configure static or dynamic MAC addresses, access VLANs, DHCP and router guards, MAC spoofing; enable or disable individual integration services; and set Generation 2 Secure Boot. Inspect the VM to load current device identities and switches. A disk detach leaves the backing file untouched. Device and switch identities are checked against the selected VM or current host before each change.


## HCN resources

The HCN resources settings tab lists and inspects networks, endpoints, namespaces, load balancers and SDN routes using the installed HCN API. Create and modify resources with native HCN JSON settings; IDs are assigned by NanaBox. The separate network tab provides simplified network creation. For a standalone endpoint, choose the ID of a NanaBox-managed network, then use `{"SchemaVersion":{"Major":2,"Minor":0}}` with any required endpoint properties. A standalone endpoint is not automatically attached to a VM. Create a namespace with `{"Type":"Host"}` or `{"Type":"Guest"}`, then add or remove an endpoint using `{"ResourceType":"Endpoint","RequestType":"Add","Settings":{"EndpointId":"<managed endpoint GUID>"}}`. Network and endpoint policy modifications use `{"ResourceType":"Policy","RequestType":"Add","Settings":{"Policies":[...]}}`. Load balancers and routes use their native creation settings and `HostComputeEndpoints` containing managed endpoint IDs. Inspect existing resources to obtain settings and IDs. SDN route changes require deleting and recreating the route. Resource manager ownership of endpoints, namespaces, load balancers and routes is recorded in the local machine registry; unrelated system resources are read-only. The available HCN APIs and schema versions depend on Windows and the HCN service.

### Plan 9 guest mounts and advanced options

Plan9 shares are configured by name, port, host directory and access mode. `AutoMount` (default `true`) mounts shares under `/media/<Name>` in a Linux guest with the NanaBox Plan 9 service installed. Turn it off to mount on demand. Names must be unique (case-insensitive) and valid directory components without commas or path separators. The default port is 50001; ports 27453–27457 are reserved for guest services. Multiple shares can use one port. `LinuxMetadata`, `CaseSensitive`, `UseShareRootIdentity`, `AllowOptions`, `AllowSubPaths` and `UnlimitedConnections` select optional HCS flags and default to false. `AllowedFiles` restricts the share to specified file names and raises the generated HCS schema minor version to at least 2. See the [guest tools guide](../GuestTool/README.md).

For a running Linux VM, the Plan 9 settings are editable. NanaBox uses the HCS `VirtualMachine/Devices/Plan9/Shares` modification resource. Removing or replacing a share requires the guest service to unmount it first; if the mount is busy, the original share is retained. After modifying the provider, NanaBox publishes the actual share inventory. Changes to automatic mounting do not recreate the provider. Use the guest service's mount commands for managed mounts so that they can be safely removed.

### Windows Virtual SMB mounts

For Windows guests, the native GuestTool share service mounts configured Virtual SMB shares under `%ProgramData%\NanaBox Guest Shares\<share>`. The Guest tools can mount and unmount individual configured shares. Manual unmount suppresses subsequent automatic mounts and removes only the local Bind Filter mapping, leaving the HCS export and transport intact. When GPU driver sharing is enabled, the FileRepository and restricted supplemental shares use the same VMBus transport with read-only Bind Filter mappings. A running Windows VM can add shares to an existing VSMB device and change the automatic mount policy. Host export removal and replacement require shutting down the VM; local guest unmount does not revoke access through the existing HCS export. Linux guests use their kernel Plan 9 client. See the GuestTool installation guide for native and compatibility mode installation and maintenance.


### Network adapter port settings

Each `NetworkAdapters` entry can include a `PortSettings` object. Omitting it
preserves legacy switch behavior. An explicit object is retained even after
resetting its values to defaults, and saving it requires configuration version 3.

| Property | Default | Meaning |
|---|---|---|
| `AllowMacSpoofing` | `false` | Permit source MAC addresses other than the assigned address. |
| `AllowDhcpServer` | `true` | Allow guest DHCP server replies; `false` enables DHCP Guard. Guest DHCP clients remain allowed. |
| `RouterGuard` | `false` | Block guest router advertisements and redirect messages. |
| `VlanId` | `0` | Untagged when zero; access VLAN ID 1–4094 otherwise. |
| `MinimumBandwidth` | `0` | Absolute reservation in bits per second; zero removes the reservation. |
| `MaximumBandwidth` | `0` | Maximum bits per second; zero is unlimited. A nonzero maximum cannot be below the minimum. |
| `PortMirroring` | `"None"` | `"None"`, `"Source"`, or `"Destination"`; source and destination use the same switch. |
| `AllowTeaming` | `false` | Permit NIC teaming inside the guest, independently of host uplink teaming. |
| `VmqEnabled` | `true` | Request VMQ resources; allocation depends on the physical adapter. |
| `IpsecOffloadMaximumSecurityAssociation` | `512` | Maximum IPsec SA count 1–4096, or zero to disable offload. |

The settings UI displays bandwidth in decimal Mbps and preserves values down to
one bit per second. Switch policies may reject a requested setting, and absolute
reservations require compatible switch bandwidth configuration. VMQ/IPsec
preferences do not establish that offload hardware is active.

The runtime verifies endpoint ownership and its generated port identity before
applying policies. It resolves all required feature properties first, reads back
applied values, and attempts reverse-order rollback on failure. Initial policies
are applied before guest CPUs start. A live disconnect removes the adapter
without pausing the guest. If saving the disconnected configuration fails, an
adapter with explicit port policies stays disconnected: reconnecting it live
before restoring those policies would expose an unconfigured port. The error
reports that the saved configuration was not updated, so the saved connection
state and current runtime state can differ until corrected.

The attach/configure path pauses the guest. If policy setup and adapter
detachment both fail, it retains the observed attachment and blocks resume until
the unsafe adapter is disconnected or repaired.

Validation boundary: startup application and readback of all four port feature
classes, live disconnect, and the failed-save behavior have been verified in
isolated HCS systems. Live reconnect with explicit port settings remains under
validation: a Windows 10 HCS test rejected adapter modification while the system
was paused. The failed reconnect left the port detached and the guest running.
Successful startup configuration does not establish support for live policy
changes or live reconnect on other hosts.
