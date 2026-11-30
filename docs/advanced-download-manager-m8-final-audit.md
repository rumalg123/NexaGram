# Advanced Download Manager final engineering audit

## Baseline and evidence

The parent of M1 is `f78d6c52ad5855ccb2f95b0e581acf5607031312`
(`Set NexaGram version 1.0.2`). Local `dev` and `origin/dev` both
point there at audit time. Local `upstream/dev` points to
`fca0d08b6852df2195e11db91f7a4e3be2cbc4a4` and is an ancestor.
`dev...M7` is 0/7, and `upstream/dev...M7` is 0/2116. The accepted
series contains 89 changed paths with 12,214 additions and 374 deletions
relative to the original baseline. No gitlink changed. This range includes
the preload signature correction required by the streaming interface and
the tracked disposable M2/M3 validation sources in `tools/`. Production
does not build those scenarios.

| Milestone | Commit |
| --- | --- |
| M0 audit baseline | `f78d6c52ad5855ccb2f95b0e581acf5607031312` |
| M1 diagnostics | `030e2674bba0a5340612fe42e8048e84a545fb4a` |
| M2 V4 queue | `d0f16b4f8b1b060088c22c9668b6d3ec2b5bc956` |
| M3 admission and fairness | `b63692cff15a9bf23c91bf3c20c493f5a2ee0532` |
| M4 UI and routing | `24e33f873f785f34c11a8beefc44560c078fa6f3` |
| M5 bandwidth | `c24d2d354426e27e2643d2089dac921f61dafcef` |
| M6 protocol and playback | `744e99de30f7cdac5e3b2f587ccc367555286fcc` |
| M7 storage and shutdown | `5eca7c7b7cb94e82a67b82e5903b6bd193015f4f` |

M1–M7 were tested and accepted by the maintainer. Individual outcomes,
measurements, captures and platform-specific results were not supplied.
M8 starts directly at M7 on `codex/nexagram-download-manager-m8`.
The Windows checkout has a Visual Studio 18 2026 x64 multi-config tree,
Qt 6.12.0 and LTO off. Linux and macOS have source findings only. No
M8 binary, automated suite, live scenario or performance run was
executed during this review.

## Architecture and invariants

| Area | Source-level audit |
| --- | --- |
| Registration and upgrade | `data/data_file_click_handler.cpp`, `Data::DownloadManager::enqueueDownloads` and `Storage::ParsePendingDownloads` form the explicit-save path. Document permissions, identity, account, canonical parent and collisions precede the durable queue write. V1 checksum-era records, V2 keyed records and V3 backup-source records decode alongside V4. V4 is written on a queue mutation. Lengths, account, inventory, values, job UUIDs and queue rank are validated. Unsupported versions leave registry bytes in place. `PendingDownloadFile` uses the account's local key with the existing authenticated encrypted record and lock. The replacement refuses direct-write fallback. |
| Data integrity | `PersistentFileSink::open/write/checkpoint/verifyParts/publish` bind stages to their saved identity, track each full write, and advance committed coverage after stage flush and sidecar replacement. Authenticated sidecars bind job, destination, size, part geometry and per-part digests. Legacy unkeyed sidecars have integrity checks without keyed authenticity. Reopen and final readback compare verified chunks; damaged and truncated ranges can be downloaded again. Dataset and offset arithmetic is 64-bit, including offsets past 2 GiB. Managed persistence supports through 4,000 MiB, below 4 GiB. Larger files do not qualify for this persistent format, regardless of native behavior. `completePending` flushes deduplicated completed history before retiring ownership. A competing final filename cannot be overwritten by the exclusive publication primitive. P0-U below limits the Unix guarantee. |
| Admission and scheduling | `scheduleManagedDownloads`, `EarlierDownloadAdmission` and `DownloadManagerMtproto::managedCapacity` enforce the application-wide file cap, default 2 and range 1–8, with two preparation slots. A stable account/job key owns admission. Account rotation, priority, rank, Download Now and 30-second eligible aging are separate from payload dispatch. Held, Paused, unavailable sources and unfinished inspections stay outside admission. Runtime reductions drain admitted work. Each account checks both logical and routed DC. Live integer configuration must be within 1–64, with 5 small and 2 large as provisional fallbacks. Code uses a strict 20 MiB boundary and treats unknown or boundary-equal sizes as large. Native transport part and session windows are unchanged. |
| Bandwidth | `DownloadBandwidthBucket` and `Request::transmit` perform atomic app/file authorization under one mutex. Credit starts empty, uses integer milli-bytes and monotonic milliseconds, and saturates before multiplication. Each managed 128 KiB attempt consumes one chunk on both finite buckets. For rate R, capacity is clamp(R/4, 128 KiB, 4 MiB) and the stable-rate authorization envelope is R times elapsed seconds plus starting credit. The finite outstanding threshold rounds half a second of rate down to chunks and clamps to 128 KiB–16 MiB, further constrained by native and sink windows. Existing attempts can settle after a rate reduction. Unsent leases expire, settlement is idempotent, and Unlimited avoids finite accrual. Fresh candidates use weighted 4:2:1 dispatch. Native replays retain native worker order and reacquire current authorization. |
| Protocol and playback | `Instance::Private::checkDelayedRequests` reuses the serialized gate, and `SessionPrivate::tryToSend` checks it when selecting pending RPC bodies for send. Route migration retires rejected work or preserves a live serialized attempt with routed capacity. The CDN path checks expected digest and exact range before delivery. Reference refresh is account- and source-bound and checked against the live request generation. Alternate sources preserve document identity, size and permission. Shared playback tracks actual offset interest and retains independent cancellation. Genuine playback and cached bytes can advance a save without new managed authorization. Native non-download RPCs, uploads, updates, exports, photos, HTTP and cache-only work stay outside the managed limiter. |
| Storage and lifecycle | `checkManagedStorage`, `DownloadStorageReservations` and `PersistentFileLoader` keep volume reservations after file permit release until the worker's last lease expires. Space available to the caller, not raw total space, is compared with pending estimates and one reserve per identified volume. Concurrent storage observations are bounded. Files without evidence of physical allocation receive no credit. Cancellation tombstones survive ambiguous or unavailable cleanup. Startup recovery now has three lanes with one in-flight inspection/publication per known volume and one shared unresolved lane. An isolated stalled lane leaves room for independent work. |
| Threading and shutdown | Queue, account snapshots, storage ledger and UI belong to the main thread. Workers hold immutable job snapshots, per-job stop flags and guarded callbacks. Sink I/O is serialized per loader. MTProto locks and the reservation mutex do not enclose callbacks to the UI. Recovery now also checks the per-job worker token and destination/stage identity before applying results. Normal quit closes admission and waits up to the 1,250 ms download checkpoint budget within application quit prevention at 1,500 ms. OS session-ending can bypass this grace period. Native filesystem operations may block past a deadline. The sink uses asynchronous queue destruction, not a synchronous main-thread join. Last published metadata is the recovery boundary. |
| UI and privacy | The Downloads provider renders stable account/job IDs and restores rows without source messages. Row search, filters, priority/order rendering and account changes read snapshots. Durable mutations occur through menu, drag/drop or keyboard actions. Drag reordering is scoped to an unfiltered priority band, with keyboard alternatives. The header distinguishes the application-wide cap from current-account counts. Rate and storage controls use localization resources. Only Debug with the explicit environment setting creates the bounded alias-based diagnostic trace. The separate legacy verbose/perf logs can contain persistent job UUIDs and should remain private. Production release has no runnable M2/M3 fault overlay. Native widgets, theme, screen-reader and layout behavior require manual validation. |

Protocol and filesystem references used for these conclusions include
[Telegram file rules](https://core.telegram.org/api/files), [app configuration](https://core.telegram.org/api/config),
[reference refresh](https://core.telegram.org/api/file-references), [RPC errors](https://core.telegram.org/api/errors),
[data centers](https://core.telegram.org/api/datacenter), [CDN integrity](https://core.telegram.org/cdn),
[client optimization](https://core.telegram.org/api/optimisation), [MTProto](https://core.telegram.org/mtproto/description),
[Qt atomic save](https://doc.qt.io/qt-6/qsavefile.html), [Qt filesystem observations](https://doc.qt.io/qt-6/qstorageinfo.html),
[Windows quota](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getdiskfreespaceexa),
and [Windows flush](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-flushfilebuffers).

## Risk register

The regressions column points to prepared fixtures and release matrix IDs.
It does not record outcomes.

| ID and severity | Trigger, impact and source evidence | Resolution, regression and remaining uncertainty |
| --- | --- | --- |
| P0-U, Unix cleanup/publication | `RemoveOpened` checked a name before unlink, `inspectPublished` unlinked a recovered hard link, and `PublishFile` used a path-dependent source. Writable directory aliases or same-user replacement can affect unrelated files or select the wrong inode. | Cleanup uses a pinned owner-controlled directory descriptor and rejects group/other write, symlinks and multiple links. Recovered hard links are retained. Unix final rename is no-replace, with post-rename identity checks. Windows uses relative rename under the opened parent handle and checks the final identity. Directory-relative operations still have a Unix final-leaf race with another process acting as the same user. **Linux and macOS public builds remain blocked** pending safe disposition of this race and native validation. Fixtures cover directory permission change, alias rejection and target collision. Matrix S02, S03, P02 and P03. [Descriptor-relative access](https://man7.org/linux/man-pages/man2/openat.2.html) · [unlink semantics](https://man7.org/linux/man-pages/man2/unlinkat.2.html) · [exclusive rename](https://man7.org/linux/man-pages/man2/renameat2.2.html) · [Windows rename structure](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_rename_info) |
| P1-I, serialized startup inspection | The M7 `_pendingScanBusy` flag let one unavailable volume block all registered stage inspections and recovered finalization. | Corrected with bounded volume lanes, per-job identity checks and independent cancellation. `TestDownloadRecoveryLanes` covers cap, duplicate and settlement. Matrix S04, R03. Three stuck workers can exhaust the pool. Unidentified volumes share one lane. |
| P1-D, durable server waits | M6 `rememberManagedRetry` originally queued a delayed preference write without a result. An immediate crash could lose a known wait. | Mandatory waits now publish via an atomic checked encrypted preference write, with 5-second retries on failure. Native and local monotonic waits remain authoritative while running. The retry encoding and account ownership tests are reused, and S07 calls for restart and storage-refusal evidence. A process crash before a successful write, a full snapshot or wall-clock change can still leave the wait to the server. This is specifically a durability boundary. A premature app-initiated replay with an intact, current snapshot is a release blocker. |
| P2-O, unregistered stage | `openPersistent` creates exclusively before `identifyPending` commits. The crash can leave a name with no durable owner record. | Storage observation now reports an unidentified stage or sidecar before repeat admission. Bytes and ownership stay untouched. `TestUnregisteredDownloadArtifacts`, S01 and R04 cover refusal and recovery guidance. No V5 or checkpoint change. |
| P2-V, shared backing pools | `ReadStorage` identifies Windows GUID or UNC root and Unix device. Remote aliases, subvolumes, quotas, junction policy and independent mounts may present different accounting identities on one pool. | Existing reliable identity is reused. Pool aliases without reliable identification remain separate. Growth checks are estimates, and actual I/O errors remain authoritative. S04 and P02–P03 require evidence from local, removable and supported network filesystems. |
| P2-C, stage-free restart | `loadPending` uses startup authorization when no stage identity exists. Path may be a replaced destination with no durable volume evidence. | Policy kept. Row explains original destination, and bulk startup authorization prompts when affected jobs exist. No automatic adoption or duplicate row. S01 and F03 cover Ready, Held, Paused and disabled mode. |
| P2-P, cost and responsiveness | `enqueueDownloads` resolves paths and checks the registry synchronously. Checked retry preference rare-path sync writes can also block if profile storage is slow. Startup verification, checkpoint and normal posting run independently as documented. | No speculative fast path. Record GUI latency, checkpoint cost and head-of-line effects in the performance guide. Block distribution if ordinary saves or account state regress materially. |
| P2-S, shutdown deadline | `persistentQuitPending`, `QuitAttempt` and sink worker destruction cannot interrupt kernel flush or filesystem calls. Short grace periods can leave fresh chunks uncommitted. OS session-ending may bypass waits. | Bounded UI wait and generation guards retained. Portable filesystems and network shares need R03–R04. No claim of elapsed process termination or physical durability. |
| P2-F, fairness and native competitors | `EarlierDownloadAdmission`, `NextDownloadDispatchTicket` and the worker's native ordering provide weighted opportunities for fresh managed work. Retries, backpressure, playback, network and server behavior can shift observed rates. | Accepted variation with no evidence of a fresh gate bypass at source review. S05–S06, R01–R02 and performance data evaluate starvation and rate envelope. |
| P3-M, attribution/visual scope | Managed meters use decoded callbacks. Discarded payload, socket traffic and mixed playback ownership are not exact counters. Native UI strings, high-DPI and accessibility need platform verification. | Keep the documented scope and run F05–F06, P04. Report missing natural CDN, migration or wait evidence as UNOBSERVED. |
| Accepted, formats | Legacy records can have unkeyed authentication history. Older builds may refuse a V4 snapshot. QSaveFile replacement and flush have filesystem-dependent durability. | Preserve encrypted profiles and destination artifacts together. Test upgrade/downgrade on clones only. Use the compatible build or full consistent pre-upgrade snapshot for rollback. S01, S03, R04. |

## Regression coverage and release decision

The existing `test_persistent_file_sink` target covers registry parsing,
rollback, cancellation and publication subprocess boundaries, verified range
repair, failure injection, large offsets, queue pure functions, bandwidth,
storage and replay helpers. M8 adds real sink refusal tests for unidentified
artifacts and permissive Unix parent directories plus a production recovery
lane fixture. Existing M6/M7 selectors continue to exercise their original
scope. Tests for full Qt UI lifecycle, network protocol, checked account
write faults and final platform-specific behavior remain maintainer cases.
The [acceptance matrix](advanced-download-manager-m8-validation-windows.md)
assigns each evidence gate. The current engineering state is **not ready
for public release**. Windows awaits M8 build and runtime evidence.
The Unix P0 remains a platform release blocker. See the
[release readiness report](advanced-download-manager-release-readiness.md).
