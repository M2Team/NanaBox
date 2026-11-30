# Windows guest filesystem namespace

This component implements the Microsoft Network Provider (NP) API for Explorer
browsing of `\\vm$\`. It does not replace WinFsp, the existing hosted bootstrap,
the protected runtime inventory, or the guest filesystem protocol. Windows guest
drive roots and the Linux root remain exports of the existing guest server.

## Implementation and deployment gates

`GuestTool/GuestFilesystemNetworkProvider.cpp` implements `NPOpenEnum`,
`NPEnumResource`, `NPCloseEnum`, `NPGetResourceInformation`, and
`NPGetResourceParent`. Global and context enumeration expose a server container
and its currently authorized running VM shares, using the existing authenticated
`GuestFilesystemInventoryRpc::RequestAll` client. Unknown servers are rejected
before service lookup. Only ordinary interactive process identities are accepted;
impersonation, elevated callers, restricted tokens and AppContainers are rejected.
There is no SYSTEM inventory fallback and no credential or logon notification API.

Enumeration handles expire after 30 seconds, with at most 64 outstanding handles
per provider process. Inventory limits and cross-page runtime/service validation
remain enforced by the existing client. A successful browse grants no mount access.

`NPAddConnection`/`NPAddConnection3` support on-demand UNC share connections. They
resolve fresh inventory, select the current account's protected profile mapping,
pin the owned installed frontend, and call the official `FspLaunchStartEx` API.
The existing SYSTEM host must independently validate protected approval and the
current runtime instance. The provider waits up to 15 seconds between filesystem
probes, checks a real UNC directory response, and rechecks inventory before
reporting success. Launcher presence or its initialized event alone is insufficient.
The filesystem probe itself follows Windows I/O timeout behavior; this is not a
hard cancellation deadline for a stalled driver call.

`NPCancelConnection` requests the existing graceful bootstrap stop. Active-handle
busy refusal remains authoritative. Forced cancellation, alternate credentials,
deferred reconnection and explicit local-drive redirection are unsupported.
The hosted mount may select a free local drive internally. Existing standalone
WinFsp drive-mount functionality remains separate from this provider's UNC API.

The provider passed x64 and ARM64 native builds, export inspection and 30 x64
direct-export checks without MPR registration. The implementation has not yet
passed real MPR /
Explorer browse, provider registration, on-demand ready, busy unmount, service
restart, access revocation and runtime replacement validation gates. Do not infer
these gates from per-share WinFsp tests. MPR must invoke the provider's connection
API when a share is opened; raw filesystem operations do not themselves call
`NPAddConnection`, so direct first-use UNC access without an MPR connection is a
separate integration gate.

## Network type allocation

Microsoft documents that new providers must obtain a network type from Microsoft.
The builder therefore requires `-NetworkType` and has no default, sample, SMB or
WinFsp identifier. Supply only the value assigned to this provider, with zero
subtype. Until that allocation exists, production provider deployment is blocked.
Passing an arbitrary number does not satisfy this requirement. There is no claim
that source implementation alone allocates a network type.

Build with `GuestTool/BuildGuestFilesystemNetworkProvider.ps1`, supplying the
output directory, architecture, assigned network type and optionally the WinFsp
SDK directory. It compiles the existing inventory RPC client and generated MIDL
client stub rather than implementing an RPC wire protocol. The package contains
the native DLL plus a hash/architecture/type manifest. Compiler intermediates are
outside the package. `BuildGuestFilesystemHost.ps1 -NetworkType` includes these
artifacts; omitting the argument leaves `NamespaceProviderIncluded` false.

Run `RegisterGuestFilesystemNamespace.ps1 -Action InstallProvider -ProviderDll
<built-DLL> -PackageManifest <build-manifest>` as administrator. It installs the
native DLL under a protected Program Files directory and publishes the documented
NetworkProvider registry records and provider order. Existing unrelated entries
are retained. Updating a loaded DLL requires unregistering, signing out and
replacing the old binary through a reviewed installation step. Explorer refresh
requires signing out and back in. No host adapter, virtual switch, bridge, IP
address, route, network service logon or credential is modified.

## Protected profile publication

The hosted mount installer publishes the namespace mapping after its protected
hosted pair is successfully registered, through `-Action PublishProfile -ManagedId
<managed-GUID> -ProfileId <profile-GUID> -UserSid <selected-account-SID>`. The
namespace installer checks the owned bootstrap record's VM, account and production
runtime identity and generates a stable per-account mount-instance GUID. It stores
only GUID mappings under the protected native HKLM namespace key. Users receive
read access and cannot supply an executable, command, runtime root or service.
This installer integration must be enabled by the hosted mount deployment flow;
manual publication is a diagnostic interface, not an authorization UI.

Retirement first calls `-Action RetireProfile -ManagedId <managed-GUID> -UserSid
<selected-account-SID>` to close new profile selection, then uses the existing
hosted profile retirement procedure. Removing a mapping does not stop a running
mount or prove it has stopped. Uninstalling the network provider removes only its
owned provider registration and order entry; it retains protected binaries and
profile mappings for explicit administrative recovery.

## Official API references

- [Microsoft network provider implementation](https://learn.microsoft.com/en-us/windows/win32/secauthn/implementing-a-network-provider)
- [Microsoft NPGetCaps and network types](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npgetcaps)
- [Microsoft NPOpenEnum](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npopenenum)
- [Microsoft NPEnumResource](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npenumresource)
- [Microsoft NPGetResourceInformation](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npgetresourceinformation)
- [Microsoft NPAddConnection3](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npaddconnection3)
- [WinFsp Launch API](https://github.com/winfsp/winfsp/blob/master/inc/winfsp/launch.h)
- [WinFsp registry records](https://github.com/winfsp/winfsp/blob/master/doc/WinFsp-Registry-Settings.md)
