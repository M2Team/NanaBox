# Guest filesystem server

This guest-side executable adapts the maintained `hugelgupf/p9` 9P2000.L server to a rooted guest filesystem. It reuses Go `os.Root` for pathname operations, Microsoft `go-winio` for Parent-only Windows Hyper-V sockets, and `mdlayher/vsock` for Linux host-CID connections. Dependencies are pinned in `go.mod` and `go.sum`; build with Go 1.25 or later and CGO disabled.

Run with exactly one of `-root <explicit-directory>` and `-all-roots`. Access is read-only unless `-allow-write` is explicitly supplied. The 9P attach name is `root`, and the production socket port is 27458. `-test-tcp 127.0.0.1:0` is an isolated-test interface; it prints the chosen loopback endpoint as JSON. It is not a production transport fallback.

The host frontend and service lifecycle are described in [Guest filesystem access](../../Documents/GuestFilesystem.md). The executable supports foreground use and a Windows SCM adapter through `-service` (with `-service-name` for an explicitly named instance). SCM state transitions have a separate mock test; installation and real service lifetime still require integration validation. Linux foreground execution handles interrupt and termination signals and can run under systemd. Building this module does not complete installer, host caller authorization or runtime discovery integration.

Third-party modules retain their own licenses: `hugelgupf/p9` and `u-root/uio` use Apache-2.0; `go-winio`, `mdlayher/vsock` and `mdlayher/socket` use MIT; Go and `golang.org/x/*` use BSD-style licenses. Distribution must include the corresponding license/notice texts alongside packaged binaries.
