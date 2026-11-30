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
