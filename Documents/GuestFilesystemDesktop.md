# Desktop guest-file workflow

Guest file access is explicitly authorized per registered VM and Windows account.
The user-facing workflow is in **Guest tools → Guest filesystem access**:

1. Enable the request, choose read-only or writable access, set its friendly name
   and select the allowed Windows accounts.
2. Check host authorization, then approve the current request in the confirmation
   dialog. The default native backend reads the protected approval revision again,
   prepares protected installed components and automatically provisions a hosted
   pair plus namespace mapping for each approved individual account.
3. Use **Mount**, **Status**, **Unmount** or **Open files** for the current Windows
   desktop account. No VM, profile or mount-instance GUID is entered by the user.

Read-only remains the default. Writable access also requires explicit permission
in the guest filesystem service. Saved preferences alone are not an approval.

The same settings page offers **Repair host support** and **Remove host support**
for all accounts, with explicit confirmation and standard Windows elevation.
These use the existing running runtime service's separate administrative
maintenance interface. They retain VM data, approvals, the runtime service and
installed files. Busy mounts retain a pending operation for retry. See
[host support maintenance](GuestFilesystemHostMaintenance.md) for ownership,
capability cleanup and sign-out details.
An existing host runtime registration and an installed native WinFsp runtime are
required. Untrusted writable development binaries cannot become protected hosted
components merely by launching the settings page as administrator.

## Host package installation

`BuildGuestFilesystemHost.ps1` includes the frontend, native host, desktop helper,
ordinary session agent, resources, installers and notices. Its manifest contains
relative component names, lengths and hashes only. `InstallGuestFilesystemHost.ps1`
stages that flat manifest into a protected Program Files version directory and
asks the staged native host to register its installed support. It does not create,
start, stop or reconfigure a VM and does not change adapters, switches or bridges.

The native `--guest-files-install-support` entry takes no extra paths or VM
identities. It pins the installed executable, frontend, desktop helper and agent,
checks the installed WinFsp library, publishes protected component locations and
registers an ordinary interactive COM server and Windows sign-in entry. The GUI
approval flow calls the same native registration when bundled protected support
has not yet been published.

The optional namespace provider is packaged only with the explicitly supplied,
Microsoft-assigned network type. Its normal Windows server/share browsing
hierarchy supplies Explorer's `\\vm$\` root. Omitting that component does not
constitute a completed server-root browsing installation. See
[namespace deployment gates](GuestFilesystemNamespace.md).

## Separate ordinary desktop session

`NanaBox.GuestFilesystem.Session.exe` is built as `asInvoker`. It rejects elevated,
restricted, AppContainer, service and impersonating contexts before discovery or
mount work. The application window does not own this agent's lifetime. Closing
NanaBox leaves the ordinary desktop session and its hosted mounts independent.

The agent uses the existing authenticated ordinary-user inventory to prepare
per-VM WinFsp prefixes for raw UNC access. VM replacement, approval revision or
alias changes require normal retirement of the earlier binding before starting a
replacement. Missing or revoked guests are retired after a complete fresh
inventory; a discovery failure is not treated as a successful empty inventory.
Unmount preference belongs only to the current user's HKCU and grants no mount
authority. Explicit unmount suppresses automatic remount for that VM until the
user requests Mount again.

The elevated management UI uses official local COM `IDispatch` automation to ask
the ordinary session for fixed List/Status/Mount/Unmount/Open actions. Requests
carry only a managed VM identity, never an executable, command, filesystem path,
replacement account, password or runtime store. The server compares the caller's
authenticated SID and logon session to its own, reverts identification before
inventory access and separately rechecks its ordinary primary process identity.
COM uses privacy, identification and disabled activate-as-activator/custom
marshalling. No private RPC wire protocol is implemented.

`Interactive User` COM activation is not proof of correct multi-session routing.
A wrong-account or wrong-session activation fails closed. Console, RDP, fast user
switching and simultaneous authorized accounts require isolated end-to-end gates.

## Status and validation

A launcher start acknowledgement or Initialized event alone is not a filesystem
ready claim. The explicit desktop status action probes the approved UNC directory.
Busy normal unmount remains a refusal to force active handles. Broker lease,
driver-prefix disappearance and simultaneous-user prefix isolation have their own
integration gates; process absence alone is not proof of all these outcomes.

The new workflow, COM deployment, per-user lifecycle and raw first-use access have
not yet passed those complete integration gates. Compiler/static and synthetic
results must not be described as a successful production guest mount. Settings
test backends have explicit provisioning/session hooks and cannot fall through
to real installation or desktop activation.
