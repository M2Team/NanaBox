# Guest filesystem access

This feature is under development. The binary protocol and client are implemented in `GuestTool/GuestFilesystemProtocol.h` and `GuestTool/GuestFilesystemClient.h`. The Windows host socket adapter in `GuestTool/GuestFilesystemSocket.h` uses a fixed service port, VM runtime GUID and bounded nonblocking transfers. `GuestTool/GuestFilesystemReadOnlyServer.h` provides a read-only protocol dispatcher over an injected file backend; it is a protocol foundation, not a connected guest service or filesystem implementation. The guest listener and backing filesystem, host WinFSP namespace, runtime registration, installer permissions and settings UI are not connected yet. Existing GuestTool file exchange and guest-side 9P mounts are separate features.

## Intended namespace

An explicitly enabled host service exposes `\\vm$\`. Its children are the running virtual machines for which the current Windows user has permission and has enabled guest filesystem access. `\\vm$\VMName\` represents the Linux root or a directory of available Windows drive letters. Names must resolve to a registered runtime identity, never to an address supplied by a guest. Stopping or replacing a runtime invalidates its sessions and handles.

The WinFSP network filesystem API supports a volume prefix; the implementation must also handle enumeration of the virtual-machine namespace rather than assuming that creating a per-machine UNC prefix implements server-root enumeration. Server-root browsing must implement the Windows network-provider enumeration contract as well; see [NPOpenEnum](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npopenenum) and [NPEnumResource](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npenumresource). See the [WinFSP reference implementation](https://github.com/winfsp/winfsp/blob/master/tst/passthrough/passthrough.c).

## Transport and trust boundaries

Use a dedicated, VM-pinned Hyper-V socket on the Windows host and a parent-only HvSocket/vsock listener in the guest. There is no automatic TCP fallback. Installation of GuestTool alone does not opt a guest into exposing its root filesystem. Both the guest filesystem service and the host's per-user/per-VM policy must permit access. Read access is the default; a writable session requires both sides to permit writes.

NBFS version 1 uses a 32-byte little-endian header and a payload bounded to 1 MiB. File contents are binary and are not Base64 encoded. Requests have monotonically increasing identifiers, an operation and a guest handle. Replies must match the request identifier, operation and handle; Open alone can return a new handle. A complete error response carries one bounded numeric error code, never an executable command or a host path. Malformed framing poisons the connection permanently. The transport must enforce finite connect and transfer deadlines.

Paths are bounded lists of UTF-8 components. The protocol rejects NUL, invalid and overlong UTF-8, surrogate code points, empty components, dot components, parent traversal, path separators and colon. The empty list means guest root. Windows drive roots are represented by letter components, not `C:` strings. Mapping guest filenames that Windows cannot represent needs an explicit reversible escaping layer; it must never silently redirect to a different filename.

Guest metadata, filenames, link targets and error data are untrusted. The host must not pass them to CreateFile on the host, ShellExecute, LoadLibrary, a command interpreter, another UNC provider or the host's reparse-point machinery. Symlinks and reparse points are resolved inside the guest filesystem implementation, subject to its export policy. A filesystem handle is scoped to one authenticated host user, VM runtime and guest session. It cannot name a host handle or survive a runtime replacement.

Directory replies need bounded counts and continuation tokens, and must reject duplicate or ambiguous names after Windows normalization. Unmount and service shutdown must cancel outstanding requests and release handles without terminating or rebooting the guest. The WinFSP broker should run without the VM management service's administrative privileges; its control endpoint must authorize the Windows caller before resolving a runtime.

## Validation

Protocol tests use an in-memory peer and mock read-only backend to exercise client/server round trips, handle lifetime and adversarial frames, with no VM, host filesystem or disk access. Required later tests include guest-side traversal and nonregular-file rejection, per-user authorization, runtime replacement, concurrent open/read/write and cancellation, Windows name collisions, Linux/Windows root enumeration, WinFSP UNC enumeration, disconnection and guest shutdown. Protocol tests alone do not validate a connected guest service, WinFSP mount or the whole security boundary.
