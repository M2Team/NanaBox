# Linux appliance capabilities and normal shutdown

Linux guest capability observations distinguish the kernel interface, installed
service configuration, current service policy and successful protocol responses.
An enabled component in a protected installation file is not proof that its
process is alive. Published supervisor observations can be stale; they are marked
as published observations and never authorize signalling their PIDs. A VSOCK
protocol entry or device node is not a completed connection. The NanaBox guest
tool does not supply the Microsoft Guest Compute Service process/container
protocol required by the separate HCS process manager.

## GPU support observations

The GPU report includes kernel/device observations and fixed standard locations
for DirectX GPU-PV, CUDA, OpenCL and Vulkan user-mode libraries and common vendor
diagnostic tools. Exposed files are checked for root ownership, protected parents,
file type and a small ELF identification header. A matching ELF machine indicates
only an architecture match; it does not prove compatible libc, dependencies,
driver versions or working GPU workloads. Writable/untrusted candidates are
reported without loading or executing them. Environment search paths are not
used. No vendor command, dynamic library constructor or device ioctl is invoked.

The DirectX GPU-PV path requires compatible guest `dxgkrnl` support and `/dev/dxg`,
along with compatible guest user-mode libraries. A DRM render node is a separate
interface. A host GPU assignment alone cannot add a missing guest kernel driver.
NanaBox does not bundle or redistribute proprietary GPU drivers/libraries through
this observation feature, replace guest drivers, or claim arbitrary appliance
kernels are supported. WSL-specific deployment instructions are not evidence that
the same packages work in every standalone Linux guest.

## Normal shutdown

The connection's normal shutdown uses native Hyper-V integration when available. Linux's
Hyper-V utility driver implements that channel and delegates orderly shutdown to
the guest operating system. Capability observations show whether the device and
driver are exposed; only the host's observed stopped runtime confirms completion.

An optional NanaBox guest-tool shutdown channel is disabled by default. When
enabled in a protected installation profile, an explicit request is bound to the
current guest boot identity and an operation nonce. It selects a root-owned,
protected normal shutdown helper: a running systemd manager's `systemctl
--no-block poweroff`, or the guest's `poweroff` program. The helper's file is
retained by descriptor before execution. No caller supplies executable paths,
arguments, environment, a password, or a signal target. The tool does not invoke
`reboot(2)`, pass `-f`, or substitute host forced power-off after an error.

A prepared request is invoked only after its response has been sent. A failed
response leaves it prepared until the same request is explicitly retried. A
helper's invocation, successful exit, and the guest's actual stopped state are
different observations. Failure or loss of the transport leaves the outcome
unconfirmed; it does not authorize storage changes or force power-off. Repeated
requests reuse their nonce within the current service lifetime. Service restart
clears that in-memory history, while the boot identity still prevents requests
from an earlier boot being applied to a new guest boot.

The installed service manager owns service shutdown and filesystem cleanup.
When an enabled, available guest service explicitly reports its native shutdown device or driver absent, NanaBox selects that service before submitting a power operation. Otherwise normal power actions first request native HCS guest shutdown. Only an
explicit unsupported/not-implemented result selects the guest-tool provider,
and that provider must report normal shutdown both enabled and available. The
request uses the observed guest boot identity and a fresh operation nonce.
Native timeouts and uncertain native failures never select this fallback. If
the guest-tool acknowledgement is lost after submission, the runtime retains
its pending power state and does not re-pause the guest; actual HCS exit is
still required to confirm shutdown. This also applies to normal restart and
service-managed shutdown, without introducing an automatic forced power-off.

Unknown platform startup managers remain explicitly manual/platform-managed;
NanaBox does not rewrite vendor boot scripts. Existing portable service stop and
uninstall commands preserve exact supervisor ownership and report pending cleanup
instead of killing unrelated processes. Shutdown helper behavior ultimately
depends on the guest's installed init/helper implementation and its local policy.

Sources: [Linux Hyper-V utility driver](https://github.com/torvalds/linux/blob/master/drivers/hv/hv_util.c),
[BusyBox normal and forced poweroff paths](https://git.busybox.net/busybox/tree/init/halt.c),
and [Microsoft GPU compute guidance for WSL](https://learn.microsoft.com/en-us/windows/wsl/tutorials/gpu-compute).
