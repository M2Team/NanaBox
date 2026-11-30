# HCS guest process management

The settings window's **Manage running guest processes** dialog uses Microsoft's
HCS process APIs. It binds to the selected running runtime, lists guest processes,
launches an executable with individual arguments and environment entries, and
retains an opaque session for input, output, signals, console resizing, process
termination, and host-handle release. No shell is inserted. A user can explicitly
choose a guest shell executable, subject to the guest's own permissions.

This feature requires a guest compute service compatible with the Microsoft HCS
guest protocol. Installing the NanaBox guest tool does not implement that
protocol. Export presence is not proof that a particular VM or guest supports
process execution. Unsupported hosts and guests return the official API failure;
there is no fallback to executing the command on the host or to a custom guest
execution protocol. Windows and Linux signal forms are selected from the actual
HCS runtime properties, rather than a caller-supplied operating-system flag.

The dialog can use a directly owned connection's serialized owner queue or a
registered runtime service worker. The service verifies its protected registration,
configuration identity and live worker before forwarding the fixed `GuestProcess`
command. Both the exact owner instance and nonzero runtime epoch are required.
Process work never starts, replaces, or cold-boots an unavailable VM. Stopped,
paused, changing, and stale runtimes reject requests.

## Process identity and operation completion

Only process handles created and retained by this runtime manager authorize
signals, resizing and termination. Selecting another PID from the guest inventory
permits a read-only observation, checked against its creation timestamp before
and after opening the process. This does not adopt that PID for mutation.

Launches include a nonce and canonical parameters. Retrying the same nonce returns
the original session; changing its parameters is rejected. Each runtime retains
up to 64 session records, including released records so old launch nonces cannot
start another process. Reopen a new runtime to clear its records. An accepted HCS
operation is distinguished from completion. Startup and control operations that
remain pending are retained and polled; another process control mutation is
rejected while the previous one is pending. An unknown PID is represented as
null, never synthesized. The operation wrapper uses the official notification,
context, ID/type, result, process-information, and resource-lifetime APIs. Native
callback data is bounded and is not published in management inventory. Closing
operation tracking does not claim to cancel the native operation.

## Streams and lifetime

Each stdout/stderr stream retains the most recent 64 KiB in memory, with absolute
byte offsets. Reads return at most 8 KiB per stream as canonical Base64 and report
when requested bytes were overwritten. The dialog displays the exact response,
including offsets and binary output. Input accepts at most 16 KiB per request and
64 KiB queued bytes. Its expected accepted offset prevents a retried send from
silently duplicating data. Accepted and actually written offsets are separate.
The dialog sends UTF-8 text; a newline must be entered explicitly.

Closing input drains queued bytes before closing the host pipe. Releasing a
session closes host handles and can deliver EOF to the guest process; it does not
invoke process termination. Closing the dialog leaves the manager in its runtime
owner, preserving ongoing processes and bounded output. VM exit releases the
manager before runtime resource retirement. A host I/O thread that cannot be
cancelled within its deadline retains only its own pipe state; further stream
creation is blocked until the owner is restarted. Threads and guest processes
are never forcibly killed as a cleanup fallback. Termination explicitly targets
only the retained guest process handle, never the compute system.

No command, environment, input or output is persisted by this feature. Applications
can still record information inside the guest; users should apply the guest's
ordinary credential and logging practices. No password field is provided.

## Validation boundary and remaining HCS workflows

This source slice requires the Native build and a key smoke check. Actual process
creation requires an explicitly isolated compatible guest; ordinary metadata
tests do not establish execution or console support. This feature is separate
from HCS namespace creation/enumeration, container/layer ownership and deployment,
and live migration, whose complete typed product workflows remain subsequent
work. Saved CPU requirements inspection is not a migration compatibility verdict.

Official references: [HcsCreateProcess](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcscreateprocess),
[process result and stream handles](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcswaitforoperationresultandprocessinfo),
[HcsOpenProcess](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsopenprocess),
[HCS process schemas](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#processparameters),
[operation notifications](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcscreateoperationwithnotifications),
and [Microsoft hcsshim process stream implementation](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/process.go).
