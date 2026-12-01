# NexaGram S8-A combined regression validation

S8-A completed the cumulative source review, standalone regression pass and full-client test preparation. S1 through S7 remain conditionally accepted. Application compilation, runtime and visual acceptance, assistive technology, and real installation validation remain pending. Linux and macOS public distribution remain blocked. Stable release approval is pending.

The maintainer accepted the S8-A evidence and authorized the S8A-01 correction. The focused source and standalone verification is recorded below. Overall S8 acceptance remains open.

## Reviewed revision and ancestry

`stabilization/s8-combined-regression` starts at the approved S7 commit `2a8a3de7d3aedf3fb548ae13c32a974a0a135222`. The S7 review started on `stabilization/s7-interaction-accessibility` at `23482d1c1f31b657413ff87e1d50de29521918f0`. Both working and staged diff checks included the new S7 files before the commit. The complete linear ancestry above audited dev `8bf369cfadf2713080d10576a0646f97983a8a2f` is below.

| Milestone | Commit | Subject |
| --- | --- | --- |
| S1 | `706d1602c1b3b0fb4db31c793c1ae7cf7890722a` | fix(downloads): harden checkpoint publication and filesystem ownership |
| S2 | `7b7a212c81a195684b0bf4f3b63d567fc7dfabd3` | fix(api): enforce download admission, mandatory waits and transfer authorization |
| S3 | `dcc30368a71cb9873c33215d1766cb082bfdc3eb` | perf: optimize smart selection and download scheduling |
| S4 | `5cd839d1738429b6e6f6d4af22d9d28c8725ed88` | fix(updater): preserve verified trust and harden installation handoffs |
| S5 | `3b12bf8d406ee25ea761719e3f1a6248ee116b9a` | refactor(ui): adopt native styles and theme-aware custom controls |
| S6 | `23482d1c1f31b657413ff87e1d50de29521918f0` | fix(ui): improve responsive layouts, text overflow and DPI handling |
| S7 | `2a8a3de7d3aedf3fb548ae13c32a974a0a135222` | fix(ui): improve interaction consistency, selection and accessibility |

The cumulative diff has 90 files, 4,747 insertions and 1,060 deletions. Review found no reverted milestone or change to Git submodule pointers, version fields, updater trust assets, or unrelated local configuration. The modified native entry points still delegate their inherited operations to the existing controllers and APIs. The scope-deferred 64Gram findings retain their existing dispositions. Registry V1–V4 decoding, authenticated checkpoint V1–V2 decoding and signed V2 update packages remain in place. S1's previous-sidecar recovery is new filesystem choreography around that format. S2's supplemental cooldown records include conservative legacy restoration. S4's staging handoffs require the verification inputs even though the signed package format is unchanged.

## Integration review

| Spanning | Production boundaries reviewed | Evidence and remaining gate |
| --- | --- | --- |
| S1 filesystem + S2 authorization | `PersistentFileSink::writeCheckpoint`, `DownloadManager::managedSourceCurrent`, `publishRecoveredPending` and the worker publication stop token | The recovery path checks current source authority before publish and acquires a stop token tied to active authorization. Stale completion is reconciled against the current job and token. A rename already accepted by the OS can finish at the invalidation boundary. Test direct and shared transfers, change authority before publication, and exercise logout and shutdown. |
| S1 ownership + S3 performance | `PersistentFileSink::checkpoint` and recovery, `ObserveDownloadStorage`, stage seeding and capacity credit | Storage accounting remains distinct from authenticated range verification. The optimization does not skip revalidation of the stage identity, sidecar authentication, flush or final publication. Check previous-sidecar restart, replaced volumes, held state and multiple simultaneous recoveries. |
| S2 admission + S3 payload indexing | `DownloadManagerMtproto::updateDocumentPayloadTasks`, `nativeCapacity`, `managedCapacity` and payload issue/settlement | The active index tracks tasks as their payload occupancy transitions. Logical and routed DC checks remain at admission and dispatch. Draining and native/managed ownership still govern replay, cancellation and route changes. Shared playback fairness and actual dynamic configuration changes need runtime evidence. |
| S2 waits + S3/S7 Smart Select | `reserveSmartSelectScan`, `rememberMandatoryWait`, `SmartSelectionBox` page slices and cancellation | The profile lease serializes whole-chat scans. Bounded processing and partial results do not mint another lease or clear the wait on closing. A single regex evaluation or page preparation can exceed the intended GUI slice. Test late results, cancellation and restart with controllable RPC replies. |
| S2 authorization + S7 Downloads | `managedSourceCurrent`, selected stable IDs, `moveQueuedDownloadTo`, progress refresh and cancellation | Mutation and cancellation re-resolve account and job. Authorization and tombstone settlement stay in the existing backend. Search, focus and scrolling are presentation inputs. S8A-01 now shares the queue's reorder eligibility with the UI. |
| S2 moderation + S7 confirmation | `Api::ChatParticipants` bulk preflight, mandatory-wait persistence, stop and completion callbacks, filtered peer menus | Explicit confirmation still precedes dispatch. Current target permissions are checked, one applicable request is outstanding, and Stop Remaining prevents further dispatch. A transmitted request can still complete and an uncertain outcome remains separate. Verify with a controlled batch that fails or receives a wait. |
| S3 progress + S5/S6 Downloads | `ManagementBar::refresh`, Downloads status formatting, shared document paint and reflow | Same-value guards retain coalescing. Header reflow follows changed scope, summary or labels. Provider and paint have one Downloads percentage path. Confirm update cadence, visible details, row stability and focus under sustained progress. |
| S4 trust + lifecycle | `RefreshForkUpdateTrust`, checked local manifest storage, updater staging and `Platform::PrepareProtectedUpdate` | In-memory trust stays newer on failed persistence. Staging and installation handoffs revalidate at their own boundaries. Standalone verification covered signed fixtures. Portable restart, protected UAC and fully lost trust evidence still have the limits in the S4 report. |
| S5 styles + S6/S7 interactions | `ChatStatusToolbar`, Downloads mirrored gutter and row-menu resolution, peer-list row identity | Native metrics and palette remain shared with control and pointer geometry. Stable endpoint checks reject stale reorder actions and filtered selection is bounded to visible rows. Tab routing, mixed DPI, native focus indicators, historical member right-click and screen readers require the client. |

### New source finding

**S8A-01, P2, confirmed remaining integration defect in S2/S7.** `Provider::canReorder` and `canDrop` in `info_downloads_provider.cpp` use `Data::CanReorderQueuedDownload`. In `data_download_manager_pending.cpp`, `pendingView` can produce an editable, permit-free `WaitingRetry` job that the UI predicate admits. `managedAdmission` maps a future `managedRetryAt` to `Blocked` and `moveQueuedDownloadTo` requires `Queued` at both ends. A retry-blocked row in the unfiltered queue may show a reorder affordance or qualify for preview, then reject a valid-looking gesture. The backend rejects it before writing ranks. This is a source-confirmed mismatch with no claim of a new S7 regression or rendered reproduction.

**Correction.** `makePendingView` derives `canReorder` from the existing `managedAdmission` decision, queue editability, enabled mode, and the writable registry. `Storage::AllowsDownloadReorder` keeps the previous Verifying and Waiting Source gates. The handle and drag preview use the same predicate as hit testing. Drop candidates, Alt-key moves, and mouse/keyboard/assistive activation of row menu actions use the current view. Both mutation entry points resolve stable IDs and recheck the shared decision before changing ranks. Targets still have to share the priority band and account. The S6 mirrored gutter and the S7 captured-ID check are unchanged.

The row's visible text is separate from admission. A Paused or Manual-mode row can still reorder when its admission is Queued, and a displayed transport wait alone does not override that admission decision. When the per-job retry deadline changes the admission predicate, the existing coalesced view refresh repaints the handle and invalidates the old drag view. No retry deadline, request dispatch, or priority semantics changed. A menu already open during a transition still goes through mutation-time validation. Actual mouse, keyboard, RTL and assistive-technology behavior is pending in DL-05.

**Risks for runtime verification.** A filesystem publication already in flight can outlast authorization invalidation or a shutdown timer. A stalled destination can delay unrelated recovery work. Production playback can expose queue draining or replay latency absent from occupancy fixtures. A storage failure before the first durable cooldown snapshot can leave no recoverable duration after process loss. S3 still has dense-match overhead and GUI work during native page preparation and some matching. Expiration retains S4's existing aggregate policy. Complete loss of local trust evidence cannot reconstruct an observed revocation. See the [issue register](nexagram-stabilization-issue-register.md) for dispositions.

## Executed standalone validation

Windows 11 x64 Debug on an AMD Ryzen 7 250 with 8 cores, 16 logical processors and 31.3 GiB of RAM. The configured generator was Visual Studio 18 2026 with v143, Qt 6.12.0, `/Ob0 /Od /RTC1`, LTO Off. The six primary executable targets built with exit 0. The updater enable and restore configurations each returned 0. `TDESKTOP_BUILD_UPDATE_TESTS`, `DESKTOP_APP_TEST_APPS` and `TDESKTOP_RELEASE_TEST_HARNESS` are all Off. CMake's pkg-config probes reported missing `libwebp`, `libwebpdemux` and `libwebpmux` metadata. Configuration and the requested targets succeeded. Logs are local under `out/s8-evidence`.

| Run | Passed checks | Failed | Skips or scope | Exit |
| --- | ---: | ---: | --- | ---: |
| S1 integrity | 97 | 0 | 0 | 0 |
| M6 recovery | 159 | 0 | 0 | 0 |
| M7 storage | 122 | 0 | 0 | 0 |
| S2 requests | 253 | 0 | 0 | 0 |
| S3 performance policy | 35 | 0 | 0 | 0 |
| Full persistent-file-sink | 1,821 | 0 | 1, directory symlink, Windows error 1314 | 0 |
| Full bulk member policy | 23 | 0 | 0 | 0 |
| Offscreen text and interaction contracts | 31 | 0 | Includes S5–S7 native button, range, geometry and filename checks | 0 |
| S4 trust only | 52 | 0 | Focused subset of updater verification | 0 |
| Full signed V2 verification | 109 | 0 | Standalone verification | 0 |
| Update unpack | 494 | 0 | 56 cases | 0 |
| Windows updater helpers | 108 | 0 | Standalone synthetic package and handoff checks | 0 |
| Native core settings | 19 | 0 | Existing Debug executable, supplemental source-unchanged fixtures, not rebuilt | 0 |
| S3 benchmark equivalence | 22 | 0 | 0 | 0 |

Focused policy counts overlap the full suites. The full application, harness overlay, production RPC scenarios and real installer paths were outside this run. The directory-symlink skip leaves the Windows link fixture open. Network shares, physical power loss and Unix publication and cleanup remain unverified.

Reproduction from the configured Windows repository root, using scoped test resources and the original Off updater settings:

```powershell
try {
    cmake -S . -B out -DTDESKTOP_BUILD_UPDATE_TESTS=ON
    if ($LASTEXITCODE -ne 0) { throw 'Configure failed' }
    cmake --build out --config Debug --target test_update_verify test_update_unpack test_updater_win test_persistent_file_sink test_bulk_member_policy test_text_contracts
    if ($LASTEXITCODE -ne 0) { throw 'Standalone build failed' }
} finally {
    cmake -S . -B out -DTDESKTOP_BUILD_UPDATE_TESTS=OFF
}
$sink = '.\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe'
& $sink --s1-integrity-only
& $sink --m6-recovery-only
& $sink --m7-storage-only
& $sink --s2-requests-only
& $sink --s3-performance-only
& $sink
& .\out\test_bulk_member_policy\Debug\test_bulk_member_policy.exe
$env:QT_QPA_PLATFORM = 'offscreen'
& .\out\test_text_contracts\Debug\test_text_contracts.exe
& .\out\Debug\test_update_verify.exe --s4-trust-only
& .\out\Debug\test_update_verify.exe
& .\out\Debug\test_update_unpack.exe
& .\out\Debug\test_updater_win.exe
& .\out\test_core_settings\Debug\test_core_settings.exe # If the existing binary is available
& $sink --s3-benchmark
Remove-Item Env:QT_QPA_PLATFORM
```

Record `$LASTEXITCODE` immediately after each command. The Windows privilege skip refers to symlink creation by the fixture. Repeat in an isolated Windows profile that permits creating the fixture's directory symlink, and record that result separately.

### Style and localization

Both native generators exited 0. The generated style headers contain all 10 added or modified symbols across the four affected modules. The five directly referenced palette roles checked against the native palette were `dialogsBg`, `dialogsBgOver`, `dialogsNameFg`, `dialogsNameFgOver` and `windowBoldFg`. The generated language header resolves all 23 introduced or modified phrases, counting plural forms under their base key. Accessible labels continue through generated language keys and the inherited fallback. Runtime theme, RTL and translation expansion remain gated.

```powershell
$telegram = (Resolve-Path Telegram).Path
$src = "$telegram/SourceFiles"
$validation = Join-Path (Resolve-Path out) 's8-resource-check'
New-Item -ItemType Directory -Force -Path "$validation/styles","$validation/lang" | Out-Null
& .\out\Telegram\codegen\codegen\style\Debug\codegen_style.exe "-I$src" "-I$telegram/lib_ui" "-I$telegram/Resources" "-o$validation/styles" "-t$validation/styles/s8" "-w$telegram" "$src/dialogs/dialogs.style" "$src/dialogs/dialogs_widget.style" "$src/info/info.style" "$src/overview/overview.style"
& .\out\Telegram\codegen\codegen\lang\Debug\codegen_lang.exe "-o$validation/lang" "$telegram/Resources/langs/lang.strings"
```

### S3 benchmark rerun

The original 22 checksums matched at S8. Each workload uses three warmups and 31 timed samples through `QElapsedTimer`. The observations below use the two variants in the same S8 Debug run. The S3 report supplied the earlier candidate timings. The workload stands in for parts of the production path. It neither measures full-client performance nor estimates production RPC limits.

| Workload | Operations before → after | S8 before p50 / p95 | S8 after p50 / p95 | S3 after p50 / p95 |
| --- | ---: | ---: | ---: | ---: |
| 10,000 filenames, 1% matches | 10,000 → 100 | 44.42 / 62.87 ms | 11.83 / 16.91 ms | 11.43 / 14.14 ms |
| 10,000 filenames, all match | 10,000 → 10,000 | 19.08 / 23.55 ms | 32.19 / 37.50 ms | 31.31 / 39.24 ms |
| 100,000 filenames, no matches | 100,000 → 0 | 473.84 / 552.32 ms | 149.37 / 182.64 ms | 118.80 / 126.47 ms |
| 64 tasks, eight active per 200 decisions | 12,800 → 1,600 | 18.30 / 18.40 µs | 3.70 / 3.80 µs | 3.70 / 3.80 µs |

Operation counts agree with S3. Dense matching retains its measured overhead. The 100,000-name no-match test took longer for both variants than in S3. One Debug run establishes neither causation nor an application-level regression. Preserve both timings and repeat on an otherwise idle equivalent host if they drive an acceptance decision. [S3 method and full baseline](advanced-download-manager-performance-validation.md#s3-focused-performance-validation)

### Regression rerun after the S8A-01 correction

`TestS8DownloadReorder` invokes the production eligibility helper in both modes, from queued to blocked and back. It includes paused, active, disabled, verifying and missing-source states. Its rank checks use the production rank move and registry reorder implementations. They cover stale identities, priority-band rejection with identical registry bytes, and a valid same-band change. Existing native button and RTL geometry contracts ran again. Standalone fixtures cannot drive the live Downloads widget or establish Windows Narrator or NVDA behavior. DL-05 and V3 cover those paths.

```powershell
cmake --build out --config Debug --target test_persistent_file_sink test_bulk_member_policy test_text_contracts
$sink = '.\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe'
& $sink --s8-reorder-only
& $sink --s1-integrity-only
& $sink --m6-recovery-only
& $sink --m7-storage-only
& $sink --s2-requests-only
& $sink --s3-performance-only
& $sink
& .\out\test_bulk_member_policy\Debug\test_bulk_member_policy.exe
& .\out\test_text_contracts\Debug\test_text_contracts.exe
```

| Run | Passed | Failed | Skipped | Exit |
| --- | ---: | ---: | --- | ---: |
| Standalone build for the three targets | — | — | — | 0 |
| S8A-01 focused | 13 | 0 | 0 | 0 |
| S1 integrity | 97 | 0 | 0 | 0 |
| M6 recovery | 159 | 0 | 0 | 0 |
| M7 storage | 122 | 0 | 0 | 0 |
| S2 requests | 253 | 0 | 0 | 0 |
| S3 performance policy | 35 | 0 | 0 | 0 |
| Full persistent-file-sink | 1,833 | 0 | 1 directory-symlink fixture, Windows error 1314 | 0 |
| Full bulk member policy | 23 | 0 | 0 | 0 |
| Offscreen text and interaction | 31 | 0 | 0 | 0 |

The focused checks are also in the full sink suite. Their count includes the previously existing temporary-directory check. Build and execution logs are local under `out/s8-reorder-evidence`. The correction left style, language, updater, and benchmark resources unchanged, so the corresponding S8-A evidence above still applies.

## Maintainer build handoff

Use the tip of `stabilization/s8-combined-regression`, the commit titled `fix(ui): align download reorder affordance with queue eligibility`. Run from the repository root in the Windows x64 Visual Studio tools environment matching the configured `out`. Use Debug with the existing settings. `DESKTOP_APP_TEST_APPS`, `TDESKTOP_RELEASE_TEST_HARNESS` and `TDESKTOP_BUILD_UPDATE_TESTS` stay Off. Debug already includes `-testagent`. The smoke overlay must be copied into the compiled scenario slot before building. One Debug build then supplies both the automated smoke and ordinary launches. The generated project identifies target `Telegram` and output `out/Debug/NexaGram.exe`. [Repository harness guide](../Telegram/SourceFiles/test/README.md) · [Launch requirements](../Telegram/SourceFiles/test/docs/launch.md) · [Checked-in overlay pattern](../Telegram/SourceFiles/test/docs/overlay-example.md)

```powershell
$slot = 'Telegram/SourceFiles/test/test_scenario.cpp'
git log -2 --format='%H %s'
git diff --quiet HEAD -- $slot
if ($LASTEXITCODE -ne 0) { throw 'Scenario slot has local edits' }
Copy-Item docs/fixtures/nexagram-s8-smoke-overlay.cpp $slot -ErrorAction Stop
try {
    cmake --build out --config Debug --target Telegram
    if ($LASTEXITCODE -ne 0) { throw 'Full client build failed' }
} finally {
    git restore --worktree -- $slot
}
$exe = (Resolve-Path '.\out\Debug\NexaGram.exe' -ErrorAction Stop).Path
```

The restore step removes the overlay from the working tree. The built executable still contains the smoke, which runs only with `-testagent`. Keep the client's normal update and harness configuration intact. Use a fresh profile root under `out` and a run-specific evidence directory. Close other clients before setting up the test profile. On the fresh intro screen, type the existing `testmode` code with focus outside text inputs, then verify the Test environment before signing in. When using a prepared disposable profile with the Accounts list, the Debug Add Account context menu also offers Test Server. The harness needs an authenticated Test environment account already active at launch. In Settings → Advanced, enable Resumable Downloads and restart the same isolated profile, then enable Advanced Download Manager. Keep Downloads empty, leave the normal chat list visible and exit. Use a separate isolated profile for ordinary runtime checks that need different data. The setup launch uses `-noupdate` to skip applying a staged update, and the harness suppresses the background checker as well.

```powershell
$profile = Join-Path (Resolve-Path out) ('s8-profile-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $profile | Out-Null
$profileArgs = "-workdir `"$profile`" -noupdate"
Start-Process -FilePath $exe -ArgumentList $profileArgs -Wait
# Repeat the previous command with this same $profileArgs if setup requires a restart.
```

After setup, run the following in the same PowerShell session.

```powershell
$evidence = Join-Path (Resolve-Path out) ('s8-client-' + [guid]::NewGuid().ToString('N'))
$savedEvidence = $env:TDESKTOP_TEST_EVIDENCE_DIR
$savedScale = $env:TDESKTOP_TEST_SCALE
try {
    $env:TDESKTOP_TEST_EVIDENCE_DIR = $evidence
    $env:TDESKTOP_TEST_SCALE = '125'
    $run = Start-Process -FilePath $exe -ArgumentList "$profileArgs -testagent" -Wait -PassThru
    "Process exit: $($run.ExitCode)"
    Select-String -LiteralPath (Join-Path $evidence 'test_log.txt') -Pattern 'TEST_RESULT|SCENARIO_RESULT|TEST_COMPLETE|SCREENSHOT'
} finally {
    $env:TDESKTOP_TEST_EVIDENCE_DIR = $savedEvidence
    $env:TDESKTOP_TEST_SCALE = $savedScale
}
```

The prepared overlay asserts four in-bounds non-overlapping chat-status controls with accessible names, then inspects Pause All and Resume All in empty Downloads. It checks bounds, Telegram and Qt disabled states, the Qt accessibility state, rejected activation and the unchanged queue. Require `SCENARIO_RESULT: PASS (failures: 0)` with zero skipped stages, the `TEST_COMPLETE` marker, and both PNGs in `$evidence/screenshots/` named `s8-chat-status.png` and `s8-empty-downloads-actions.png`. Check `TEST_RESULT: FAIL`, `SCENARIO_RESULT: FAIL`, nonzero exit and missing markers as failures to investigate. A session refusal or N/A is a blocked fixture. The overlay is source prepared and awaiting compilation and execution. Other full-client results in this document start as NOT RUN. [Prepared smoke overlay](fixtures/nexagram-s8-smoke-overlay.cpp)

Report each failure with scenario ID, commit, client configuration, OS scaling, internal scale, actual panel dimensions and language. Include expected versus actual behavior and the shortest reproducible sequence. Share relevant harness result lines, synthetic timestamps or counts, and cropped settings or test-account screenshots. Keep local profile files, access tokens, signing keys, real chat content, identifiers and full personal paths private. Use a fresh evidence directory for every run.

## Combined manual and full-client matrix

Results for all rows below are **NOT RUN**. Use disposable NTFS destinations, isolated profiles and consented test accounts. For injected RPC outcomes, bind the exact Test account and the relevant registered request to the harness. `DeliverControlledRpcSuccess`, `DeliverControlledRpcError` and `DeliverControlledRpcStale` provide callback delivery. Suppressing a live request requires an explicit fixture interception before send. A Test account alone does not mock the server. Mark unavailable routed or injected cases BLOCKED, or UNOBSERVED for optional natural protocol paths. No live flood or production moderation is required. [Controlled RPC fixtures](../Telegram/SourceFiles/test/docs/helpers/test_rpc_fixture.md)

| Scenario | Steps and expected result | Evidence |
| --- | --- | --- |
| BOOT-01 Startup and profile compatibility | Launch the fresh test profile and a separate disposable copy of a prior-version test profile. Check startup, login/account switching, settings, held and paused intent, migrated registry entries and completed history. Restart and confirm each profile owns only its data. | Startup outcome, test-profile source version, legacy job and history counts. |
| DL-04 Integrity and restart | Exercise first and repeated checkpoint publication, controlled NTFS replacement, cancellation tombstone, destination collision, denied writes and disconnected/replaced destination in a disposable directory or drive. Make a normal restart and a forced process exit at explicit fixture boundaries. Compare recovered valid ranges and sentinel SHA-256 before/after. | Stage/sidecar disposition, final hash, no replaced or deleted sentinel. Record directory symlink, network share and Unix results separately. |
| DL-02 Admission and protocol | Admit native-first and managed-first with same/different DC and small/large files. Share playback and save. Feed valid, invalid and reduced app-config counts through controlled requests. Exercise replay, reference refresh, migration, CDN integrity and mandatory wait + restart. Verify bounded dispatch, draining, no duplicate file occupancy, prompt playback and no early retry. | Timestamped synthetic occupancy, route, byte and retry timeline. |
| DL-03 Authorization | Revoke protection or access during direct and shared saves, withhold publication, deliver a stale response, then log out or revoke the session. Restart with an authenticated partial. New work and publication require current authority. Existing completed files remain intact. | Accepted payload and publication timestamps, original and final hashes. |
| DL-01 Bandwidth, scheduling and scope | Queue synthetic mix across two accounts. Switch Automatic and Manual, Download Now, Pause/Resume/Retry/Cancel, Pause All and Resume All, move priority, vary global and file limits. Verify job identity, account scope, expected queue/run states and validated rate bounds. | State, start and settlement counts by synthetic IDs. |
| DL-05 Queue interactions | Begin with two editable same-priority jobs in All. Exercise drag, Alt-key moves and keyboard/context-menu actions, including activation via assistive technology. Verify the handle disappears when a mocked per-job deadline blocks admission and returns when the job is queued again. Enter or leave the wait mid-drag as source and target, and invoke a stale open menu action while still blocked. Try active and paused jobs, Automatic and Manual, cross-band targets, search and status filters, stale job IDs after removal/account switch, and resizing/scrolling during drag. | One mutation for a valid move. Unchanged ranks for invalid attempts, filtering, scrolling or focus alone. Capture LTR and RTL pointer bounds, menu availability and visible selection. |
| SS-01 Smart Select | Use loaded, whole chat and range in synthetic history. Combine filename, sender and media filters, invalid and expensive regex, Unicode, dense, sparse and zero matches. Verify matching equivalence, the cap and migrated history ordering. Cancel, close, change account, delete a candidate, then deliver a late page or a wait. Partial matches require explicit action, stale pages cannot update a new dialog, and the lease and cooldown retain their scope. | Candidate/retained counts and synthetic RPC trace, keyboard focus and feedback. |
| FW-01 Selection retention | In classic and modern views exercise native Forward, Keep Selection, Forward as Copy and Saved Messages with albums, captions, attribution, multiple destinations and mixed results. Cancel, delete source messages, change permissions/accounts, move focus and make a newer selection before the old callback. Verify that retention stays scoped and native successful clearing respects the newer selection. | Synthetic destination outcomes and before/after source IDs. |
| CH-01 Chat statuses | Load deleted, unavailable and restricted fixture rows in lists, archive and contacts. Check counts, search, account switching, keyboard activation, hover/selected badge placement, wrap transitions and full status in the native menu and accessible name. | Before/after toolbar screenshots and logical control rectangles. |
| MB-01 Member filters and selection | Try regular, bot and deleted filters, username/name search, pagination, duplicate names and disappearing rows. Verify scoped hidden selections and stable identities. | Correct menu and selected scope, mock row identity. |
| MB-02 Moderation | Check explicit confirmation with Cancel focused and no premature dispatch. Revoke permission before next send. Deliver mixed outcomes, timeout, late answer and mandatory wait. Stop Remaining, reopen and recreate session. Check result counts and unresolved selection. An in-flight removal may settle. A new batch requires fresh confirmation and an eligible wait. | Mock dispatch/confirmed/failed/uncertain/stopped counts, no production moderation. |
| MB-03 Historical filtered-row crash | Open Channel Management → Member Filter → Regular Member → right-click a row with join metadata. Repeat via keyboard with a synthetic participant. | Repro sequence, correct menu, stable row identity and no crash. |
| NT-01 Feature disabled | Disable Advanced Download Manager. In isolated accounts check login/switch, chat sync, send and receive, ordinary file download/upload, streaming and automatic media, forwarding, search, folders, notifications, voice/video calls, proxies, themes and shutdown/restart. | Compare against equivalent baseline or native behavior. Record any inherited defect separately. |

After these functional checks, run the visual and accessibility pairs below, then PERF-01 and UP-01.

### Visual and accessibility pairs

Use logical window/panel dimensions in the evidence. Set OS display scaling and Telegram internal scaling independently and record both plus monitor DPI. Representative monitor resolutions are 1280×720, 1366×768, 1920×1080, 2560×1440 and 3840×2160. Resize short and narrow windows independently. Use available translations or synthetic strings.

| Pair | Conditions | Inspect and capture |
| --- | --- | --- |
| V1 | Light, 100%, English, minimum and one-column | Empty and busy Downloads, search and bulk actions. Compare fonts, hierarchy and padding to native media lists. Confirm one progress percentage, bounded controls, focus reachability and disabled behavior. |
| V2 | Dark, 125%, German or Russian expansion, narrow Downloads and chat column | Long wait/failure labels, paths and near-identical names differing at their suffix. Check intentional elision, keyboard details and room for actions. Exercise large counts across toolbar wrap points and capture hitboxes. |
| V3 | Night, 150%, Arabic RTL, short Downloads | Check scrolling to actions and rows, order of focus, mirrored drag gutter and drop target, long mixed-direction text and placement against native unread/verification. Capture bounds and drag preview. |
| V4 | Imported theme, 175%, CJK samples, multi-column | Use Chinese, Japanese and Korean titles and an expanded confirmation. Check actual font fallback, alignment, action visibility, transparent/disabled states and confirmation focus. |
| V5 | Live light/dark/custom switch, 200%, Sinhala and Tamil samples plus emoji/combining sequences | Check Smart Select messages, settings descriptions and badge/menu text at full scale. Move the same SessionController between mixed-DPI monitors and check visible focus, actual control rectangles, clipping, blur and RTL hitboxes. Capture before and after. |

Repeat the critical keyboard paths with Narrator or NVDA on Windows. Record the actual announcements for names, roles, selection or check states, disabled state, and complete file details without per-byte announcements. Exercise Tab/Shift+Tab, arrows, Space/Enter, Escape and keyboard context menus. Type inside search to confirm reordering keys do not capture text input. Compare focus before and after resizing, wrap, filtering and progress refresh. The overlay inspects Qt-facing names/states and records two frames when run. Interpret that evidence separately from actual assistive technology output and the pairwise renders.

### Updater runtime fixture boundary

**UP-01 — portable and protected installation, NOT RUN.** In a disposable portable directory or VM, deny snapshot write and restore storage. Verify newer in-memory trust and revoked signer rejection. Exercise staged package and manifest substitution before elevation, restart, interrupted handoff and beta/stable eligibility. Confirm the current app remains usable and rejected packages never install. Record portable restart and protected UAC separately, with synthetic manifest sequence and signer labels.

The normal build serves application and UI checks with its existing trust settings. Real UP-01 handoffs need a separate disposable VM build with test-only public trust in `TDESKTOP_FORK_UPDATE_TRUST_DIR` and a private test HTTPS prefix in `TDESKTOP_FORK_UPDATE_URL`. These settings are configure-time and expect an eligible stable or beta configuration. Reuse supported build settings in an isolated build directory, prepare synthetic keys and staged packages, and block access to production feed endpoints. Use the documented portable and elevated helper routes. A staged verification pass does not stand in for either actual handoff. If a synthetic feed, protected install fixture or package-substitution timing control is unavailable, record BLOCKED rather than using production artifacts. [Build and feed configuration](../Telegram/build/updates.md) · [S4 updater procedures](nexagram-stabilization-s4-updater.md)

### Full-client performance and soak

**PERF-01 — full-client performance, NOT RUN.** Complete the corresponding Debug functional scenarios before comparing timings.

Compare audited dev and the accepted stabilization tip with equivalent Release binaries, compiler and LTO configuration, profile snapshots, display settings, hardware, cache state, connection, account, fixture sizes and destination. Treat a no-update isolated profiled run separately from a normal launch. Alternate run order and record cold and warm startup, median and tail timings, idle/active CPU and RAM, disk I/O, admitted and actual throughput, scheduling delay, playback stalls, Smart Select and cancel latency, repaint/coalescing counts, restart recovery and shutdown. For startup/recovery, use datasets with identical authenticated staged bytes. Compare queue and selection results and final file hashes before comparing timing. Use one or a few authorized representative transfers, controlled faults and synthetic large inventories. For a longer soak, predeclare workload/duration, keep the same account/volume conditions, repeat pause, restart and recovery at separated checkpoints, and record resource trends and any unresolved wait or permit. Do not extrapolate dense-match benchmarks to app-wide gains. [Reproducible performance procedure](advanced-download-manager-performance-validation.md)

## Disposition

S8-A is accepted for source and standalone scope. S8A-01 is corrected and verified by standalone fixtures, with full-client behavior pending. All seven milestones keep their previously documented acceptance limits. S8-B is ready for the maintainer build and remains pending explicit approval and executable delivery. Windows directory links, network shares, physical durability, Linux/macOS filesystem and installation paths, and stable release acceptance remain separate gates.
