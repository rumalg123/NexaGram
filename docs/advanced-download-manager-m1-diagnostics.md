# NexaGram M1 download diagnostics

M1 observes the current downloader before implementing Advanced Download
Manager policy. A Debug build enables the capture only when the launch
environment contains `TDESKTOP_DOWNLOAD_DIAGNOSTICS=1`. Unset the variable
or set it to `0` and restart to disable it. Neither `-debug` nor
`-testagent` is required. Use the
[Windows procedure](advanced-download-manager-manual-validation.md) for
the exact build, launch, collection and analysis commands.

## Log and correlation

Each enabled process creates a separate
`download-diagnostics-XXXXXX.log` in the client's working directory
when the first account is tracked. The usual `log.txt` records a single
activation or writer error message. The separate diagnostic log contains
only controlled event names, counters and run-local aliases. The hooks
never serialize native identities, pointers, raw RPC error text, message
contents or paths. A diagnostic file's sizes, times and DC numbers still
describe fixture activity. Share the separate capture and fixture notes.
Keep the regular client logs private.

`NDM1` lines contain monotonic elapsed milliseconds (`at`), a flush batch
number (`batch`), and an `event`. Use `account` and `file` to join document
save, queue, transport, sink and row events. Several `task` aliases can belong
to one file, including a new task after resume or a separate preload.
`job` identifies the pending record within the process. `rpc` identifies a
tracked request when a request-level event is emitted. Logical `dc` is
the scheduler's task DC. `route` is the bare DC of the request's known
route after assignment, CDN redirection or migration. `session` is the
download-session index. Every alias is scoped to a single capture. Use
fixture labels and sizes to correlate restarts and different accounts.

Diagnostic counters are collected on the main thread. The helper batches
output every 500 ms, samples selection and budget checks up to once per
account and logical DC per 250 ms, and records up to 32 candidates per
selection sample. It rate-limits repeat same-priority enqueue detail and
keeps a cumulative repeat counter. The writer caps a batch at 512 normal
rows and each file at 32 MiB. A `gap` reports lost observations, while
`candidates.queued` versus `observed` identifies an unsampled queue tail.
The writer labels a size-limited capture. A forced exit or write error can
omit the final batch. Use uninstrumented comparisons for timing-sensitive
findings, because the sampled readiness checks and batched writes have
observer cost. M1 reports observations of the current scheduler.

## Events

| Event | Evidence |
| --- | --- |
| `trace_start`, `trace_end`, `trace_limit`, `gap` | Format version and sample periods, clean capture close, file size cap, and count of omitted observations. A clean close with gaps still has incomplete coverage. |
| `account_start`, `account_end`, `application`, `shutdown` | Account attachment and teardown, app inactive flag, and the download manager's shutdown gate. App inactivity is a process-wide signal. Use fixture notes for changes between two windows of the same app. |
| `app_config` | Initial or refreshed snapshot of the two production config reads. `small` and `large` are actual integral values when available. A status of 1 is a positive integer, 0 is absent or nonnumeric through the typed getter, and 2 is outside the positive-integer form. Zero and exact negative integers retain their observed numeric value. Other invalid forms use 0 with status 2. The read issues no extra RPC and applies no fallback or cap to the scheduler. |
| `document_save`, `automatic_save` | Entry to `DocumentData::save`. `value` is the document size in bytes and `aux` records whether a destination was supplied. The entry can precede permission or cache decisions and does not guarantee a transfer. |
| `enqueue`, `reenqueue`, `priority_demoted`, `queue_remove`, `task_end` | Current and previous queue priority, repeat enqueue, generation demotion to −1, queue removal, and the end of an observed task. Enqueue rows include the known size, backend, and direct-loader automatic flag. `kind=other` covers uncategorized native tasks. |
| `window`, `session_window`, `window_totals`, `session_timeout` | Logical DC bytes and chosen session candidate, actual per-session requested bytes and budget, cumulative decision and full-window counts, and timeout session index. `selected_session=-1` means no session passes the existing test. `accounted_requests` includes control work charged at the current part size. Session retirement can temporarily raise accounting above the nominal window. |
| `candidates`, `candidate` | Sample of an actual decision with a viable window. The header gives the picked task alias (`selected=0` when there is no known winner), priority restriction, full queue count and sample coverage. Each row gives queue position, priority, readiness, dispatch count and RPCs outstanding or parked. `kind=selected` is the real decision. `later` and `priority` distinguish a sampled ready task later in the scan and a ready task outside the eligible priority band. `not_ready` is the sampler's reading of the task's predicate at that decision. |
| `first_send`, `task_totals` | First payload admission and cumulative sent/replied chunks, raw received payload bytes, and parts delivered to the loader after transport checks. `delivered` is the parser's transport completion measure. The samples also report canceled, failed and direct redirect settlements, outstanding and parked RPCs, peak outstanding, first/last admission, last payload receipt, and maximum time between same-task admissions. Route, offset and session describe the most recent payload dispatch or subsequently observed route update. |
| `rpc_error`, `server_wait`, `premium_wait`, `rpc_backoff`, `authorization_wait`, `rpc_replay`, `file_migrate`, `rpc_end` | Error code, server-directed wait or backoff seconds, waiting for auth import, replay by the existing code, route change, and terminal disposition for an exceptional, parked or CDN control RPC. Disposition is 0 success, 1 redirect, 2 cancel or 3 failure. These rows contain no raw server error strings. |
| `reference_refresh`, `reference_refreshed`, `reference_unchanged` | The task requested the native source-based reference refresh, obtained a new reference, or received one that leaves the request invalid. Only lifecycle flags are captured. |
| `cdn_redirect`, `cdn_reupload_needed`, `cdn_control_send`, `cdn_token_retry`, `cdn_hash_invalid` | CDN route and offset, reupload request, hash/reupload RPC issue, token fallback and rejected chunk offset. CDN payload bytes can appear in `received` before the hash passes. Failed or unchecked parts do not increment `delivered`. |
| `registry_absent`, `registry_locked`, `registry_read`, `registry_read_done` | Discovery of the account registry, refusal to obtain its lock, beginning of asynchronous read, and number of decoded jobs or −1 when reading/decoding failed. |
| `job_registered`, `job_discovered`, `job_state`, `job_retire`, `history_committed` | Durable new pending record, decoded old record, requested registry lifecycle transition (`value`) and write outcome (`aux`), retirement and acknowledged completion history. The states are the existing `PendingDownloadState` enum. |
| `scan_start`, `scan_end`, `resume_requested`, `source_start`, `source_end`, `source_valid`, `source_timeout`, `source_unavailable`, `source_retry`, `source_switch` | Recovery inspection, result and inspected bytes, explicit resume request, message-source request and completion, validation result, timeout, and change to a verified alternate. `source_end` is the lookup result arriving and precedes local authorization and identity checks. Compare the timestamps of each matching start and end before blaming the scheduler. |
| `sink_open`, `sink_open_done`, `sink`, `sink_reset`, `sink_suspend`, `sink_failure`, `sink_publish` | New/recovery open, result and verified bytes, outstanding offsets and queued writes, generation invalidation, pause intent and registry success, worker failure, and entry into finalization. `sink` includes written and committed bytes, cap and per-batch peaks. Sustained cap occupancy with pending writes and no acknowledgements supports sink backpressure. Outstanding offsets alone include network work. |
| `stream_attach`, `stream_detach`, `task_totals.playback/save/shared` | Persistent save attachment and release, plus cumulative remote offset ownership observations on the shared task. Ownership counters count demand, including coalesced offsets. Use the separate transport counters for bytes and requests. |
| `row_registered`, `row_unhidden`, `row_progress`, `row_removed`, `pending_row_shown`, `pending_row_hidden`, `pending_ui_flush` | Native row bookkeeping, accumulated change notifications, synthetic pending row lifetime and the coalesced pending update signal. These observe the model. Actual widget painting and whether a row is on screen need the scenario notes. |

M2 reuses the same capture for durable queue events. See the
[M2 event descriptions](advanced-download-manager-m2-persistence.md#diagnostics)
for the queue metadata fields and the registry write outcome.

## Reading the evidence

- Repeated `candidate` rows with stable `sent`, `ready=1`, and a different
  selected task are evidence of observed selection loss. The parser only
  joins nearby usable samples and closes a span when evidence is missing.
  It reports possible starvation, with no inference of continuous
  readiness between probes.
- Full windows, outstanding requests, explicit waits, and replay timing
  help attribute a stall to transport. A filled window without responses
  can also reflect RTT or disconnection. The helper observes no packet
  timestamps or retransmissions inside the transport worker.
- Disk acknowledgements and durable bytes move independently of network
  arrivals. A quiet interval before `sink_open_done` or `source_valid`
  belongs to preparation until the trace shows eligible chunk work.
- Client payload receive rate is distinct from wire and verified-file
  throughput. The parser uses first dispatch to last payload reply. Common
  receive batches establish overlap at the capture granularity. An RPC
  delivered once for two consumers counts once. Cache-only work can move
  sink or row counters without raising the receive total.

`Main::AppConfig::refreshed` observes the existing `help.getAppConfig`
path. Use `kind=refreshed` to report values received in this process.
An initial value can come from configuration already available when the
session is tracked. The official examples give five for small files and two
for large files. Report the captured values or mark that the server response
was unobserved. Treat the 20 MB size split and the effective routed DC for
replayed chunks as points to confirm before implementing policy.
[File API](https://core.telegram.org/api/files) ·
[Client configuration](https://core.telegram.org/api/config) ·
[Client optimization](https://core.telegram.org/api/optimisation) ·
[RPC errors](https://core.telegram.org/api/errors) ·
[CDN handling](https://core.telegram.org/cdn)
