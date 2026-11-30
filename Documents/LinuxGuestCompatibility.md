# Portable Linux guest services

The portable package installs prebuilt guest tools without a guest compiler, Go,
OpenSSL shared library, or systemd requirement. It contains native amd64 or arm64
C++ binaries linked with musl and a Go filesystem server built with CGO disabled.
The package records the actual dependency versions, redistribution notices,
relative filenames and SHA-256 digests. The Windows host still needs its ordinary
guest-tools and filesystem authorization setup.

Static linking removes the builder's glibc dependency. It does not supply missing
kernel facilities or prove support for a particular appliance or distribution.
Go's [documented minimum kernel requirements](https://go.dev/wiki/MinimumRequirements)
are only a starting point. Hyper-V sockets, VMBus drivers, filesystem operations,
the CPU architecture and the guest vendor's kernel configuration also matter.
No compatibility claim is made for an untested vendor kernel.

Transfer tokens use the kernel CSPRNG. `getrandom` remains the preferred source;
only `ENOSYS` selects a fixed root-owned `/dev/urandom` character device on older
kernels. The tool rejects symbolic links, regular files and incorrect device
identities. Both sources handle interrupted and short reads; errors and EOF
fail closed, with no time-based or other weak PRNG fallback. The guest must
initialize its kernel random pool during boot. See
[`getrandom`](https://man7.org/linux/man-pages/man2/getrandom.2.html) and the Linux
[device assignments](https://kernel.org/doc/html/next/admin-guide/devices.html).

## Build an offline package

Use a native musl build environment with C++17, static libstdc++, static OpenSSL,
Boost headers, nlohmann-json headers, Go, Python, pkg-config and binutils. Run the
notice collector in that build environment, specifying its actual musl version:

```sh
python3 GuestTool/CollectLinuxGuestLicenses.py --output /build/notices --musl-version 1.2.5
sh GuestTool/BuildLinuxGuestPackage.sh --output /build/linux-guest --license-directory /build/notices
```

The version above is an example, not an instruction to mislabel the builder.
The CI workflow creates separate native amd64 and arm64 packages. Its artifact
checks reject an ELF interpreter or shared-library dependency. No build step
installs services, opens a guest connection or freezes filesystems.

## Install inside the guest

Verify the artifact's provenance before extracting it. Extract into a root-owned
directory whose ancestors are root-owned and cannot be modified by other users,
such as a new directory under `/root`. The hashes detect a damaged package;
they are not a signature or substitute for trusted provenance. The installer
rejects links, hard-linked inputs, untrusted paths and unexpected manifest names.

```sh
sh /root/linux-guest/InstallLinuxGuestPackage.sh --enable-guest-filesystem
```

The filesystem service defaults to read-only. Add
`--allow-guest-filesystem-write` only when writes are wanted. Network integration,
legacy Plan 9 shares, file exchange, clock changes and checkpoint quiescing are
separate opt-ins: `--enable-network`, `--enable-plan9`,
`--enable-file-exchange`, `--allow-clock-set`, `--allow-checkpoint-quiesce`.
The portable backend does not configure DNS interception, loopback interception
or bind coordination. Requests for those options fail before installation.

`--service-backend auto` selects a running systemd manager, OpenRC, or a SysV
manager with `update-rc.d` or `chkconfig`. An unknown init system selects `manual`;
no vendor startup files are edited. Choose `--service-backend manual --no-start`
to install without starting or registering a service. A platform-specific boot
manager can invoke the fixed service-control entry below. An existing source
checkout's `InstallLinuxGuest.sh --offline-package DIRECTORY` forwards to the
same installer. Existing separately installed units must be stopped and removed
through their original installer before migration to the bundle.

## Lifecycle and recovery

```sh
/opt/nanabox-gns/nanabox-guest-service start
/opt/nanabox-gns/nanabox-guest-service status
/opt/nanabox-gns/nanabox-guest-service diagnose
/opt/nanabox-gns/nanabox-guest-service stop
sh /opt/nanabox-gns/uninstall-guest-package
```

The root-owned native supervisor launches fixed installed executables and
Boolean options from `/etc/nanabox-guest/services.json`. It retains its own child
process ownership, restarts exited children with backoff, and publishes protected
state under `/run/nanabox-guest`. Start success means the supervisor started;
process status does not claim protocol readiness, a host connection or a mounted
share. Stop targets a randomly generated current supervisor epoch through a
protected request file. It never kills a PID read from a stale pidfile. A changed
epoch aborts the wait. A stop timeout retains the state for diagnosis and does
not escalate to forced termination. The guest checkpoint watchdog remains
independent so service shutdown does not cancel its automatic thaw deadline.
Legacy Plan 9 cleanup completes before the bundle reports stopped.

Installation publishes `Installing` before replacing executables, flushes its
owned files and directories, and publishes `Installed` before startup. An
interrupted installation cannot start the bundle; rerun the trusted installer to
repair it. Uninstall removes fixed owned startup entries and files, preserves
unrelated files and guest exchange data, and does not recursively erase logs.

## Shutdown diagnostics

`nanabox-guest-tool --diagnose-platform` and the service `diagnose` action are
read-only. They report the kernel, init family, exposed VMBus and socket support,
and the shutdown integration device's driver binding. They do not execute a
poweroff command, connect sockets, load modules or claim a successful shutdown.
The shutdown class identifier follows the Linux kernel's
[VMBus device list](https://github.com/torvalds/linux/blob/master/tools/hv/lsvmbus).
A bound shutdown integration driver is evidence of exposure, not a successful
end-to-end host shutdown handshake. Actual lifecycle, reconnect, filesystem and
shutdown checks require a separately authorized disposable guest.
