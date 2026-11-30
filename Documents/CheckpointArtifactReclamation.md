# Native checkpoint artifact reclamation

Logical tree removal and physical storage reclamation are separate transactions.
The tree operation writes new standalone disks and publishes the new active and
restore-point configurations. It never merges into a parent that another branch
or an external child might still use. Reclamation subsequently removes only
NanaBox-created objects with a complete, current dependency proof.

## Ownership and reference protocol

The machine-protected artifact ledger has a fixed internal anchor below the
product's ProgramData checkpoint metadata. It is not stored in a guest share.
Each acknowledged creation records the native creator process identity, a
successful native creation acknowledgement, flushed contents, protected storage
scope, volume GUID, filesystem file ID and creation time. An existing pathname,
a VHD unique ID, a user-supplied path or a catalog entry alone does not grant
ownership. Imported disks and unacknowledged partial outputs remain retained.

Reference publication follows the lock order **VM ownership → global artifact
policy → checkpoint catalog**. Reclamation takes the global policy lock and
catalog witnesses without acquiring VM ownership in the reverse direction.
Long-running native copies have durable source-reference intents before their
first write; process exit does not release those references. Runtime leases
initially have no runtime epoch. A lease is activated only after querying the
actual HCS runtime ID, and live attachment extends its protected references
before the attachment. Runtime references are released only when the HCS owner
is proved absent. Process IDs alone do not prove that storage is unused.

The global census reads active configurations, saved checkpoint configurations,
guest/runtime/RAM state, pending journals, registered external consumers and
actual resolved VHD parent chains. Runtime service snapshots retain their
recorded working directories. Catalog and configuration read handles prevent
replacement during the proof; reference subsets of service metadata are checked
again immediately before disposition. A live owner without the matching
reference protocol, inaccessible metadata, an unknown journal, an unresolved
parent, a cycle, or an unverified external consumer makes the proof incomplete.

Directory exports record both their lexical scope and resolved volume path.
Exposure of an artifact outside the closed managed storage model retains that
object and its ancestors. Removing a share later does not prove that no external
child or copied reference remains. Unknown exposure is therefore not cleared by
a checkbox or an unmount notification.

"Complete" describes the protected owned scope, registered consumers,
cooperating reference publishers and their currently resolved physical chains.
It does not mean a scan has proved that no privileged third-party tool has
created another VHD child anywhere on the host. The closed managed scope denies
untrusted subjects permission to create or modify those references. Host
administrators and SYSTEM remain trusted host authorities. NanaBox attachment,
import and export paths must register references before exposing data; a foreign
ACE, hard link, unknown origin or external exposure remains a retention reason.

## Deletion transaction

Analysis returns a ledger revision, bounded candidates and retention reasons.
It does not authorize deletion. A request selects at most 64 opaque artifact
IDs from that result and supplies its expected ledger revision; the management
interface does not accept file paths as deletion authority.

For each artifact, the backend performs these steps under the same global policy
lock:

1. Rebuild the census and retain every nonselected or failed child and all its
   ancestors. Process selected files in child-before-parent order.
2. Publish a durable `PendingDelete` record containing an operation nonce and
   the exact creation/retirement identity proof.
3. Rebuild the census again after reservation. New reference registration rejects
   the reserved file identity.
4. Pin protected directories and open the original file by volume GUID and
   filesystem file ID, with exclusive sharing. Check its owner, protected ACL,
   single-link regular-file status, original creation time, final volume path,
   retirement write/change stamps and length.
5. Request ordinary handle-based disposition. Do not use a recursive delete,
   pathname delete, forced POSIX deletion or an in-place VHD merge.
6. Confirm that the original file ID is absent, then durably mark the tombstone
   `Deleted`. Retain the identity-bearing audit record.

A busy file, timeout, changed identity, moved original, offline volume or
incomplete proof leaves data and the deletion journal available for recovery.
Recovery can acknowledge an already-absent original without deleting anything.
If the original remains, recovery requires the exact protected intent and a new
full proof before another disposition attempt. A replacement file occupying an
old pathname is never selected by that pathname.

Each reclamation backend batch has a 30-second census budget and requires a
refreshed analysis after partial progress. Known VMMS observation and stopped
reference recovery are separate bounded stages; synchronous Windows calls do
not provide a cancellable HCS operation handle. Byte totals describe acknowledged
allocations and are estimates; filesystem free-space changes may differ.

Before global management analysis or reclamation, the frontend observes current
and snapshot disk bindings of registered VMMS VMs through the official Hyper-V
objects. Only chains that intersect owned native artifacts become persistent
external consumers; unrelated disks do not become artifact deletion candidates.
VMMS configuration/state directory scopes are sticky exposure records. If VMMS
is installed but stopped or cannot be queried, the management operation retains
files and reports the unavailable proof rather than starting that service.

NanaBox VMMS import, export, snapshot and storage-move paths publish their source
reference observations before mutation and recheck the selected VM's bindings
immediately before the operation. Import uses Microsoft's compatibility-report
object; the application does not decode `.vmcx` or invent snapshot dependencies.
An import or attachment that later fails still leaves exposure retained.

The recovery action also examines protected runtime reference leases. A lease
can be released only after opening its exact HCS kernel identity proves that
system absent. A reused/live identity, query failure or unknown creator work is
retained. PID death alone never releases creation/export references.

## Space and validation gates

Copy preflight accounts for source-chain payload, disk metadata and block
rounding, plus a safety margin. State-file copying uses the source's file length.
Insufficient available space must retain the operation in `WaitingForSpace`
before starting another output. A disk-full race during a native copy retains
the partial output and journal rather than deleting an unacknowledged file.

The artifact backend is connected to native creation, publication, runtime and
the checkpoint storage management dialog. Native copying acknowledges newly
created identities; successful tree publication closes their creation intents
and reconciles no-longer-referenced owned files. A failure in this later storage
maintenance step reports a pending warning and does not prevent an already
committed checkpoint's saved-RAM continuation. Source-level implementation is not evidence of
successful physical reclamation. Required validation includes isolated small
VHDX fixtures, retained external siblings, saved-RAM chains, low space, busy
handles, alias/path replacement and fault recovery around every durable phase.
Do not exercise these deletion/freeze paths against an existing guest or host
filesystem as an installation check.
