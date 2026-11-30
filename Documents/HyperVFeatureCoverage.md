# VM management feature coverage

This ledger distinguishes implemented source paths from actual integration
evidence. A successful compiler or pure self-test does not establish that a
storage, network, device-assignment or guest-consistency operation works on a
particular host. Hardware changes and guest freeze operations need separate
explicitly isolated validation.

| Area | Implemented source path | Remaining work or validation boundary |
|---|---|---|
| Native VM lifecycle | `VirtualMachineRuntime`, serialized runtime worker, retained owner identity, power-transition controls | Continuation failures must report the actual stopped state. A pending checkpoint journal must never trigger an automatic cold boot. |
| SCM lifetime and recovery | Protected runtime catalog, owned worker adoption, recovery/start/stop policies | Frontend detach, service restart, preshutdown deadlines and stale process identities require their own lifecycle gates. |
| Native checkpoints | Protected catalog/tree, HCS execution-state capture, restore, expected revision, live guest lease adapter, worker/service forwarding and manager UI | RAM readback, continuation, expired leases, guest death and cross-epoch thaw still need isolated guests. |
| Native current-leaf deletion | New standalone dynamic disk copy and `Consolidate` journal; original parents and external branches retained | Copy readback, disk full, crash boundaries and external branch preservation are pending. Old file reclamation is a separate dependency proof. Legacy in-place deletion recovery stays blocked. |
| Native arbitrary checkpoint tree removal | `RemoveGraph` journal, single-node/whole-subtree selection, descendant reparenting, standalone cold copies, active/snapshot output separation and exact RAM dependency retention | Arbitrary branch, mixed RAM/cold, current active descendant, external child, low space, changed chain and crash recovery fixtures remain gates. No original file reclamation is claimed. |
| Native checkpoint storage/policy | Typed version-5 checkpoint settings, location guard wired to capture/restore/consolidation, startup-only automatic capture and explicit continuation bypass | Protected custom roots, older configurations, automatic failure recovery and startup/continuation separation need isolated validation. |
| Guest production consistency | Linux freeze/thaw supervisor and bounded watchdog; Windows VSS requester/provider and explicit installer opt-in | Real VSS writer status, filesystem coverage, freeze failure, host loss, watchdog and finally-thaw need disposable guests. No installation-only or guest self-report is consistency evidence. |
| VMMS checkpoints | Standard/production policy, creation, tree, restore, removal, subtree removal, rename/export and automatic setting | VMMS owns its merge operations. Native catalog operations do not substitute for VMMS registration. |
| Physical disks and DDA | VMMS paths validate selected identities and require previously prepared offline/assignable devices | No hardware mutation was performed by these source changes. Host device preparation and device-specific correctness remain separate gates. |
| VMMS processor/memory/NUMA | Processor scheduling, dynamic memory and independent CPU/memory NUMA operations | Installed Hyper-V module and hardware decide availability. These setters are not invented native HCS topology fields. |
| Native processor/memory | Typed compute options and editor now feed version-5 persistence and HCS creation, including documented scheduling, monitoring, backing-page, hint and MMIO fields | Installed-host feature support and real creation behavior need isolated gates. Changed creation options refuse live device modification. |
| VMMS disk/NIC/integration/start-stop | Identity-based disk and DVD operations, per-disk IOPS, NIC add/remove/connect/rename/MAC/VLAN/guards, integration services and automatic lifecycle policies | Device and state-dependent application need isolated Hyper-V fixtures. |
| Native NIC device options | Typed HCS 2.4 interrupt/IOV options and editor now feed model/parser/creation, alongside endpoint/MAC configuration | Configured offload is not proof of available hardware offload. These options apply on full VM recreation. |
| Native integration declarations | Typed HCS 2.5 heartbeat/shutdown/time/KVP declarations and editor now feed version-5 configuration and creation | Omission of a creation declaration is not a live disable operation or observed guest status; guest operation needs isolated validation. |
| HCN resources | Owned network/endpoint/namespace/load-balancer/route inspection and supported native CRUD, with schema-based settings | Host/HCN version decides policy availability. SDN route modification requires delete/recreate; unrelated system resources remain read-only. |
| Host vNICs and uplinks | VMMS/NetAdapter operations for host interfaces and selected physical uplinks, including managed switch-team changes | Real adapter/switch mutation, rollback and connectivity preservation need separate hardware gates. Guest file setup never configures them. |
| Mirrored networking | Existing guest discovery/synchronization, HCN port reservations, optional bind coordinator and libc launcher | There is no eBPF/XDP or registered-I/O/zero-copy backend yet. Launcher scope excludes static/direct-syscall/secure-execution cases; periodic discovery is not atomic pre-bind arbitration. |
| Guest file namespace | Protected approval/inventory, broker/decoder/WinFsp components, provider browse/connection, profile provisioning, ordinary desktop session and settings UI | Full install/authorize/mount/status/unmount/raw-UNC flow, prefix removal, busy handles and multi-account/RDP isolation remain integration gates. Metadata discovery is never mount authority. |
| Host guest-file maintenance | Separate typed admin RPC in the runtime service, actual effective/process identity checks, repair/uninstall UI, protected profile retirement journal and exact startup capability ACL cleanup | Compilation, admin-negative authority tests, owned synthetic cleanup, busy retry and historical driver ACL fixtures remain gates. Installed binaries and VM approvals/data/runtime service are retained. |
| Portable Linux guest deployment | Static-musl/CGO0 package builder, dependency notices, native owned-child supervisor, systemd/OpenRC/SysV/manual installation and removal, read-only lifecycle/shutdown support diagnostics in settings | Artifact builds, protected-path installer mocks and isolated guest lifecycle/transport/shutdown remain gates. Static linking does not supply missing kernel facilities or establish appliance compatibility. |
| Other HCS creation devices | Validated additional creation properties can express documented optional device/chipset/service fields without overriding managed fields | Expert JSON acceptance is not typed UI coverage, resource preparation, live modification support or successful host validation. PCI/PMem/crash-reporting and similar devices require individual capability/ownership work. |
| HCS host CPU groups | `HostComputeCpuGroups`, typed create/delete/capacity/priority/idle-reserve actions, topology selector and VM assignment UI | APIs are resolved per host; absent exports are unsupported. Compilation and source coverage do not prove host CPU scheduling changes. No unsupported-host mutation is required. |

The public HCS schema contains container, process, credential-guard and layer
APIs in addition to VM APIs. The current VM-management UI does not implement all
of those product flows. Generic HCS/HCN creation JSON is therefore not a claim of
complete API coverage.

Sources: [HCS schema reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference),
[HCS API overview](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/apioverview),
[HCN schema](https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema),
[HCS host-service modification](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsmodifyservicesettings),
[Hyper-V NUMA configuration](https://learn.microsoft.com/en-us/windows-server/virtualization/hyper-v/manage/configure-non-uniform-memory-access?tabs=hyper-v-manager).
