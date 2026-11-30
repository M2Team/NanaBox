# Native checkpoint tree removal

Native tree removal distinguishes a restore-point tree from the physical VHD
dependency graph. A catalog parent is not proof that a backing file has no
children in another VM, catalog or unopened branch.

Removing one selected checkpoint preserves its descendants and connects them
to the nearest surviving logical ancestor. Removing a selected subtree removes
all restore points beneath that selection. Both operations preserve the current
VM's disk contents. If its current logical parent is removed, the active VM is
attached to the nearest surviving logical ancestor, or the tree root. Removing
a restore point never implicitly restores an older disk or starts the VM.

The backend requires a stopped, released HCS runtime, its configuration owner
mutex, an exact protected catalog revision and the exact configuration content.
It creates standalone dynamic disks through the official virtual disk API's
`CreateVirtualDisk` source-copy path. It does not merge into an original parent.
Every surviving cold restore point and the cold active VM receive copied disk
bindings. Snapshot outputs can be shared only with other immutable snapshots;
the writable active VM has separate output files. Original source files and
external branches remain untouched.

A checkpoint containing saved RAM retains its original disk paths, saved
configuration, guest state and execution state. The active VM also keeps these
bindings when it has saved RAM. The operation records these retained execution
dependencies explicitly. Changing the logical tree does not imply that those
physical files can be removed or that their RAM state has been rebound to a
different disk chain. Physical passthrough disks need a separate dependency
model and are rejected before the operation journal is created.

The protected `RemoveGraph` journal precedes all target creation. Each output
has a unique intended filename, acknowledged identity and full resolved source
chain. Source and target chains are pinned against writes, deletion and ancestor
replacement during copying and publication. Recovery compares backing-file
identities, VHD identifiers, sizes and write/change stamps before reusing copied
outputs. A changed source or saved-state disk dependency stops recovery; it
does not silently combine outputs from different source revisions. A partial
unacknowledged target is retained and receives a new filename on retry.

After every copy is flushed and verified, the operation journals its next
configuration and catalog, conditionally publishes the configuration, and then
commits the catalog. The catalog's operation identifier distinguishes a commit
from an interrupted pre-commit transaction. Disk-full errors retain a
`WaitingForSpace` journal. The operation never deletes original, partial or
retired files while ownership and external dependencies are uncertain. Extra
space is required; removal does not promise immediate storage reclamation.

Source code and documentation do not establish successful guest restore or RAM
continuation. Validation must include arbitrary roots and internal nodes,
multi-level branches, active descendants, mixed RAM/cold checkpoints, external
children, output isolation, low space, interrupted copy/config/catalog phases,
and changed source identities. Use disposable fixtures and guests for those
checks. Legacy in-place deletion recovery remains refused.
