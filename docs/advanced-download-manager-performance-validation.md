# Advanced Download Manager performance validation

## Comparable builds

Compare the original baseline
`f78d6c52ad5855ccb2f95b0e581acf5607031312` with the candidate tree.
Keep a separate checkout and build directory for each, with pinned
submodule contents already available. Do not switch source underneath the
candidate build directory. If measuring an uncommitted candidate, archive
its change set and source inventory with the evidence. Record hashes of
both built executables. Use the same compiler, generator, SDK, architecture,
Qt 6.12.0 configuration, API settings and LTO OFF. The checked Windows
tree uses Visual Studio 18 2026 x64. Configure a baseline tree separately
if it does not already exist, using matching private API credentials and
dependency paths. Keep credentials and the complete cache out of evidence.

If a dedicated baseline checkout does not exist, this prepares its source
tree without moving any branch. Use only pinned dependency content already
prepared for the baseline. If those objects are unavailable, keep the
comparison BLOCKED until the maintainer has prepared the isolated tree.
For a fresh Windows build tree, provide the same private API values as
the candidate through the indicated process environment variables.
Match any further product switches from the candidate cache before
running configuration.

```powershell
$baseline = 'D:\TBuild\tdesktop-adm-baseline'
$candidate = 'D:\TBuild\tdesktop'
git -C $candidate worktree add --detach $baseline f78d6c52ad5855ccb2f95b0e581acf5607031312
$env:QT = '6.12.0'
cmake -S $baseline -B "$baseline\out" -G 'Visual Studio 18 2026' -A x64 `
    "-DTDESKTOP_API_ID=$env:NEXAGRAM_BENCH_API_ID" `
    "-DTDESKTOP_API_HASH=$env:NEXAGRAM_BENCH_API_HASH" `
    -DDESKTOP_APP_ENABLE_LTO=OFF -DDESKTOP_APP_DISABLE_CRASH_REPORTS=ON
Remove-Item Env:QT
```

With the two prepared configurations, run manually in matching native
tools PowerShell:

```powershell
$baseline = 'D:\TBuild\tdesktop-adm-baseline'
$candidate = 'D:\TBuild\tdesktop'
git -C $baseline rev-parse HEAD
git -C $candidate rev-parse HEAD
foreach ($root in @($baseline, $candidate)) {
    Select-String -LiteralPath "$root\out\CMakeCache.txt" -Pattern 'CMAKE_GENERATOR:','CMAKE_GENERATOR_PLATFORM:','qt_requested:','DESKTOP_APP_ENABLE_LTO:'
    cmake --build "$root\out" --config Release --target Telegram
    if ($LASTEXITCODE) { throw "Build failed for $root" }
    Get-FileHash -Algorithm SHA256 -LiteralPath "$root\out\Release\NexaGram.exe"
}
```

For each run, launch one isolated profile using the built executable,
with the other client closed. Seed both profiles with equivalent account,
message, media cache and settings state. Use separate destinations on the
same fixture volume when measuring saves, and keep identical free-space
conditions. Run baseline native, candidate Advanced off, and candidate
Advanced on as distinct legs. Release throughput and resource comparisons
use diagnostics off. If measurements need NDM1, run paired Debug legs
separately and compare only equivalent Debug configurations. The original
baseline predates NDM1. For it use visible progress, file timestamps,
trusted hashes and OS counters. M1 is an optional Debug observability
reference and does not replace the original performance baseline.

```powershell
$work = 'D:\TBuild\adm-performance\candidate-managed-run1'
$root = $candidate
New-Item -ItemType Directory -Path $work
Remove-Item Env:TDESKTOP_DOWNLOAD_DIAGNOSTICS -ErrorAction SilentlyContinue
& "$root\out\Release\NexaGram.exe" -many -workdir "$work"
```

From a second PowerShell, identify the exact process for the chosen
isolated run. In Windows Performance Monitor use **Process** counters
**ID Process**, **% Processor Time**, **Working Set – Private**, and
**IO Write Bytes/sec** for that PID, and **LogicalDisk** write throughput
for the test volume. Use one-second samples and record timestamps when
scheduling, pausing, disconnecting and completing. On systems with
English counter names, the following exports process counters. Set the
instance to the one whose ID Process matches the isolated client.
Use the counter picker on localized hosts.

```powershell
Get-Counter '\Process(NexaGram*)\ID Process'
$instance = 'NexaGram'
Get-Counter @(
    "\Process($instance)\% Processor Time",
    "\Process($instance)\Working Set - Private",
    "\Process($instance)\IO Write Bytes/sec"
) -SampleInterval 1 -MaxSamples 300 | Export-Counter -FileFormat Csv -Path "$work\process.csv"
```

## Workloads and comparison

Fix test file IDs, sizes, known DCs, account tier, connection type,
region, disk and OS versions. Use controlled accounts and equivalent
original fixtures. Separate cold cache/network transfers, warm-cache
playback and resume. Alternate test order across repeated runs to
reduce time-of-day and Telegram/CDN variance. Record proxy/VPN, background
network load, Defender activity, volume contention and pool quota effects.
Start with a short warmup run and exclude it from reported comparisons.
Keep endpoints and captures under run-local aliases. If caps cannot reach
steady state because the server, disk or link is already slower, report
the measured bottleneck and repeat under comparable headroom.

| Workload | Measurement |
| --- | --- |
| Single file, then simultaneous files | Start the same large file, then a fixed batch of three or more on both builds. Record first progress, verified finish time, useful bytes over stable time, summed throughput and wall time until the last completes. Repeat with same and mixed DCs. |
| Fresh fairness and queue latency | With cap 2, queue same-size equal-priority files, then mix High/Normal/Low across two accounts. Record eligibility, admission and completion timestamps. Measure per-job eligible wait, vacancy-to-next-admission, fresh attempt share and account wait. Keep replay samples separate. |
| Global and file caps | Repeat under fixed global and per-file caps with available headroom. Hold each rate for a stable window. Use at least 40 steady authorized chunks where practical. At 32 KiB/s this is about 160 seconds after warmup for one continuously eligible job. Split observations at setting changes and record previously outstanding work. |
| Playback | With the same ordinary media and seek points, record time from Play to first decoded playback and cumulative visible stalls, first without saves and then with them. Capture both cold and warm cases. Observe save-only and same-file shared playback separately. |
| CPU, memory and disk | Collect the same counter set over each run and report median, peak and distribution, using consistent normalization for logical CPU count. Distinguish process writes, allocated bytes on the volume and received payload. |
| Checkpoint and registry | Use separate paired Debug runs where event timing is needed. Record checkpoint flush/replace latency, enqueue publication time, and verification cost via trace boundaries. Bulk-enqueue the same selection and compare registry-write events. Use existing optional performance instrumentation only in its isolated Debug leg and keep regular logs private. |
| Startup, exit and recovery | Reopen equivalent authenticated partials, record launch-to-first-ready and time to verify. Measure quit initiation to window close and process exit separately. With controlled interruption, compare previously verified bytes, resumed authorized payload, fresh bytes and final hash. Record lease/permit handoffs and any failed snapshot. |

For a finite rate R in bytes/s, a stable interval of T seconds can
authorize at most `R*T+B`, where `B = clamp(floor(R/4), 128 KiB, 4 MiB)`.
Each authorization charges 128 KiB including a shorter final result.
Use monotonic worker timestamps on a complete Debug capture to apply this
envelope separately to both scopes. Before a rate change, already
authorized chunks may arrive afterward. Received bytes, shared/cache
progress, TCP retransmit and OS overhead answer different questions.
Record uncertainty from incomplete trace batches and avoid universal
percentage tolerances. Compare observed changes against the predeclared
user-experience and product limits for the paired workload.

## Evidence sheet

Copy one row per measured run and one workload table per pair.

| Run ID | Tree and executable SHA-256 | Toolchain, Qt, LTO | Platform, volume and quota | Cache/network and account/DC aliases | Mode, caps and reserve | Trace flags | Duration and observation interval | Outcome |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| | | | | | | | | NOT RUN |

| Workload | Baseline | Candidate off | Candidate on | Variability and interpretation | Evidence |
| --- | --- | --- | --- | --- | --- |
| Throughput and batch time | | | | | |
| Fairness and progression | | | | | |
| Caps and low-rate envelope | | | | | |
| Playback first frame and stall time | | | | | |
| CPU, memory and disk | | | | | |
| Checkpoint and registry latency | | | | | |
| Startup, shutdown and resume | | | | | |

See the [final acceptance matrix](advanced-download-manager-m8-validation-windows.md)
for safe profile and disposable-volume setup and cleanup.

## S3 focused performance validation

Use conditional S2 commit `7b7a212c81a195684b0bf4f3b63d567fc7dfabd3` for the application baseline and the reviewed S3 tree for the candidate. Use equivalent binaries, profiles, account tiers, files, network conditions and storage for the paired measurements. Full application builds and runtime checks are maintainer-owned.

### Standalone commands and results

Run from the configured Windows checkout.

```powershell
cmake --build out --config Debug --target test_persistent_file_sink test_bulk_member_policy
$sink = '.\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe'
& $sink --s1-integrity-only
& $sink --m6-recovery-only
& $sink --m7-storage-only
& $sink --s2-requests-only
& $sink --s3-performance-only
& $sink
& .\out\test_bulk_member_policy\Debug\test_bulk_member_policy.exe
& $sink --s3-benchmark
```

| Windows x64 Debug run | Passed checks | Failed checks | Skipped fixtures | Exit |
| --- | ---: | ---: | ---: | ---: |
| S1 integrity | 97 | 0 | 0 | 0 |
| M6 recovery | 159 | 0 | 0 | 0 |
| M7 storage | 122 | 0 | 0 | 0 |
| S2 requests | 253 | 0 | 0 | 0 |
| S3 performance policy | 35 | 0 | 0 | 0 |
| Full persistent-file-sink suite | 1,821 | 0 | 1 | 0 |
| Bulk member policy | 21 | 0 | 0 | 0 |

Both standalone targets built with exit `0`. The full fixture skipped the directory symlink on Windows with error 1314. The focused runs overlap the full suite. A selective MSBuild attempt for `history_smart_selection_box.cpp`, `download_manager_mtproto.cpp` and `data_session.cpp` reported MSVC `C1090` with PDB API error `12` and exit `1` for each file. `SelectClCompile` confirmed one translation unit per invocation. `ClCompile` used the existing Debug project with project references, extra PCH creation and module selection disabled. The compiler settings and existing PDB were retained. This attempt supplies no production compile result. The full application build and runtime checks are pending.

### What the standalone benchmark measures

The Windows 11 x64 test host used an AMD Ryzen 7 250, 8 cores and 16 logical processors, with about 31.3 GiB of RAM. The configured generator was Visual Studio 18 2026 with MSVC v143 `14.44.35207` and Qt 6.12.0. Debug used `/Od /Ob0 /RTC1`, with LTO off. Each workload uses three warmups and 31 timed samples. The benchmark reports p50 and p95 using `QElapsedTimer`, counts, and a result checksum for each implementation. Compare within the same Debug configuration. Use Release pairs for application throughput and responsiveness.

The filename loop exercises the shared Qt filename matcher with 100 through 100,000 synthetic ASCII names and 100%, 50%, 1% and zero matches. Its baseline simulates a model lookup with a shallow `QString` copy and the existing case-insensitive `contains`. The candidate runs the production prefilter and invokes the regular matcher on survivors. The reported operation count represents simulated model accesses. It excludes application parsing, document-cache lookup, real model creation, history RPCs and actual GUI cancellation latency. Occupancy timings use synthetic task visits to isolate traversal cost. The production code also reads real request routes, builds deduplicated DC sets and checks ownership. The benchmark excludes those costs and the cost of mutating the index. The process peak and application memory consumption were left for paired application measurements.

A baseline-only run preceded the production edits. In that run, 10,000 names with 1% matches took 42.21 ms p50 and 47.97 ms p95. Traversing 64 tasks with eight payload tasks took 18.5 µs p50 and 18.6 µs p95 per 200 checks. The following rows use the baseline and candidate from the same final run. All 22 checksum comparisons passed, with zero skipped and exit `0`.

| Filename workload | Model accesses before → after | Before p50 / p95 (ms) | After p50 / p95 (ms) |
| --- | ---: | ---: | ---: |
| 100, 1% matches | 100 → 1 | 0.397 / 0.469 | 0.112 / 0.625 |
| 1,000, 1% matches | 1,000 → 10 | 4.10 / 6.49 | 1.12 / 1.50 |
| 10,000, 100% matches | 10,000 → 10,000 | 19.29 / 22.46 | 31.31 / 39.24 |
| 10,000, 50% matches | 10,000 → 5,000 | 31.65 / 52.65 | 21.47 / 25.97 |
| 10,000, 1% matches | 10,000 → 100 | 42.07 / 49.69 | 11.43 / 14.14 |
| 100,000, 1% matches | 100,000 → 1,000 | 426.23 / 449.81 | 121.96 / 136.49 |
| 100,000, zero matches | 100,000 → 0 | 427.39 / 506.11 | 118.80 / 126.47 |

| Occupancy workload per 200 checks | Task visits before → after | Before p50 / p95 (µs) | After p50 / p95 (µs) |
| --- | ---: | ---: | ---: |
| 8 queued, 8 active | 1,600 → 1,600 | 4.1 / 4.1 | 3.8 / 3.8 |
| 64 queued, 1 active | 12,800 → 200 | 17.6 / 17.6 | 1.8 / 1.9 |
| 64 queued, 8 active | 12,800 → 1,600 | 18.3 / 18.3 | 3.7 / 3.8 |
| 256 queued, 8 active | 51,200 → 1,600 | 70.1 / 97.1 | 4.6 / 5.6 |

Every survivor in the filename benchmark still receives the authoritative model match. The all-match workload exposes its additional lookup cost. The production selection cap terminates a dense scan early. Short runs showed tail variability, including the 100-name sparse example. The 256-task case exercises traversal scaling and conveys no change to the production queue limits.

### Source assessment

- Smart Select still needs to visit every applicable history candidate. A definitive raw keyword miss can avoid constructing a history item and document. The prefilter keeps the model path for loaded and cached documents, Unicode filenames or keywords, absent or ambiguous metadata, and special document variants. The existing Qt matcher remains authoritative after materialization. PCRE match and depth limits and the 150 ms budget per scan page remain. Matching yields after up to eight candidates or a 5 ms checkpoint. A single match can overrun the slice before it returns. Preparation still processes the native page on the main thread. Near the selection cap it can materialize up to the remainder of that page before regex evaluation stops. Loaded-selection actions retain the synchronous matcher and its existing budget. No extra history request or worker thread is required.
- Download occupancy traversal changes from `O(Q + R)` to `O(A + R_active)` for the payload-task section of the capacity checks. Here `Q` is queued tasks, `A` is queued tasks with outstanding document payload, and the request terms are the records inspected by each implementation. Managed permit scans remain. The index holds one pointer per active task plus a count and queue marker on each task. Mutations follow enqueue, removal and request settlement on the owning thread. CDN and DC changes still use current request state. The existing competing document identity, rate, authorization, DC limits and queue policies apply. Full-queue replay and wake paths retain their existing lifecycle coverage.
- A progress-only Downloads refresh previously reset two `FlatLabel` blocks and requested layout and paint every time. `ManagementBar::refresh()` now resets only changed text and requests layout only when labels or controls need it. Changed byte totals still repaint the progress line. The existing progress cadence, model updates and state transitions are preserved. The deterministic maximum for an unchanged progress tick is two label updates, one explicit relayout and one explicit repaint request avoided. The two strings retained in the widget share their contents with existing tooltip copies. Provider scans and formatting still run.
- The audit traced registry mutations, two-second or 8 MiB checkpoint batching, authenticated reads, grouped storage probes and the coalesced cooldown timer. A recovery scan still needs to verify the authenticated ranges. Cooldown snapshots are encoded only when a write is due, with time-based retries on failure. Existing durable operations, publication checks, recovery lanes and first-attempt cooldown persistence stay in place. No application-level timing evidence supported changing those paths.

### Maintainer checks after application compilation

| Paired scenario | What to record and verify |
| --- | --- |
| Smart Select on dense, sparse and zero-match controlled histories | Compare loaded, whole-chat and range results, including the same 100-result cap and ordering. Exercise Unicode, long names, compound extensions, cached document metadata, TTL documents, and mixed media and sender filters. Record task duration, candidates processed, materializations, history RPC count and peak working set. Keep fixtures synthetic where practical. |
| Regex work and cancellation | Compare simple and expensive patterns, invalid input, budget exhaustion and both full and partial selections. Time input-to-cancel, confirm the next scan acquires its lease, delete or edit a buffered item, and switch chats or accounts. Include a migrated group. Inject a mocked wait and verify that reopening respects it. |
| Mixed request occupancy, fairness, and playback | Run native-first and managed-first with one and several active downloads, a full supported account queue, two accounts, multiple DCs, and mixed size classes. Exercise changed limits, pause, cancel, CDN, migration, and playback of the same document. Compare occupancy, eligible wait time, first frame and stalls. Confirm account isolation and drain behavior. |
| Download progress and recovery | Observe idle, stalled, concurrent and throttled transfers with the Downloads view open. Count label/layout/paint activity and verify byte progress and immediate critical feedback within the existing cadence. Keep source authorization and S1 file ownership checks in the regression matrix. |
| Storage and cooldown costs | Compare registry writes, checkpoint flush and restore time using equivalent partials. Observe a blocked disposable destination, profile write retry and unchanged cooldown polls. Measure latency and operation counts while checking identical durable state and server wait enforcement. |

Record before and after median and tail latency, distinguish synthetic checks from UI and network evidence, and keep the S1 and S2 pending cases open. Use mocked server errors, synthetic queues and disposable storage. Leave production flood limits untouched.
