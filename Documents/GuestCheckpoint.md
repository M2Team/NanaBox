# Guest production-checkpoint quiescing

This work is separate from guest filesystem export. Enabling file exchange or
guest root export does not grant filesystem-freeze capability.

The Linux native GuestTool has an explicit `--allow-checkpoint-quiesce` opt-in.
`InstallLinuxGuest.sh` accepts the same option **inside the guest** and adjusts
only that guest integration service. It grants the guest service `CAP_SYS_ADMIN`
and permits it to observe the real writable mount namespace. Its default remains
disabled. Windows uses an optional dedicated guest VSS service, built with
`BuildWindowsGuestCheckpointVss.ps1` and installed **inside the guest** with
`InstallWindowsGuestCheckpoint.ps1`. Its out-of-process COM provider uses the
Microsoft software-provider interfaces and its requester uses
`IVssBackupComponents`. During `CommitSnapshots`, the provider signals a protected
SYSTEM-only rendezvous and holds the actual VSS flush-and-hold window for at most
8 seconds. It exposes no guest shadow-volume device: the host owns the external
VM disk checkpoint. Provider snapshot identifiers are private to its own request;
it does not claim another provider's snapshots. A private SYSTEM request gate
prevents selection as a default provider for unrelated backups. This source has
not yet passed its Windows production integration gates.

The existing host-parent-only GuestTool resource protocol adds `Checkpoint`
`Query`, `Freeze`, `Status` and `Thaw` operations. Freeze is bound to an exact runtime GUID
and a 256-bit operation nonce. The reply includes that binding, a separate random
lease token and its remaining lifetime. Thaw must match the same epoch, nonce and
token, even if a saved guest is subsequently resumed through a new HCS runtime
instance. Discovery metadata never constitutes freeze evidence.

Requests are constrained by `GuestCheckpointProtocol.schema.json`, and the
existing version-1 GuestTool envelope remains the only transport frame. Unknown
fields are rejected. `Query` takes empty settings; `Freeze` takes only canonical
lowercase nonzero `RuntimeEpoch` and a 64-character lowercase hexadecimal
`OperationNonce`; `Thaw` additionally requires the independently generated
64-character `Token`. Guest errors return `Success: false` and never a successful
freeze claim. The host validates the echoed epoch/nonce, freeze kind, boolean
confirmation, token length and integer remaining lease before proceeding.

The host transport budget is 4 seconds for capability queries. Linux freeze/thaw
uses a 12-second request budget; Windows freeze permits up to 75 seconds for VSS
preparation before its much shorter actual write-hold lease. The Linux guest
waits at most 10 seconds for the helper to confirm a full
freeze or thaw, while the helper's lease is at most 15 seconds from creation.
These are operation budgets, not a guarantee that Linux can cancel a blocked
filesystem ioctl. A timed-out helper remains independently responsible for thaw.
After a failed freeze, a later capability query exposes `RecoveryPending` and
`RecoveryConfirmed`; a fallback must not assume a failed request left the guest
thawed until recovery is explicitly confirmed. The runtime adapter re-queries
the active lease immediately before the HCS cut, applies a conservative remaining
budget, and attempts finally-style thaw. That source integration still requires
isolated failure and continuation validation.

The Linux provider enumerates `/proc/self/mountinfo` before freezing. It selects
all writable persistent local ext2/ext3/ext4, XFS, Btrfs and F2FS superblocks,
deduplicated by their kernel device identity. The writable root must be visible.
In-memory kernel mounts are excluded. Any other writable filesystem fails the
operation instead of claiming all disks were quiesced. Host shares, unusual mount
layouts and container filesystems therefore require a further coverage audit;
they are not silently omitted. Mount paths never become host paths or commands.

An independent forked supervisor performs the actual `FIFREEZE` and reverse
`FITHAW` ioctls. Before the first freeze it closes all inherited descriptors other
than the selected mounts and its two control pipes, including listeners, client
sockets and logging descriptors. The helper uses no file-based control, logging,
heap allocation or C++ locks while filesystems are frozen. It observes a 15-second
monotonic lease and parent pipe closure; service death therefore requests thaw.
Only successfully frozen filesystems are thawed. A pre-existing foreign freeze is
not accepted as this operation's success.

Linux `close_range` support is required to isolate inherited descriptors. A kernel
without it fails before the first freeze. A blocked freeze ioctl may exceed the
request budget; the host receives no success, the parent closes cancellation,
and the independent helper remains responsible for thaw after that syscall
finishes. It is not killed on timeout. Failed thaws are retried while retaining
mount descriptors. Unexpected helper death leaves recovery unconfirmed and
disables further freeze success claims for that service instance.

This is filesystem consistency, not application-writer consistency. The Windows
implementation uses a separate local SYSTEM VSS requester/provider pair; it does
not substitute service stopping for writer coordination. Native HCS capture,
runtime epoch replacement, failed/expired leases and crash recovery remain
separate validation gates. These operations must be validated only in explicitly
isolated disposable guests; no production guest freeze has been performed.

## Windows guest opt-in

`BuildWindowsGuestTool.ps1 -IncludeCheckpointProvider` also builds the native
guest VSS provider. In an isolated Windows guest, the explicit installer option
`InstallWindowsGuest.ps1 -EnableCheckpointQuiesce` registers that provider and
adds `--allow-checkpoint-quiesce` only to the integration service. An optional
`-CheckpointVssExecutable` selects the provider input. Both checkpoint options
are off by default, and the network service never accepts this permission.
The checkpoint sibling installer and its ancestors must be protected against
ordinary-user replacement before elevated setup invokes it.

Installation and COM registration do not freeze a volume or prove production
consistency. The real VSS freeze, writer status, exact epoch/nonce/lease, watchdog,
continuation and thaw remain isolated end-to-end validation gates. The host uses
a longer bounded Windows freeze request budget for VSS preparation; the provider
itself still holds writes only within its short independent timeout.

References: [Linux fsfreeze manual](https://man7.org/linux/man-pages/man8/fsfreeze.8.html),
[Microsoft checkpoint behavior](https://learn.microsoft.com/en-us/windows-server/virtualization/hyper-v/checkpoints),
[HCS save API](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcssavecomputesystem).
