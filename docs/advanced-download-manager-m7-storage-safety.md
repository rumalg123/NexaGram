# M7 storage safety

## Ownership and publication

`Data::DownloadManager` owns the scheduler and a main-thread reservation
ledger keyed by authenticated account and pending job UUID.
`DownloadStorageLease` pins the observed destination directory and
effective volume. The account runtime and the sink worker share the lease.
The ledger charges live leases only. A file slot can be released when
requests have safely drained. Storage remains reserved while the worker
still owns the lease. A worker release is reflected at the next ledger
read. A second lease for the same job is refused while either owner lives.

The existing sink exclusively creates a sibling stage. The account
registry records its native identity before the first checkpoint for a new
stage. The sink marks a part written after its full write succeeds. A
checkpoint flushes the data, authenticates and publishes the new sidecar,
then advances committed coverage. Checkpoint replacement uses `QSaveFile`
with direct-write fallback disabled and leaves the previous checkpoint in
place if commit fails. Recovery verifies recorded per-part hashes against
the stage, retaining valid ranges. Stage verification may repeat after
restart. [Qt QSaveFile](https://doc.qt.io/qt-6/qsavefile.html) and [Qt QFileDevice](https://doc.qt.io/qt-6/qfiledevice.html).

Finalizing is persisted before readback and publication. The final name
is established on the same filesystem with existing no-overwrite
operations. Windows uses by-handle rename. M8 anchors it to the validated
directory handle. Linux and macOS use exclusive rename and verify the
resulting identity. Existing two-link interrupted publications can be
recognized without deleting the extra link. No second full copy is reserved. If the
destination name is occupied, the other file stays in place. Once
publication is recognized by identity and checkpoint validation, completed
history is deduplicated and flushed before removing the owned sidecar and
retiring the registry record.

Cancellation persists its existing tombstone before cleanup. Cleanup
requires the recorded volume device and stage identity when present.
Deleting a sidecar still requires native identity and existing
authentication checks. A volume failure leaves the cancellation pending.
No automatic reclaim removes unrelated files or completed downloads.

## Capacity and volume identity

The worker resolves the **exact existing destination parent**. The code
rejects unresolved parents and redirects such as symlinks and ordinary
Windows junctions. A genuine Windows volume mount point is supported as an
ancestor. Local Windows destinations use the volume GUID, volume serial
and an opened parent directory identity. UNC targets use the resolved
share root and directory handle identity where Windows can report them.
Unix uses the opened filesystem's device identity and the parent's
device/inode. The authenticated stage identity is also checked where it
exists. These identifiers stay in memory and are never emitted in logs.

Windows measures bytes available to the caller through
`GetDiskFreeSpaceExW`. Unix refreshes `QStorageInfo` and checks its ready,
valid, read-only and available-byte values. Capacity checks use allocation
units when reported, clamped from 1 byte to 2 MiB. The default unit when
the platform gives no value is 64 KiB. Volume identity, allocation and
quota reporting depend on the filesystem. Multiple paths referring to
the same stable local volume share capacity. Independently named remote
shares and Unix devices/subvolumes can expose different views of one
backing pool. Their internal quotas or capacity pool cannot always be
deduplicated. [Qt QStorageInfo](https://doc.qt.io/qt-6/qstorageinfo.html),
[Windows volume information](https://learn.microsoft.com/en-us/windows/win32/fileio/obtaining-volume-information)
and [Windows caller-available bytes](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getdiskfreespaceexa).

For total size `S`, supported physical credit `P` and allocation unit
`U`, the per-file claim is

```text
ceil(S / U) * U - floor(P / U) * U + 2 MiB + 4 * U
```

Only acknowledged durable coverage backed by measured allocation is
credited. Local Windows uses the confirmed staging identity, normal
non-sparse, non-compressed, non-encrypted attributes and allocation size
covering the file's logical length. Sparse, compressed, remote and
unmeasurable stages receive zero credit. Unix currently uses this
conservative fallback. The finalization-only recovery claim covers
checkpoint and publication overhead. Pending writes are included in the
remaining estimate until an accepted observation proves credit. Writes that
are visible to the OS but unacknowledged can therefore be charged
conservatively. The reserve for each effective volume is applied once, then
live claims are subtracted with checked arithmetic. A batch publishes
physical credit and the minimum observed caller-available bytes together.

The reserve is enabled by default at 512 MiB. Values from 128 MiB to
10 GiB are stored as bytes in the existing checked settings storage.
Turning protection off skips the capacity inequality. Identity,
availability, permission and actual I/O checks still apply. Reservations
are estimates held in the application, so external software, quotas and
filesystem maximum file sizes can still cause failures.

## Admission and recovery

The existing scheduler selects a Ready job, resolves its source and
revalidates the document and destination. It waits for a current storage
observation before acquiring a storage lease. It then reserves DC/file
capacity and durably records the admission before launching the loader.
A refused quote or registry write creates no stage. The sink validates the
lease again before opening a stage and checks it at checkpoint and
publication boundaries.

Queue registration pins one existing directory/volume identity per
destination folder during its existing synchronous path validation.
Capacity probes run off the main thread after a coalesced wakeup. Observations
older than 15 seconds are refused for admission. Known volume IDs group
jobs. Before discovery, directory paths group jobs. One worker task per
group uses caller-available samples for the group's destinations. At most
four local or unresolved groups and two known remote groups are in
flight, with up to 16 jobs per group per pass. Older observations take
precedence across groups. Within a group active jobs are checked first.
The monitor revisits active and storage-blocked work every five seconds.
Actual storage faults and pressure drains normally wait 15 seconds before
rechecking. Setting changes request a fresh observation. A probe result
must match the current session/job alias, probe serial, destination,
staging identity and terminal phase.

Insufficient space, read-only or unavailable storage stops additional
admission. Running affected saves detach payload work and checkpoint
through the same non-manual interruption path used for capacity drains.
Permission, write, flush, checkpoint, collision and replacement failures
preserve the last successful checkpoint and are recoverable where the
destination can be safely revalidated. Ready jobs can return to scheduling
after space or access is restored. Telegram retry deadlines, startup
authorization, Held and Paused remain authoritative. Playback can
continue through its independent consumer.

The V4 registry stays unchanged and contains no capacity snapshots or
volume lease. At launch, staged jobs have persisted device/file evidence
and must pass stage authentication. A restored job with no identified stage
requires explicit startup authorization even with startup resume enabled.
This protects a queued destination under a removed mount that has become
an ordinary directory. Before authorizing it, verify the intended volume in
Explorer. Within the same run a change to the pinned directory/volume is
blocked. The system cannot authenticate a stage created immediately before
a process dies and before its registry identity commits. It preserves this
unregistered artifact and refuses to adopt it automatically.

The account registry and completed history may be on a different volume.
A refused registry transaction leaves the last encrypted snapshot
authoritative and prevents loader start. A history flush failure retains
Finalizing. The bounded recovery path or a restart can reconcile the
published file and retry history.
The destination policy does not allocate account profile disk space.

## Shutdown and fault boundaries

Quit closes admission, stops scheduler wakeups and cancels pending
inspection/publication. Running loaders invalidate payload generations and
flush already accepted writes. A durable Downloading record already
recovers as interrupted, so quit can preserve it without a new main-thread
profile write. Queue disposition and manual intent remain durable.
Opening and publishing loaders receive a stop flag and a serialized
worker barrier. An unregistered stage that the worker itself created is
discarded only through owned-file cleanup. Gateway and registry calls do
not wait for network responses. The download manager's existing checkpoint
wait is 1,250 ms, within the application's 1,500 ms quit prevention budget.
The deadline allows exit with recoverable on-disk state. It cannot force
an OS filesystem call to return. Finalization and cancellation interrupted
in this interval reconcile on restart using their existing lifecycle.

The stage and checkpoint use the existing flush routines, including
`FlushFileBuffers` on Windows and `fsync` on Unix. Atomic name
replacement, a completed worker callback and physical power-loss
durability have different guarantees. OS caches, filesystem metadata,
devices and remote controllers can affect the last durable state.
Uncheckpointed or damaged ranges can be requested again.
[Windows FlushFileBuffers](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-flushfilebuffers).

## Diagnostics and M8

The existing opt-in trace emits `storage_state`, `storage_observed`,
`storage_reserve`, `storage_release`, `storage_outstanding`,
`storage_sink_failure` and `storage_history_refused`. Shutdown
adds `storage_shutdown`, `storage_shutdown_worker_done`,
`storage_shutdown_checkpoint` if a barrier failed and
`storage_shutdown_deadline` when it timed out. Volume numbers and job
aliases are run-local. A main-owner release may carry a worker handoff.
The parser reports unmatched main-owner events and observed balances.
Truncated captures and callbacks after trace end leave settlement unknown.

The standalone fixtures inject capacity snapshots and wrong directory or
device identities, and reuse short write, checkpoint refusal, readback
corruption and publication-crash fixtures. They do not instantiate Qt's
production scheduler or impersonate system-wide disk pressure. The
M8 inspection limit is three, with one in-flight operation per known
volume and one shared lane for unresolved volumes. Three blocked lanes
can still delay other stage verification.
Network shares may remain blocked when identities or quota observations
are unavailable. The application has no independent way to cancel a
blocked native filesystem query. M8 should test these conditions alongside
same-volume Windows recovery, account isolation, ordinary download
regressions, replay, playback and costs of periodic observation. See the
[Windows acceptance guide](advanced-download-manager-m7-validation-windows.md).

M8 requires an owner-controlled Unix destination directory for stage
writes, publication and cleanup. Descriptor-relative cleanup preserves
the parent identity and rejects replaced or multiply linked entries.
Unix still has a window between checking and unlinking the final name
against concurrent mutation by the same user. This remains a Unix public
release blocker. See the [final audit](advanced-download-manager-m8-final-audit.md#risk-register).
