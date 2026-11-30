# Native checkpoint consolidation

Native checkpoint deletion refuses the former in-place parent merge.
A VM's catalog cannot establish that a parent has no children belonging to other
VMs or unopened branches. A failed or interrupted legacy deletion remains
blocked, with its original files and operation journal retained.

`CheckpointDiskConsolidation.h` supplies the replacement disk-copy primitive. It
uses the official `CreateVirtualDisk` version-2 `SourcePath` operation with no
parent path and no full physical allocation flag. It verifies the Microsoft
provider reports a dynamically expandable standalone disk (provider subtype 3),
then checks backing-file identity, virtual size, storage type and sector size.
The source chain, including every resolved parent, is held against writes and
deletion during the copy. Directory handles also exclude ancestor rename and
reject reparse traversal. An incompatible open fails rather than weakening this
source exclusion. The primitive never invokes MergeVirtualDisk, rewrites parent
locators or deletes source, parent, child or partial output files.

The primitive and `NativeCheckpointConsolidation.cpp` transaction are wired into
the coordinator and project, pending validation. The transaction keeps the stopped-VM
ownership and protected catalog revision gates, then:

1. Persist a distinct `Consolidate` operation containing the exact current leaf,
   source identities, original configuration and fresh output intents before
   creating any disk.
2. Copy each current virtual disk to a fresh standalone output and journal its
   verified output identity. Existing parents and external children stay intact.
3. Preserve the journal and partial outputs on insufficient space. A retry must
   use a new target for any copy without a durably confirmed completion identity;
   the presence of a valid-looking VHDX alone cannot establish a finished copy.
4. Persist the complete next configuration and next catalog before switching the
   active configuration. Remove only the selected current leaf restore point and
   move its current-parent relationship to the retained ancestor.
5. Publish the catalog through the existing revision/operation transaction and
   complete only the matching `LastOperationId`. After a crash, accept only the
   exact original or recorded next configuration and verify every output before
   completing a recorded switch.

This approach can retire a restore point without changing a shared original
parent. It does not promise immediate host-space reclamation: old backing files
must remain until a separate provenance and dependency proof permits explicit
cleanup. Application UI must describe that retention accurately.

The primitive and future transaction require isolated fixture compilation,
readback, external-branch preservation, disk-full and crash-boundary validation.
No VM, host disk or production guest operation is implied by this source change.

References: [CreateVirtualDisk](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/nf-virtdisk-createvirtualdisk),
[creation parameters](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ns-virtdisk-create_virtual_disk_parameters),
[disk information and provider subtypes](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ns-virtdisk-get_virtual_disk_info),
[creation flags](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ne-virtdisk-create_virtual_disk_flag).
