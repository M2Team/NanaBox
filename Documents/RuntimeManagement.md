# Native runtime control

NanaBox includes a native worker entry point that owns one VM independently of a connection window. Run it with an elevated token:

```text
NanaBox.exe --runtime-worker "C:\Virtual Machines\Example\Example.7b"
```

The worker resolves the configuration path before setting its working directory to the configuration's directory. Relative disk, share and state-file paths therefore retain the same meaning as in the connection window. The worker holds the runtime's VM mutex and owns its HCS handles, guest managers and HCN endpoints until the guest exits. A second owner cannot start the same VM.

Control requests also require elevation:

```text
NanaBox.exe --runtime-control "C:\Virtual Machines\Example\Example.7b" Status
NanaBox.exe --runtime-control "C:\Virtual Machines\Example\Example.7b" Pause
NanaBox.exe --runtime-control "C:\Virtual Machines\Example\Example.7b" Resume
NanaBox.exe --runtime-control "C:\Virtual Machines\Example\Example.7b" Shutdown
```

Supported operations are `Status`, `Pause`, `Resume`, `Shutdown`, `Restart`, `ForcePowerOff`, `ForceRestart`, `Save` and `Reload`. `Shutdown` and `Restart` request guest shutdown; they do not automatically force a guest that does not respond. Forced operations are separate explicit commands. `Save` uses the runtime's existing transactional save-and-stop implementation.

`Reload` reads the worker's fixed configuration file and applies supported live device changes through the same runtime code used by the connection window. It persists the actual resulting configuration, including partial-operation failures. Presentation properties are stored for connection frontends; the worker does not create an RDP client. `Status` includes the current runtime ID and SCSI controller identities and display names. It also returns a `NetworkAdapters` array with each adapter's index, endpoint ID, display name, network ID, last observed attachment state (`Connected`), assigned MAC address, effective MAC mode and `ExplicitMacAddressMode` flag. These are the runtime's observed device states, rather than a fresh physical-link probe. After a disconnect succeeds but saving the configuration fails, `Status` reports the detached state even though the unchanged configuration file may still request a connection. Use the adapter index from the same runtime inventory for `SetNetworkConnection`.

An optional fourth argument after the executable writes the structured response to a UTF-8 file:

```text
NanaBox.exe --runtime-control "C:\Virtual Machines\Example\Example.7b" Status "C:\Diagnostics\runtime-status.json"
```

Native callers can use `RequestRuntimeControl` for these operations and `SetNetworkConnection` with an adapter index and Boolean connection state. Requests cannot supply shell commands or replacement configuration paths.

The local named pipe has an explicit protected DACL permitting SYSTEM and administrators, rejects remote clients, and reserves its first instance before starting the VM. Clients check that the server runs with an elevated token. Messages use a bounded length-prefixed protocol, bounded nesting, cancellable overlapped I/O and acknowledgement before disconnect. Invalid messages and ordinary client disconnects leave the VM running. A listener failure retains the runtime and retries control registration rather than releasing its HCS handles.

## Machine runtime service

A separate native SCM supervisor is available through `ExecuteRuntimeServiceAction`, or the administrative file interface:

```text
NanaBox.exe --runtime-service-action "C:\Diagnostics\request.json" "C:\Diagnostics\response.json"
```

Request files use UTF-8 with a BOM, like NanaBox configuration files. Responses include `Success`; check it before using any other fields. The caller must be elevated. The worker entry point alone does not install a service.

Install uses this request:

```json
{"Action":"Install"}
```

The production service is `NanaBox.Runtime`. Its executable, approved configuration snapshots, catalog and worker logs are stored under the protected `%ProgramData%\NanaBox\Runtime` directory. The service runs as SYSTEM and starts automatically with Windows. Installation registers and starts the service. A later `Start` request also starts a stopped service when needed. Only administrators should register trusted VM configurations and storage. Registering a VM authorizes its configured host resources for use by the service.

The installation package must include `NanaBox.DesktopHost.exe` beside
`NanaBox.exe`. Setup copies and protects both in the versioned host directory.
The additional executable holds private desktop objects for optional guest
filesystem sessions; ordinary VM workers do not launch it.

Existing service storage is validated before use. Directories must have protected ACLs and an Administrators/SYSTEM owner; metadata and existing worker logs must also be owned by these principals and grant access only to them. Reparse points and hard-linked metadata are refused. Installation does not take ownership of an untrusted existing directory or repair its ACL to make its contents appear trusted. Use a new service directory or investigate the unexpected contents separately. Directory and metadata handles are held without delete sharing while they are validated and read. This storage gate does not replace runtime-pipe caller authorization or approved-configuration validation.

An existing SCM registration is checked before installation changes machine data. It must be an own-process LocalSystem service whose exact runtime command, service name, protected catalog and protected `Host-<GUID>` executable belong to this installation. A different service using the same name is refused, including during an installation race; the installer does not silently replace its binary path or account. Waking, removing, or queuing lifecycle and policy changes also verifies this identity before affecting the service or recording a pending operation.

Register a configuration with explicit lifecycle policy:

```json
{
  "Action":"Register",
  "ConfigurationPath":"C:\\Virtual Machines\\Example\\Example.7b",
  "Policy":{
    "StartAction":"StartIfRunning",
    "StartDelaySeconds":3,
    "StopAction":"Shutdown",
    "StopTimeoutSeconds":120,
    "ForceOnTimeout":false
  }
}
```

Registration returns an `Id`. Use that ID with `Start`, `Stop`, or `Policy`. `List` returns the registered machines, phase, worker process ID and, after readiness, HCS runtime ID. Configuration snapshots retain the source working directory so relative disk and share paths keep their original meaning. Re-registering a source updates lifecycle policy without replacing a live worker's approved configuration snapshot.

`StartAction` accepts `Nothing`, `Start`, or `StartIfRunning`. `StopAction` accepts `Shutdown`, `Save`, or `TurnOff`. Startup delay ranges from 0 to 86400 seconds; stop timeout ranges from 1 to 600 seconds. Defaults are `Nothing`, `Shutdown`, 0 seconds delay, 120 seconds timeout, and no forced fallback. Forced termination can require up to 30 additional seconds to confirm process exit.

The supervisor accepts SCM stop and preshutdown notifications. Each worker owns its VM independently of the supervisor process. On supervisor recovery, it verifies the control-pipe server process and protected executable before adopting the worker; an unavailable existing owner is retained and retried rather than replaced. The service's recovery policy restarts the supervisor after a failure.

`RemoveService` stops and unregisters the SCM service. It preserves the runtime directory and registered VM files. It fails if the configured stop actions have not completed; it does not silently terminate an unverified owner or delete VM disks.

### Guest filesystem approval metadata

The administrative API accepts `ApproveGuestFilesystemAccess` and `RevokeGuestFilesystemAccess` for a registered machine `Id`. Both require `ExpectedRevision`; use zero when `List` shows no `GuestFilesystemApproval`, otherwise use that record's `Revision`. Approval additionally takes an `Access` object with the same shape as the saved `GuestFilesystemAccess` preferences. Its `Enabled` value must be true. The account picker supplies user SIDs; the service resolves each selected SID again and requires an existing individual Windows user.

Both operations verify ownership of the SCM registration before editing the protected catalog. Approval also validates the existing protected configuration snapshot belonging to that registered machine. It does not replace disks, paths or other VM settings from request data, and it never promotes a user-writable source configuration implicitly. Each successful approval or revocation increments the protected revision; stale requests fail with `ERROR_REVISION_MISMATCH` without changing the record. Revision overflow is rejected. Revocation clears the approved access settings without resolving old accounts or reading the configuration snapshot, so missing or damaged configuration files do not prevent access revocation. A damaged old access payload can be replaced by a disabled record when its revision is still valid.

These operations currently persist approval metadata and return `Applied: false`. The authenticated socket broker, revocation of live connections and automatic mount lifecycle are not connected yet. An approval record is not proof that a user can browse or mount a guest filesystem. VM configuration preferences and the Windows guest service installation remain separate requirements.

Connection windows have not yet been migrated to this ownership model. Do not start the same machine through the connection window while its service worker is running. Service settings UI, frontend attachment, guest shutdown/save validation and host reboot validation remain separate integration work.

## Validation

### Direct Linux kernel boot

Expert `AdditionalHcsSettings` may supply `Chipset.LinuxKernelDirect` for a
Linux guest. It requires a nonempty `KernelFilePath`; `InitRdPath` and
`KernelCmdLine` follow the [HCS LinuxKernelDirect schema](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#linuxkerneldirect).
NanaBox omits its generated UEFI boot object for this mode and raises the
generated schema minor version to at least 2. Explicit UEFI settings and UEFI
secure boot are refused with direct boot. COM ports remain available, but the
kernel command line controls its console output. This expert configuration is
separate from ordinary UEFI guests and does not install a guest OS or kernel.

The native self-test exercises request validation, unexpected arguments, pipe identity, actual local IPC, server rejection of unknown commands and excessive nesting, and successful requests after invalid input. These tests use an in-process mock dispatcher and do not create a VM.

Hardware integration additionally needs a disposable HCS VM. Verify running, pause/resume, metadata reload, restart, power-off and process exit; confirm an unelevated client cannot access its pipe. A firmware-only VM can test ownership and HCS control, but guest shutdown and saved-state restoration require a booted guest. Verify those separately before relying on lifecycle automation.

### Runtime instance identity

Worker status includes `Generation` and `ProcessCreationTime` in addition to `RuntimeId` and `ProcessId`. `Generation` changes when the worker releases or creates its HCS instance; `ProcessCreationTime` is the Windows process creation FILETIME encoded as an unsigned integer. Consumers must compare the complete identity when binding a filesystem session or another long-lived guest connection. A VM name, runtime GUID or recycled PID alone does not prove that the same instance is still running. Validate the named-pipe server PID and its process creation time against the OS as well; do not trust identity fields received from an unauthenticated substitute pipe. These fields do not authorize access on their own.

Runtime requests can carry `ExpectedInstance`, an object containing exactly these four identity fields. `RuntimeInstanceFromStatus` copies and validates them from a previously authenticated status response. The native client checks the connected pipe's server PID and OS process creation time while retaining the process handle; the worker checks all four fields on its dispatch thread before performing the requested action. Stale identities return `ERROR_REVISION_MISMATCH` without executing the operation. Malformed or incomplete identities are rejected. Existing requests without this field retain their previous behavior, so consumers that require a fixed instance must explicitly include it. This request guard does not yet implement filesystem mount lifecycle supervision or account authorization.

The background supervisor uses this guard for worker mutations. `RequestRuntimeControlFromOwner` first binds even the initial status query to the actual named-pipe server PID and creation time obtained from its retained worker process handle. The supervisor compares the returned process identity again and sends the action with that exact `ExpectedInstance`. Discovery and the action share the operation's original deadline. A restart between discovery and dispatch therefore fails rather than applying an old action to the replacement instance.

## Native checkpoint management

The connection toolbar and NanaBox checkpoint card open the same native tree
manager. A direct connection uses an in-process queue on its runtime owner
thread. A service-managed configuration resolves its protected registration and
snapshot, retains the actual worker PID/creation identity, and forwards only the
fixed `NativeCheckpoint` operation with a strict `Request` subobject. Stopped
storage operations independently prove VM ownership and absence of live HCS;
they never launch a replacement VM to perform maintenance.

Checkpoint mutations require the exact catalog revision. The live worker
additionally requires `ExpectedInstance`. Creation uses real save/quiesce/
continuation handling; restore, current-leaf consolidation and recovery require
a released runtime. Control requests cannot select executables, storage paths,
guest quiescing claims or replacement runtime stores. The saved policy supplies
the permitted bulk-storage location and can disable creation.

`List` is a bounded management listing: at most 32 entries and approximately
48 KiB per page inside the existing 64 KiB control frame. It projects only tree
metadata, omits saved VM configurations/disk bindings, strips the policy's
storage path, and returns only the pending operation's identity/kind/phase.
`Offset`, optional `ExpectedRevision`, `NextOffset`, `Total` and `Complete`
describe pagination; a continuation requires its exact revision. A page's
`TimeoutMilliseconds` is an integer from 1 to 30000 and defaults to 5000.

The management client assembles at most 4096 entries under one 30-second read
budget, verifies progress and completeness, and rejects changed revision,
runtime instance, current parent, policy or pending-operation identity between
pages. It validates the complete tree before presenting it. Expired queued
owner reads are discarded; a read timeout does not create, stop or replace a VM.
Existing OS/metadata calls may still need to unwind after a caller stops waiting.
Mutation replies return the resulting revision and operation result, followed
by a fresh projected listing, rather than returning a full storage catalog.

Native checkpoint `Delete` requires `Id` and `ExpectedRevision` and accepts only
a Boolean `IncludeDescendants` (default false). False removes one restore point
and preserves its descendants; true removes the selected restore-point subtree.
The stopped backend preserves current active contents and journals safe new disk
copies under `RemoveGraph`. Saved RAM retains its original bindings, and original
files remain retained. `Recover` resumes this journal through the same owner
channel. See [native checkpoint tree removal](NativeCheckpointTreeRemoval.md)
for the physical dependency and storage-reclamation limits. The legacy
`DeleteCurrentLeaf` control remains available for existing clients.

Compilation and metadata-only checks do not establish disk-copy correctness,
RAM continuation, guest production consistency or crash recovery. These remain
separate isolated integration gates.
