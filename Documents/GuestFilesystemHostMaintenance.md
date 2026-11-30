# Host support repair and removal

Host support maintenance is separate from per-VM authorization, ordinary
inventory and the runtime service's VM lifecycle. The administrative interface
accepts only `Repair` and `Uninstall`. It does not accept a program, arguments,
file path, runtime store, user SID, profile or VM identity supplied by the caller.
The existing production runtime service hosts the interface; no additional
persistent SYSTEM service is installed for maintenance.

The interface uses official MIDL-generated local RPC with Windows authentication
and packet privacy. Its server checks the kernel-reported local client process,
impersonates the RPC caller to retain its effective token, and compares that
token with the actual process's primary token. Both must be unrestricted,
elevated administrators outside an app container, with the same SID, logon
authentication identifier and session. The client's executable must be the
protected installed host image. The service reverts impersonation before
maintenance and retains the process, tokens and image guards for the operation.
The ordinary inventory interface keeps its existing ordinary-user policy; it
does not fall back to SYSTEM inventory or this administrative channel.

The frontend invokes a fixed maintenance CLI in the protected installed image
through Windows elevation. A missing/stopped runtime service requires its
explicit normal installation/start workflow. Maintenance does not silently
start a different service, select another runtime directory or create a SYSTEM
helper with caller-controlled arguments. A timed-out frontend does not forcibly
terminate an in-progress maintenance transaction or automatically retry it.

Repair restores the owned COM activation, sign-in registration, namespace
provider registration and fixed WinFsp startup capability. It preserves VM
approvals. A pending uninstall must be completed before reinstalling host
support; repair does not erase its journal.

Uninstall records each protected mapping in a root-protected maintenance
journal before withdrawing discovery. It verifies the profile's fixed command,
owner, installed image, managed identity, account and instance. As SYSTEM it
requests normal unmount through the existing protected stop/completion events.
Busy handles and timeouts retain the journal; they do not trigger a launcher
kill, forced unmount, event-ACL change or VM shutdown. Profile retirement follows
normal idle checks. Incomplete journal entries are never treated as authority
to stop an unrelated instance.

Unmapped hosted pairs left by an interrupted provisioning flow are inspected
through their protected fixed profile records. Their complete command must match
the installed production runtime, images, managed identity and account. Actual
instance tuples returned by the official WinFsp Launch inventory can receive the
same normal stop request. Absence from a possibly truncated inventory is never
an idle proof. The separate conservative idle check must still pass before
retirement; unknown installation provenance remains pending.

The fixed WinFsp startup capability is removed only after hosted profiles have
retired. Grants and removals share a protected global mutex with a short wait.
The mutex's owner and complete DACL are verified before use, so an ordinary
process cannot substitute its own pre-created lock. Maintenance reads the
current SCM/WinFsp filesystem-driver DACL and removes only an exact fixed
capability SID, exact owned access mask, ordinary allow ACE and zero ACE flags.
Other entries remain byte-for-byte; unexpected masks and deny entries are
retained and reported. This is never restoration of an installation-time DACL.
Installed and historical WinFsp service identities are enumerated through SCM,
validated as filesystem drivers and changed without stopping/deleting drivers.

After successful profile and policy cleanup, removal unregisters owned COM,
sign-in and namespace-provider entries. The runtime service, VM approvals, VM
data and installed binaries remain. Explorer or an existing session may retain
loaded binaries until sign-out; removal does not recursively erase the protected
installation folder. A later ordinary installation/provisioning flow can restore
host support using the retained approvals.

The source implementation requires separate compilation, authentication-negative
tests and owned synthetic lifecycle fixtures. A source-level interface or ACL
fixture is not proof of a complete real mount/unmount or cross-session flow.

References: [RPC call attributes](https://learn.microsoft.com/en-us/windows/win32/api/rpcasync/ns-rpcasync-rpc_call_attributes_v2_w),
[RPC impersonation](https://learn.microsoft.com/en-us/windows/win32/api/rpcdce/nf-rpcdce-rpcimpersonateclient),
[service enumeration](https://learn.microsoft.com/en-us/windows/win32/api/winsvc/nf-winsvc-enumservicesstatusexw),
[security-information updates](https://learn.microsoft.com/en-us/windows/win32/api/aclapi/nf-aclapi-setsecurityinfo).
