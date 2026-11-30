# Guest filesystem access

Guest filesystem access is under development. The implementation uses the WinFsp native filesystem API for brokered per-VM UNC access, retains the FUSE frontend for direct/legacy mounts (`GuestTool/WinFspPlan9.cpp`), the existing binary 9P2000.L client (`GuestTool/Plan9Client.h`), and the `hugelgupf/p9` server library. Guest file operations use Go's `os.Root` API. It does not implement a new filesystem driver or a new wire protocol.

The guest filesystem settings page separates saved preferences from host
authorization. Its host authorization card reads the default protected runtime
catalog, binds the selected configuration path to exactly one registered VM,
and keeps that registration's approval revision. Approving the current request
or revoking access requires an explicit modern confirmation. Approval displays
the protected VM name, alias, access mode and selected Windows accounts. It
sends the retained revision to the administrative API; a concurrent update is
rejected rather than silently reloaded and overwritten. Switching configuration
files requires a fresh authorization check. Revocation does not require valid
current access preferences. These operations neither install a service nor
register a new VM, start a mount or prove that an old mount has exited. A VM
must already be registered with the host runtime service. UI test backends
cannot fall through to the real machine's authorization API.

## Current state

The Windows frontend can connect to a specific VM runtime GUID using `--guest`, or to a private loopback server for tests. It can expose a per-VM UNC prefix using WinFSP's `VolumePrefix` support. The foreground guest-server executable supports an explicitly selected export directory, or Linux root / Windows drive roots. Read-only access is the default on both sides. Explicit write permission is required independently on the host frontend and guest server.

Per-share UNC alias access has been tested with both a private in-memory 9P server and the native guest server exporting private temporary backing files over loopback. Readonly enforcement, file I/O and hashes, directory and file mutations, disconnect/remount, and caller-SID ACLs have separate passing tests. The real guest transport, host service registration, per-user authorization, automatic runtime lifecycle, Windows network-provider root enumeration, and settings UI have separate validation gates. They are not proved by a successful per-share UNC mount. In particular, browsing `\\vm$\` is not implemented yet.

Existing GuestTool file exchange and guest-side mounts of host shares remain separate features. Installing GuestTool alone must not enable root filesystem export.

## Saved access preferences

The VM configuration can contain `GuestFilesystemAccess` with `Enabled`, `ReadOnly`, `Alias`, and `AuthorizedUserSids`. Existing configurations default to disabled and read-only. The Guest tools settings include a filesystem-access page with permission selection, UNC-name preview and Windows account selection. These are saved preferences; protected service approval and automatic mount lifecycle remain separate integration work. Merely adding this object to a `.7b` file does not register a WinFsp profile, start a decoder, install the guest server, or expose `\\vm$\`.

Flags require actual JSON booleans; unknown keys, invalid types, malformed account identifiers and unsafe aliases are rejected. Enabling the preference requires an alias and at least one explicit account SID. Aliases must fit within 200 UTF-8 bytes, matching the native mount client. Account choices are deduplicated and sorted on round-trip. Saving a disabled preference retains the selected alias and access mode without opening a connection.

Offline configuration validation accepts canonical Windows account-domain and Entra SID syntax. It does not prove that the account exists or is a user. Trusted profile provisioning separately resolves each SID and requires `SidTypeUser`, so a group SID with account-domain syntax cannot become an authorization grant. The Windows account selector backend uses `NetUserEnum` and account lookup APIs to supply friendly local account names plus the current user; users do not need to enter SIDs. Account enumeration and lookup do not modify accounts, services, VMs or host networking.

## Foreground development interface

Build the guest server with Go 1.25 or later, using the pinned module versions and checksums:

```powershell
.\GuestTool\BuildGuestFilesystemServer.ps1 -TargetOS windows -Architecture amd64 -OutputDirectory C:\GuestTools
.\GuestTool\BuildGuestFilesystemServer.ps1 -TargetOS linux -Architecture amd64 -OutputDirectory C:\GuestTools\linux
```

An extracted WinFSP SDK can be supplied without installing its developer feature:

```powershell
.\GuestTool\BuildWindowsPlan9.ps1 -WinFspSdkDirectory C:\SDK\WinFsp -OutputDirectory C:\GuestTools
```

Inside an explicitly opted-in guest, run `nanabox-guest-files -root <directory>` or `nanabox-guest-files -all-roots`. Add `-allow-write` only when writes are intended. These are foreground development commands; opt-in guest service installers are described below, and real guest service lifetime remains a separate validation gate.

The host frontend uses an unused drive letter and a VM alias:

```text
nanabox-plan9-winfsp --guest RUNTIME_GUID 27458 root Z: --volume-prefix VM_ALIAS
```

This defaults to read-only. To request writes, select port `27459` and add `--read-write`; the guest server must independently enable its write endpoint. The runtime GUID must come from the authorized VM inventory. It must not come from guest metadata or a user-writable substitute for the runtime registry. Update the host communication-service registration with the packaged `RegisterHost.ps1` before using the new write endpoint.

Direct `--guest` access requires an unelevated user process and rejects SYSTEM and built-in service identities before loading WinFsp or opening the guest connection. Thread impersonation alone does not make an elevated decoder process safe. Legacy `--hvsocket` guest-to-host sharing and isolated `--test-loopback` tests retain their separate execution models.

## Windows guest service installation

After installing the core GuestTool, run `GuestTool/InstallWindowsGuestFilesystem.ps1` as administrator **inside the guest**. Pass `-Executable` when the filesystem server binary is not next to the installer. The service uses Windows SCM automatic startup and restart recovery. Without `-ExportRoot`, it exports the guest drive roots; an explicit directory limits the export. Writes require the separate `-AllowWrite` switch and remain disabled by default.

The installer refuses an existing service registered to a different executable, untrusted writable installation directories and reparse-point destinations. It stages the binary in the protected installation directory and replaces the destination directory entry, rather than writing through an existing hard link. Installation failures report an error; automatic rollback of a service update is not provided. Real SCM lifetime still requires a Windows guest integration test. Do not run the guest installer on the virtualization host.

The main `InstallWindowsGuest.ps1` also accepts `-EnableGuestFilesystem`, an optional `-FilesystemExecutable`, and the separate `-AllowGuestFilesystemWrite` switch. Without the enable switch it does not install this component. The guest uninstaller removes the recognized filesystem service before removing the core GuestTool. Exported guest data is not deleted.

## Linux guest service installation

On a guest with systemd, `InstallLinuxGuest.sh --enable-guest-filesystem` installs the packaged `nanabox-guest-files` executable and enables its service. `--allow-guest-filesystem-write` explicitly enables mutations. The standalone `InstallLinuxGuestFilesystem.sh` can update the component after core GuestTool installation and accepts `--executable` for a separately built binary. It exports the Linux root and uses parent-only vsock. The default service also receives a read-only filesystem view from systemd. Explicit write mode removes that read-only view but does not grant network-administration or mount capabilities.

Installation checks root ownership, directory permissions and unit ownership before updating the component. Existing unrecognized units are refused. The guest uninstaller disables and removes the recognized service without deleting exported data. The systemd installer is not a DSM service installer; systems without systemd require their own supported service integration. Real guest service lifetime remains a separate validation gate.

## Launcher control adapter

The native frontend exposes `--launcher-list`, `--launcher-status PROFILE_GUID INSTANCE_GUID`, `--launcher-stop PROFILE_GUID INSTANCE_GUID`, and `--launcher-start PROFILE_GUID INSTANCE_GUID MOUNTPOINT`. These call the installed WinFsp Launch API; they do not implement another process supervisor or its pipe protocol. Listing filters the global launcher inventory to NanaBox filesystem profiles and checks query permission for each instance. Transport and malformed-response errors are reported rather than presented as a partial successful listing. Commands do not print registered command lines.

Mount arguments reject quotes and line breaks, occupied drive letters and existing directories. Optional trailing directory separators are removed before calling the launcher so they cannot affect argument quoting on older runtimes.

Start accepts a local drive or an absolute local mount directory and only one mount argument. The trusted host component must first provision the `NanaBox.GuestFiles.<PROFILE_GUID>` class with its fixed VM/export/mode configuration. The adapter requires `RunAs=.` and the expected frontend executable, requests caller impersonation, and refuses elevated or built-in service identities. The CLI pins its own executable; an in-process caller can supply the installed helper path from trusted host configuration. That path must not come from guest metadata. An elevated management frontend must supply its authorized, unelevated user context; it must not decode guest file traffic as SYSTEM. Starting a launcher instance is not proof that its filesystem is ready.

Authorized runtime discovery, settings integration and server-root browsing remain separate work; these commands do not by themselves implement `\\vm$\`. See the [WinFsp Launch API](https://github.com/winfsp/winfsp/blob/master/inc/winfsp/launch.h) and [service architecture](https://github.com/winfsp/winfsp/blob/master/doc/WinFsp-Service-Architecture.asciidoc).

### Trusted profile provisioning

The internal administrator interface `--launcher-register PROFILE_GUID RUNTIME_GUID VM_ALIAS USER_SID [--read-write]` provisions a class through `FspLaunchRegSetRecord`. It pins this installed executable, the runtime GUID, the root export, access mode and UNC alias. Only the mount point is a Launcher substitution argument. Read-only is the default. The typed `GuestProfiles` API can authorize multiple individually selected Windows users. Each SID must resolve to an existing user account; unresolved SIDs, groups and built-in service identities are refused. These internal arguments are not a replacement for a user-facing VM/account picker or broker authorization.

Registration requires an administrator-owned installation whose executable and ancestor directories cannot be replaced by an untrusted user. Reparse points and multiply linked helper files are refused. Registry records have protected administrator/SYSTEM write access, with read access for the selected principals. The registered `RunAs=.` asks the WinFsp Launcher to use the actual caller rather than SYSTEM. Existing classes are not overwritten: retire the old profile before provisioning a different runtime or access mode.

`--launcher-retire PROFILE_GUID` first closes the class's user start gate, then queries the Launcher's inventory. If an instance is still running, retirement reports an error and leaves the profile disabled; stop its filesystem instances and retry. It does not stop the VM or delete guest files. Foreign registry records are refused. An interrupted or failed registration can leave an owned disabled record for administrative retirement. Registration and retirement still require real privileged integration tests before production use.

## Intended namespace and lifecycle

An explicitly enabled host service exposes `\\vm$\`. It lists only running VMs that the current Windows user is authorized to access and has opted into filesystem access. `\\vm$\VMName\` represents the Linux root or a directory of accessible Windows drive letters. Stopping or replacing a runtime invalidates its connections and file handles. A display-name match is not sufficient to reconnect to a replacement VM.

WinFSP supplies filesystem callbacks, UNC prefix registration and the filesystem driver. Windows network-provider enumeration must also be integrated for server-root browsing. See [WinFSP's API](https://github.com/winfsp/winfsp/blob/master/doc/WinFsp-API-winfsp.h.md), [NPOpenEnum](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npopenenum) and [NPEnumResource](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npenumresource).

The existing [WinFsp network provider](https://github.com/winfsp/winfsp/blob/master/src/dll/np.c)
accepts connected/context enumeration, ignores the supplied container, and
rejects global-network enumeration. It enumerates existing volume prefixes;
that does not provide an authorized catalog of running guests below `\\vm$`.
A server-root provider must obtain that catalog from authenticated host policy,
while continuing to use WinFsp for the actual per-VM filesystem. Provider
enumeration is discovery, not authorization to connect to a replacement runtime.

The runtime service now has a separate read-only local RPC discovery interface.
It authenticates an ordinary interactive Windows account, rejects service,
elevated, restricted and AppContainer tokens, and derives the account SID from
the retained Windows token. Requests cannot choose an identity or runtime store.
The server returns at most eight approved running entries per page, verifies
their actual worker/epoch through the existing runtime reader, and rereads
protected approval before publishing the page. A page that loses authorization
fails as a whole. Pagination counts only that account's visible entries, so
hidden registrations do not change its cursor. Results contain aliases and
runtime bindings, not configuration paths or other accounts' approvals.

The client uses authenticated packet-private `ncalrpc`, pins the SYSTEM server
identity, and checks the authenticated server's reported process against SCM
before and after the request. It does not require ordinary users to open the
SYSTEM process or weaken that process's permissions. Each reply carries its
service process/creation identity; callers combining pages must restart if
`ServiceInstance` changes. Generated MIDL stubs carry fixed-size pages; guest file
data does not pass through this endpoint. Async cancellation retains buffers
through completion. Discovery registration failure is recorded in runtime
service health without disabling VM startup/shutdown supervision.

The internal `NanaBox.exe --guest-files-discover REQUEST_JSON RESPONSE_JSON`
command invokes one page as the current ordinary Windows user. The request
accepts only optional `ServiceName` (default `NanaBox.Runtime`) and unsigned
`Offset` (initially zero). Continue with `NextOffset` until `Complete` is true.
This management interface does not itself register a Windows network provider,
create a mount, or implement the complete `\\vm$` browsing surface. Discovery
is advisory; mounting still reauthorizes the exact live runtime epoch.

`NanaBox.exe --guest-files-list REQUEST_JSON RESPONSE_JSON` assembles a complete
bounded browse for the current ordinary account. Its request accepts only
optional `ServiceName`; callers cannot choose an offset or account. It keeps
all pages private until completion, rejects service process/creation changes,
duplicate managed identities and Windows ordinal case-insensitive alias
collisions, and fails without a partial result on any page error. It limits
collection to 4096 entries with a 30-second browse budget checked between calls
and entries; an in-flight RPC retains its own cancellation/completion rules.
This is a browse across independently validated pages, not an atomic catalog
snapshot or permission to mount a stale runtime.

The existing WinFsp network provider is not a server-root inventory API: its [NPOpenEnum implementation](https://github.com/winfsp/winfsp/blob/master/src/dll/np.c) supports `RESOURCE_CONNECTED` and `RESOURCE_CONTEXT`, and rejects other scopes including `RESOURCE_GLOBALNET`. Its volume enumeration must not be treated as an authorization-filtered list of running VMs. NanaBox server-root browsing therefore still needs an authorized inventory and appropriate Windows namespace integration; mounting individual UNC aliases alone does not satisfy that requirement.

Enabled approvals reserve their alias within the protected runtime-service
catalog, including while a VM is stopped. Alias comparison uses Windows ordinal
case-insensitive Unicode comparison. A second VM cannot reserve the same name,
even for different users; a UNC prefix must identify one VM. Approval checks
this in the same catalog transaction before publication. Mount authorization
also checks the reservation on every protected policy read, so conflicting
legacy records fail closed rather than selecting one VM. Revocation does not
scan other approvals and remains possible when their metadata is damaged.
This catalog rule does not implement server-root browsing or coordinate aliases
across independently installed test services. Changing an approval also does
not prove that an older mounted prefix has disappeared: mount lifecycle
integration must confirm its actual removal before reusing that prefix.

## Transport and trust boundaries

The guest service listens on port 27458 using a Parent-only Hyper-V socket on Windows, or a vsock listener restricted to host CID 2 on Linux. This endpoint always enforces read-only access, even with `-allow-write`. Explicitly enabling writes adds a separate endpoint on port 27459. Read/write host profiles select that second endpoint; both listeners must bind before readiness is reported, and they share a total limit of 32 connections. Failure to bind either required listener fails startup instead of announcing partial readiness. There is no automatic TCP fallback. `-test-tcp` accepts only a literal loopback address, retains its single endpoint and requested access mode, and is for isolated tests, not guest deployment.

The host must grant a connection to the endpoint selected by approved policy. A read-only flag in a user-owned decoder is not sufficient as a per-user authorization boundary when a writable server endpoint is reachable directly. Authenticated broker socket handoff and restricting direct guest-socket access remain separate integration work; neither the saved preference nor the Launcher profile alone provides that authorization.

Mounted standard guest sessions send a read-only 9P root-metadata keepalive every ten seconds so an idle mount does not depend on incidental Explorer traffic to survive the server's idle deadline. Unmounting cancels this wait immediately. A failed keepalive exits the mount with an error instead of silently rebinding old handles to another runtime. This does not implement automatic remounting; runtime discovery and authorization must choose a new session explicitly. Legacy HCS host-share transport does not use this worker.

Guest paths are resolved inside the guest. `os.Root` constrains operations to the selected root and rejects symlink traversal outside it, including absolute symlinks; it does not itself prohibit mounts, device files or procfs. The backend restricts ordinary file reads to regular files and directories. Full filesystem export and unusual symlink/device behavior require dedicated guest tests, not an assumption that a generic rooted API covers every case. See [the standard-library Root contract](https://pkg.go.dev/os#Root).

Filename components that Windows cannot represent are escaped as `~HH` bytes. Literal `~` is escaped as well, and decoding rejects noncanonical aliases, separators and parent traversal. Directory snapshots and identity maps have resource limits. Long escaped names and platform-specific filename limits need additional compatibility coverage.

Guest metadata, names and contents remain untrusted even when the transport identifies the VM. The host must not use them as host backing paths, commands, DLL names, security principals or alternate UNC targets. Guest symlinks must not become host reparse points. The filesystem worker must not inherit unnecessary VM-management privileges. Host broker IPC must authorize the Windows caller before resolving a runtime or launching a mount; a claimed SID in a command line is not an authorization mechanism.

The Windows frontend build enables stack-cookie checks, Control Flow Guard, ASLR and DEP, restricts implicit dependency loading to System32, and marks x64 binaries CET-compatible. Actual CET enforcement depends on the host hardware and OS. These compiler and loader protections supplement process privilege separation; they do not establish a VM security boundary on their own.

## Validation

For transport diagnosis, `--trace-protocol` prints initialization stages and at most 10,000 request/response header records (message type, tag and frame length). It does not print guest names, paths or payloads and is disabled by default. The frontend's `--busy-event` reports a refused stop while file handles remain open; it is not a mount-readiness event. Integration tests must probe a known synthetic file with an independent timeout instead of waiting on the busy event.

Keep protocol, rooted-filesystem, native WinFSP, per-user authorization, VM identity/lifecycle and real guest transport tests separate. Test readonly enforcement at both ends, path aliases and traversal, directory continuation, random I/O and hashes, rename/delete, disconnect/unmount, cross-session handles and runtime replacement. Store machine-specific logs outside the repository. A loopback server test does not establish Hyper-V socket or guest-service behavior.

## Local RPC connection adapter

The Windows frontend also accepts `--broker-endpoint ENDPOINT` with `--guest`.
This entry point is preparation for the managed broker, not a working replacement
for Launcher registration. It pins the local RPC server to LocalSystem, requires
an unelevated restricted decoder token before loading WinFsp, requires a private
volume alias, and rejects `--all-users`. Read-only mode requires port 27458;
explicit write mode requires 27459. It never falls back to a direct connection.
The managed runtime server and restricted worker launch are not yet integrated.
Do not use an ordinary user RPC test server as a production broker.

`GuestFilesystemRpc.idl` uses Windows MIDL-generated NDR stubs over authenticated
`ncalrpc`. The ACF enables asynchronous RPC. Each call waits on a completion
event and uses abortive `RpcAsyncCancelCall` on its deadline, then consumes the
completion notification before releasing call buffers. The ordinary
`RPC_C_OPT_CALL_TIMEOUT` option is [ignored for local RPC](https://learn.microsoft.com/en-us/windows/win32/api/rpcdce/nf-rpcdce-rpcbindingsetoption).
Query, acquire and release carry fixed control structures; file data
continues over the connected Hyper-V socket. `BuildWindowsPlan9.ps1` generates
and links the RPC adapter automatically. `BuildGuestFilesystemRpc.ps1` can also
build the standalone x64 or ARM64 control library without a WinFsp SDK.

The adapter checks runtime identity, readiness, approval revision, alias and
access mode before acquisition, and checks them again after importing the
socket. It imports only an AF_HYPERV stream ticket, checks the actual socket
peer VM and selected service GUID, and releases its lease on
unmount or initialization failure. It does not reconnect automatically. The
broker must independently authorize the actual RPC caller, validate the known
restricted child, constrain the selected guest endpoint and revoke connections
when approval or runtime identity changes. Client checks do not replace those
server responsibilities.

`GuestFilesystemRpcPeer.h` obtains the caller PID from Windows RPC, pins that
process, and matches the RPC subject to its primary-token user. Its restricted
token validator requires the intended restriction set, deny-only VM management
groups and removal of unnecessary privileges. This helper does not establish
image trust, process mitigations, protected child ownership or complete sandbox
isolation by itself. Those remain integration requirements.

`SocketTransferTests.ps1` checks ownership, rejected tickets and real restricted
tokens. `GuestFilesystemRpcIntegration.Tests.ps1` exercises local RPC and a
connected loopback TCP socket across processes. Neither suite proves connected
Hyper-V socket transfer, LocalSystem deployment, WinFsp operation under the
restricted token, or the full authorized UNC namespace.

## Restricted decoder construction

The security adapters separate the authorized Launcher bootstrap from its guest
protocol decoder. `GuestFilesystemDecoderToken.h` constructs a restricted primary
token from an authenticated, unelevated user primary token. Its restricting SIDs
are Users, Everyone and a unique group derived using Windows
`DeriveCapabilitySidsFromName`. It uses the NT-authority group SID. Local API
checks found that adding the AppAuthority capability SID instead fails with
error 87. The broker validator requires the particular child's retained derived
group, rather than discovering and accepting any caller-supplied restriction.

Administrators and Hyper-V Administrators are deny-only, and privileges other
than Traverse are removed. The token object grants its decoder restriction only
query access. A new primary token is created with the protected object DACL at
duplication time; the authenticated source token needs query/duplicate access,
not WRITE_DAC, and its ACL is not changed. Client startup can recognize its own
restriction; this does not replace the broker's exact-child authorization.

`GuestFilesystemDecoderDesktop.h` supplies fixed descriptors for the window
station, desktop, process, thread, control events and resource job. They have a
SYSTEM owner and protected ACLs for SYSTEM and the exact user/restriction pair,
with no broad Users/Everyone ACEs. The desktop creator accepts only a dedicated,
single-threaded SYSTEM helper in Session 0 without impersonation. It creates new
objects and restores its own prior window station before returning. It does not
change ACLs on existing interactive objects. A restoration failure requires
exiting that dedicated setup helper.

`GuestFilesystemDecoderProcess.h` retains the protected installed helper image,
token and private desktop. It creates a suspended child using
`CreateProcessAsUserW`, no inherited handles, the authenticated Launcher
bootstrap as parent, an atomically assigned resource job and process
mitigations. The broker must record the real child before resuming it. The job
permits one process, kills on close, and applies a caller-selectable memory
budget (512 MiB by default, at least 64 MiB). The minimal environment does not
inherit the SYSTEM helper's environment. Input must be the actual Session 0
Launcher bootstrap, not an interactive-session substitute. Stopping requests
job termination; a preallocated Windows threadpool wait retains desktop, token
and image ownership until the process is actually signaled, without blocking a
destructor indefinitely. Before connection handoff, `Authorize` checks the actual
RPC caller against the retained child's PID, creation time, user, restriction,
resource job and child/dynamic-code mitigations. Stopping prevents further
authorization. The broker must still validate current VM policy and serialize
ownership teardown against active manager calls.

These constructors are not yet wired into a deployed broker. Local tests cover
token/object access checks, including denial of implicit owner ACL mutation,
and parent-job inheritance with handle inheritance disabled. SYSTEM/Session 0
cross-token launch, actual WinFsp initialization on the private desktop, broader
network-credential isolation, Win32k lockdown and an authorized guest mount
remain separate deployment gates. They must not be inferred from header
compilation or ordinary-token rejection tests.

## Broker server and session composition

`GuestFilesystemRpcServer` hosts the generated asynchronous interface using
Windows RPC automatic listening. It registers only local, authenticated calls,
disables security-callback caching, caps concurrent calls and incoming messages,
and constructs an exact endpoint/interface ACL for SYSTEM, the selected user
and this decoder restriction. It inspects the OS caller on every operation.
Manager callbacks must independently authorize that caller, remain bounded and
roll back any allocation when throwing. Failed asynchronous acquire replies call
`Abandon` on the issued lease. Shutdown unregisters this interface rather than
stopping unrelated process RPC listeners. Use one manager in a dedicated helper;
endpoint ACLs alone are not operation authorization.

`GuestFilesystemRpcBroker` implements the connection manager for a retained
`DecoderProcess`. It binds the initial approval revision, access mode, alias and
complete runtime epoch. It rereads authoritative protected state before and
after connecting to the fixed AF_HYPERV read-only or write endpoint, validates
the actual peer and authenticates the particular child before exporting a
socket. A session issues only one connection and does not reconnect silently.
The caller must drive `Tick` on policy/owner-change signals and a bounded
fallback timer. Revocation immediately shuts down the shared connection and
requests termination of only that decoder.

The broker retains its original socket and Winsock lifetime until the decoder
exits. This avoids closing it while a receiver can race changes to shared socket
options such as SO_LINGER. A normal release permits the unmounting process to
exit cleanly; the driven retirement deadline is five seconds. Failed replies
and policy/owner changes instead retire forcibly. The privileged manager does
not decode guest paths or 9P file messages.

`GuestFilesystemBrokerSession` composes token, private desktop, control events,
suspended decoder, broker and RPC server. Construction keeps the child
suspended. Its one-shot `Run` establishes the observation loop and startup budget
before resuming the known child. It watches bootstrap/child exit, initialization,
busy-unmount notifications and auto-reset policy wakeups. After revocation it
removes permanently signaled owner/policy notifications while waiting for child
exit. The default startup budget is
30 seconds. RequestStop uses the existing client unmount event; Busy reports a
refused unmount while handles remain open. Control code must honor that result
before requesting a forced Launcher stop. Brokered native UNC targets require
`*`; an explicit drive letter is rejected instead of silently ignored. Legacy
mounts can select an unused drive letter. Arbitrary host directory mount targets
are not accepted by the brokered path.

The brokered decoder uses the official WinFsp NET filesystem API with the
approved per-VM UNC prefix. It starts the filesystem dispatcher without calling
`FspFileSystemSetMountPoint`; it does not request a drive letter through the
Launcher's general device-mapping pipe. Direct/legacy mounts retain their FUSE
backend. Optional desktop drive mapping requires a separate session operation.

The frontend's `--ready-event NAME` is an **initialization notification**. It is
signaled after 9P setup and native dispatcher startup (or FUSE initialization for
legacy mounts). It does not prove that a client can access the Windows namespace.
A frontend must separately verify UNC visibility before displaying a mounted
state. Legacy loopback tests alone do not validate the brokered native backend;
real guest read/write, read-only denial, busy shutdown and revocation have
separate validation gates.

The decoder token's default object DACL grants full access only to SYSTEM, its
user and its own derived restriction. The token object's capability ACE remains
query-only. Tests verify unnamed event creation and exact access to precreated
control objects. On the tested host the unnamed event did not materialize a
DACL; its creation alone is not an ACL-isolation assertion. Named controls use
explicit descriptors. Creating arbitrary new names in the shared Local namespace is
not required or enabled; it remains denied. These checks do not establish that
every WinFsp runtime dependency works under the restricted token.

The server library has real ncalrpc and cross-process loopback socket tests.
Session composition has compilation, token/object tests and static review.
Native executable entries connect Launcher bootstrap identity, protected catalog
policy and BrokerSession in source. SYSTEM/session-zero and live Hyper-V socket
deployment still require end-to-end validation. Restricted WinFsp startup,
revocation lifecycle, application provisioning and the authorized `\\vm$\`
inventory remain integration requirements.

## Reused platform interfaces and protected metadata

The hosted mount uses WinFsp's Launcher API for process lifecycle rather than
implementing its named-pipe wire protocol. The planned caller bootstrap and
SYSTEM broker require separate registered classes: `RunAs .` preserves the
caller's identity in the Launcher service session, while `RunAs LocalSystem`
starts the broker. Instance names are not automatically command-line arguments;
fixed registered command templates must pass each required argument explicitly.
Launcher start acknowledges process creation, not mount readiness. Launcher stop
can return before exit, and its JobControl option does not replace independent
job membership verification. Authorization, readiness and retained process
identity remain NanaBox responsibilities.

Native runtime control now has a standalone client translation unit, independent
of HCS and the settings UI. It preserves the existing framed protocol and pins
an expected owner PID and creation time before sending requests. The broker can
reuse this client instead of reproducing runtime worker control.

`RuntimeStorageTrust.h` shares the runtime service's existing owner, ACL,
reparse-point and hard-link checks with headless consumers. Protected metadata
is read through the same validated file handle, with an explicit size bound;
callers retain the protected ancestor directory handles. Reads preserve the
original bytes, including a UTF-8 BOM, for compatibility with catalog compare
and replace writes. The service limits its marker to 64 KiB and catalog to
16 MiB. These shared primitives do not yet constitute a deployed broker entry
point or an authorized mounted filesystem.

References: [WinFsp service architecture](https://winfsp.dev/doc/WinFsp-Service-Architecture/)
and [Launcher API](https://winfsp.dev/doc/WinFsp-API-launch.h/).

## Native approval and live runtime binding

`ReadRuntimeGuestFilesystemState` is a privileged native API for a broker with
an independently authenticated primary user token. It obtains the caller SID
from Windows, requires that exact account in protected approval, and never
accepts a caller SID from guest messages or VM preferences. It validates the
service registration, existing catalog, unique managed GUID, exact protected
configuration snapshot, installed worker image and matching VM name. A missing
catalog is rejected without initialization. Worker access uses query and
synchronize rights only; this read API does not request process termination.

The API derives the owner PID and creation time from a retained live process
handle, queries Status through the owner-pinned client, then performs a final Status query requiring the same full runtime epoch.
Only after that query does it reread and compare protected approval and
configuration identity, rejecting revocation during the final status call. Paused,
stopping, restart-pending, special partition IDs and changed approvals are
rejected. `BindGuestFilesystemRuntime` returns only the runtime tuple, approval
revision, ready flag, access mode and alias, without configuration paths or
account inventories. Account authorization happens before snapshot/runtime I/O.
Catalog locking and HCS status are separate operations, so this is not an atomic
transaction with future worker or approval changes. The broker must continue
checking authoritative state and revoke an old session when it changes.

The native `--guest-broker-host` entry now uses these APIs for its initial
approval and BrokerSession authoritative reader. Synthetic mapper tests and
static reader review do not prove a deployed SYSTEM broker, a live guest mount,
or the runtime behavior of catalog/SCM races.

## Hosted Launcher profile lifecycle

`GuestProfiles::PrepareHosted` describes a separate Bootstrap/Host pair for one
explicit Windows account. Its profile GUID is distinct from the managed VM GUID.
The bootstrap runs as the Launcher caller (`RunAs .`); the host runs as
`LocalSystem`. Bootstrap grants its account start/stop/query, while Host grants
that account start only. Each account needs its own pair because Launcher ACLs
apply to classes, not individual instance owners. The host must independently
authenticate its bootstrap before using the native approval reader. A Launcher
start ACL alone does not authorize guest file access.

Fixed managed identity, runtime store, service and owner SID are registered
literals. Only mount, bootstrap rendezvous and explicit instance arguments use
WinFsp substitutions. Literal percent signs are escaped; substituted arguments
are left for the SDK to quote. The instance name is also passed explicitly
because Launcher does not add it to the child command automatically.

`RegisterHosted` pins both protected helper images (which may be distinct
Bootstrap and Host executables), requires administrator access and
refuses existing or foreign records. It creates protected owner-tagged keys,
stages both full records with start disabled, reads them back through the
SDK's `FspLaunchRegGetRecord`, and checks all required fields before publication.
Final record sizes include the final ACL and must fit the supported SDK's
2 KiB string buffer. Bootstrap is published before the privileged Host. Failure
attempts to close both owned gates even if one close fails; failures are reported.
Incomplete keys that cannot initialize their owner marker are removed before an
executable is installed. Cleanup failures need administrative recovery.

Retirement closes both gates before checking idle. `RetireHostedPart` can
recover a single owned half-pair without changing a foreign key occupying the
other role. A missing or different owner marker never authorizes deletion.
Neither operation stops unrelated filesystems. These operations are not an
atomic registry transaction, and changing registry ACLs does not revoke the
cached ACL of an already running Launcher instance.

The official Launcher's fixed-size `GetNameList` response can silently truncate
a nonempty inventory. Therefore an absent class in such a response is not idle
proof: retirement requiring idle is refused while the global Launcher inventory
is nonempty. This conservative restriction also applies to direct-profile
retirement. New registrations use new protected class keys and can coexist with
other active classes; this lifecycle deletes keys only after proving idle.
Manual registry deletion outside this lifecycle is not supported. Records remain disabled when idle cannot be established;
stop relevant mounts and retry only after the inventory is empty. Do not infer
that all mounts have exited from an unlisted class. See the official
[Launcher implementation](https://github.com/winfsp/winfsp/blob/master/src/launcher/launcher.c)
and [registry record API implementation](https://github.com/winfsp/winfsp/blob/master/src/dll/launch.c).

The helper exposes hosted registration/start/stop/retirement commands for setup
and integration. Application provisioning and a settings picker remain pending.
The Bootstrap/Host entries and authenticated BrokerSession path exist in source;
privileged deployment and end-to-end validation are not established by pure
preparation tests.

## Hosted executable entries

The console helper's `--guest-bootstrap` entry requires its actual unelevated
user identity, session zero, Launcher job ownership and protected registered
image. NanaBox dispatches `--guest-broker-host` before App/XAML initialization
and requires SYSTEM/session zero and its protected registered image. The Host
gets its bootstrap PID from Windows, retains the actual process and primary
token, and checks session, user SID and image.

The user bootstrap validates the protected Host registration and its
`LocalSystem` role, but does not open the privileged runtime installation files.
The SYSTEM Host pins its own executable and the adjacent desktop holder.
Runtime catalog and executable directories retain their Administrators/SYSTEM
ACLs; guest filesystem access does not grant users directory read permissions.
The bootstrap authenticates its rendezvous through Windows' SYSTEM pipe owner
and server session, rather than requesting the SYSTEM process's primary token.

A fixed one-byte marker is read before `ImpersonateNamedPipeClient`, because
that API authenticates the last message read. The subject SID must match the
process SID, followed by `RevertToSelf` before isolation setup. No claimed PID,
user identity, guest path or guest file data is accepted over that pipe. See
[Microsoft's impersonation contract](https://learn.microsoft.com/en-us/windows/win32/api/namedpipeapi/nf-namedpipeapi-impersonatenamedpipeclient).

`BrokerSession::PrepareIsolation` creates an opaque token/desktop pair. The
hosted entry pins the adjacent protected `NanaBox.DesktopHost.exe` and uses it
to create the private window station and desktop. The main broker never changes
its own process window station. The small SYSTEM/session-zero helper checks for
one actual thread before switching its own station, restores its previous
station and thread desktop, then holds the new objects until the decoder lifetime ends. The same
pair is moved into the session after authorization. An already queued
cancellation never resumes the child and reports success only after its actual
exit.

The setup request uses a fixed-size inherited section and three explicit control
handles: ready, stop, and a synchronize-only handle to the actual broker process.
Only these four handles appear in the child inheritance list. The section
contains host-created descriptors and a random new station name, never a guest
request. The helper is assigned atomically to a one-process job with kill on
close and no breakaway permission. It does not initialize XAML, COM, RPC or WinFsp.
Setup waits are bounded and observe cancellation. Unexpected helper exit denies
new decoder authorization and revokes the session. The helper image remains
pinned for that lifetime. Service installation deploys it beside the protected
NanaBox executable; incomplete packages are refused.

The creator starts with an explicitly empty desktop name and a protected
working directory. It does not inherit the broker's USER desktop association
or an interactive desktop handle. Windows chooses the noninteractive logon
session's initial station before the helper creates its private objects; see
[desktop selection](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessasuserw)
and [window-station connection rules](https://learn.microsoft.com/en-us/windows/win32/winstation/process-connection-to-a-window-station).

The trusted desktop holder does not use the process-creation child-policy
attribute: a SYSTEM/session-zero probe on Windows 10 reached its entry point
with the explicit handle list and single-process job, but failed during DLL
initialization with `STATUS_DLL_INIT_FAILED` when that attribute alone was
added. The holder still receives only SYSTEM-created descriptors and control
handles, never guest file traffic. The restricted filesystem decoder is a
separate security boundary and retains its child-process mitigation; this
holder-specific launch change does not relax decoder authorization checks.

The decoder also avoids that failing creation attribute. It is atomically
assigned to a non-breakaway, one-process memory-limited job while suspended.
At its first brokered frontend entry, before guest input, WinFsp loading or any
socket request, it calls `SetProcessMitigationPolicy(ProcessChildProcessPolicy)`
and verifies `NoChildProcessCreation` with secure-process overrides disabled.
Failure exits without a guest connection. Broker authorization independently
rechecks this policy, dynamic-code protection and the exact job resource limits.
A session-zero restricted-token probe without a one-process job verified that
an ordinary child reached its entry before the setter, while a second creation
after the setter failed with `ERROR_CHILD_PROCESS_BLOCKED`. This isolates the
policy from the job limit; it does not prove the complete guest mount path.

The SYSTEM setup thread is not left on the decoder's desktop. Both station and
thread associations are restored before success is signaled; restoration failure
fails setup. This accounts for [CreateDesktop's thread association](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-createdesktopw),
rather than assuming that restoring the process window station restores both.

The Host creates SYSTEM-owned Initialized, Busy and Completed events. Users have
only synchronize/read-control rights to those results and can modify only their
own Stop request. Opening controls validates owner and user access masks.
Initialization comes from internal decoder initialization; Completed follows
confirmed clean exit. The connected pipe stays open for the Host lifetime;
the bootstrap observes EOF and the protected completion event. Initialization
still requires a separate drive/UNC visibility check.

The native reader observes store changes, acknowledging the notification before
rereading policy. A change during the read retains a wakeup; bounded fallback
checks continue even without notifications. A wakeup never proves permission.
Catalog mutation, HCS epoch changes and socket export are not one atomic
transaction; changes revoke an old session rather than silently rebinding it.

Normal `--hosted-stop` requests unmount without forced Launcher stop. Open files
return ERROR_BUSY; a bounded wait returns ERROR_TIMEOUT; startup cancellation
can return ERROR_IO_PENDING. Busy/timeout do not mean the mount has exited.
`--hosted-start` acknowledges process creation, not initialization. Registration
requires an administrator and protected local executables. These backend
commands do not replace application settings or install a Guest Tool in a VM.

The management frontend can request `NanaBox.exe --guest-files-desktop-start
PROFILE_GUID INSTANCE_GUID MOUNTPOINT`. This delegates the fixed
`--hosted-start` command to the existing unelevated Explorer desktop through
the [Windows Shell automation API](https://learn.microsoft.com/en-us/windows/win32/shell/samples-execinexplorer).
The desktop must belong to the same Windows account and session. The registered
frontend image is pinned before dispatch; an impersonating caller, another
account's desktop, an elevated shell or a missing desktop is refused. There is
no elevated launch fallback or stored credential. The automation code belongs
to the management application, not the restricted filesystem decoder; its Shell
and USER dependencies are not added to the decoder's startup imports.
Shell dispatch success does not confirm that the
normal-user process started or that a volume initialized; status and actual
namespace access remain separate checks. This command provides the launch
boundary for management integration, not a complete mount management UI.

`--hosted-status PROFILE_GUID INSTANCE_GUID` returns a single JSON document on
standard output. `Phase` is `NotRunning`, `Starting`, `Initialized`, or
`Completed`. The same unelevated Windows account must query its registered
profile. `InstancePresent` comes from the official Launcher API; `Initialized`
and `Completed` sample protected SYSTEM-owned result events. The query never
waits on or consumes Stop/Busy notifications. Missing startup events mean
`Starting`; an invalid event owner or ACL is an error. A Launcher instance that
disappears during the query reports `NotRunning`. This advisory snapshot does
not bind a runtime epoch, enumerate a mount path, or prove filesystem access.

The confined volume descriptor has explicit SYSTEM owner and primary group,
with a DACL containing SYSTEM, the actual user and the exact decoder restriction.
The owner/group fields are required by Windows `AccessCheck`; a DACL-only
descriptor can pass `IsValidSecurityDescriptor` and still fail access checks with
error 1338. Tests pass the generated descriptor directly without injecting missing
trustees. SYSTEM ownership avoids granting the user implicit owner rights.
Both restricted-token access checks must succeed. A
user-only ACL denies the decoder; broad Users/Everyone rights would admit other
restrictions. Read-only/read-write AccessCheck tests cover the original user,
matching decoder and a different capability. This does not prove real WinFsp
driver behavior under that token.

Native builds generate the asynchronous RPC server stub in each platform's
intermediate directory and compile it with the project CRT. Generated code and
private installation data are not committed. SYSTEM-positive startup, real
guest mounts, recovery, packaging and the full `\\vm$\` inventory remain gates.

The previous full-broker SYSTEM/session-zero probe retained three threads for
the entire 45-second wait and correctly failed the single-thread desktop guard
with ERROR_BUSY. The dedicated desktop-holder implementation replaces that
process-wide switch; its actual SYSTEM startup and lifecycle validation remain
pending. Hosted mounts are not deployment-ready until those gates pass. The
guard must not be weakened or classified as an unsupported-OS feature.

The headless Host writes a fixed startup-stage name and numeric error code to
standard error when it fails. It does not log account identifiers, VM names,
paths or guest input. A Launcher start acknowledgement and the process exit
code alone should not be interpreted as successful initialization; capture the
stage output when diagnosing an installation.

Brokered decoder startup preserves native RPC, Winsock and hosted-control error
codes instead of replacing them with exit code 1. Other failures return a fixed
`0xE147000N` startup phase: 2 argument parsing, 3 token validation, 4 WinFsp
loading, 5 transport setup, 6 9P attach, 7 root metadata/options, 8 filesystem
loop and 9 filesystem initialization. These codes contain no paths, identities
or guest bytes. Successful background authorization polls restore the host's
previous stage, so a later decoder failure is not mislabeled as status conversion.

The SYSTEM filesystem host also writes a failed stage, numeric error code and
process ID to the local Application event log under source
`NanaBox.GuestFilesystem`, event 1001. Launcher startup can otherwise discard
standard error. These diagnostics contain no profile, account, alias, filesystem
path or guest text and are not authorization evidence. Inspect the event's
insertion strings when a message resource is unavailable; a friendly Event Viewer
message resource remains a packaging requirement. A successful Launcher start
only acknowledges process creation and does not establish initialization or UNC
access.

WinFsp startup also uses a dedicated, fixed restricting capability derived by
Windows. The decoder retains Users, Everyone and its unique per-process
restriction, with this fourth restriction added for service startup. Protected
host setup grants the fixed capability only SCM connect and query/start rights
on the installed WinFsp filesystem driver selected by the pinned runtime's
side-by-side identity. It does not grant service enumeration, configuration,
stop, ACL modification or filesystem-device permissions to the decoder.

The registered runtime loader supports WinFsp's official side-by-side layout,
where the installation's `bin` directory is a junction into
`SxS/sxs.<identity>/bin`. It resolves the opened DLL handle to a direct local path,
accepts only the legacy location or that bounded layout within the same registered
installation, and pins the direct DLL and its ancestors with the existing strict
owner, ACL, hard-link and no-reparse checks. Leaf reparse points, targets outside
the installation and unexpected layouts are rejected. This does not enable
arbitrary junctions for helper executables or other guest-selected paths.

The driver must be queried and started through SCM even when it is already
running; starting it in advance does not eliminate this access check. The
normal account access check remains required alongside the restricting-SID
check. Guest volume, private desktop, broker and token-object permissions retain
the unique decoder capability. The shared startup capability is explicitly
excluded when constructing the guest volume ACL. This source change requires
matching host/frontend binaries and separate restricted-token mount validation;
successful compilation alone is insufficient. Host-support removal must revoke
only its exact capability ACEs and preserve unrelated policy changes.
