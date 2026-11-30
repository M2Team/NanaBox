# Headless guest queries

```powershell
NanaBox.exe --query-guest C:\Example\machine.7b lifecycle C:\Example\lifecycle.json
NanaBox.exe --query-guest C:\Example\machine.7b system C:\Example\system.json
NanaBox.exe --query-guest C:\Example\machine.7b heartbeat C:\Example\heartbeat.json
```

The example paths are placeholders. Pass the absolute configuration path actually
used by the running owner. A service-managed worker uses its protected catalog
snapshot path, which can differ from the source configuration's path. The command
does not search another VM, substitute the source path or start an unavailable
runtime. Configuration and report must be separate ordinary local files; report
names use `.json`.

Only the three fixed resources are accepted. `lifecycle` reads Linux platform,
service and GPU capability observations; `system` reads guest system information;
`heartbeat` reads the integration service heartbeat. The command reuses the
existing query APIs. It accepts no guest command, executable, arguments, resource
settings, credentials or caller-provided runtime identifier. An unknown resource
is rejected before contacting a runtime or guest.

Run as the elevated runtime owner. A protected SYSTEM worker is accepted only
with protected platform-owned configuration and executable files. The command
retains the selected owner's OS process handle, creation time and SID, binds the
worker status to the selected configuration, and reads `RuntimeId` through the
existing HCS compute-system properties API. It confirms the same running HCS
epoch, owner instance and configuration content after the guest query. A stale,
stopped, paused, replaced or changing runtime does not yield a successful report.
Caller-owned/platform-owned file permissions, aliases and hard links are checked;
paths cannot redirect the query through reparse points.

Success writes versioned JSON with `Success`, `Resource`, `RuntimeId`,
`RuntimeEpochVerified`, `ReadOnlyGuestQuery` and `Data`. Failures write structured
`Success: false`, HRESULT and error information to a validated report file. If the
report itself cannot be validated/written, a structured error is emitted to
standard error. A zero exit code means the report succeeded; guest capabilities
inside the data remain observations, not proof of a GPU workload or completed
shutdown. No guest mutation or host power command is issued by this entry point.
