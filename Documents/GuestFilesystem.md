# Guest filesystem access

Guest filesystem access is under development. The active implementation reuses the existing WinFSP/FUSE frontend (`GuestTool/WinFspPlan9.cpp`), the existing binary 9P2000.L client (`GuestTool/Plan9Client.h`), and the `hugelgupf/p9` server library. Guest file operations use Go's `os.Root` API. It does not implement a new filesystem driver or a new wire protocol.

## Current state

The Windows frontend can connect to a specific VM runtime GUID using `--guest`, or to a private loopback server for tests. It can expose a per-VM UNC prefix using WinFSP's `VolumePrefix` support. The foreground guest-server executable supports an explicitly selected export directory, or Linux root / Windows drive roots. Read-only access is the default on both sides. Explicit write permission is required independently on the host frontend and guest server.

Per-share UNC alias access has been tested with both a private in-memory 9P server and the native guest server exporting private temporary backing files over loopback. Readonly enforcement, file I/O and hashes, directory and file mutations, disconnect/remount, and caller-SID ACLs have separate passing tests. The real guest transport, host service registration, per-user authorization, automatic runtime lifecycle, Windows network-provider root enumeration, and settings UI have separate validation gates. They are not proved by a successful per-share UNC mount. In particular, browsing `\\vm$\` is not implemented yet.

Existing GuestTool file exchange and guest-side mounts of host shares remain separate features. Installing GuestTool alone must not enable root filesystem export.

## Foreground development interface

Build the guest server with Go 1.25 or later, using the pinned module versions and checksums:

```powershell
.\GuestTool\BuildGuestFilesystemServer.ps1 -TargetOS windows -Architecture amd64 -OutputDirectory C:\GuestTools
.\GuestTool\BuildGuestFilesystemServer.ps1 -TargetOS linux -Architecture amd64 -OutputDirectory C:\GuestTools\linux
```

An extracted WinFSP SDK can be supplied without installing its developer feature:

```powershell
.\GuestTool\BuildWindowsPlan9.ps1 -WinFspSdkDirectory C:\SDK\WinFsp -OutputDirectory C:\GuestTools
```

Inside an explicitly opted-in guest, run `nanabox-guest-files -root <directory>` or `nanabox-guest-files -all-roots`. Add `-allow-write` only when writes are intended. These are foreground development commands; installer/service integration is not complete.

The host frontend uses an unused drive letter and a VM alias:

```text
nanabox-plan9-winfsp --guest RUNTIME_GUID 27458 root Z: --volume-prefix VM_ALIAS
```

This defaults to read-only. Add `--read-write` to request writes; the guest server must independently allow them. The runtime GUID must come from the authorized VM inventory. It must not come from guest metadata or a user-writable substitute for the runtime registry.

## Intended namespace and lifecycle

An explicitly enabled host service exposes `\\vm$\`. It lists only running VMs that the current Windows user is authorized to access and has opted into filesystem access. `\\vm$\VMName\` represents the Linux root or a directory of accessible Windows drive letters. Stopping or replacing a runtime invalidates its connections and file handles. A display-name match is not sufficient to reconnect to a replacement VM.

WinFSP supplies filesystem callbacks, UNC prefix registration and the filesystem driver. Windows network-provider enumeration must also be integrated for server-root browsing. See [WinFSP's API](https://github.com/winfsp/winfsp/blob/master/doc/WinFsp-API-winfsp.h.md), [NPOpenEnum](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npopenenum) and [NPEnumResource](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npenumresource).

## Transport and trust boundaries

The guest service listens on port 27458 using a Parent-only Hyper-V socket on Windows, or a vsock listener restricted to host CID 2 on Linux. There is no automatic TCP fallback. `-test-tcp` accepts only a literal loopback address and is for isolated tests, not guest deployment. The server bounds live connections and applies I/O deadlines.

Guest paths are resolved inside the guest. `os.Root` constrains operations to the selected root and rejects symlink traversal outside it, including absolute symlinks; it does not itself prohibit mounts, device files or procfs. The backend restricts ordinary file reads to regular files and directories. Full filesystem export and unusual symlink/device behavior require dedicated guest tests, not an assumption that a generic rooted API covers every case. See [the standard-library Root contract](https://pkg.go.dev/os#Root).

Filename components that Windows cannot represent are escaped as `~HH` bytes. Literal `~` is escaped as well, and decoding rejects noncanonical aliases, separators and parent traversal. Directory snapshots and identity maps have resource limits. Long escaped names and platform-specific filename limits need additional compatibility coverage.

Guest metadata, names and contents remain untrusted even when the transport identifies the VM. The host must not use them as host backing paths, commands, DLL names, security principals or alternate UNC targets. Guest symlinks must not become host reparse points. The filesystem worker must not inherit unnecessary VM-management privileges. Host broker IPC must authorize the Windows caller before resolving a runtime or launching a mount; a claimed SID in a command line is not an authorization mechanism.

## Validation

Keep protocol, rooted-filesystem, native WinFSP, per-user authorization, VM identity/lifecycle and real guest transport tests separate. Test readonly enforcement at both ends, path aliases and traversal, directory continuation, random I/O and hashes, rename/delete, disconnect/unmount, cross-session handles and runtime replacement. Store machine-specific logs outside the repository. A loopback server test does not establish Hyper-V socket or guest-service behavior.
