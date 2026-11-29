# Host networking and modern dialog validation

Host network management opens from the welcome page without a VM configuration. Its host-only view must hide VM configuration save, reload, and validation actions.

## Navigation and identity

Switch nodes contain their management OS adapters and an action to add another adapter. Multiple host adapters can share a switch. Selection uses stable IDs; renaming must retain IDs and MAC addresses.

Host adapter rename updates the Hyper-V name and Windows interface alias. Failure to rename the interface restores the original Hyper-V name; failed recovery is reported.

Guest connection-toolbar network actions retain the configured adapter ID, display name, and network. Static MAC requests are retained; explicit dynamic MAC addresses can be reallocated when an endpoint is recreated. Do not assume that HCS preserves an endpoint after hot removal. The display name does not rename an interface inside the guest.

### HCS capability and policy boundaries

Query `HcsGetServiceProperties` with `PropertyTypes: ["Basic"]` using an authorized process and record `SupportedSchemaVersions`. An entry `2.X` advertises minor versions zero through X. The `ConnectionState` adapter field starts with schema 2.4; it cannot be assumed available on a host advertising only 2.3. See the [HCS schema reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#networkadapter).

An isolated Windows 10 host advertising HCS 2.3 verified startup application/readback of Security, VLAN, Bandwidth and Offload feature settings, and running disconnect with explicit policies. A failed configuration save left the port detached and the VM running. Policy-enabled reconnect remains unresolved: the current paused attach path returned `0xC0370105`. Class metadata listing `Msvm_EthernetSwitchPort.RequestStateChange` did not imply operation support; the isolated port returned `1` (not supported) for a disable request. These results do not establish the behavior of other hosts.

Endpoint ACL configuration/readback alone does not prove that traffic, including non-IP Ethernet frames, is blocked. Require a successful packet baseline and measured filtering before using an ACL as a temporary safety barrier. Feature readback also does not prove physical offload use or achieved bandwidth. Mark those integration checks as unproven until measured, rather than as missing OS capabilities.

## Physical uplinks

An external switch accepts one physical uplink or multiple compatible Ethernet adapters using Switch Embedded Teaming (SET). The backend accepts one to eight distinct adapters and checks ownership and matching models/drivers. Wireless team members are rejected. Platform validation still applies.

Existing SET switches can update members. An existing external switch created without SET requires a new SET switch; the application must not silently recreate it.

References: [New-VMSwitch](https://learn.microsoft.com/en-us/powershell/module/hyper-v/new-vmswitch), [Set-VMSwitchTeam](https://learn.microsoft.com/en-us/powershell/module/hyper-v/set-vmswitchteam), [SET requirements](https://learn.microsoft.com/en-us/azure/azure-local/concepts/host-network-requirements).

An advertised cmdlet parameter does not prove every OS edition or adapter combination supports the operation. Record an actual unsupported result in the compatibility ledger. Without dedicated compatible uplinks, record physical integration as **not exercised**, rather than passed or unsupported. Automated tests must not commandeer the active management network.

## Connection protection

Before external switch creation, a hidden recovery worker must start and signal readiness. Startup or readiness failure prevents creation. The normal path restores host networking in `finally`; the worker also attempts restoration if completion is not signaled.

Recovery preserves protocol bindings, manual addresses, DHCP settings, static routes, and DNS settings by address family. Multiple selected uplinks carrying host configuration are rejected rather than implicitly merging their IP configurations.

Host adapter removal, disabling, VLAN changes, and existing SET updates check default routes and active RDP connections. Unknown interfaces or failed protection queries reject the operation. IPv6 scope suffixes and IPv4-mapped IPv6 addresses must not bypass RDP comparison. Switch deletion also checks VM adapters and HCN endpoints.

Exercise success, partial creation failure, worker startup failure, readiness timeout, and rollback failure with isolated mocks. Do not inject these failures into real host networking.

## Mock and dialog fixtures

`NanaBox.exe --host-network-manager-test [report-prefix]` uses only an in-memory model. The optional prefix writes results such as `<prefix>.test-HostManagementResult.txt`; keep these outside the repository.

Validate two host adapters beneath one switch, rename, enable/disable, VLAN, deletion, and a mock SET switch with multiple physical members. Inspect returned `Items`, `AccessVlanId`, `EmbeddedTeaming`, and `UplinkIds`. An edited text box retaining its value after cancellation does not prove that a change was applied.

`NanaBox.exe --test-modern-dialog <audit-file>` exercises ContentDialog without a VM or host operations. Verify Enter and Escape record cancellation, explicit Continue records acceptance, repeated dialogs remain responsive, and parent closure does not leave a blocked process. The audit records `IDYES` (6) or `IDNO` (7).

Short confirmations and errors use asynchronous ContentDialog operations on the owning XAML root. Do not synchronously wait with a nested message pump inside a XAML input handler: this can reenter pointer processing on older Windows builds. Detailed forms may retain their existing XAML tool windows.

## Evidence

Keep screenshots, dumps, report files, and host-specific configurations outside the public repository. Record application revision, OS build, advertised interface, test setup, observed result, and skipped integration tests. Distinguish product failures, automation limitations, unsupported features, and integration work not exercised.
