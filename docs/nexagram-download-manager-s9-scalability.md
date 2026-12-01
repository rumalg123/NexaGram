# NexaGram S9 Download Manager handoff

## Baseline and scope

Branch `stabilization/s9-download-manager-scalability` starts at `5238aad5a338bb2017df58331be9138012fa9b47`. The accepted S8 commit `b755bb0ca70078c931d036267d3ea2766732275b` is an ancestor. S9 has five local checkpoints. This pass uses the configured Windows x64 Debug standalone targets. Full application compilation, live transfers, and rendered full-client validation are maintainer gates.

## Changes and evidence

| Issue | Cause and correction | Evidence |
| --- | --- | --- |
| S9A-01 | The explicit-close confirmation callback could return without closing. `QueueSelectionInFolder` in `menu_item_download_files.cpp` uses a one-shot guard, re-resolves the reviewed source and document in the same account, takes the final close callback once, and reports admission outcomes after the store commits. All-write failure keeps the unresolved selection available for retry. | Standalone confirmation guard and persistence failure checks. Full dialog event delivery is pending. |
| S9A-02 | The managed preview received a subset after file collection and routing to ordinary downloads. It now starts from selected message identities and records one outcome per identity. Already queued, already saved, ordinary work started, unavailable, ineligible, destination errors, conflicts, and write failures are counted explicitly. The exact missing item in the original screenshot was not reproduced. | Five admission checks and the 100-item restart workflow. Actual mixed native/managed launch and selection UI are pending. |
| S9A-03 | The old common success callback cleared the entire selection. `HistoryInner::clearDownloadSelection` and `HistoryView::ListWidget::clearDownloadSelection` now clear only matching resolved IDs. The original native-only workflow remains available when the manager is disabled. | Standalone outcome/resolution checks. Verify active selection edits and message deletion in both history views. |
| S9A-04 | Single and bulk managed entry points now use `enqueueDownloads` including duplicate checks, buffered changes, profile durability, and wake-up after commit. A bulk admission normally commits once. If pre-admission validation rejects a newly changed source or path, individual admission provides outcomes for the other items. | Duplicate/stale transaction, failure, and 150 sequential addition fixtures. |
| S9B-01 | The header used pending rows for both numerator and denominator. `DownloadBatchLedger` retains successful retired bytes and counts. `erasePending` commits the row retirement and ledger together, while the sink remains authoritative for verified partial bytes. | Eight presentation checks and successful, failed, mixed, cancelled, and restarted batch fixtures. |
| S9B-02 and B-03 | `flushPendingViews` provides a coalesced snapshot. The Downloads header distinguishes bytes, remaining files, running and waiting jobs, held slots, and DC capacity. The managed sidebar uses the app-wide batch snapshot. A stale cached header tooltip was removed. With the pending indicator disabled, the tray uses the currently transferring managed contributions. | Standalone aggregation and offscreen text checks. Verify screenshot-level synchronization and mixed ordinary downloads in the client. |
| S9B-04 and B-05 | `PendingPresentation` and `overview_layout.cpp` use the localized separator and collapse identical inline account/source text. `PendingDetails` keeps labeled account and source context, the full filename, verified bytes, and destination. The S6 extension-aware filename elision and keyboard-accessible row details are reused. | Separator/empty-name and offscreen filename checks. Rendered bidi, scripts, and compound extensions are pending. |
| S9B-06 and B-07 | `makePendingView` distinguishes app slot, DC, Telegram wait, source, storage and manual states. Header and row counters update during wait expiry. The priority and saved queue rank are shown as order information. `AllowsManagedQueueControl` applies the same cooldown gate to visible and dispatched Download Now and Retry actions. Reordering still uses the S8 stable identity, priority band, and stale-target checks. Details explain relevant storage recovery steps. | Existing request and reorder checks plus focused storage/cooldown coverage. Actual pointer, keyboard, accessibility action, and transition checks are pending. |
| S9B-08 | The header uses native scale-aware multiline label styles. The shared S6 RTL drag geometry and S7 keyboard entry points were preserved. | Native style generation and 31 offscreen text/interaction checks. Application rendering and screen-reader output are pending. |
| S9C-01 to C-04 | The 64-record constraint is limited to decoding legacy registry snapshots. New admission, ordering, and recovery work above 64. `pending_download_queue.cpp` uses authenticated per-job records, transactions, bounded SQL query pages, unique keys, and an authenticated activation marker. `SessionData::indexPending` indexes job, document and destination identifiers. `requestPendingRows` creates synthetic rows only after the account?s Downloads panel is requested and constructs them in batches. | Standalone store tests for 0 through 10,000 jobs, migration, transactional conflicts and fault recovery. Full-client model, search and layout performance remain open. |
| S9D-01 | `ProjectDownloadStorage` groups planned files by actual destination volume and includes queued future demand and the configured reserve. Existing verified allocations receive credit only when the storage code can confirm them. The preview is evaluated on a worker and is advisory. Runtime reservations still recheck before transfer. | Same-volume, unavailable-volume and reserve fixtures. Multiple physical drives and actual disk/drive failures require the client test. |
| S9D-02 and D-03 | The header separates an app-wide slot ceiling from transfers, queued and waiting jobs, or slots retained during a wait. Destination checks use indexed job ownership. Existing DC, retry, global/per-file bandwidth and scheduling gates continue to control dispatch. | Storage fixture applies eight slots to 150 pending jobs. S2 tests cover the production request policy. Live account/DC fairness and throughput are pending. |
| S9E-01 to E-04 | Queue changes are already durable when visible. Shutdown stops the view timer and records actual checkpoint failure separately from worker settlement. Recovery reconciles the queue and the existing authenticated sink checkpoint. | Subprocess termination during write, after commit and during migration; 150 individual plus 100 selected synthetic items; restored intent and bandwidth settings; mixed and successful batch finalization. Actual app shutdown, direct and shared-stream integration, and account removal remain pending. |

## Batch and storage model

A batch begins when an accepted job enters an account with no unsettled jobs. Additions join that batch until it settles. Verified resumed bytes seed each recovered job. While transfers run, the display uses available transfer progress, and after restart it resumes from the last authenticated checkpoint. Cancelled jobs leave the byte denominator when cancellation begins. Cleanup tombstones stay tracked separately. Retryable and unavailable failures remain unresolved until retried, resolved, or cancelled. At successful settlement, the header can display 100%. Mixed cancellations retain a cancelled result alongside the percentage of bytes still in scope. A later accepted job starts a new batch. The app-wide tray combines active account snapshots and distinguishes batch size from files remaining.

The previous per-account encrypted `.bin` was one V1?V4 snapshot. This version uses Qt SQL and its SQLite driver already supplied by the configured Qt 6.12.0 installation. The existing project-native cache was evaluated. Its evictable cache model does not provide the required durable admission transaction. No vendored package or submodule is added. New database rows and batch metadata are encrypted with existing account-local storage helpers. Equality indexes use account-keyed tokens for job ID, document, source, destination and rank. The records verify their store generation and owner on load. Queue updates write changed rows and the authenticated metadata in a single transaction. Metadata includes a revision and expected row count. The record size is bounded, while pending population has no fixed product limit. The legacy 64-record parser remains bounded. The SQLite driver must be present in supported builds.

Migration runs on the first successful write after loading a legacy queue. The old snapshot is read before creating a fresh private SQLite generation. After transaction commit and authenticated readback, the exact old encrypted snapshot is preserved as `.bin.legacy` and the active `.bin` is atomically replaced with an encrypted generation marker. Before activation, the old snapshot is authoritative. After activation, only the marked generation is authoritative, and unreadable active state fails closed. Interrupted activation can leave an inactive database file. It is never loaded as a queue. The backup is diagnostic material and must not be restored into a live profile to downgrade. Older clients cannot deserialize the new marker as V4. A rollback must use a complete pre-upgrade disposable profile and matching partials, with the understanding that later work is absent.

The account model still keeps lightweight records in memory after background paged database reads. Duplicate checks and scheduling use that inventory even before synthetic rows exist. Opening a large Downloads panel eventually creates its listing rows using the existing media provider. Repeated search and sort on very large rendered lists still need an application responsiveness measurement. Single mutations retain linear in-memory snapshot/difference work even though disk updates are incremental. Protected metadata remains in the profile trust boundary; a destroyed profile, unsupported network filesystem, or storage that fails to honor flushes cannot be reconstructed locally. Existing S1 Linux and macOS public distribution gates remain in force. [Qt SQL drivers](https://doc.qt.io/qt-6/sql-driver.html) ? [SQLite atomic commit](https://www.sqlite.org/atomiccommit.html)

## Standalone commands

Run from the repository root with the configured Windows build environment.

```powershell
cmake --build out --config Debug --target test_persistent_file_sink test_bulk_member_policy test_text_contracts codegen_style codegen_lang
$sink = '.\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe'
foreach ($case in @(
    '--s1-integrity-only', '--m6-recovery-only', '--m7-storage-only',
    '--s2-requests-only', '--s3-performance-only', '--s8-reorder-only',
    '--s9-admission-only', '--s9-presentation-only', '--s9-queue-only',
    '--s9-storage-only', '--s9-restart-only')) {
    & $sink $case
    Write-Output "$case exit $LASTEXITCODE"
}
& $sink
& .\out\test_bulk_member_policy\Debug\test_bulk_member_policy.exe
& .\out\test_text_contracts\Debug\test_text_contracts.exe
$t = (Resolve-Path Telegram).Path
$s = "$t/SourceFiles"
$g = (New-Item -ItemType Directory -Force out/s9-resources).FullName
& .\out\Telegram\codegen\codegen\style\Debug\codegen_style.exe "-I$s" "-I$t/lib_ui" "-I$t/Resources" "-o$g" "-t$g/s9" "-w$t" "$s/info/info.style"
& .\out\Telegram\codegen\codegen\lang\Debug\codegen_lang.exe "-o$g" "$t/Resources/langs/lang.strings"
git diff --check
```

The test fixture uses the production SQLite store, admission/ordering policies and sink with disposable paths and a synthetic authentication codec. It does not exercise live session crypto integration, GUI confirmation dispatch or real Telegram operations. Full-suite assertion counts overlap the focused runs. The Windows directory-symlink fixture reports error 1314 when the process lacks symlink privilege.

## Windows Debug results

The configured Visual Studio 18 2026 and Qt 6.12.0 Windows x64 standalone build and each executable below exited 0. The full run reported one skipped directory-symlink fixture with Windows error 1314. No executed assertion failed.

| Fixture | Passed |
| --- | ---: |
| Full persistent file sink | 2,115 |
| S1 integrity | 97 |
| M6 recovery | 159 |
| M7 storage | 122 |
| S2 requests | 253 |
| S3 performance policy | 35 |
| S8 reorder | 13 |
| S9 admission | 5 |
| S9 presentation | 8 |
| S9 queue | 68 |
| S9 storage | 8 |
| S9 restart | 193 |
| Bulk member policy | 23 |
| Offscreen text and interaction | 31 |

Native style and language generation both exited 0. The tested queue sizes were 0, 1, 63, 64, 65, 100, 150, 500, 1,000, and 10,000. In the final focused run on a Ryzen 7 250 and Windows 11, the 10,000-job database took 6,339 ms for its initial transaction and validation, 2,383 ms to reopen and authenticate records, and 53 ms to add one job. The full run took 6,324 ms, 2,439 ms and 55 ms for the same operations. In those two runs, 150 sequential admissions took 1,789 ms and 1,693 ms respectively. For each incremental-add fixture, exactly one job and the metadata were encrypted. These are two Debug samples with a synthetic authentication codec. Application rendering, real profile encryption costs, memory and Release performance were not measured. Raw local logs are `out/s9-final-tests.log` and `out/s9-final-integrity-tests.log`.

## Maintainer acceptance

Use a new disposable profile and a dedicated destination directory. Upgrade with an isolated profile prepared by the previous beta containing genuine held, paused, and partially downloaded test jobs. Preserve the pristine profile independently. Do not copy only the legacy backup file into an activated profile.

```powershell
git branch --show-current
git log -6 --oneline
git status --short
cmake --build out --config Debug --target Telegram
$profile = Join-Path $env:TEMP ('NexaGram-S9-' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $profile
& .\out\Debug\NexaGram.exe -workdir $profile
```

1. Verify the previous-beta fixture opens with its full ordering, identities, destinations, verified bytes, and held and paused intent. Trigger a first write, restart twice, and verify the same work remains visible and manageable before original messages load.
2. Add 150 different files individually. Select 100 more with forwarded duplicates, an unavailable source, and a non-downloadable selection. Check all outcomes sum to 100. Use double-click and repeat Enter on confirmation, change a selection while the review is open, and confirm only the reviewed managed work once. Check unresolved selections remain and a retry cannot duplicate accepted jobs.
3. Watch several consecutive files complete. Capture Downloaded, Remaining, Files remaining and per-account/app-wide figures at each completion, after adding more work, and after cancellation. Verify an all-successful batch reaches 100%. Compare a failed batch and an all-cancelled batch.
4. Exercise low free space with a disposable volume and configured reserve. Compare the estimate against actual capacity, include same-volume and different-volume destinations, and detach/reconnect only a disposable drive. Check safe waiting, retry explanations and preserved verified data.
5. Start authorized ordinary and managed test downloads across several accounts with a configured ceiling of eight. Check counts for active transfers, app-wide slots and jobs waiting for DC capacity or a Telegram retry. Test global and per-file bandwidth with reasonable workloads. Let any naturally observed cooldown expire.
6. Switch Automatic and Manual modes, pause and hold jobs, change priority, and reorder within a priority band. Exercise context menu, keyboard, mouse, stale target, search and RTL. Ensure waiting-for-Telegram rows cannot advertise actions disallowed by the authoritative policy.
7. Open narrow and short Downloads panels, switch themes, and test RTL and OS/Telegram scaling independently. Use long Unicode names, equal name prefixes, multipart archives, very long errors, and keyboard-only full details. Inspect Narrator or NVDA on key controls.
8. Close normally and separately terminate only the disposable instance with a transfer in progress. Restart after both and verify the last authenticated bytes, stage identity, jobs, destination and queue state. Include a destination collision, cancellation tombstone and a completed file. Compare the completed file with a known checksum.
9. Repeat with Advanced Download Manager disabled to check ordinary Telegram behavior. Measure populated and filtered large queues and confirm keyboard focus, search, cancel, and reorder remain responsive. Retain any timings as separate application evidence.

Windows distribution still requires a clean full-client build and the upgrade/recovery, UI, and scheduler gates above. S1 platform restrictions apply to Linux and macOS. No release or publishing operation was performed.
