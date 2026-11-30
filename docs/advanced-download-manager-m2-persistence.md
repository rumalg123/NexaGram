# NexaGram M2 persistent download queue

M2 adds durable queue metadata to the existing authenticated account
registry and adds internal queue operations to `Data::DownloadManager`.
New managed jobs stay dormant. The ordinary document download and
resumable paths still use their existing loaders. In M3, an admitted job
will pass from the queue to those loaders after source and destination
checks. M2 exposes no queue menu actions or settings UI.

For the follow-on admission implementation, see [M3 scheduling](advanced-download-manager-m3-scheduling.md).

## Registry V4

The payload remains the account-local encrypted registry under
`pending-downloads/<session-id-hex>.bin`. The basename incorporates the
authenticated account and test-network bit. The registry lock and
`QSaveFile` transaction remain in use. The payload limit is 2 MiB and
the inventory limit is 64 total pending records per account, including
ordinary incomplete downloads and cleanup tombstones.

V4 uses the same `QDataStream::Qt_5_1` encoding and byte order. The header
remains a `quint32` magic `0x36475052`, `quint32` version, `quint64`
account, and `quint32` record count. All original records use the complete
V3 layout with checkpoint key and alternate-source triplet. An appendix
contains a `quint32` queue entry count and the following fields for each
managed entry, in order.

| Field | Encoding and constraint |
| --- | --- |
| Job UUID | `QUuid`, 16 bytes under this stream version. Refers to one base record. Every referenced UUID occurs at most once in the appendix. |
| Order | `quint32` range 1–64. Unique account-wide, including across priority bands. Gaps are legal after removals. |
| Priority | `quint8`. Low = 1, Normal = 2, High = 3. |
| Disposition | `quint8`. Ready = 1, Held = 2, Paused = 3. Held and Paused identify mutually exclusive explicit user intents. |
| Flags | `quint8`. Bit 0 marks a job whose staging has been deferred. All other bits must be clear. |
| Bytes per second | `qint64`. Zero means unlimited. A finite limit is 32,768–268,435,456 bytes per second. |

The appendix contains at most the base record count. Unknown versions,
duplicate or unknown IDs, duplicate/out-of-range ranks, invalid fields,
incompatible lifecycle states, truncated data, wrong accounts and trailing
bytes fail closed. Existing readers reject version 4 and preserve the file.
Use a compatible build to manage its records. This remains true when a V4
account no longer has managed entries.

### Legacy records and migration

V1, V2 and V3 continue to decode with their original field boundaries. A
record without appendix metadata remains on the ordinary lifecycle. Its
queue defaults are Normal and unlimited, with legacy order by persisted
start time and UUID. Legacy `Paused` still represents a manual pause.
Ordinary updates continue using the smallest applicable legacy version.
Reading and inspecting a registry does not promote its format.

The first successful advanced queue write chooses V4. That choice stays
with the account snapshot for later writes. Existing UUIDs, checkpoint
keys, source identifiers and backups, destinations, staging identities,
and partial and sidecar bytes are preserved. V4 does not alter sidecar
authentication, chunk verification, or the 128 KiB chunk format.

## Lifecycle and recovery

| State or intent | M2 behavior |
| --- | --- |
| Fresh queued | `Initializing` lifecycle with the deferred flag, an empty staging identity and no overwrite intent. Ready, Held, and Paused are all legal. A fresh job reserves its destination and participates in duplicate detection without a loader, a stage file, or disk inspection. |
| Ready | Eligible for future admission when the queue is enabled, any startup hold is released, inspection is settled, and the dormant lifecycle permits transfer. Persisted `Downloading` with no live loader is an interrupted transfer. M2 never admits it. |
| Held | Explicitly released with a Ready update. Manual queue mode applies this default to new jobs. Mode changes preserve existing record intents. |
| Paused | Explicitly released with a Ready update. Legacy `Paused` inside V4 must carry Paused disposition when it is a managed record. An explicit release of a staged `Paused` or `Retryable` record changes the lifecycle to `Interrupted` and keeps its stage identity. |
| Active or interrupted | A persisted `Downloading` managed record requires Ready. Existing staged records keep their verified contents. An explicit update of a dormant `Downloading` job first records `Interrupted` in the same transaction. |
| Retryable or unavailable | Remain distinct from runnable lifecycle states. A Ready update can explicitly requeue `Retryable`. `Unavailable` needs source recovery before it can be admitted. Legacy retry and backup-source behavior remains in its existing path. |
| Finalizing | Requires Ready when managed. It can reconcile a published final file or finish a fully committed stage using the existing worker and history path. It is ineligible for payload admission. |
| Cancelling | May retain any prior disposition. It is never eligible. Existing cleanup verifies artifact ownership; a fresh deferred tombstone can retire only when the unowned artifact paths are absent. |

Queued records reload even with Advanced or resumable mode disabled.
They keep their durable disposition. A transient startup hold is latched
if startup resume or Advanced mode was disabled when the account loaded.
An explicit Ready update releases that hold after commit. Managed rows
stay out of the legacy Downloads actions during M2, and native Resume or
alternate-source launch cannot start them.

Legacy jobs use their normal startup setting, including existing inspected
partial recovery, manual pauses, cancellation and finalization. An inactive
persisted `Downloading` record presents as Interrupted without rewriting
the registry on discovery. A later durable action or reconciliation can
still write the registry as before.

## Internal operations and transactions

Call the `Data::DownloadManager` methods on the main thread.
`enqueueDownload` and `enqueueDownloads` take the stable account identity,
loaded source message, exact document or variant ID, and a normalized
absolute destination. Intake checks the existing persistent-source policy,
the current native loader, profile and account reservations, and the
destination and parent. New paths use the canonical parent and require an
unused filename. A conflicting or invalid row rejects the entire batch.

`queuedDownloads(account)` returns managed snapshots in High, Normal, Low
order with ranks within each band, including eligibility and startup hold
readings. `updateQueuedDownload(id, update)` sets priority, disposition,
and/or rate. An explicit disposition can adopt an inspected dormant legacy
job that already owns a stage. A live loader or an ongoing source request
blocks adoption. Priority changes append to the new band's tail.
`reorderQueuedDownloads` accepts a complete UUID permutation of one
priority band and `moveQueuedDownload` moves a job up, down, first or last.
These edits use stable UUIDs even when the registry's physical record
order differs. `cancelQueuedDownload` records a tombstone through the
existing cancellation path and can explicitly manage existing jobs even
while Advanced mode is off. Caller-facing cancellation confirmation
remains the responsibility of the future UI.

Operations return `Applied`, `Disabled`, `Unavailable`, `NotFound`,
`Invalid`, `Conflict`, `Full` or `WriteFailed`. Enqueue returns committed
IDs only on `Applied`. Registration, reorder and updates work on a copy
of the account snapshot. The account lock, existing encrypted write,
flush and atomic commit must succeed before replacing the in-memory
snapshot, clearing a runtime hold, or publishing queue notifications.
Account registry discovery and artifact inspection remain worker tasks.
Verified partial ownership and writes remain with the existing sink.

## Settings and M3 boundary

The checked preference map stores internal Advanced opt-in and Manual
queue mode. Opt-in defaults off, Manual defaults off, and managed edits
require activated resumable downloads. New entries are Ready in Automatic
mode and Held in Manual mode. Startup resume and cancellation confirmation
keep their prior meanings. The concurrency setting, Telegram DC caps,
weighted scheduling, global bandwidth enforcement, per-job rate
enforcement, and disk reserves are reserved for future milestones.

M3 should consume eligible snapshots only after checking its own slot
and DC policy and revalidating the source and destination. It must durably
clear the deferred flag before the existing stage identification sequence.
If interrupted after clearing the flag, use the existing `Initializing`
reconciliation and ownership checks. A deferred record never enters the
legacy source resolver. Admission needs its own call site and cleanup
integration for managed live loaders.

## Diagnostics

Enable the existing Debug `TDESKTOP_DOWNLOAD_DIAGNOSTICS=1` capture.
`queue_registered` identifies a newly committed job. `queue_restored`
and `queue_disposition` record disposition as `value` and rank as `aux`.
`queue_priority` gives priority and rank, `queue_order` gives rank and
priority, and `queue_rate` records bytes per second. `registry_queue_format`
marks the first V4 publication and `registry_write_failure` records the
attempted inventory count. These use the existing process-local aliases.

Compilation and tests are maintainer-owned. Use the
[Windows validation procedure](advanced-download-manager-m2-validation-windows.md)
for the exact commands and acceptance cases.
