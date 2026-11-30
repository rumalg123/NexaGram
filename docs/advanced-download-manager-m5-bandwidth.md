# NexaGram M5 bandwidth accounting

## Scope and settings

The application-wide cap covers managed document saves across authenticated
accounts. A job's individual cap applies in addition to the global cap.
Both default to Unlimited. Finite caps accept 32 KiB/s through 256 MiB/s
inclusive. One KiB is 1,024 bytes and one MiB is 1,048,576 bytes.
The global value uses the existing checked application preference transaction.
Individual values use the existing V4 field, with zero representing Unlimited.
A file selection changes the eligible jobs in one registry transaction for
its account. A failed write leaves the working limits unchanged.

Playback-only requests, automatic caching, unmanaged downloads, independent
HTTP downloads, uploads, exports and updates keep their native policies.
New managed jobs require Advanced mode. Previously admitted managed jobs
finishing under opt-out continue to use both caps. The global setting,
queue rates and manual intent survive restart. Token balances, measurement
samples and reservations belong to the running process. Restored jobs still
require the normal startup authorization and file admission.

## Admission, transmission and settlement

`Data::DownloadManager` owns one `Storage::DownloadBandwidth`. Each M3
transport permit owns one job bucket. `DownloadManagerMtproto` checks task
readiness, existing DC capacity and native request capacity before trying
the rate policy. The rate policy checks both buckets together under one
short mutex. An accepted attempt takes one outstanding reservation and
one pending-credit claim against both scopes. A loader that cannot obtain
a reservation keeps its offset eligible for a later pass. Time spent
waiting for initial credit consumes no native request window.
An unsent reservation's claim expires after one second. This lets a
ready file on another connection use the bandwidth while a cold or
disconnected route sets up. The original native request keeps its identity
and must reacquire both capacity and credit when it reaches the worker.

`DownloadMtprotoTask::sendRequest()` attaches the gate when it constructs
`upload.getFile` or `upload.getCdnFile`. The helper also accepts a gate on
`upload.getWebFile`, while the production queue admits supported persistent
Telegram documents. The gate travels with the serialized request. It runs
on the existing session worker as `SessionPrivate::tryToSend()` chooses
requests for the next encrypted message or container. Only this boundary
spends credit. Control messages and eligible unrelated requests can leave
while a gated payload request waits.

The gate runs again if the same serialized request is queued by
`Instance::Private::checkDelayedRequests()`, dependency and authorization
resends, or the session worker's `resend()` and `resendAll()`. It uses the
rate and clock at the new selection. An RPC waiting after an explicit
server error releases its payload-window reservation while keeping native
request identity, the M3 file permit and the original deadline. A replay
must take window capacity and acquire current tokens. Connection-level
retransmissions of a previously selected request retain that request's
native slot and spend fresh credit whenever selected again. M3's routed
`FILE_MIGRATE_X`, file-reference refresh, CDN redirect, reupload retry and
session retirement can instead produce a new task attempt through
`makeRequest()`. It acquires a fresh reservation on the current route.

CDN hashes, CDN reupload control, reference refresh and other protocol
control requests do not consume payload tokens. Existing CDN verification
and sink bounds still apply after receipt. Late callbacks for cancelled
requests follow the existing request-ID checks. Redirect or cancellation
releases the outstanding slot exactly once. An unsent request has no
transmission charge. An authorized attempt is never refunded, including on
a redirect, cancellation, uncertain RPC outcome or short response.
The last request pays for its full protocol limit of 128 KiB, and the
receipt and progress counters use their actual byte counts.

## Arithmetic and bounds

For a finite rate `R` bytes per second and request size `C = 131072`
bytes, capacity is `B = clamp(floor(R / 4), C, 4194304)` bytes. The
balance starts empty. In milli-bytes the refill is
`min(1000 * B, balance + elapsed_ms * R)`. The code saturates before
performing the multiplication. A backward clock reading produces
no refill. The wakeup delay is `ceil(deficit_milli_bytes / R)`
for each finite bucket, using the later of both deadlines. After a
finite rate change, accumulated credit is preserved up to the new
capacity. Enabling a finite rate after Unlimited starts with zero credit.
Unsent and replaying requests always apply the current rate. A reduction
honors ownership of already selected requests and preserves file progress.

At steady rate, authorized attempt bytes in any interval of length
`T` seconds are bounded by `R * T + B` per finite scope. The finite
outstanding-request ceiling is
`clamp(floor(R / (2 * C)) * C, C, 16777216)` bytes per scope, subject to
the smaller existing transport and sink capacities. The check includes
already reserved requests, including reservations made while Unlimited.
Existing reservations may exceed a newly reduced bound until they drain.
For stable rates, observed response bytes can include pre-interval
outstanding responses in addition to attempts authorized in the interval.
At a rate change, use the measured pre-change outstanding amount. A socket
can deliver an already authorized response in a shorter burst. Transport
framing, bytes from abandoned requests and duplicates discarded before an
RPC callback are outside these counters.

## Arbitration and wakeups

When the global rate is finite, a coalesced application wake collects
locally ready jobs from all tracked account/DC queues. It uses the M3
weighted rotation with the existing 4:2:1 weights and process-local
per-permit sequence numbers. A successful load advances the application
cursor. A skipped, individually capped, unready, or failed candidate does
not spend a turn. If no candidate can run, the earliest available token
deadline is armed, or progress waits for a real settlement. At Unlimited,
each native queue uses its existing M3 rotation while skipping jobs that
cannot meet an individual cap. No bucket is divided statically among
active jobs. A ready job can use otherwise unused credit.

This rotation governs new ready offsets and task-level reattempts. The
worker runs native retries of an existing serialized RPC in its normal
session order and charges the same buckets. Heavy native retry contention
can change the measured weight ratios. A separate coalesced timer on an
affected worker rechecks credit for queued serialized RPCs. A parked
request blocked by outstanding capacity waits for a capacity-release
notification. Neither path sleeps or polls the network. At 32 KiB/s,
one full request needs about four seconds of credit. The delay represents
bandwidth admission and creates no RPC timeout before the request is sent.
Managed response timing for the native adaptive request window uses the
last worker authorization. Waiting in the limiter is excluded from that
latency sample.

## Measurement and playback

The manager tracks callback-observed managed network payload once at the
RPC response boundary, before CDN validation. Cached data adds no network
bytes. Shared offsets originally owned by playback stay outside the gate.
When playback joins an unsent managed request, it can continue immediately
under native ownership. When it joins a sent request, the existing response
counts as managed if no later playback-owned resend was authorized. The
original managed charge stays spent in either case. A response after an
unmetered playback resend is ambiguous and is excluded from managed network
statistics. One physical response is never counted twice in the managed
aggregate. A file can progress faster than its configured cap when cache
or legitimate shared playback delivery supplies useful bytes.

Written and committed progress retain their original meanings. A useful
sample is the increase in unique accepted bytes after a sink acknowledgement.
The diagnostics classify the delivery as save network, shared playback or
cache. Rates use one-second monotonic buckets over at most 16 seconds and
require multiple observations. Per-file rate and ETA use useful progress.
Application-wide and current-account rates use observed managed network
payload. The ETA stays absent when speed evidence or remaining time is
insufficient. Recovery and reopening a transfer reset its useful rate
samples. Network waits, source recovery, finalization and manual state
continue to take precedence in presentation.

## Evidence and M6 boundary

M6 extends the worker gate with revocable route authorization, retry
deadlines and reversible playback ownership. This document records the
accepted M5 baseline. See the
[current recovery rules](advanced-download-manager-m6-protocol-recovery.md).

Enable M1 diagnostics with `TDESKTOP_DOWNLOAD_DIAGNOSTICS=1`. M5 adds rate
settings, per-job applied rates, pending reservation and settlement snapshots,
worker transmission timestamps, received and useful payload, and visible
bandwidth waiting transitions. Worker times are emitted at settlement,
with at most 16 attempt timestamps per RPC. Capture gaps, truncated attempt
histories and unresolved requests make quantitative totals incomplete.
The `bandwidth_wait` auxiliary mask uses 1 for global credit, 2 for file
credit, 4 for the global window and 8 for the file window. CDN validation
queue events are separate from `sink` write and checkpoint observations.
The parser distinguishes the reported byte categories and uses process-local
aliases. See the [Windows validation](advanced-download-manager-m5-validation-windows.md).

M6 remains responsible for the broader protocol and playback review.
Probe natural CDN and reference changes, routed capacity changes while an
RPC is parked, replay-heavy contention, and rapid playback ownership
transitions. The source audit covers the serialized worker gate, while
runtime evidence is needed to confirm the corresponding behavior. Network
layer retransmission and payload discarded before RPC delivery are outside
application-level measurement. Protocol payload shapes and error handling
follow Telegram's published documentation.
[Files](https://core.telegram.org/api/files),
[CDN](https://core.telegram.org/cdn),
[Errors](https://core.telegram.org/api/errors).
