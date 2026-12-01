# NexaGram stabilization issue register

S1 starts from `dev` at `8bf369cfadf2713080d10576a0646f97983a8a2f` (NexaGram `1.0.3.beta`). This register tracks the NexaGram-specific stabilization scope and records inherited findings separately.

## S1 download integrity and filesystem safety

The maintainer conditionally accepted S1 for Windows based on the verified local NTFS implementation. Unix cleanup runtime verification, repeated checkpoint publication and source-name substitution remain open. Windows directory symlinks, network shares, physical power loss, the full application build and combined runtime validation remain outstanding. Linux and macOS distribution remains blocked. Stable release approval remains pending.

| Finding | Source evidence and trigger | S1 disposition |
| --- | --- | --- |
| T03 · Release blocker on Unix | The original `RemoveOwnedName()` in `persistent_file_sink.cpp` called `fstatat()` and then `unlinkat()` with the final name. The pinned directory, owner check and advisory stage lock did not prevent a process running as the same user from swapping that entry. | Fixed but partially verified. `PersistentFileSink::cancel()` and `removePublishedCheckpoint()` defer deletion of present artifacts on Unix. Unknown or replaced entries remain untouched. Authenticated partials and cancellation tombstones survive. The Unix fixture remains unexecuted. |
| T04 · Checkpoint replacement race | `PersistentFileSink::checkpoint()` checked the existing record and then called `QSaveFile::commit()`. Atomic publication could replace the file present at commit time even if it differed from the verified file. | Fixed and verified on local NTFS. `writeCheckpoint()` on Windows uses handle-based exclusive renames and retains the previous authenticated record through interruption. Not fixed on Unix, where the repeat path still uses `QSaveFile`. |

### Windows publication and recovery

`PersistentFileSink::writeCheckpoint()` reopens the current record with delete access, shares only read access and verifies the opened file against the current sink. A rename of that handle, with replacement disabled, moves the old proof to `.resume.previous`. Publication renames the flushed, exclusively created new file to `.resume`, also with replacement disabled. A competing file at either name prevents the corresponding rename. If publication fails, rollback can restore the previous record only to a vacant primary name. If it cannot, the previous authenticated record stays at `.resume.previous`.

An absent primary allows resume and finalization recovery to verify `.resume.previous` against the same job, stage identity and recorded chunks. A present untrusted primary blocks recovery. New admissions and destination checks treat the previous proof as a reserved artifact. Cancellation and finalization accept authenticated owned checkpoints on Windows and retain the existing refusal for unregistered artifacts. The registry and checkpoint encodings are unchanged.

NTFS can restore a recently vacated name's creation time during a rename. A checkpoint rename therefore records the post-rename identity from the same open handle and verifies that the name resolves to it. Final-file publication restores the original creation time through the stage handle when necessary so its registered identity remains valid. The standalone suite verifies publication at a name freed immediately before the retry. Process exit between the final rename and metadata restoration was outside the tested boundaries. [Windows file tunneling](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/fltkernel/nf-fltkernel-fltgettunneledname) · [Windows `SetFileTime`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-setfiletime)

Each rename is exclusive. There is a recoverable gap between renames, and abruptly terminating the process can leave a uniquely named checkpoint temporary file. Recovery ignores such a temporary file because it has no published ownership record. A compatible build is required if `.resume.previous` is the only valid checkpoint. Before downgrading, let the compatible client reconcile the checkpoint and back up the profile, stage and sidecars together. Handling a conflicting unrelated entry requires the operator to identify and move it independently while NexaGram is closed. Preserve the stage and both checkpoint files while investigating. Flush and process-exit tests give no guarantee of physical power-loss durability.

### Unix disposition and release gate

A retained artifact keeps cancellation pending until the relevant names are safely resolved. Completed history and the downloaded file remain intact when sidecar cleanup is deferred. Unresolved tombstones can consume registry capacity. Existing Deferred and Finalizing recovery paths remain available. The Unix repeat-checkpoint path still has the destination identity race. Exclusive Unix publication also still opens a source-name substitution window between `fstatat()` and the rename, despite refusing any overwrite at the target. Keep Linux and macOS public distribution blocked until these ownership risks, recovery behavior and native validation are reviewed. [Linux `unlinkat`](https://man7.org/linux/man-pages/man2/unlink.2.html) · [Linux exclusive rename](https://man7.org/linux/man-pages/man2/renameat2.2.html) · [Qt `QSaveFile`](https://doc.qt.io/qt-6/qsavefile.html) · [Windows handle rename](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/ns-ntifs-_file_rename_information)

### S1 validation

Run from the repository root in the configured Windows Debug tree:

```powershell
cmake --build out --config Debug --target test_persistent_file_sink
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --s1-integrity-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m6-recovery-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m7-storage-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe
```

The Windows x64 Debug standalone build and all four invocations passed on local NTFS. The fixtures cover first and repeat publication, foreign primary and backup names, a pinned checkpoint, rollback refusal, abrupt exit in the checkpoint rename gap, authenticated recovery, hard-link refusal, final-destination collisions and exact output. The existing directory-symlink fixture skipped with Windows error 1314. Unix fail-closed cleanup and final-leaf substitution fixtures are prepared. The full client, Unix, network shares, removable storage and physical power interruption require separate evidence. See the [M7 Windows storage validation guide](advanced-download-manager-m7-validation-windows.md) for isolated manual storage scenarios.

## S2 Telegram request safety

The maintainer conditionally accepted S2 based on the standalone results and documented limitations. T05–T08 remain partially verified pending full application compilation and manual validation. S1 platform restrictions and the stable release gate remain in force.

| Finding | Revalidated source evidence | Disposition |
| --- | --- | --- |
| T05 · Mixed file admission | `DownloadManagerMtproto::managedCapacity()` considered in-flight native document requests. Native dispatch could start another file without the same admission check. Matching a planned route reservation to the candidate document could also bypass the actual routed capacity. | Fixed but partially verified. Both callers use `DownloadFileOccupancy`. Active shared payload can reuse its slot. An unserved reservation cannot admit itself to a saturated route. Settling the last payload on a route wakes other queues. Mixed production dispatch and playback still require application validation. |
| T06 · Durable mandatory waits | Legacy timestamps depend on wall time. Session-owned in-memory state and the shared profile write could leave an observed wait unrecoverable after a failed first write and session teardown. The former corrupt-record fallback inferred an account-wide duration. | Fixed but partially verified. Account-owned state, paced local storage recovery, validated migration and clock-independent snapshots cover recoverable failures. A wait whose evidence was completely lost is a documented fundamental limitation. |
| T07 · Smart Select and bulk moderation | `WholeChatScan::pageFailed()` owned its wait in the box. `ChatParticipants::kickForBulk()` stored the wait only in its session-owned controller. | Fixed but partially verified. Each operation has independent recovery and timing at account scope. Invalid flood durations stop the current moderation batch. Production dialog, session teardown and permission tests remain open. |
| T08 · Active transfer authorization | Admission and file-reference refresh checked the source. Active and recovered publication could proceed using an older source decision or callback. | Fixed but partially verified. Managed saves listen for source changes and revalidate before preparation, recovery and publication. Active callbacks check generation and recovered callbacks check the task's stop token. Direct and shared-stream runtime tests remain open. |

### File admission and Telegram rules

Telegram documents request geometry and recommends limiting parallel files from a DC using the two app-config values. A positive integral value representable as an `int` replaces the previous value. Invalid values leave the last known value in place. The built-in fallback is five small files and two large files. Those defaults, the accepted configuration range, the binary interpretation of the boundary and the separate configurable one-to-eight managed files are NexaGram client policy. Files below 20 × 1,048,576 bytes are small. The exact boundary and unknown sizes use the large class. Telegram documentation leaves the exact cutoff convention and unknown-size classification unspecified. The local official `upstream/dev` at `c73cc479c9fb6cb5ac2102933aebb97f5561af50` has adaptive media request windows and session limits in `download_manager_mtproto.cpp` and uses neither app-config key in that download path. Those transport implementation constants give no universal server file-count limit. [Downloading files](https://core.telegram.org/api/files) · [Dynamic client configuration](https://core.telegram.org/api/config)

Each authenticated `DownloadManagerMtproto` instance accounts for its own unique documents, including the original and routed DC when they differ. Admission includes managed permits and payload requests. A native request for a document already counted in that DC may continue without claiming another slot. New native file dispatch and CDN retries check the same occupancy. Eligible native `FILE_MIGRATE` redispatch goes through the gate when Advanced downloads are enabled or draining. The existing managed replay gate remains in effect. The originating document ID survives file-reference refresh. Document thumbnails, peer photos, web requests, control requests, and traffic outside this document download queue retain their existing behavior. Admissions already active can drain after a decrease. Existing playback shares document occupancy, and a new playback document can wait when a DC is full. Production tests are needed to characterize playback latency and queue fairness. Dedicated media sessions, chunk geometry and per-session request windows are unchanged. [DC routing](https://core.telegram.org/api/datacenter) · [References](https://core.telegram.org/api/file-references) · [CDNs](https://core.telegram.org/cdn) · [MTProto](https://core.telegram.org/mtproto)

### Wait scope and persistence

Native RPC errors still determine retries and Premium notifications. Download waits follow the authenticated account and document ID across references, routes and queue records. Profile-owned `MandatoryWaits` survives recreation of the session while the profile remains in memory. Per-scope encrypted files use the existing checked, atomic local write. A refusal retains live deadlines and retries local I/O at 1, 2, 4 seconds and onwards, capped at one attempt per minute per pending scope. The timer retries storage without sending a Telegram probe. New deadlines never overwrite unread storage. A temporarily unavailable read gets an initial five-second storage recovery window for the affected operation while retries run. The window does not renew. Opted-out native loads still honor known deadlines and skip the storage-only window.

New snapshots record remaining monotonic duration. Restart replays that duration from the last successful snapshot, so downtime or an unsuccessful expiration write can extend a wait. A structurally valid legacy wall-clock deadline migrates if its future difference is representable. The original duration cannot be recovered from an expired or implausible legacy timestamp. Invalid records give no duration to enforce. A successful atomic migration retires the previous preference. The inventory retains up to 128 document waits and applies the longest overflow wait to document transfers for that account only. Complete loss of evidence, including profile erasure or process exit before the first successful write, leaves the unknown wait to Telegram's native server-side enforcement. Older clients do not read the new files. [Telegram RPC errors](https://core.telegram.org/api/errors) · [File download errors](https://core.telegram.org/api/files)

Smart Select uses the existing history RPC, holds one scan slot per account, and releases it on cancellation. Bulk moderation checks its separate cooldown before membership preflight and removal. An unrepresentable flood reply stops the batch. Restart requires fresh confirmation. These operation scopes are client policy. [Admin and banned rights](https://core.telegram.org/api/rights) · [Telegram API Terms](https://core.telegram.org/api/terms)

### Authorization and coverage

The managed save checks the live source, exact document and size, protected-content flags and known peer access. It observes peer flag and message changes, detaches the save on revocation, and preserves staged bytes. Source lookup remains available for a missing or expired source. A completed stage being recovered now requires a valid source before the final-file rename. Revocation stops queued publication through the worker's existing atomic stop flag. A rename already accepted by the OS can finish and is reconciled through existing ownership checks. Completed user files remain untouched. Ordinary playback retains its own authorization and lifecycle.

The standalone tests exercise document ID deduplication, DC combinations, size boundaries, dynamic-limit decisions, duration snapshots with fake clock inputs, corrupt records, inventory overflow, the replay worker gate, revoked publication and bulk result policy. Required follow-up includes config updates during competing playback, migration and CDN changes, checked-write failure across restart, sign-out followed by reauthentication, cooldown interaction with closed or concurrent dialogs, moderation timeouts and revoked rights, and direct, shared and recovered saves after source revocation. Exercise server errors with mocked replies or naturally observed waits only. The S1 platform gates remain in force.

Run the standalone fixtures in the existing Windows Debug tree. Full application compilation and manual runtime validation remain pending maintainer verification for S2 and subsequent stabilization milestones.

```powershell
cmake --build out --config Debug --target test_persistent_file_sink test_bulk_member_policy
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --s1-integrity-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m6-recovery-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m7-storage-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --s2-requests-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe
& .\out\test_bulk_member_policy\Debug\test_bulk_member_policy.exe
```

The Windows x64 Debug standalone build and all six runs exited `0`. S1 integrity passed 97 checks, M6 recovery 159, M7 storage 122, focused S2 253, full persistent file sink 1,786, and bulk member policy 21. The full suite skipped the directory-symlink fixture with Windows error 1314. There were zero failed checks. The focused suites overlap the full suite.

| Runtime scenario still needed | Evidence required |
| --- | --- |
| Exhaust one class on one DC in both native-first and managed-first order. Repeat with shared streaming, two accounts and a synthetic limit decrease. | Distinct file IDs at payload dispatch stay within the new bounds, existing occupants drain, and unrelated classes and accounts make progress. A shared document keeps one file slot. Record playback start latency. |
| Mock a redirect and repeated migration into a full destination. Cancel the blocked transfer and then retry. | Both route claims are applied before fresh sends, canceled offsets release occupancy, and a shared save keeps its verified partial. Observe the test without creating live rate limits. |
| Inject standard and Premium waits. Refuse the first write, recreate the live session with its profile, restore write access, then restart and enqueue the same document from another source. Repeat with a wall-clock change and opt-out. | The live and later durable wait block the observed scope. Independent accounts and features remain eligible. The native Premium notification remains unchanged. Destroying all evidence falls back to native server enforcement. |
| Mock a flood reply during a whole-chat scan. Close the box, start another scan for a second peer, switch accounts and recreate the session. | Scans for the same authenticated account remain blocked until the wait expires. The other account stays independent, cancellation releases the scan slot, and partial results survive within the authorized scan. |
| Mock moderation preflight success, a flood response, permission loss, and an ambiguous timeout in separate batches. Stop a waiting batch and restart. | No removal occurs without preflight and confirmation. Existing guards reject owner, self and administrator targets. The stopped or interrupted batch stays stopped. The timeout keeps its uncertain result and does not repeat the mutation. |
| During direct and shared saves, revoke access or enable content protection, remove the source, and attempt interrupted publication recovery. | New save payload and publication stop on processed revocation. Legitimate alternate-source recovery still requires authorization. Staged bytes and previously completed files survive. Observe playback independently. |

## S3 performance review

S3 starts at the conditionally accepted S2 commit `7b7a212c81a195684b0bf4f3b63d567fc7dfabd3`. Full application compilation and manual verification remain pending. All S1 platform gates and S2 validation requirements still apply. Linux and macOS public distribution remain blocked.

The maintainer conditionally accepted S3 based on standalone regression, benchmark equivalence and isolated performance evidence. T10 and T14 remain partially verified. The measured dense-match overhead, possible single-match slice overrun, main-thread page preparation and loaded-selection matching, and pending production compilation, playback, startup and recovery measurements remain open. Stable release approval remains pending.

| Finding | Evidence and correction | Status and remaining work |
| --- | --- | --- |
| T10 Smart Select | `WholeChatScan::pageReceived()` previously constructed a model for each possible document before applying filename keywords. `shouldMaterialize()` now rejects definitive raw ASCII misses for ordinary uncached documents. Existing model matches and ambiguous metadata use the original filename semantics. `processRegexPage()` cooperatively evaluates IDs from the current page. It rechecks the loaded item before each match. | Fixed but partially verified. Standalone fixtures cover matching, regex guards, processing budgets and slice boundaries. Compare production selection results, deletion during a slice, cancellation, migrated history, account changes and mocked waits. Measure GUI latency and peak memory. |
| T14 Download Manager | `nativeCapacity()` and `managedCapacity()` previously traversed every queued task in addition to current requests. The account's downloader now keeps an index of queued tasks with document payload in flight. Current routes, sizes and sharing state still come from the task and request. `ManagementBar::refresh()` skips text resets for unchanged labels and skips unchanged progress-only reflow. | Fixed but partially verified for these hot paths. Standalone fixtures cover the occupancy policy and task presence. Profile startup verification, volume probing, durable writes, provider formatting, playback and dispatch on the full client. The existing S1 and S2 policies and gates are unchanged. |

The [S3 validation procedure and evidence](advanced-download-manager-performance-validation.md#s3-focused-performance-validation) records the Debug comparison, regression counts and maintainer checks. The synthetic benchmark provides timing for isolated loops. GUI responsiveness, native history materialization, process memory, live transfer throughput and recovery cost require application measurements.

## S4 updater hardening

| Finding | Evidence and correction | Status and remaining work |
| --- | --- | --- |
| T13 Updater trust persistence | Manifest adoption continued after a storage error, and trust reconstruction lost verified revocations. The fork now preserves newer trust in memory, checks durable replacement, refreshes compatible on-disk state, and verifies the signed package again at installation. Protected handoff binds the exact package bytes and durable manifest used in preflight. | Fixed but partially verified. Windows x64 Debug standalone trust, V2 verification, extraction, and updater-helper tests passed. Full application compilation, portable restart, and protected installation remain pending. A restart can only reconstruct authenticated evidence that survives or can be obtained again. |

The [S4 updater report and checklist](nexagram-stabilization-s4-updater.md) describes the formats, limits, fixture results, and manual acceptance checks. The conditional S1 through S3 gates remain in force. Stable release approval remains pending.

The maintainer conditionally accepted S4 based on its source and standalone evidence. T13 remains partially verified. The restart and storage-failure limits, aggregate manifest expiry policy, and pending Windows portable, Windows protected, Linux and macOS integration checks remain open. Linux and macOS public distribution remain blocked.

## S5 native UI styling

The maintainer conditionally accepted S5 in `3b12bf8d406ee25ea761719e3f1a6248ee116b9a`. The S5 checklist remains open for rendered visual and interaction validation.

| Finding | Evidence and correction | Status and remaining work |
| --- | --- | --- |
| U01 Chat-status toolbar | Fixed height, Qt stylesheet metrics and English labels were present. The toolbar now uses generated Telegram button and label styles, localized names and counts, and a compact two-row layout when needed. Existing main-menu status shortcuts use the same localization infrastructure. | Fixed but partially verified. Native style and language generation and source-level width checks passed. Rendered focus, theme colors, DPI and translation expansion remain pending. |
| U02 Chat-status badges | The original renderer used three fixed RGB fills, fixed white text and a 9 px font. The native unread-pill painter now provides typography and state colors. The overlay uses the styled avatar bounds and localized compact labels. | Fixed but partially verified. Verify live theme updates, placement around avatar decorations, RTL and compact-label legibility in the full client. Full-label access remains S6. |
| Downloads management appearance | The management header now uses Info text hierarchy, native action sizing and the existing slider palette. The S3 progress guards still apply. | Fixed but partially verified for styling. Duplicate percentages, clipping and responsive row/header behavior remain deferred to S6. |
| Bulk removal appearance | The existing destructive menu action and confirmation now use native attention styling. | Fixed but partially verified for styling. Broader interaction and feedback work remains deferred to S7. |

The [S5 UI inventory, validation, and visual checklist](nexagram-stabilization-s5-native-ui.md) records the local baselines, checked styles, standalone results and required captures. Full application compilation and visual acceptance remain pending. The S1 through S4 gates still apply.

## S6 responsive UI

The maintainer conditionally accepted S6 at `23482d1c1f31b657413ff87e1d50de29521918f0`. U01 through U05 still require the S6 rendered visual and interaction checks.

| Finding | Root cause and correction | Disposition |
| --- | --- | --- |
| U01 Chat-status toolbar | The S5 breakpoint used one shared fixed preferred width. The toolbar now packs rows using measured localized labels and counts. An oversized control has a localized compact caption and full text in its tooltip and accessible name. The summary wraps. | Fixed but partially verified. Check rendered focus, wrapping, and resize transitions. |
| U02 Chat-status badges | S5 passed an absolute center to an unread-badge API whose center argument follows a different convention. The badge now uses an explicit measured rectangle within the actual styled avatar. The row menu and accessible name expose the full status. | Fixed but partially verified. Check narrow rows, RTL, and adjacent native decorations. |
| U03 Downloads text and duplicate percentages | The provider and the generic painter each appended a percentage. The Downloads formatter now owns that text. Filename, state, transfer, and queue/context have separate positions. The existing row menu provides the complete information. | Fixed but partially verified. Qt middle elision passed the Unicode fixtures. Check actual pending and completed rows and the details dialog. |
| U04 Downloads header | Three equal action columns ignored label widths, and the pinned header could consume the viewport. Measured actions wrap inside the native scrolling content. Statistics and account context wrap using the existing labels. | Fixed but partially verified. Check search, short-window scrolling, and keyboard focus reveal. |
| U05 Downloads row geometry | The reorder icon, pointer test, and drag preview used different horizontal positions, and the row width lost the reorder padding twice. Downloads now reserve one mirrored gutter and use its bounds for paint and hit testing. The cancel button and context-menu fallback remain separate. | Geometry fixed but partially verified. Broader keyboard reordering and selection consistency remain S7. |

The [S6 implementation report and visual matrix](nexagram-stabilization-s6-responsive-ui.md) record the standalone evidence and remaining integration checks. S1 through S5 verification gates remain in force.

## S7 interaction, accessibility and feedback

The maintainer conditionally accepted S7 at `2a8a3de7d3aedf3fb548ae13c32a974a0a135222`. U05, U06 and U07 remain partially verified until full application testing.

| Finding | Correction or source assessment | Disposition |
| --- | --- | --- |
| U05 Downloads reorder and selection | Keyboard reorder uses the drag eligibility rules and existing account and priority-band rank mutation. Drops revalidate the captured job IDs and current endpoints. Shift ranges require both visible endpoints. Keyboard menus open only on the selected visible row. Selection descriptions now follow the existing selection and structural refresh paths. | Fixed but partially verified. Standalone order and range checks passed. Full application drag, keyboard, filtering, and account-switch interaction remain open. |
| U06 Smart Select | A failed whole-chat scan now keeps partial matches available for explicit acceptance and frees the request and timer lease. Cancel and origin teardown stop work. The native Keep Matches button follows both Qt and Telegram disabled state. | Fixed but partially verified. Existing scan lease and cooldown tests and offscreen disabled-button tests passed. Controlled page failure, late callback and dialog focus tests remain open. |
| U06 Keep Selection After Forward | Both views already retained the selection by omitting the clear callback. The Saved Messages path could resolve an empty stale selection, and the normal clear callback could clear a newer selection. Source checks and result feedback now cover the explicit retention paths. | Fixed but partially verified. Mocked sends, cancellation, captions, albums, and partial destinations need the full application. |
| U07 Members and bulk removal | The historical moved-menu crash fix remains in place. Filtered menus now expose the same row by keyboard and apply the filtered removal gate. Hidden counts use peer identities. The confirmation focuses Cancel, and a Telegram wait stops the current bulk batch. Results preserve distinct counts for confirmed, failed, uncertain and stopped outcomes. | Fixed but partially verified. Standalone queue results passed. The reported filtered-row right-click, destructive-focus, and controlled moderation run remain pending. |
| Chat-status and settings interactions | S5 and S6 reuse native focus, selected state, badge menu text, and settings controls in the audited paths. | Deferred to combined runtime validation. Verify wrapping focus, RTL, settings input, and Narrator or NVDA in S8. |

The [S7 report and acceptance matrix](nexagram-stabilization-s7-interaction-accessibility.md) records the source changes, tests, and consolidated S8 validation requirements. The S1 through S6 gates still apply.

## S8-A combined regression validation

| Category | Status and evidence |
| --- | --- |
| Verified standalone corrections | The Windows Debug standalone pass covered S1 checkpoint ownership, the M6/M7 request and storage policies, S2 request policy, S3 performance and equivalence, S4 signed trust and updater helpers, bulk policy, and S5–S7 offscreen text and interaction contracts. Native style and language generation succeeded. |
| Partially verified corrections | Keep the existing T03–T08, T10, T13, T14 and U01–U07 dispositions. The full sink suite skipped the Windows directory-symlink fixture with error 1314. |
| Pending application compilation | Full Windows client and the prepared S8 harness overlay need the maintainer-built Debug client. |
| Pending application runtime testing | Download admission and authorization, restart and recovery, queue actions, Smart Select/forwarding, moderation, ordinary native behavior with managed mode disabled, and application performance and soak testing. |
| Pending visual validation | Narrow/short Downloads, long names and failure messages, RTL, badge adjacency, wrapped toolbar focus, live themes and mixed-monitor scaling. |
| Pending accessibility validation | Actual focus traversal and Windows Narrator or NVDA output. Standalone geometry and offscreen events provide narrower evidence. |
| Pending updater installation validation | Synthetic trust denial/recovery, actual portable restart, protected installation, staged substitution and channel eligibility. |
| Pending platform verification | Windows directory links, network shares and physical power-loss behavior. Unix final-leaf cleanup, repeated checkpoint publication and source-name substitution during publication keep Linux and macOS public distribution blocked. |
| Fundamental documented limitations | Total loss of all local cooldown or trust evidence cannot reconstruct an unknown restriction or revocation. Native filesystem calls can outlast the shutdown deadline. Keep S2 legacy-snapshot/storage caveats, S3 GUI work and dense-match overhead, and S4 aggregate manifest expiration policy. |
| Deferred inherited findings | T01, T02, T09, T11, T12, U08 and U09 remain outside current implementation scope and retain their prior dispositions below. |
| S8A-01 Downloads reorder eligibility | P2 corrected. The handle, drag and row menu actions use the backend-derived eligibility, including the existing admission check on both endpoints. Rejected moves leave ranks unchanged. Focused and full standalone checks passed. Actual wait transitions during drag, keyboard and assistive activation, and RTL hitboxes remain in the S8-B acceptance matrix. |
| Newly discovered probable risks | No new high-confidence defect beyond S8A-01. Prior authorization/publication timing, mixed playback latency and native callback transitions still need combined client scenarios. |

The maintainer accepted S8-A and authorized the S8A-01 correction. The [S8 report and maintainer handoff](nexagram-stabilization-s8-combined-regression.md) record the ancestry, both sets of standalone evidence, test skip, benchmark equivalence and timing, prioritized full-client matrix and prepared harness overlay. S8-B runtime validation requires the maintainer-built executable and approval. Further corrections and release candidate validation remain pending.

## Deferred inherited issues

These findings remain open in the inherited issue register. Their deferral records scope only.

| Finding | Inherited component |
| --- | --- |
| T01 | View as JSON |
| T02 | Radio Controller |
| T09 | Blocked-user mirror |
| T11 | Enhanced settings and URL handling |
| T12 | Platform-policy divergences |
| U08 | Enhanced settings styling |
| U09 | Profile, clipboard, media and call interfaces |
