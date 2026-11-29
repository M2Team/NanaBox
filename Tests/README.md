# NanaBox automated tests

Before running host integration tests, inspect the required API exports, command availability and parameter metadata. Record a confirmed missing operating-system capability as **unsupported on this host**, with the evidence and the supported environment needed for follow-up. Do not attempt the corresponding mutations on that host, report the test as passed, or remove the feature from the project. Continue portable, configuration and mock tests. A missing VMMS `InstancePath` parameter does not establish that HCS GPU assignment is unsupported. Keep missing build dependencies, port conflicts, code defects and unverified capabilities separate from operating-system limitations. Store machine-specific validation ledgers outside the public repository, without private guest configuration or credentials.

The Windows build runs configuration/HCS request self-tests and creates, resizes, compacts, and queries a temporary VHDX using the production disk APIs. `Tests/SettingsUI.ps1` drives the real settings editor through Windows UI Automation: it changes controls, adds/removes GPU, network, disk and share rows, saves a temporary .7b file, checks the serialized values, reloads, and tests the all-GPU mode. The test does not create or start a VM. It requires a Windows desktop session with a working XAML Islands/UI Automation environment.

Run the UI test from Windows PowerShell:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File Tests/SettingsUI.ps1 -Executable Output/Binaries/Root/Binaries/x64/NanaBox.exe
```

The packaged executable must have `resources.pri` and its XAML resource file beside it. The editor can also be opened directly using `NanaBox.exe --edit-config path.7b`.

The host-network mutation, GPU-PV, live VM power controls and guest integration tests require a compatible Hyper-V host and disposable test guests. Never run destructive VM/network tests against production VMs or networks.

The native runtime-control self-test opens a private local named pipe with a mock dispatcher. It tests real framed IPC, server-side rejection of invalid commands and excessive nesting, and successful requests after rejection. It does not create a VM. See [Native runtime control](../Documents/RuntimeManagement.md) for the worker interface and separate hardware validation requirements.

Run `Tests/RuntimeControlIntegration.ps1 -Executable <NanaBox.exe> -OutputDirectory <artifacts>` in elevated PowerShell 7 to test the actual background worker. It creates its own small firmware-only HCS VM with four empty SCSI controllers, no disks, no network adapters and disabled GPU assignment. It verifies malformed-frame rejection, recovery from early disconnect, pause/resume, controller display-name reload, forced restart, power-off and worker exit. The script closes only its own worker and retains its configuration and diagnostic artifacts. It does not test guest shutdown or saved-state restoration.

Run `Tests/RuntimeServiceIntegration.ps1 -Executable <NanaBox.exe> -OutputDirectory <temp-artifacts>` in elevated PowerShell 7 against a build containing the runtime-service CLI. It creates a unique test SCM service and a firmware-only synthetic VM with one processor, 512 MiB, four empty SCSI controllers, no disks, no network adapters and disabled GPU assignment. It checks registration (including rejection of a case-only duplicate name), Start/Stop, the StartIfRunning delay across Stop-Service/Start-Service, and recovery after terminating only that run's verified SCM host process. The test confirms that the recovered service adopts the same worker PID and RuntimeId. It removes only its uniquely named test service, leaves its protected temp root and diagnostic files in place, and does not test guest shutdown/save behavior or recovery across host reboot/power loss.

The settings test executes VHDX creation, expansion, compaction and inspection in the storage page and checks the returned disk sizes. With `-HostIntegration`, it also creates and deletes a uniquely named private Hyper-V switch, registers an isolated Hyper-V firewall creator, configures its policy, creates/disables/enables/deletes a rule, and creates/inspects/deletes an HCN NAT network. Use an elevated, interactive, dedicated Windows Hyper-V runner with NetSecurity's Hyper-V firewall cmdlets available. The manually dispatched hardware workflow enables this mode. External switch creation is not exercised on shared network adapters.

The hardware workflow uses two disposable VM configurations with GPU-PV and mirrored networking enabled, the guest service installed, and a reachable TCP test server. It verifies the exact HCS Running/Paused states, successful HCN synchronization, actual guest GPU identity, a guest address matching a host address, TCP connectivity using a mirrored source address, and clean guest shutdown. The GPU regex inputs must identify the actual expected GPU; for a Linux dxg guest, a pattern such as `"Dxg"\\s*:\\s*true` is accepted. Do not point the workflow at production VMs or network services.

The native self-test also covers atomic configuration replacement, revision conflicts, HCN endpoint ownership, partial network-operation failures, and fault injection at each stage of VM state saving. Production PowerShell scripts (including scripts embedded in C++) are syntax-checked on Windows before building. The settings UI test verifies recovery from a concurrent file edit. The hardware test checks restart, save/restore from the paused state, graceful shutdown and confirmed forced power-off in both disposable guests, including GPU identity and mirrored connectivity after restoration. The guest service workflow also tests IPv4/IPv6 route reconciliation and multiple interfaces in an isolated Linux network namespace.

`Tests/ToolbarUI.ps1` opens the production main-window XAML toolbar with a recording window-command receiver, without creating an HCS VM or an RDP connection. It checks the exact commands generated by every toolbar action, including both toggle states and the power menu. Native self-tests also inject failures into VM stop requests, verifying that failed forced power-off preserves an already pending graceful stop or restart. Hardware integration tests remain necessary for HCS, RDP and physical GPU behavior.

The default SettingsUI run uses a stateful host-management mock for switch, physical adapter, firewall creator, firewall rule and HCN network operations. It exercises XAML controls, confirmation dialogs, request construction, list refresh, state changes, error reporting and recovery. The -HostIntegration switch selects real host APIs instead. Guest queries have a separate injected backend.

The managed HCN network editor supports a default ICS NAT network or a custom JSON creation document. The mock tests use the production settings builder and check preservation of a custom type, schema version, subnet and firewall flag, and rejection of reserved identity properties and host-controlled flow steering. Actual network types and policy support depend on the HCN implementation installed on the host.

The native configuration self-test validates Plan 9 flags, allowed files, manifest generation, hot-add/remove requests, and injected failures in guest unmount, HCS removal and replacement. The guest tests validate mount ownership, default `/media` and custom directories, busy unmounts, inventory refresh and rollback. Windows GUI automation verifies the Plan 9 editor and guest mount operations with a mock backend.

`Tests/DialogsUI.ps1` verifies the exit confirmation choices, About dialog and message confirmation. External navigation is replaced by injected recording functions.

The Windows GuestTool CI runs an isolated local Bind Filter integration test, including read-only protection, writable mappings, executable image sections, DOS filename reporting, and mapping removal. The hardware workflow additionally requires both guests to enable host GPU driver sharing. It checks the native Windows VSMB mount, all configured Windows share names, GPU restart status and driver inventory, and the Linux read-only WSL driver and library mounts before testing connectivity. The checks run again after restart and restore.

The Windows GPU GuestTool self-test covers initial disabled state, repeated disabled inventories, re-enabling GPU mapping, and retry after an injected cleanup failure. Driver file restoration and link ownership are tested using disposable files.

Virtual SMB inventory tests reject invalid Windows directory components, case-insensitive duplicate names (including Unicode), malformed access flags and writable GPU shares before mounting. The host configuration self-test rejects names that cannot be mounted as Windows directories.

### Linux GTK clipboard input integration

The Linux GuestTool workflow compiles the shared C++ keyboard encoder, checks Unicode scalar conversion and balanced key press/release batches, and exercises a real GTK 3 text entry under Xvfb. The GTK test injects the generated keyboard events using XTest and compares the resulting UTF-8 text. Windows CI tests the host configuration, the keyboard encoder, and the settings control. Actual Hyper-V console transport requires a running VM.

The Windows GuestTool self-test validates Unicode keyboard event encoding, CRLF and tab handling, surrogate pairs, malformed text, active-session selection and default-disabled protocol behavior. The interactive test launches the production input helper, transfers text through the private named pipe, and verifies that the child process inserts the expected text into a real native Windows edit control. The same test creates a temporary LocalSystem service in session zero, selects the active session, obtains the user's token, starts the helper with CreateProcessAsUserW and verifies the text again. The test removes its service on exit. Actual host-to-guest Hyper-V socket transport requires a running Windows guest.

The VMMS command tests and settings UI test cover GPU partition adapter creation (automatic or a selected physical GPU), all twelve GPU resource quota fields, partial quota updates, removal, invalid device IDs, resource ordering, UInt64 overflow and restrictions on changing a running VM. These tests use mocked Hyper-V devices; actual allocation and driver-dependent resource limits require a compatible physical GPU and dedicated Hyper-V test host.

The Windows 9P workflow compiles the native WinFsp client for x64 and ARM64 and exercises an x64 mount against a loopback 9P2000.L server. Tests cover read-write and read-only filesystems, random access, UTF-8 names, data and executable image sections, open-file unmount protection, and automatic and manual mount management. For the hardware workflow, add ordinary 9P shares to the disposable Windows guest configuration and install the service with `-EnableWinFspPlan9` to exercise mount, unmount and remount over the actual HCS transport. Do not use shares containing active applications or production data for this test.

The native Windows VSMB mount manager is tested against disposable local Bind Filter mappings using the same mapping and detachment functions as the guest service. The tests verify automatic and on-demand mounts, persisted manual preferences, read-only access, writable data, rejection of unrelated directory contents, and removal of obsolete mappings. The existing VMBus transport is not started in these tests; actual HCS export and GPU behavior are covered by the dedicated hardware workflow.

The Linux installer regression tests use disposable binaries and mocked service commands. They verify that an unavailable DNS resolver or a failed optional bind-shim compilation leaves existing services and installed files untouched. Run them with `python3 -m unittest -v Tests.InstallLinuxGuestTests` on Linux.

See [Host networking and modern dialog validation](HostNetworking.md) for switch hierarchy, multiple host adapters, SET uplinks, recovery protection, and ContentDialog checks.

See [SCSI topology validation](StorageTopology.md) for controller and fixed device address coverage and interactive regression checks.

### Configuration schema regression

Install `jsonschema>=4.17,<5`, then run `python Tests/ConfigurationSchemaTests.py`. This portable test validates accepted configurations and rejection cases at their real VM property paths, including MAC modes, port policies, device types, GPU selection and required share paths. It guards against a syntactically valid schema silently treating VM fields as unknown schema keywords. The independent configuration-schema job runs these cases without Hyper-V, a guest or network changes.
