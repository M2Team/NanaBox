# HCS container storage layers

The layer manager uses the native ComputeStorage APIs, separately from virtual
machine SCSI disk attachment. Container layers are not VM checkpoints.

## Ownership and transactions

The administrative store lives in `ProgramData\NanaBox.HcsLayers`. It owns new,
randomly named directories and records volume/file identities. Existing folders
cannot be enrolled as deletable layers. Catalog access requires an elevated
administrator, private Administrators/SYSTEM ACLs, pinned local ancestors and an
exclusive process-held lock file. Catalog publication flushes a new file before
an atomic replacement. A crash leaves its existing reservation pending.

Antecedent layers retain their order and must be ready read-only layers. Parent
records precede children; duplicate IDs, cycles, deleted live dependencies and
unrecognized catalog versions are rejected. Consumer references prevent mutation.
Native calls start only after publishing a pending operation and unique operation
identity. Failed native calls are uncertain even if the HRESULT is explicit:
partial disk mutations are possible. An interrupted operation is not retried or
cleaned up automatically. Native destroy success also requires observed directory
absence before the catalog records deletion.

Import/export folders must be protected local folders outside the store. Export
requires an empty folder. Import pins all descendants, rejecting reparse points,
hard-linked files, foreign ACLs and sources exceeding the bounded entry count.
No recursive fallback deletion runs on failed imports or exports.

## Implementation status

The typed API adapter covers fourteen ComputeStorage exports and reports missing
exports individually. The current transaction backend implements read-only layer
import, writable layer initialization, export and owned layer destruction. It is
connected to the welcome page and host management dispatcher. Managed virtual
disk enrollment, legacy writable mount ownership, filter/overlay leases, explicit
uncertain-operation recovery, and container runtime attachment still need their
product workflows. These incomplete operations must not be presented as working
merely because an API export is available. No actual layer mutation has been
verified on the development host.

References:

- [Microsoft storage API overview](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/apioverview)
- [HcsImportLayer](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsimportlayer)
- [HcsDestroyLayer and its privileged deletion behavior](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsdestroylayer)
