# NanaBox GuestTool

NanaBox GuestTool provides guest networking, diagnostics, file exchange and shared-folder management for Windows and Linux virtual machines. It accepts versioned network configuration requests from the Hyper-V parent partition over Hyper-V sockets (Linux VSOCK port 27453). It identifies a hardware network adapter by its MAC address and applies IPv4/IPv6 addresses, routes, DNS servers and interface state/MTU. It does not accept executable commands.

The NanaBox host's MirroredNetworking component registers an HCN guest network service using Microsoft's installed WSL RPC dependency, creates endpoints on HCN flow-steering networks, reserves an ephemeral port range and configured TCP/UDP listening ports, and synchronizes host interface changes over this protocol. Enable Mirrored networking in the VM's Network settings before boot. Use a dedicated guest with its network manager configured for host-managed adapters. The host supports explicit listening-port reservations and optional periodic discovery of non-loopback guest TCP listeners and bound UDP ports. Explicit reservations are acquired before starting the synchronization worker.

## Installation

Run `RegisterHost.ps1` as an administrator on the Windows Hyper-V host.

On a Linux guest with systemd, iproute2 and systemd-resolved, run the installer from the extracted GuestTools directory:

```sh
sudo sh InstallLinuxGuest.sh --enable-file-exchange
```

Add `--allow-clock-set` to enable manual clock synchronization. Run the same command to upgrade or change permissions. Uninstall with `sudo sh UninstallLinuxGuest.sh`; exchanged files are preserved.

On a Windows guest, run as administrator:

```powershell
.\InstallWindowsGuest.ps1 -EnableFileExchange
```

The native services run as SYSTEM. Enable DNS tunneling with `-EnableDnsTunnel`. Add `-AllowClockSet` to permit manual clock synchronization. Re-run the installer to upgrade or change permissions. Run `UninstallWindowsGuest.ps1` to remove the service while preserving exchanged files. Configure only adapters dedicated to host-managed networking; other guest network managers may overwrite these settings.

## Guest tools

Guest filesystem access is an additional opt-in component, separate from file exchange. Install the packaged filesystem server with `InstallWindowsGuest.ps1 -EnableGuestFilesystem` or `sh InstallLinuxGuest.sh --enable-guest-filesystem`. Both default to read-only access. Explicit writes require `-AllowGuestFilesystemWrite` or `--allow-guest-filesystem-write`. Service installation alone does not authorize a host user or complete automatic `\\vm$\` browsing; see [Guest filesystem access](../Documents/GuestFilesystem.md) for the current integration and validation status.

In the VM settings, open Guest tools while the virtual machine is running. Heartbeat checks whether the installed agent responds. System information reports the guest OS, architecture, logical CPU count, UTC time, agent uptime and supported query capabilities. Network diagnostics reports the actual guest network configuration. The agent works over Hyper-V sockets independently of the VM network mode.

From the Windows host, using the GuestTool executable:

```powershell
.\nanabox-guest-tool.exe --query <runtime-vm-guid> Heartbeat
.\nanabox-guest-tool.exe --query <runtime-vm-guid> GuestInformation
.\nanabox-guest-tool.exe --query <runtime-vm-guid> Diagnostics
```

The Guest tools tab also offers clock-offset measurement, explicit clock synchronization, and file exchange. Clock changes require the installation option above and confirmation in the host UI. File exchange is enabled by the file-exchange installation option and uses a protected directory: `/var/lib/nanabox-gns/exchange` on Linux and `ProgramData\NanaBox Guest Exchange` on Windows. Specify the filename within that directory and the local host file path. The service transfers 64 KiB chunks, checks SHA-256, publishes a completed file atomically, and rejects existing destinations unless replacement is explicitly authorized. Aborted uploads remain unpublished; expired or interrupted sessions are cleaned up by the service. File exchange does not expose arbitrary guest filesystem paths.

## Host requests

Send a request to the running HCS VM's runtime GUID:

```powershell
.\nanabox-guest-tool.exe --send <runtime-vm-guid> request.json
```

Example request (replace the MAC and addresses with the target interface's values):

```json
{
  "Version": 1,
  "AdapterMac": "00-15-5D-12-34-56",
  "ResourceType": "IPAddress",
  "RequestType": "Add",
  "Settings": {
    "Address": "192.0.2.20",
    "OnLinkPrefixLength": 24
  }
}
```

| ResourceType | RequestType | Settings |
|---|---|---|
| IPAddress | Add, Update, Remove | Address, OnLinkPrefixLength |
| Route | Add, Update, Remove | DestinationPrefix, NextHop (optional for on-link routes), Metric |
| DNS | Add, Update, Remove | ServerList (array of IP addresses; Remove restores resolver defaults) |
| Interface | Add, Update | Connected (boolean), NlMtu |
| PortRange | Update | Start, End (inclusive dynamic port range, at least 255 ports) |

Messages use a 4-byte big-endian length followed by UTF-8 JSON (maximum 256 KiB); one request and one response per connection. Replies include Version, Success and, on failure, Error. Linux route operations use protocol number 242 to distinguish agent-managed routes. Linux DNS management requires systemd-resolved. On Windows the agent calls the NetTCPIP and DnsClient PowerShell cmdlets.

## Testing

```sh
./nanabox-guest-tool --self-test
./nanabox-guest-tool --bind-self-test
sudo unshare --net ./nanabox-guest-tool --network-self-test
sudo unshare --net ./nanabox-guest-tool --loopback-self-test
```

The self-tests verify protocol framing, validation, file exchange, DNS tunneling and command generation for both platforms. Linux additionally tests bind coordination and isolated network namespace changes. Actual Hyper-V socket connectivity and network changes require a Hyper-V host and installed guest agent.

## Architecture references

The guest-side operations follow the approach in Microsoft's MIT-licensed [WSL GnsEngine](https://github.com/microsoft/WSL/blob/master/src/linux/init/GnsEngine.cpp), [NetworkManager](https://github.com/microsoft/WSL/blob/master/src/linux/init/NetworkManager.cpp) and [HCN schema](https://github.com/microsoft/WSL/blob/master/src/shared/inc/hns_schema.h). NanaBox uses its own transport and implementation for ordinary Windows and Linux guests. See also [Hyper-V socket integration services](https://learn.microsoft.com/virtualization/hyper-v-on-windows/user-guide/make-integration-service).

For mirrored networking, dedicate guest adapters to host-managed configuration. Exclude those interfaces from guest DHCP clients and network managers. The service disables IPv6 router advertisements, autoconfiguration, and duplicate address detection on mirrored Linux interfaces; on Windows it disables DHCP, router discovery, and duplicate address detection on the corresponding managed interfaces. Applications using listening ports outside the reserved ephemeral range must have their ports explicitly configured in NanaBox before the VM starts.

Read-only requests: `{"Version":1,"ResourceType":"Diagnostics","RequestType":"Query","Settings":{}}` returns actual guest addresses, adapters, GPU information and dynamic port ranges. `Connectivity` with `RequestType: "Query"` and settings `Address` (literal IP) and `Port` attempts a single TCP connection and reports its local source address. Both operations use the same host-only transport.
The host registers the Hyper-V socket service when starting a mirrored VM, checking that the service GUID is not registered to another application.

The host sends a complete `Reconcile` request for each dedicated mirrored adapter. The guest validates and compares the desired addresses, routes, DNS, MTU and dynamic port range with its actual network configuration. Direct routes are installed before gateway routes; stale agent-managed routes are removed before addresses. Repeated synchronization repairs configuration drift after guest service restarts without a host-side applied-state cache. IPv6 link-local addresses remain managed by the guest kernel. Use the current host and guest service versions together.

On Ubuntu, the guest workflow additionally runs the native networking self-test in an isolated network namespace with a real veth pair. It checks route ordering, stale-address cleanup, repeated reconciliation and recovery after simulated drift. Resolver calls in that test use a controlled in-memory resolver; production resolver commands use systemd-resolved.

Automatic listening-port reservation is enabled by default in mirrored mode and may be disabled using `MirroredAutoReservePorts`. The guest reports TCP listeners and non-loopback UDP endpoints, and the host reserves or releases HCN ports as the discovered set changes. Conflicts with existing host ports are shown in the VM status. Periodic discovery happens after the guest application binds; applications requiring guaranteed availability at bind time should reserve those ports explicitly before starting the VM. This does not intercept arbitrary application bind system calls.
Host interface metrics are synchronized alongside routes to retain relative preference across Ethernet, wireless, VPN and other mirrored interfaces. The Linux integration test also checks IPv6 gateway routes and preserves routes belonging to a second interface.

NanaBox subscribes to HCN network events and Windows IP Helper address, interface and route notifications, then periodically reconciles actual guest state. The host re-registers its HCN session after a disconnect and reuses endpoint identities during the VM process lifetime. `MirroredIgnoredPorts` excludes ports from periodic listener reservation (both TCP and UDP); it cannot overlap explicit reservations and does not override the HCN dynamic port range. The host also mirrors the connection-specific DNS suffix. Connection-specific DNS suffixes remain synchronized when DNS tunneling is enabled. The Linux guest applies per-interface ARP and reverse-path settings for dedicated mirrored interfaces; global forwarding and external-interface loopback settings are unchanged.


### Linux interface policy routing

For dedicated mirrored interfaces, the Linux guest agent maintains one IPv4 and IPv6 routing table per interface index (table 0x40000000 + ifindex). Routes and policy rules use protocol 242. Interface-bound traffic uses the matching interface table; traffic bound to a specific mirrored source address uses the table ordered by the synchronized interface metric. Unbound traffic continues to use the main routing table. Other applications should avoid these reserved table IDs and protocol value. If an unmanaged route or rule is found in a required table, synchronization reports a conflict rather than modifying that object. Disconnecting an interface removes its managed table routes and rules; subsequent synchronizations remove rules left by hot-unplugged interfaces. This requires a Linux kernel and iproute2 version supporting the routing rule protocol selector.

### DNS tunneling

Enable `MirroredDnsTunneling` in the VM settings and install the guest service with `InstallLinuxGuest.sh --enable-dns-tunnel` or `InstallWindowsGuest.ps1 -EnableDnsTunnel`. The local UDP/TCP DNS proxy listens only on `127.0.0.1:53`; an existing server on that address must be stopped or reconfigured. Four host-initiated Hyper-V socket channels carry raw unicast DNS queries to the Windows `DnsQueryRaw` API, including negative responses and TCP length framing. Windows DNS policies (including NRPT and encrypted DNS) are applied by the host. Host network diagnostics report connected channels and query results. DNS failures return SERVFAIL without sending the query directly to an external server.

Linux requires systemd-resolved and a system resolver configuration that uses it. The installer manages a dedicated global DNS configuration file and mirrored adapters use no direct upstream DNS servers; non-mirrored interfaces retain their own configuration. Windows mirrored interfaces use the loopback DNS server. Use the same setting on both host and guest. Before uninstalling the Windows service, turn off DNS tunneling in the VM configuration and allow ordinary DNS reconciliation. Linux uninstallation removes the NanaBox resolver configuration. The proxy is optional and disabled by default. This feature requires a Windows host with a working `DnsQueryRaw` API.

### Linux IPv4 loopback routing

Enable `MirroredLoopback` in the configuration of a Linux guest and install the guest service with `--enable-loopback-routing`. The host recognizes the HCN guest-exclusive loopback NIC by its interface constraint, separately from ordinary mirrored adapters. The guest uses the GELNIC gateway and dedicated policy routing tables for IPv4 TCP and UDP; `MirroredHostAddressLoopback` additionally routes mirrored host IPv4 addresses through their respective adapters. Ignored ports and the local DNS proxy (when enabled) retain local delivery. The guest changes the priority of the ordinary local routing rule and saves the original sysctl settings in its protected runtime directory. Stopping the service restores normal local routing and removes its own routes, rules and static neighbor entries. Conflicting high-priority rules or unmanaged routes cause synchronization to fail. IPv6 loopback and Windows guest loopback are unchanged. The architecture follows the GELNIC routing described in the [WSL NetworkManager source](https://github.com/microsoft/WSL/blob/master/src/linux/init/NetworkManager.cpp).

## Synchronous Linux bind coordination

Enable `MirroredBindCoordination` in the VM network settings and install the guest service with `--enable-bind-coordination`. A Linux kernel with bound-inactive TCP socket diagnostics (6.7 or newer) and a C compiler are required. Add authorized users to the `nanabox-bind` group and start dynamically linked applications with `nanabox-bind <command> [arguments]`. The launcher interposes libc `bind()` for IPv4 and IPv6 TCP/UDP sockets, requests a host reservation before entering the kernel, and reports `EADDRINUSE` for conflicts or `ENETDOWN` if the coordinator cannot be reached. Local-only addresses and ignored ports retain the normal guest behavior. The host reserves ephemeral port ranges in advance. The guest renews other reservations while the kernel reports the corresponding bound socket; leases expire within 45 seconds without renewal. A process using static linkage, direct system calls, or secure execution is outside the launcher scope. This feature does not enforce security policy or intercept unrelated processes, and periodic discovery remains available for them.


### Plan 9 directory sharing (Linux)

Configure Plan9 shares in the NanaBox VM settings. The Linux installer enables the native C++ Plan 9 mount service by default; use `--disable-plan9` to opt out. The service receives the inventory over a separate Hyper-V socket and automatically mounts enabled shares under `/media/<share-name>`. It passes an AF_VSOCK connection directly to the Linux kernel's 9p fd transport, without exposing a TCP port or copying the shared files. Linux requires `CONFIG_9P_FS`, `CONFIG_NET_9P_FD` and Hyper-V sockets. The service must run in the system mount namespace.

Use `sudo nanabox-plan9 list` to view the available shares, mount points and errors. `sudo nanabox-plan9 mount ShareName` mounts a share on demand; `sudo nanabox-plan9 mount ShareName /mnt/my-share` selects an empty directory with root-owned, non-writable parents. `sudo nanabox-plan9 unmount ShareName` safely unmounts a managed share and suppresses its automatic mounting until explicitly mounted again or the host changes its definition. An explicit mount can specify `--read-only`; it cannot downgrade a read-only host share. To mount a share before receiving its host definition, use `sudo nanabox-plan9 mount ShareName /mnt/my-share --port 50001`. Locally defined shares remain mounted during host inventory refresh and service restart; a host definition with the same name takes precedence. Unmounting a locally defined share removes its local definition. The mount service refuses to replace existing filesystems or nonempty directories and uses nosuid and nodev. Busy mounts are reported and never forcibly detached. Stop the service or unmount before changing access mode or removing the host share. Windows guests require a separate Windows 9P filesystem driver.

### Linux GPU driver integration

Select Linux as the guest operating system and enable Share Host Driver Store in the VM GPU settings. The read-only driver repository and host lxss libraries are mounted at `/usr/lib/wsl/drivers` and `/usr/lib/wsl/lib`. The native mount service manages its own loader configuration and login-shell PATH, LD_LIBRARY_PATH and LIBRARY_PATH entries while the library share is mounted. Existing unrelated configuration files are preserved. Linux packages include the native executable; building from source requires a C++17 compiler and Boost.JSON headers. Applications that already loaded GPU libraries may need restarting after a host driver update. A compatible guest dxgkrnl driver and GPU-PV support remain required.


## Windows shared folders and GPU-PV

Select Windows as the guest operating system. Configure Virtual SMB shares in the Shared folders settings and enable Share host GPU driver store in the GPU settings when using GPU-PV.

Install the Windows share and GPU service as administrator:

```powershell
.\InstallWindowsGpuTool.ps1
```

The default backend is the native Windows Virtual SMB redirector over VMBus, using Bind Filter for local directory mounts. It does not install a third-party filesystem driver. Windows build 18362 or later is required. The service maps configured Virtual SMB shares under `%ProgramData%\NanaBox Guest Shares\<share>` when `AutoMount` is enabled (the default). Use the host Guest tools to inspect the current bindings, mount a configured share by name, or unmount it. The service stores manual mount preferences in its registry and restores them when the inventory is received. Unmount removes only the matching local Bind Filter mapping; the HCS share and the native VMBus transport remain available. Host and guest read-only settings are both enforced. Set `NoDirectmap` to disable direct file mapping for an individual share. With an existing VSMB device, add exports and adjust automatic mounting from the running VM settings. Shut down the VM before removing or replacing a host export.

The native GPU service maps the host's read-only FileRepository at `%SystemRoot%\System32\HostDriverStore\FileRepository`. SetupAPI resolves the selected GPU's installed driver package and the WDDM CopyToVm rules, including renamed files and WOW64 destinations. Supplemental system-directory dependencies are published as restricted read-only shares; Windows kernel-mode driver files and INF/catalog files are excluded from these supplemental shares. Each mapping is verified before use. For executable dependencies, GuestTool tests whether Windows can create an image section before changing the destination. Existing regular files are backed up before replacement and restored when mappings are removed. Windows-protected files, unrelated reparse points and conflicting destinations are preserved. Driver directories are added to the machine PATH and LIB variables.

GuestTool restarts present Microsoft Virtual Render devices only after the driver inventory is complete, and only when the inventory changes. Administrator-disabled devices remain disabled. Failed restarts are retried after one minute. If Windows requires a restart, the service reports it without rebooting the guest. `-DisableAutomaticGpuRestart` disables automatic device restart.

The native transport retains an open share handle for the lifetime of the guest. Because unloading an active VSMB transport can affect the Windows kernel and loaded GPU modules, ordinary service stop is disabled after the connection is established. For service maintenance, run:

```powershell
.\UninstallWindowsGpuTool.ps1 -PrepareMaintenance
```

Restart the guest, then rerun the installer to update it, or run the uninstall script without parameters to remove it. Disable GPU-PV devices before removing their driver mappings. Native Bind Filter mappings are recreated after each guest boot.

For compatibility with guests that cannot use native VSMB, select the Plan 9 backend explicitly:

```powershell
.\InstallWindowsGpuTool.ps1 -Backend Plan9
```

This backend uses the pinned Mile.Cirno 1.3.1180.0 package and its matching Dokany driver. The installer verifies the release SHA-256 and selects the native architecture. Use `-CirnoArchive` for an offline archive, or `-CirnoDirectory` and `-DokanyDriver` for a compatible extracted distribution. Existing unrelated Dokany installations are preserved. This mode manages the GPU repository using Plan 9; ordinary Virtual SMB shares require the native backend.

The VSMB initialization follows the version-specific request layouts in [NanaRun VirtualSmb](https://github.com/M2Team/NanaRun/tree/main/VirtualSmb) and the [Microsoft hcsshim VSMB implementation](https://github.com/microsoft/hcsshim/blob/main/internal/gcs-sidecar/vsmb.go). The automated build checks request layout, response parsing and driver mapping logic without starting the VMBus transport. Windows CI also exercises native Bind Filter mappings with disposable local directories, including executable image sections, read-only enforcement, writable mappings, filename resolution and cleanup. Actual VMBus transport, image loading and device restart require a compatible Hyper-V guest and hardware integration testing.

## Native integration service

The native C++ GuestTool service handles heartbeat, system information, clock queries and optional synchronization, and protected file exchange on Hyper-V socket port 27457. Installers start it alongside the native network service. DNS tunneling uses the native service on both systems. Linux GELNIC routing also uses the native service. Linux bind coordination uses the native network service with the optional libc interposer. File exchange and clock synchronization permissions are assigned only to the native service. The host selects the native transport before starting a file transaction; diagnostics continue to use the networking component. The Linux source build requires C++17, nlohmann-json and OpenSSL development headers. The Windows installer uses the prebuilt `nanabox-guest-tool.exe` from the matching GuestTool artifact. The guest service rejects requests exceeding 256 KiB, limits concurrent transfers to 16, and expires incomplete transfers after 15 minutes.

### Windows architecture selection

The Windows distribution contains native x64 executables at the GuestTool directory root and native ARM64 executables in `arm64/`. The installers select the Windows guest's native architecture. ARM64 binaries are cross-compiled in the x64 Windows CI job; execution on ARM64 requires an ARM64 guest or runner.

When host GPU driver sharing is disabled in a Windows VM configuration, the host publishes the disabled state even if no other shared folders are configured. GuestTool restores its backed-up guest driver files, removes its own symbolic links and PATH/LIB entries, and retries incomplete cleanup on subsequent inventory updates. Unrelated files and environment entries are preserved. Restart affected guest applications or devices if they still have old driver images loaded.

### Windows Unicode keyboard input

For Windows guests, install the native integration service with `InstallWindowsGuest.ps1 -EnableUnicodeInput`, then enable Native Unicode input (Windows) in the VM session settings. The clipboard typing button sends up to 4096 UTF-16 code units through the existing parent-only Hyper-V socket. The service starts a short-lived helper under the active user's logon token, on the ordinary interactive desktop. Clipboard text is transferred through a private local named pipe; no text is included in the process command line or written to a disk file. Console and enhanced sessions are selected separately, and multiple active enhanced sessions are rejected. The helper uses SendInput Unicode keyboard events, including UTF-16 surrogate pairs, with physical Enter and Tab events for line breaks and tabs. Locked desktops, elevated applications that block input through UIPI, and ambiguous sessions are excluded. Use the scan-code mode for firmware and pre-login screens. The service does not automatically retry an input operation after a partial result. Re-run the installer without EnableUnicodeInput to disable the capability.

### Windows 9P shared folders (WinFsp)

WinFsp - Windows File System Proxy, Copyright (C) Bill Zissimopoulos. [WinFsp repository](https://github.com/winfsp/winfsp).

Install the signed WinFsp runtime from its [official releases](https://github.com/winfsp/winfsp/releases), then run `InstallWindowsGpuTool.ps1 -EnableWinFspPlan9` in an elevated native PowerShell session in the Windows guest. Virtual SMB remains the default GPU driver transport. Configured user 9P shares use the native C++ 9P2000.L WinFsp client over a parent-partition Hyper-V socket. Automatic mounts appear at `%ProgramData%\NanaBox Guest 9P\<share>`. The host Guest tools display both 9P and Virtual SMB mounts. Use the share name to mount or unmount it, optionally specifying a direct child directory of the protected 9P root. The target must not already exist. Manual mount and unmount preferences are stored in the service registry and reset when the published share definition changes. Open files and mapped file objects prevent normal unmount. Windows may retain cached executable image sections after the application closes; in that case, the guest reports the share as busy until Windows releases the file object. Retry unmount after the references have been released, or restart the guest to release the remaining references. Unmount managed shares before stopping the service. To change the host provider configuration for a Windows guest, shut down and recreate the VM.

For an independent mount, run `nanabox-plan9-winfsp.exe --hvsocket 564 Projects X:` from the GuestTools directory; add `--read-only` for a read-only mount. Close open files before stopping an independent mount. Directory mounts require a nonexistent target. The client implements ordinary files and directories, random read/write, metadata, directory enumeration, rename, create, remove, truncate, flush and file-backed memory mapping, including PE image sections. Host share permissions remain authoritative. Symbolic links, special files, extended attributes and NTFS ACL translation are not implemented. The managed service grants local users access to configured shares according to their read-only setting. Install WinFsp separately; the runtime is not embedded in the executable.
