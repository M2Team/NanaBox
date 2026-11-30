# GPU-PV guest deployment

GPU assignment, guest kernel support, user-mode libraries and a successful GPU
workload are separate requirements. The GPU settings page exposes the existing
Default, selected-adapter and Mirror policies. Mirror can include multiple
partitionable adapters from different vendors; this does not guarantee that a
particular guest kernel or graphics API can use every adapter. The GPU driver
deployment dialog initializes its source selection from that policy. Default
mode requires an explicit adapter selection for export; it never guesses that the
first enumerated device is the host's boot/default graphics adapter.

The existing live path remains available: host DriverStore and Linux user-mode
libraries are read-only shares. The Windows guest GPU service resolves verified
WDDM CopyToVm mappings and supplemental file allowlists, preserves unrelated or
protected files, and maintains its owned environment registration. The Linux
Plan 9 manager mounts the managed driver/library shares and maintains its owned
loader configuration and login environment. Guest tools still need to be
installed inside the guest. The Windows installation entry remains
`InstallWindowsGpuTool.ps1`; live Linux sharing uses the portable guest package's
explicit Plan 9 option.

## Inspect and export

**Inspect and export GPU driver packages** reads the current selected adapters'
installed SetupAPI/WDDM inventory. Inspection reports package versions, target
architecture and metadata completeness without hashing all driver files. Export
requires the inspected inventory fingerprint. It rereads the official inventory,
copies into a fresh private package under the host's protected common application
data directory, and publishes the manifest only after all file copies and a final
inventory comparison succeed. A driver update during export leaves an incomplete
directory without a complete manifest. It is not automatically retried.

The exporter retains trusted source/target directory handles, rejects untrusted
writers, limits file counts and bytes, hashes while copying, verifies unchanged
source metadata, and flushes files before publishing metadata. A trusted OS
library alias must resolve inside the selected OS source roots. Supplemental
Windows paths are rebuilt from verified Windows-relative WDDM rules; an absolute
inventory string is never a copy authority.

The manifest includes relative filenames, SHA-256, sizes, roles, package versions
and target architecture. It contains no source filesystem root, VM identity,
device-interface identity, credentials or arbitrary install command. Associated
packages without their own reported version are explicitly marked as lacking
version metadata in the inspection result. Local export is not permission to
redistribute vendor files: review the applicable driver/library terms before
sharing a package. No proprietary driver binary is included in this repository.

A Linux export contains matching ELF user-mode files from selected driver
packages and the host's Linux GPU-PV library directory. A complete common
`libdxcore.so`/`libd3d12.so` set is required. It does not convert a Windows kernel
driver into a Linux driver or add `dxgkrnl` to an appliance kernel. A Windows
export preserves installed driver package data for inspection/offline handling;
it does not claim to perform guest PnP installation. The existing verified Windows
live integration remains the supported automatic mapping path.

## Linux package installation

Copy the complete exported directory to protected root-owned guest storage. The
native guest tool supplies fixed commands:

```sh
nanabox-guest-tool --inspect-gpu-package /protected/gpu-package
nanabox-guest-tool --stage-gpu-package /protected/gpu-package
nanabox-guest-tool --install-gpu-package /protected/gpu-package
nanabox-guest-tool --recover-gpu-install
nanabox-guest-tool --deactivate-gpu-package
nanabox-guest-tool --gpu-package-status
nanabox-guest-tool --verify-active-gpu-package
```

The path above is a placeholder, not an installation-specific guest path.
Inspection validates manifest structure, ELF architecture, protected file
identity and every digest without mutating the installation. Staging checks
space before copying to a new immutable package generation. It never replaces
current libraries in place. Activation additionally requires `/dev/dxg`, protected
guest tools and owned writable environment registration locations. Missing kernel
support rejects activation; explicit staging remains useful for a later supported
guest kernel. Architecture identification does not verify libc, dependencies or
the vendor's host/guest ABI contract.

Activation writes the owned loader configuration, login environment and fixed
service environment data, then refreshes the loader cache using the protected
guest Plan 9 tool's fixed cache-refresh action. New processes/login sessions are
required to inherit changed environment. Existing processes keep their mapped
libraries. A durable transaction records old/new package identities before
registration changes. Recovery accepts only exact old/new owned content and the
matching immutable package; customized or foreign files are preserved. Failure
retains the journal and package files. Deactivation removes owned registration,
refreshes the loader cache and retains package generations because running
processes can still map them. It never kills GPU workloads or deletes a vendor's
system driver files.

Live Plan 9 and offline registration use the same protected cross-process guest
environment lock. Each refuses activation while the other's registration owns
the environment. Disable the live host-driver sharing policy and let managed
shares clean up before activating an offline package. Inspecting or exporting a
package does not silently change the VM's GPU policy or host networking.

## Validation boundary

The guest tools page also provides **Review installed guest GPU packages**.
It reads eight package generations per page, their metadata revisions, active
registration and retained transaction status. Explicit file verification uses
the selected immutable manifest revision and a bounded control-channel budget;
an interrupted verification never reports complete hashes. Local root can use
`--verify-active-gpu-package` without entering a package identifier.

Remote recovery and deactivation require `AllowGpuManagement` in the protected
installation profile (or the explicit guest service `--allow-gpu-management`
option), disabled by default. They bind to the current guest boot and exact
registration revision and reject active/unconfirmed checkpoint quiescing. The
core service accepts these fixed actions; it does not accept a source path,
executable, arbitrary environment or PID. Registration revisions change on
publication, so a stale request cannot deactivate a later activation cycle.
No purge is provided: retained generations and incomplete staging files remain
available for later explicit maintenance. The current UI never deletes them.

Supervisor observations include recorded process creation ticks. A live service
probe compares the current root-owned installed executable's device/inode and
creation ticks before reporting process identity/liveness. An inaccessible,
reused or changed PID is unverified. A live process is still not proof of protocol
readiness or a GPU workload, and these observations never authorize signalling
published PIDs.

Build and read-only schema/CLI checks do not prove a GPU workload or vendor ABI.
Real activation and GPU exercises belong only in an explicitly isolated guest.
No diagnostic loads a vendor library, runs a vendor utility or opens a GPU device
merely to infer support. The host/guest lifecycle reports distinguish exposure,
configuration, protocol readiness and observed completion.

References: [Microsoft WDDM GPU virtualization](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/gpu-paravirtualization),
[SetupGetInfDriverStoreLocation](https://learn.microsoft.com/en-us/windows/win32/api/setupapi/nf-setupapi-setupgetinfdriverstorelocationw),
and [Microsoft Linux GPU compute guidance](https://learn.microsoft.com/en-us/windows/wsl/tutorials/gpu-compute).

## Minimal Linux environment integration

When Plan9 GPU libraries or GPU management are enabled, the portable installer
creates protected profile and loader configuration directories if missing.
It registers marked compatibility blocks in /etc/profile and /etc/ld.so.conf
for systems that do not include their configuration directories automatically.
New login shells receive PATH, LD_LIBRARY_PATH and LIBRARY_PATH entries only
while the GPU library share is mounted through 9p and its managed profile exists.
Existing shell sessions require a new login. Loader registration includes only
the NanaBox GPU configuration files.

Updates preserve unrelated configuration and refuse edited or duplicate managed
blocks. Uninstall removes only unchanged owned blocks; a separately installed
offline GPU package retains its environment integration. This registration does
not establish driver compatibility or prove that a GPU workload succeeds.
