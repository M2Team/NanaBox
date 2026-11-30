# Host CPU groups and network observations

CPU groups allocate a host processor pool shared by several VMs. They are
different from an individual VM's CPU count, reserve or weight. The typed backend
uses the official HCS service API to enumerate groups and processor topology,
create a new group, delete a selected group, or change its capacity, scheduling
priority and idle logical-processor reserve. Processor selection uses the HCS
topology's logical-processor indices rather than assuming that Windows processor
group masks or CPU set IDs have the same numbering.

Capacity uses the documented range 0–65536, where 65536 represents 100 percent.
Other property values are validated by the OS; unsupported host versions or
values are reported without generating a replacement JSON schema or silently
falling back to a different scheduler configuration. All modifications require
an unrestricted administrative caller. The application serializes its own host
CPU-group mutations and compares the selected group's fresh state with the
reviewed snapshot before calling HCS. Changes made concurrently by other trusted
host administration tools remain outside that application mutex.

Successful native modification and successful readback are distinct results.
The backend checks the resulting affinity, property value or absence, depending
on the operation. It never retries a mutation because a later observation failed.
The management interface requires refreshed review when the accepted result
cannot be verified. Binding a selected group into a saved native VM configuration
uses the documented processor `CpuGroup` object and its schema capability gate;
that creation option applies on a full VM startup.

The CPU group schema and service request structure follow Microsoft's
[HCS service sample](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/servicesample),
[schema reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference)
and [Hyper-V CPU group controls](https://learn.microsoft.com/en-us/windows-server/virtualization/hyper-v/manage/manage-hyper-v-cpugroups).
Property codes use the definitions published in Microsoft's
[HCS schema implementation](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/cpu_group_property.go).

## HCN observations

The network observation backend exposes fixed endpoint-address, endpoint-counter
and guest-port-reservation queries. It uses the selected endpoint GUID from the
existing resource inventory. The user does not provide an executable, arbitrary
native query JSON or credential. Port enumeration frees only its returned memory;
it does not release any reservation handle. Optional exports are loaded from the
Windows system directory and unavailable capabilities are reported individually.
These observations require administrative access and have no ordinary-inventory
SYSTEM fallback.

Dedicated guest network service callbacks feed a bounded epoch-bound inbox.
Native callbacks do not invoke an owner object, parse guest data, call HCN/HCS or
change networking. A relay wakes the owning runtime's serial queue once until
that queue drains the inbox, so pause/busy periods do not produce a tight loop.
Overflow requests a full resynchronization. Shutdown first stops dispatch to the
owner and joins the relay, then unregisters the native callback before closing
the service and module. An unverified unregister keeps the preallocated callback
context/module alive, rejects new registrations in that process, and requires
an owner restart; it never frees an OS-visible callback target speculatively.

The remaining HCS/HCN product coverage is tracked separately. Source integration
or export presence alone is not evidence that a particular host supports CPU
QoS, mirrored networking or a guest driver. Live network and scheduler changes
need their explicitly authorized isolated host/guest validation.

## Saved checkpoint processor requirements

The native checkpoint manager can inspect the runtime-state or saved-memory
file of a selected checkpoint using
[HcsGetProcessorCompatibilityFromSavedState](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsgetprocessorcompatibilityfromsavedstate).
The request contains only a checkpoint ID, its reviewed catalog revision and a
Boolean choice of retained state kind. The backend resolves the file from the
protected catalog, pins its trusted ancestors, verifies its private regular-file
identity, and checks file stamps and catalog content after the OS query. Returned
memory is released with the API's documented allocator.

The output is the saved `VmProcessorRequirements` document. It does not certify
that the current host can restore the state, run a compatibility workload, start
the guest or migrate it. Missing state files and optional exports are reported
explicitly. This read-only operation can inspect immutable checkpoint state while
the current runtime remains running; it never falls back to a cold boot.
