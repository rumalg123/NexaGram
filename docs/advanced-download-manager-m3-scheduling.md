# NexaGram M3 scheduling

M3 coordinates managed file admission across authenticated accounts while using
the existing persistent loaders and account MTProto download managers. Managed
downloads require Advanced opt-in and activated resumable downloads. The
internal checked setting `downloads.advanced.active_limit` defaults to 2 and
accepts 1–8. Queue mode, intent and startup policy remain in the existing
settings and V4 registry. The Windows overlay controls these settings for
validation. [Windows procedure](advanced-download-manager-m3-validation-windows.md)

## File admission and ownership

`Data::DownloadManager` runs admission on the main thread, coalescing pending
wakeups. A stable account ID and job UUID identify each candidate. Relevant
registry changes, loader transitions, completed inspections, source observations,
reachability, account work, retry deadlines and policy refreshes wake admission.
The settings cap counts managed permits across accounts. Up to two managed
source lookups and two managed loader preparations may be pending. Existing
recovery inspection remains serialized on its worker path. Source lookup work
does not acquire a payload permit.

The coordinator checks durable Ready intent, the startup latch, registry lock,
inspection, retry deadlines, account and source identity, current permissions,
document size, destination and any existing save loader. Recovered sources
use the native message lookup. Loaded sources can be revalidated locally and
file-reference refresh remains on the existing path. Admission acquires one
account transport permit, then durably clears `deferred` and prepares the
existing loader. Registration failure releases the permit before loader
creation. If the process exits after publication, an empty stage remains a
valid `Initializing` recovery case. The sink owns verification and stage
identity through the existing worker protocol.

`queuedDownloads()` distinguishes queued, preparing, active, blocked and
draining work. Preparation uses assigned file capacity until the loader
starts or fails. Pause commits intent, stops the backend and suspends the
sink. Cancellation uses the existing checkpoint ownership rules and
tombstone. Finalization releases payload capacity after detachment and
settlement. The same reservation is released on failure, cancellation,
source loss, retirement or account teardown. Checks on the stable job ID
keep release idempotent. A shared request can transfer ownership to playback
when playback joins the offset. The save still consumes only one file permit.

Changing the application cap upward allows new admissions. Reducing it
leaves existing transfers running and stops new admissions until usage falls
below the new cap. A reduced DC limit or conflicting destination route can
block new payload chunks on an existing file. Already-owned requests settle
under their original ownership. Once those requests settle, the loader can
suspend at a verified checkpoint and release the permit. The saved job
remains Ready for a compatible opening. Opting out stops new managed
admissions. In-progress managed files finish through their existing permits.

## Telegram DC policy and request ownership

The existing `Main::AppConfig` supplies `small_queue_max_active_operations_count`
and `large_queue_max_active_operations_count` per account. Values must be
integers from 1 through 64. A malformed refresh keeps the last valid limit.
Initial fallbacks are 5 Small and 2 Large. Telegram documents a 20 MB split
and omits the exact-boundary case and a byte value for that split. Telegram's
Android client uses `20 * 1024 * 1024` bytes in `FileLoader`. M3 uses that byte
boundary and conservatively treats equality and unknown sizes as Large.
Verified managed jobs have a known positive size.
[Telegram file parallelism](https://core.telegram.org/api/files)
[Telegram client configuration](https://core.telegram.org/api/config)
[Telegram Android FileLoader](https://github.com/DrKLO/Telegram/blob/master/TMessagesProj/src/main/java/org/telegram/messenger/FileLoader.java)

A managed permit charges the logical file DC and the known routed DC in the
appropriate size class. Accounting includes other managed permits and native
document work with outstanding requests. It counts distinct document identities
per account and DC, including shared streaming work once. Native traffic and
playback retain their own dispatch path. They can create a capacity conflict,
in which case managed dispatch waits or drains. Existing native operations
keep their native admission behavior.

The task keeps the original logical DC for the existing session-window
byte counters. It records the actual physical route for payload capacity.
CDN redirection updates the route before further managed payload dispatch.
`FILE_MIGRATE_X` on a managed payload settles the original task request and
requeues its offset for normal capacity and window checks on the new route.
Native migrations keep the MTProto replay path. CDN authentication, hash
checking and reupload keep the existing control path. No new configured
sessions, request-window increases, chunk size, registry version or sidecar
format are introduced. [Telegram CDN protocol](https://core.telegram.org/cdn)

A delayed native request retains task and permit ownership until replay,
cancellation or settlement. Replaying such a request keeps its already
accounted request slot. If local cancellation or a CDN route rewrite removes
a parked managed request, the session retains the original retry deadline
for the document and defers managed admission until that deadline. This
runtime cache is session-local. The server remains authoritative across
process restarts. The existing Premium notification and retry mechanisms
remain in use. [Telegram error handling](https://core.telegram.org/api/errors)
[Telegram client optimization](https://core.telegram.org/api/optimisation)

M6 extends these rules with route authorization at the native worker,
safe permit drain during long waits, and wall-clock expiry for managed
flood waits stored in the encrypted account preferences. See the
[current recovery rules](advanced-download-manager-m6-protocol-recovery.md).

## Fairness

A newly Ready account competes using rotation after the last account admitted.
Within an account, priority and the persisted rank determine ordinary order.
`downloadQueuedNow(id)` durably releases a Held or Paused item and gives it
preference for the next compatible opening. Earlier preferences go first.
At 30 seconds of eligible wait, an aged account and priority band can move
ahead of fresh preferences and High arrivals. Its first compatible row by
persisted rank gets the opening. The oldest eligible row supplies the band
age. Held, paused, unverified-source and retry-wait periods do not earn age.
Selections can skip a candidate without a usable source, storage or DC slot.
Aging never preempts an active transfer. Manual mode keeps held jobs held
until an explicit release. Runtime preferences and age are process-local.

At the logical DC's existing request window, managed readiness is evaluated
separately from native readiness. The scheduler walks a cyclic cursor across
rounds and stable admission sequences. High has four positions, Normal two,
and Low one. With one continuously ready file in each class the cycle is
`H N L H N H H`. With equal priorities the two or three ready files rotate
in sequence order. Unready files consume no opportunity. A successful send
advances the cursor. Re-enqueue and progress events leave it in place.
Changes to priority update the available rounds without reopening a file.
Each admitted request consumes one opportunity, including a short final
response. The weights describe opportunities and do not predict throughput.

When both native and managed work are ready, the scheduler alternates between
the two classes. The shared reader exposes playback offsets through the native
path and save-only offsets through managed scheduling. Playback can promote
a shared offset with no second RPC. With no managed reservation the original
native queue remains the selection path.

## Evidence and boundaries

The M1 opt-in trace stays disabled by default. `admission_wake`, `admission_cap`
and `admission_cap_drain` show application counts. `admission_small_limit`
and `admission_large_limit` show validated limits. `admission_attempt` reports
priority and aging, `admission_success` reports active count and cap, and
`admission_dc_block` records logical DC and Small membership. `admission_rotate`
marks a change in the admitted account. Destination,
write and loader rejections have separate events. `permit_acquire` and
`permit_route` report logical and routed DC. `permit_release`, `permit_drain`,
`permit_shared_playback`, `permit_retry_deadline` and `admission_shutdown`
observe ownership changes. `managed_dispatch` gives the weighted round and
session index. The existing job, file, task and request aliases correlate
these events without exposing persistent identifiers or paths.

The scheduler needs maintainer validation on live routes, especially a
DC cap reduction during delayed RPC replay, media playback joins during
seek, and repeated CDN redirection. Sampled trace gaps limit conclusions.
M4 can use the internal operations and queue snapshots. M5 owns request
byte budgets, wire-rate limits and progress presentation. The current
per-job rate remains persisted metadata.
