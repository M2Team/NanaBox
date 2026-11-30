# Guest file directory

The welcome page's **Guest files** action opens an application directory of the
current desktop account's approved, running VMs. It uses the existing protected
runtime inventory through the ordinary desktop session agent. Users select a
guest by its approved alias; no runtime GUID, executable, script, credentials, or
filesystem target is accepted from the dialog.

The directory provides refresh, mount, open in Explorer, and graceful unmount.
**Open** is available only after the desktop agent has observed a real UNC
directory response for that fresh runtime binding. A started helper or signaled
startup event does not establish readiness. A runtime replacement or approval
change requires the agent to reconcile the existing mount before exposing the
new binding. An unmount blocked by open files remains visible as busy; the
directory does not force termination.

Missing protected provisioning is reported separately from a stopped mount.
Provisioning and account approval remain in the VM's file access settings. Guest
filesystem export must also be explicitly enabled on the guest. Host mounting
does not silently enable guest export or add guest write permission. Read-only
and read/write access are shown for each approved guest.

Closing the directory or welcome window does not stop the host runtime service.
The existing desktop session agent manages mounts independently and preserves
the current account's explicit unmount preference. Other accounts and desktop
sessions have no fallback to this account's agent or to SYSTEM inventory.

This directory is a product entry point for guest file access. It does not prove
that Explorer can enumerate `\\vm$\`. The custom Windows network provider has a
separate deployment gate: Microsoft requires a newly assigned network type for
new providers. The builder has no sample or borrowed production type. MPR root
browsing must be validated after that allocation and registration; direct alias
mounts and this application directory do not satisfy that gate.

References: [Microsoft NPGetCaps](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npgetcaps)
and [namespace implementation and deployment gates](GuestFilesystemNamespace.md).
