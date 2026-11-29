# Guest filesystem server

This guest-side executable adapts the maintained `hugelgupf/p9` 9P2000.L server to a rooted guest filesystem. It reuses Go `os.Root` for pathname operations, Microsoft `go-winio` for Parent-only Windows Hyper-V sockets, and `mdlayher/vsock` for Linux host-CID connections. Dependencies are pinned in `go.mod` and `go.sum`; build with Go 1.25 or later and CGO disabled.

Run with exactly one of `-root <explicit-directory>` and `-all-roots`. The 9P attach name is `root`. Production port 27458 always enforces read-only access. `-allow-write` adds a separate read/write listener on port 27459; it does not upgrade the primary listener. Both ports must bind before readiness is reported, and both share a total limit of 32 active connections. Stopping the service drains both listeners and their connections before closing exported roots.

`-test-tcp 127.0.0.1:0` is an isolated-test interface; it retains a single endpoint whose mode follows `-allow-write` and prints the chosen loopback endpoint as JSON. It is not a production transport fallback. Separating guest listener modes is a prerequisite for an authorized host broker to grant a read-only connection even when other users have write access; host broker authorization and socket handoff remain under development.

The host frontend and service lifecycle are described in [Guest filesystem access](../../Documents/GuestFilesystem.md). The executable supports foreground use and a Windows SCM adapter through `-service` (with `-service-name` for an explicitly named instance). SCM state transitions have a separate mock test; installation and real service lifetime still require integration validation. Linux foreground execution handles interrupt and termination signals and can run under systemd. Building this module does not complete installer, host caller authorization or runtime discovery integration.

Third-party modules retain their own licenses: `hugelgupf/p9` and `u-root/uio` use Apache-2.0; `go-winio`, `mdlayher/vsock` and `mdlayher/socket` use MIT; Go and `golang.org/x/*` use BSD-style licenses. Distribution must include the corresponding license/notice texts alongside packaged binaries.
