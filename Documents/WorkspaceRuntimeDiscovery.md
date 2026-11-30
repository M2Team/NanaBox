# Registered virtual machines in the welcome page

The default **All virtual machines** view combines recent configurations with
machines registered in verified NanaBox runtime services. A stopped machine with
an automatic-start policy remains visible even when its source configuration has
never been opened in this UI. Custom service roots are discovered from SCM service
registrations; no directory picker or manually entered service ID is needed.

The inventory verifies the service account, executable location, protected data
root and service marker before reading its catalog. It never starts services or
guests while discovering them. Live worker observations are bound to process
creation time and the authenticated runtime-control endpoint. A failed observation
remains unknown; it does not become a stopped-state assertion. Status queries have
a shared time budget. The welcome page refreshes registered-machine information
every five seconds while open; it does not read guest disks.

Registered rows display startup policy and current or pending state. Starting and
stopping use the selected protected registration rather than launching another
configuration owner. Stop follows the saved stop policy. Settings open the original
configuration automatically when it remains available. The Settings context menu
can apply that saved configuration after the registered machine has stopped.
Missing original files do not hide an otherwise valid service registration.
Removing or clearing recent history does not unregister service machines.

Folder scopes retain their existing configuration-directory filtering. Embedded
workspaces with custom history/launch backends do not silently enumerate or mutate
real host runtime services.

## Refreshing a registered configuration

`RefreshConfiguration` is an explicit administrative runtime-service action using
the existing `Id`, `Root` and `ServiceName` fields. It reads the source path already
recorded in the protected registration. The machine must have no pending action,
no worker process and a stopped catalog state. The operation acquires VM ownership
and verifies absence in the exact HCS namespace before acquiring artifact locks.
It rejects changes to the persistent HCS identity.

The update publishes source/import/exposure references, compares the exact old
snapshot bytes, preserves its required UTF-8 BOM and retains the managed ID,
filesystem approval and startup/stop policy. It does not unregister or restart the
machine. `Register` keeps its existing idempotent policy behavior; callers must use
the explicit refresh action to replace an existing protected snapshot.

## Coverage boundary

The service inventory discovers NanaBox service registrations. Existing foreground
configuration history remains visible as before. Discovery of arbitrary HCS/VMMS
machines that have never been registered or opened in NanaBox is a separate flow;
this implementation does not assert that such machines are service registrations.
Running-state console attachment is likewise separate from service start/stop.

Foreground and background NanaBox runtimes also publish protected live presence
metadata. The welcome page discovers these without configuration history, checks
the owner process creation time and discards dead or unverifiable records.
Service snapshots are deduplicated against these entries. Presence is display
metadata only and never grants control authority. Existing runtimes acquire
this publication support when started with the updated runtime; discovery does
not restart them. Arbitrary third-party HCS or VMMS machines remain outside this
NanaBox-owned runtime inventory.
