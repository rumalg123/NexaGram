# NexaGram M1 manual validation on Windows

The maintainer successfully tested and accepted M1. Individual build and
test results, captures, and live configuration values were not supplied.
All commands on this page are for the maintainer to execute.

## Build and regression test

Open an x64 Visual Studio developer PowerShell matching the generator in
the existing `out/CMakeCache.txt`. The audited checkout has a Visual Studio
18 2026 x64 Debug configuration. Build the two existing targets. The
normal CMake regeneration adds the new diagnostics sources.

```powershell
$root = 'D:\TBuild\tdesktop'
Set-Location $root
cmake --build "$root\out" --config Debug --target Telegram
if ($LASTEXITCODE -ne 0) { throw 'NexaGram Debug build failed' }
cmake --build "$root\out" --config Debug --target test_persistent_file_sink
if ($LASTEXITCODE -ne 0) { throw 'Persistent file sink test build failed' }

$test = Join-Path $root 'out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe'
& $test
if ($LASTEXITCODE -ne 0) { throw 'Persistent file sink tests failed' }
```

Record both build results and the test's exit code and summary. The
expected test exit code is **0**. Run the executable on a filesystem
that supports the sparse-file cases, such as NTFS.

## Start an isolated client

Use an authorized test account, non-sensitive fixture files and a fresh
local lab profile. Enable asking for a download location in
**Settings → Advanced** and use the isolated destination. Use a second
test account in the same client for the cross-account case.

```powershell
$exe = Join-Path $root 'out\Debug\NexaGram.exe'
$lab = Join-Path $env:LOCALAPPDATA 'NexaGram-M1-Diagnostics'
$profile = Join-Path $lab 'profile'
$dest = Join-Path $lab 'downloads'
$captures = Join-Path $lab 'captures'
New-Item -ItemType Directory -Force -Path $profile, $dest, $captures | Out-Null

$env:TDESKTOP_DOWNLOAD_DIAGNOSTICS = '1'
$env:TDESKTOP_EXPERIMENTAL_RESUMABLE_DOWNLOADS = '1'
$env:TDESKTOP_EXPERIMENTAL_RESUME_ON_STARTUP = '0'
Remove-Item Env:TDESKTOP_PERSISTENT_DOWNLOAD_TRACE -ErrorAction SilentlyContinue
Remove-Item Env:TDESKTOP_PERSISTENT_DOWNLOAD_PERF -ErrorAction SilentlyContinue

function Start-M1Client {
    Start-Process -FilePath $exe -ArgumentList ('-many -workdir "{0}"' -f $profile) -PassThru
}
$client = Start-M1Client
```

Quit the lab client normally before relaunching to change variables.
Every process reads its own launch environment. To test ordinary behavior
for case K keep diagnostics enabled and set
`$env:TDESKTOP_EXPERIMENTAL_RESUMABLE_DOWNLOADS = '0'` before relaunch.
To test with the instrumentation disabled, unset
`TDESKTOP_DOWNLOAD_DIAGNOSTICS` before relaunch, or set it to `0`. An enabled
Debug process creates its capture after a session is tracked. The normal
`log.txt` can confirm activation or a writer error. The main log and the
older resumable tracing switches are unnecessary for these scenarios.

## Fixture choices and common observations

- Label files A, B, C and so on in a private lab note. Use distinct
  uncached uploads as **files**, such as ZIP archives or binary data,
  with distinct sizes to match each `document_save` event. Use 8–16 MiB
  for small fixtures, 100–500 MiB for large fixtures, and larger files
  on a fast link where practical. For playback use a fresh, streamable
  video. Record original hashes for any file expected to finish.
- Start transfers with individual **Save As** actions and unused
  destinations. Start the second file while the first is still visibly
  active. For a straightforward baseline, disable automatic media
  downloads and autoplay, stay in one chat after starting, and avoid an
  active player. Re-enable them only for the navigation or playback leg
  being measured. Use fresh uploads or unused fixtures for repeat runs
  so a cache hit is visible as a changed precondition.
- Establish logical same-DC or mixed-DC membership from the targeted
  `enqueue` or `task_totals` rows after the first requests. Where possible,
  also confirm the `route` in `first_send` and subsequent samples. The
  current scheduling queue is grouped by **account and logical DC**. A
  different routed DC after `file_migrate` or `cdn_redirect` is a separate
  observation. Use a different fixture pair if the initial assumption
  fails. Do not infer either DC from chat, account location, or filename.
- For every case record the process log, fixture labels/sizes, native
  action sequence and approximate action times, resumable and autoplay
  settings, status/speed changes, and final hashes where applicable.
  Match notes to `document_save`, `resume_requested`, `application` or
  `stream_attach` timestamps. Record an exact version and build date, since
  a capture can come from an uncommitted working tree. Keep before/after
  launch logs separate.

## Scenarios

The observations below are predictions from source. Use the event patterns to
classify the run and record a different outcome when the evidence shows one.

| Case and preconditions | Actions | Collect and distinguish |
| --- | --- | --- |
| **A · Two large, same logical DC.** Two uncached direct documents and no player. | In one chat save A, wait until data arrives, save B, and leave the chat alone for at least 20 seconds or until one completes. Confirm matching account/DC. | Compare ready `candidate` positions, winner, `window`, and `task_totals`. B may re-enqueue ahead of A, and requests from A already in flight can still finish. Repeated ready losses with stable A dispatch count support starvation. A full window with no reply growth and growing wait evidence instead points to transport. |
| **B · Two small, same logical DC.** Use distinct uncached 8–16 MiB documents. | Start A and immediately save B. Repeat with fresh files if one finishes before the other starts. Verify matching DC after the run. | Use dispatch and reply totals and batches with overlap. Small files may complete before enough candidate samples exist. A missing ready interval in a short run is insufficient evidence. A local/cache finish has no corresponding new payload in `task_totals`. |
| **C · Mixed small and large.** Prioritize a pair ultimately confirmed in one logical DC. | Start large A, save small B while A is active, then reverse the order with new fixtures. | Capture `app_config`, queue priorities and both arrival orders. The current client can schedule either size first by queue position. A class boundary from the public config is an annotation for M1, since no file-class cap is applied. |
| **D · Three or more large files.** Three or four fresh direct fixtures and preferably one logical DC. | Save the files individually in sequence while A is still downloading. Observe up to the first completion and one subsequent slot change. | Compare all candidates to the winner, DC window occupancy, and first/last send times. New tasks can supersede an earlier head. Distinguish true losses from jobs still opening their sink, out of samples, or on another DC. |
| **E · Different logical DCs.** Two fresh large documents with different DCs, confirmed in the log. | Save both from the same account, leave the second chat unchanged and observe both. Find another pair if the logical DCs match. | Compare separate `window_totals` and serve routes. Same-queue choice cannot explain cross-DC stalling. Compare transport waits on either DC, shared disk acknowledgement latency, and app activity. |
| **F · Multiple accounts.** Two authorized sessions under one lab profile and one fresh large file each. | Start A in the first account, switch to the second and start B. Keep both signed in and observe without switching back for 20 seconds. | Match account aliases, independent queue counters, and both `app_config` values. An inactive account's file should be measured through payload counters. A missing visible row can reflect active-account presentation. Similar delays may reflect a shared link or destination disk. |
| **G · Navigation.** Two active files from case A or D. | With autoplay and auto-download off, scroll both files out of view and navigate between their chats without clicking a media control. Repeat on new fixtures with automatic loading enabled. | Compare `row_unhidden` and visible UI to `automatic_save`, `enqueue` and chunk totals before/after navigation. Visibility-only changes do not indicate a scheduler change. A newly ready automatic task can change the winner. Similar dispatch with slower writes points to storage. |
| **H · Click another active file.** Two active direct documents with at least one stalled-looking row. | Open B's file context menu and use an available Download or Save As action without canceling A. Repeat via Resume for a paused persistent B. Record the exact menu action. | An ordinary repeated save may generate `reenqueue`. A persistent resume can go through `resume_requested`, `source_start/end` and a new/opened loader. A no-op click or a visibility-only update gives no evidence that the scheduler changed. |
| **I · Foreground and background.** Two active direct files. | Switch to another app or minimize NexaGram for 15 seconds, then return. With two NexaGram windows, also move focus between them and note the time. | Compare `application`, `task_totals`, sink and UI counters. The app-wide state may stay active between its own windows. Continued payload or written progress with a quiet UI points to presentation. A stall needs separate evidence of readiness, network or disk. |
| **J · Playback.** Two fresh background documents and one uncached playable video. | Start both saves. Open the video, seek twice, and stop playback. Repeat while explicitly saving that same video to exercise the shared reader; pause only its file save. | Compare `kind=stream` priorities, `task_totals.playback/save/shared`, and `stream_attach/detach`. Positive-priority playback may restrict background dispatch. Shared counters alone show demand. Verify actual replies and written progress. A cached playback leg may have no remote activity. |
| **K · Resumable on/off.** Two matched pairs of fresh direct fixtures and restored downloads closed or paused. | Run A with resumable enabled. Quit, set the override to `0`, relaunch and repeat with the matched pair. Keep diagnostics enabled in both. | Compare scheduling, native row progress and transfer bytes. Only eligible enabled saves should produce job and sink events. First-ready selection applies to both. Different caches, account config, routes or link conditions weaken the comparison. |
| **L · Pause and resume.** Resumable enabled and two active files. | In Downloads pause B, wait 10 seconds while leaving A running, then resume B. On a separate disposable fixture, cancel after pausing. | Expect `job_state`, `sink_suspend/reset`, detach or cancellation, and source/open work on resume. Verify paused payload stops, A can use freed capacity, verified bytes remain, and a successful final hash matches. A wait before reopening is preparation; an eligible B repeatedly losing after reopening is scheduler evidence. |
| **M · Disconnect and reconnect.** Two active lab downloads on a controlled VM/link. | Disconnect the test client's network for 15 seconds without logging out. Restore connectivity and observe until progress or a visible failure/retry. | Look for retained outstanding requests, stopped replies, `session_timeout`, and replay or new replies after reconnect. A TCP outage need not produce an explicit server wait. If one file remains unserved after the link recovers, compare its candidate readiness and disk acknowledgements. |
| **N · Restart recovery.** One partly committed direct job and a second manually paused job. | Note committed bytes, quit the lab client, capture the first log, and restart with startup resume at `0`. Open Downloads without opening the source chat. Resume the interrupted row. Repeat with fresh pending fixtures and startup resume at `1`. | Trace registry discovery, pending rows, serialized scans, source lookup, sink open and first new sends. In the automatic leg expect only eligible interrupted work to start. The manually paused job waits. Compare final hashes and one completed row. The job/file aliases reset per process. Delayed preparation before first admission does not establish chunk starvation. |

If a case does not reproduce, record the actual outcome. Report absent
flood, Premium, migration, CDN or reference errors as unobserved. These
conditions depend on Telegram and ordinary successful transfers cannot
prove their exceptional paths.

## Collect and analyze

Quit the lab client before copying a clean capture. Select its exact
filename by creation time and note it before starting another client.
Keep forced-exit captures too. They may lack `trace_end`.

```powershell
Get-ChildItem -LiteralPath $profile -Filter 'download-diagnostics-*.log' |
    Sort-Object LastWriteTime -Descending |
    Select-Object Name, Length, LastWriteTime

$trace = Get-ChildItem -LiteralPath $profile -Filter 'download-diagnostics-*.log' |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $trace) { throw 'No M1 capture in the lab profile' }
$case = 'A-01'
$saved = Join-Path $captures "$case-$($trace.Name)"
Copy-Item -LiteralPath $trace.FullName -Destination $saved

py -3 "$root\tools\analyze-download-diagnostics.py" "$saved"
py -3 "$root\tools\analyze-download-diagnostics.py" "$saved" --account 1 --file 1 --timeline
Select-String -LiteralPath $saved -SimpleMatch 'event=app_config'
```

Use observed aliases in place of the two filter numbers. The parser
reports cumulative per-file dispatches, payload replies and delivered
parts, bytes and timing, sampled utilization, overlapping receive batches,
ready-task selection loss, sink cap observations and matched transport
waits. Inspect the timeline and
[event reference](advanced-download-manager-m1-diagnostics.md) for
priority transitions and to classify unusual spans. A dropped sample,
an unobserved tail, or a missing end is an evidence gap. Keep the parser
report and raw separate capture with the scenario notes.

For future baseline comparisons, retain the build and standalone suite
results, scenario outcomes and captures, and observed configuration values.
Include a same-DC baseline with readiness and dispatch evidence, a cross-DC
or cross-account control, and both resumable modes, playback and restart.
