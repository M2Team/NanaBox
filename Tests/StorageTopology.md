# SCSI topology validation

The HCS configuration stores SCSI controllers separately from devices. Each controller has a persistent `Id` and an optional display `Name`. Each device stores its `ControllerId` and `Location` (LUN, 0–63). A virtual machine can configure up to four controllers.

Legacy configurations without these fields use the original `NanaBox Scsi Controller` identifier. Their devices receive their original sequential locations when loaded. Saving persists the resolved addresses. Removing or reordering other devices then preserves the addresses of the remaining devices.

Topologies that cannot be represented by the legacy sequential layout are saved as configuration version 2. Older version-1-only readers reject them, preventing silent reassignment by older builds. The self-test verifies that legacy layouts retain version 1, fixed nonsequential layouts upgrade to version 2, and unknown future versions are rejected.

The storage settings navigation groups devices under their controllers. Controller and location selectors provide available choices; occupied locations are disabled. Controller identifiers are generated automatically. A controller must be empty before it can be removed. Changes to controllers or existing device addresses require shutting down the VM; display names can change independently.

The native `--self-test` covers legacy loading, address preservation after removal and reordering, independent controller LUN spaces, HCS attachment maps and resource paths, serialization round trips, and rejection of duplicate addresses, duplicate controller identifiers, missing controllers, invalid locations, excessive controller counts and full controllers. Live reconciliation tests verify that reusing a vacated address cannot disguise a disk move, rejected topology edits make no HCS calls, failed path updates retain the actual old path, and controller aliases use the original HCS identifier spelling. Native file-ID checks recognize hard links without reading disk contents.

Interactive regression checks use disposable configuration files:

1. Load a legacy configuration with three disks. Confirm controller 0 lists locations 0, 1 and 2.
2. Add a second controller, give it a display name, and add an empty optical drive at location 0.
3. Move the optical drive to an available location. Confirm occupied locations cannot be selected and the other disks keep their addresses.
4. Save and reopen the configuration. Confirm controller identities, names and device locations persist.
5. Remove one device. Confirm remaining devices are not renumbered.
6. Confirm a nonempty controller cannot be removed, and an empty controller can be removed.
7. Confirm the fifth controller cannot be added.
8. For a running disposable VM, confirm controller and existing device address changes are disabled. Disk-path updates and additions to existing controllers need a separate HCS integration test.

These checks do not validate guest device enumeration order, production disks, live disk attachment, or the host's HCS controller limits. Record those separately when performing hardware integration tests.
