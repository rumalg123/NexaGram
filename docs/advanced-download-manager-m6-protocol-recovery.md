# NexaGram M6 protocol recovery

## Request ownership

The account registry owns destination, verified checkpoint and queue intent.
The application scheduler owns one active permit per managed job. The
account transport owns its logical DC queue and the capacity policy for
the serving DC. The loader maps native RPC IDs to current offsets. A
serialized request shares an authorization object with that map. The
MTProto worker selects attempts. The main thread applies admission,
routes, deadlines and consumer ownership.

| Transition | Ownership and settlement |
| --- | --- |
| Prepare | M3 verifies the source, destination and account before creating the permit. A direct sink or shared reader supplies an eligible missing offset. |
| Queue | M5 reserves the existing payload window under the file permit. The native RPC keeps its identity while it waits for a worker. An unsent bandwidth claim expires after one second. |
| Authorize | The worker checks the retry deadline and live permit, then the serving-route decision and bandwidth. Active playback can authorize its own attempt. The worker records when it selected the attempt and leaves native message IDs and containers intact. |
| Receive | The native handler correlates the RPC, settles the reservation and delivers eligible bytes to the loader. CDN bytes must pass origin hash verification before they can reach the sink. Only useful writes and checkpoint commits change persistent progress. |
| Park | A decoded server error releases its occupied byte slot. The serialized RPC, its offset and native deadline remain owned. A short wait can replay under the same permit. |
| Drain | A route conflict or a wait with at least ten seconds left can release the file permit through the existing suspend and checkpoint path once its save-only work is safe to retire. Route authorization closes before that check. Response-uncertain work retains ownership. Shared playback can keep its RPC. |
| Restart work | Admission rechecks account, source, queue intent, route and rate before recreating work. Source refresh, migration and CDN transitions use new task-level attempts for the affected offsets. |
| Cancel | Task settlement closes the gate before MTProto cancellation. Gated cancellation removes the queued or sent RPC by request ID without reading a worker-owned message header or recreating a retired session. Existing attachment and sink generations reject stale work. |

Settlement is idempotent for an RPC, including cancellation and destruction.
An unsent claim releases its reservation. Authorized payload keeps its
token charge. SessionPrivate::tryToSend() controls containers,
acknowledgements, service messages and native resend order.

The main thread publishes route decisions before dispatch and after
relevant changes. Worker decisions use the shared reservation mutex.
Reservation methods hold no network or UI lock and invoke no callbacks.
Main-thread cancellation drops the reservation lock before removing request
map entries. Native session maps keep separate lock scopes. A permit
remains revocable while a serialized request still references it.

## Reconnection, deadlines and DCs

Network restoration wakes the transport and admission schedulers. The
worker keeps the native connection and resend machinery. A slow route
releases its unsent bandwidth claim. Held and Paused intent remain durable.

An explicit server retry is latched before deferred replay can run. The
transport keeps the latest observed deadline for the document in that
account. Queue actions, priority and speed settings leave it in force.
The worker also retains the exact RPC deadline. FLOOD_WAIT and
FLOOD_PREMIUM_WAIT for managed work use a bounded encrypted account
preference with wall-clock expiry. It restores up to 128 current document
deadlines into the new process's monotonic clock after checking the
authenticated account ID. The preference uses the
existing encrypted account format. M8 checks atomic preference and
account-map publication immediately, keeps the process-local deadline,
and retries a refused write after five seconds. A crash before a successful
write, an unusable wall clock or a full snapshot can leave deadline
enforcement to the server. Ordinary transport backoff and source lookup
timeouts are process-local. Premium notifications still come from
MTProto. A mandatory wait can show a Ready job's countdown. Held and
Paused retain their own status.

An explicitly rejected managed payload on FILE_MIGRATE_X retires the old
RPC and queues the same missing offset for the new serving DC. The same
job retains its application permit. Repeated or same-route redirects
surface a recoverable transfer failure. Work that has not been sent, or
was definitively rejected, requires strict capacity. When a capacity change
leaves older attempts unresolved, the earliest applicable owner can replay
outstanding work on an eligible route while fresh work waits. The
application drains at safe boundaries. Authorization export/import and
permanent authorization failures use the native MTProto paths. Native
competitors and unresolved work may delay permit release.

## References, sources and CDN

ApiWrap::refreshFileReference() coalesces requests by origin within the
authenticated account. The guarded callback needs the original RPC to
still own the offset. M6 rechecks the durable job's document, size and
permissions before reusing a reference for the save. Three refresh
retries are allowed per managed offset. An unchanged, missing or rejected
reference follows persistent failure recovery. Existing alternate-source
scans, identity verification and sidecar checks remain in use. A stalled
source lookup releases its preparation slot at the existing timeout and
carries any known native deadline forward. A save-only reference refresh
also times out to recoverable failure after 15 seconds. Its shared native
metadata request can continue for other consumers.

A new CDN context retires requests from the old context and queues
still-missing offsets once. Buffered plaintext and hashes from the old
context are discarded. The request geometry stays at 128 KiB. CDN
ciphertext is decrypted using the existing AES-CTR implementation.
The returned range must match the origin-supplied length and SHA-256
digest before it can reach the file. Data awaiting hashes occupies the
existing loader/sink window. Hash and reupload control RPCs remain outside
the payload buckets. Invalid CDN tokens or repeated reupload requests return managed payload to the
master DC using upload.getFile. A mismatched hash fails its affected
offset and preserves verified progress.
[Telegram file references](https://core.telegram.org/api/file-references),
[file downloads and hash ranges](https://core.telegram.org/api/files),
[CDN verification and token recovery](https://core.telegram.org/cdn).

## Playback and measurements

The reader tracks current per-offset playback and save interests. Download
attachments and playback generations remain independent. Playback stops and
seeks release only its own interest. A shared offset returns to managed
ownership in the same RPC when playback leaves. Playback can take over
an unsent managed offset without retaining its bandwidth claim. An already
authorized attempt keeps its charge. Save pause and cancellation remove
save interest while genuine playback continues. An offset-specific save
failure is delivered to the save consumer. Cached deliveries add no
managed network bytes. Useful file progress can exceed the managed rate
through valid cache or playback reuse. Cancellation retires stale
playback speed samples. Remote streaming keeps a revocable authorization
object per live RPC so a save can join playback already in progress.

| M5 finding | M6 classification and disposition |
| --- | --- |
| Native RPC retries use native session order | Native protocol constraint. Managed body attempts pass the worker gate. Exact weighted native replay ordering would require coordination across worker message queues and could delay recovery. |
| Replay-heavy workloads shift priority shares | Fairness limitation. New requests and task-level retries keep the 4:2:1 rotation. Expired claims, safe drain and retry deadlines free capacity. Native replay and unresolved responses still affect measured shares. |
| Responses dropped before callback delivery lack payload attribution | Measurement limitation. The client correlates decoded callbacks with live RPC aliases. Unknown, discarded or duplicate transport replies cannot be attributed safely to a managed job from this layer. |
| Playback takeover can mix attempt attribution | The irreversible ownership transition was a correctness defect. Shared offsets can now return to the remaining owner. Mixed unresolved attempts may still yield an ambiguous response. The managed speed meter excludes it and the trace records its size. |
| Socket retransmissions are outside the counter | Native protocol and measurement boundary. TCP retransmission and MTProto repair of a response remain native. A repeated managed RPC body needs new authorization. |

Telegram controls concurrent file guidance, server retries and the Premium
experience. The diagnostics measure application payload at the RPC boundary.
[Client configuration](https://core.telegram.org/api/config),
[Telegram errors](https://core.telegram.org/api/errors),
[DC migration](https://core.telegram.org/api/datacenter),
[client optimization](https://core.telegram.org/api/optimisation),
[MTProto service messages](https://core.telegram.org/mtproto/service_messages),
[acknowledgements and resends](https://core.telegram.org/mtproto/service_messages_about_messages),
[protocol description](https://core.telegram.org/mtproto/description).

## Diagnostics, tests and M7

The managed_ownership_begin event links a tracked RPC to its bandwidth
lifecycle. The bandwidth_transmit event includes the run-local RPC alias,
attempt ordinal and worker timestamp. The managed_replay_route event
identifies permission for fresh work and unresolved replay. Deadline,
expiry, reconnect, reference, playback join/leave, ambiguous reply and
account teardown events supplement the existing CDN, sink and cancellation
observations. An open RPC alias can reflect active work or a trace gap.
Diagnostics remain disabled by default.

The standalone tests exercise production reservation and consumer policy
with fake times, route permissions, server parking, playback changes and
account preference fixtures. Existing queue, attachment, sink and integrity
tests remain in the suite. The
[Windows guide](advanced-download-manager-m6-validation-windows.md) covers
deterministic faults and production observations. Telegram errors require
natural triggers. M7 adds disk protection and shutdown durability.
M8 covers checked deadline persistence and the final acceptance gates.
