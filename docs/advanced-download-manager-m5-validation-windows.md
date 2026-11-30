# NexaGram M5 production validation on Windows

The maintainer reported successful M5 manual testing and accepted the
milestone. Individual measurements and server-dependent results were not
supplied.

All commands on this page are for the maintainer. Use the normal interface
in an isolated profile. Build and run the existing standalone tests from
an x64 Visual Studio developer PowerShell matched to `out`.

```powershell
Set-Location 'D:\TBuild\tdesktop'
cmake --build out --config Debug --target Telegram
if ($LASTEXITCODE -ne 0) { throw 'NexaGram Debug build failed' }
cmake --build out --config Debug --target test_persistent_file_sink
if ($LASTEXITCODE -ne 0) { throw 'Standalone build failed' }
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe
if ($LASTEXITCODE -ne 0) { throw 'Standalone tests failed' }
```

The app target processes the localization resources. Record each build
exit code and the standalone test summary. The test fixtures use explicit
monotonic times for the bucket, hierarchical reservation and settlement
paths, along with the existing V4, scheduler, persistent sink and streaming
tests. Real request replay, cross-account scheduling and the UI require the
manual evidence below.

## Profile, fixtures and capture

```powershell
$root = 'D:\TBuild\tdesktop'
$lab = Join-Path $env:LOCALAPPDATA 'NexaGram-M5-Validation'
$profile = Join-Path $lab 'profile'
$dest = Join-Path $lab 'downloads'
New-Item -ItemType Directory -Force -Path $profile, $dest | Out-Null
Remove-Item Env:TDESKTOP_EXPERIMENTAL_RESUMABLE_DOWNLOADS -ErrorAction SilentlyContinue
Remove-Item Env:TDESKTOP_EXPERIMENTAL_RESUME_ON_STARTUP -ErrorAction SilentlyContinue
$env:TDESKTOP_DOWNLOAD_DIAGNOSTICS = '1'
$exe = Join-Path $root 'out\Debug\NexaGram.exe'
Start-Process -FilePath $exe -ArgumentList ('-many -noupdate -workdir "{0}"' -f $profile)
```

Use authorized test accounts and distinct large document fixtures that
last beyond the measurement window. Retain original fixture hashes for
integrity checks. Keep several small documents, one playable video and
one second account. Use dedicated destination folders per account. Turn
off automatic media download in the lab profile. Enable **Resumable
Downloads**, restart, enable **Advanced Download Manager**, set queue mode
to Automatic unless the case says otherwise, and open **Downloads**. Set
the cap with **Global managed speed limit** under Advanced settings or in
Downloads' **Filter** menu. For per-file limits, use **Set file speed
limit** from the row or **Selection Actions**. Locate the first serving
route using `permit_acquire`, `permit_route` and file/CDN RPC events.
Mixed-DC cases require observed distinct routes. Queue before measuring
and use Held mode to establish desired priority and rates before release.

Exit normally to flush the diagnostic log, then collect the newest
`download-diagnostics-*.log` in the isolated profile. Keep the M4 and M5
captures in separate directories and record settings, observed DC routes,
monotonic test boundaries and Windows link conditions.

```powershell
$trace = Get-ChildItem -LiteralPath $profile -Filter 'download-diagnostics-*.log' |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
python .\tools\analyze-download-diagnostics.py $trace.FullName --timeline
python .\tools\analyze-download-diagnostics.py $trace.FullName
# Replace these example boundaries with the observed monotonic window.
python .\tools\analyze-download-diagnostics.py $trace.FullName --bandwidth-window 20000 80000
```

Remove `TDESKTOP_DOWNLOAD_DIAGNOSTICS` or set it to `0` before relaunching
to disable captures. Use **Unlimited** for both scopes, finish or explicitly
cancel lab jobs, and close the lab client after each independent case.
For restart cases retain the queue until observations finish. Keep the
captures and fixture hashes separately from the test account profile.

## Quantitative method

1. Establish that source, native request capacity, sink and network can
   sustain the chosen test rate in Unlimited mode first. Run fairness
   measurements only while all compared jobs remain Ready to dispatch
   for the entire interval. File admission, Telegram DC limits and
   observed retries can make a fixture unsuitable.
2. Use a warmup of at least 15 seconds at 1 MiB/s and above, or at least
   24 seconds at 32 KiB/s. Begin after all required transfers have started,
   ready status is stable, and preceding cap changes have drained. Collect
   60–120 seconds of steady-state data, or at least 120 seconds at 32 KiB/s
   for 30 nominal request opportunities. Confirm that there is no completion
   or deliberate limit change inside this steady-state interval.
3. Compute admitted bytes as the sum of `bandwidth_transmit` using
   `transmit_at` in the interval, including one 131,072 B charge for each
   worker-authorized attempt. Sum `bandwidth_received` by callback time for
   observed network payload. Sum `bandwidth_useful_*` by acknowledgement
   time for unique useful progress, and inspect `sink` written and
   committed counters. Filter one file or account only for that scope.
4. For one stable finite scope, compare the observed admitted total against
   `R * T + B`, where `T` is the interval in seconds and
   `B = clamp(floor(R / 4), 131072, 4194304)`. Record clock boundaries
   and the request quantum. A 1 ms measurement boundary error is at most
   one boundary bucket's selected attempts, so place boundaries on exact
   trace timestamps and use the half-open interval. Compare received
   payload with the same envelope plus the prior in-flight allowance
   `clamp(floor(R / 262144) * 131072, 131072, 16777216)` when starting
   in a steady state. For a live reduction, use the pre-change outstanding
   snapshots and allow prior authorized work to settle. A rate below the
   cap can be legitimate. Investigate readiness and wait events before
   interpreting underutilization.
5. Assess weighted share by counts of full requests in long intervals.
   Short files and native retries can skew the useful-byte ratios. A
   bounded mismatch at either edge is normal because turns are discrete.
   A persistently ready file with no dispatch despite sustained compatible
   capacity and no individual, retry or sink wait warrants investigation.
   Incomplete logs, missing timestamps, uncontrollable server events and
   inconclusive route evidence are recorded as unobserved. Windows Task
   Manager or Resource Monitor is useful for a coarse comparison. It
   includes framing, control traffic and unrelated network flows.

## Production acceptance cases

Use the common profile, evidence and cleanup above for each case. Add to
the case notes the selected settings, key events and file status after the
operation. Cases that require restart continue with the same profile.

| Case | Actions and acceptance evidence |
| --- | --- |
| A. Global Unlimited | Set both caps to Unlimited and start two long managed files. They share normal admission, have observed payload responses and show scoped rates. No bandwidth wait is expected. |
| B. 1 MiB/s, one file | Set global to 1 MiB/s, leave the file unlimited and start one long document. Compare worker-authorized and received envelopes, useful progress and the header. |
| C. 2 MiB/s, two files | Set cap 2 files and global 2 MiB/s. Queue two ready files. Their combined traffic uses one bucket and both progress. Use app-wide counters rather than two separate envelopes. |
| D. Multiple accounts | Sign in two accounts, set 2 MiB/s global and start one job per account. Switch views. Verify the sum against one global envelope and isolate the two network counters. |
| E. Equal priority | Use three equal Normal jobs and 6 MiB/s when DCs permit. Compare opportunities over a saturated window, with all rates individually Unlimited. |
| F. Weighted contention | Use three continuously ready jobs in High, Normal and Low with 14 MiB/s when available. Compare dispatch counts to 4:2:1 and confirm Low gets service. Investigate native-window, rate and retry constraints before attributing differences to scheduling. |
| G. 512 KiB/s individual | Set global Unlimited and one file to 512 KiB/s. Verify worker attempts against that envelope and confirm the row cap and status. |
| H. Different individual rates | With global Unlimited, set two files to 512 KiB/s and 2 MiB/s. Verify two independent envelopes and correct current-account rows. |
| I. Both ceilings | Set global 2 MiB/s, one file 10 MiB/s and one 512 KiB/s. Verify the global total and the constrained file's own bound. |
| J. Redistribute | Set global 10 MiB/s and two Normal jobs, one individually capped at 2 MiB/s. Pause the capped job mid-run, then resume. The other can use spare and newly available credit, subject to transport readiness. |
| K. Raise global cap | Start at 1 MiB/s and raise to 5 MiB/s. Verify the limit event, near-term eligibility, continued same job and no accumulated unlimited burst. |
| L. Lower global cap | Start at 10 MiB/s and lower to 1 MiB/s while busy. Record outstanding bytes at the change. New worker-authorized work follows the lower cap and verified progress advances. |
| M. Change active job cap | Set an active file from 1 MiB/s to 512 KiB/s and back. Confirm rate mutations before application, stable job ID, no loader restart and sustained progress. |
| N. 32 KiB/s | Enter 32 in the custom KiB/s field. Wait for at least three successful requests and observe for two minutes. Credit intervals are roughly four seconds at saturation. Check sparse rate/ETA and distinguish genuine network waits. |
| O. Unlimited transitions | Switch global and file caps from Unlimited to finite and back during transfers. Finite activation starts with empty credit, and Unlimited releases the applicable throttle without changing file identity. |
| P. Pause and resume | Pause a bandwidth-limited job, wait past its next scheduled deadline, then Resume. No dormant sends, and written/verified progress is retained. |
| Q. Cancel in flight | Cancel a job after a worker authorization and before its response. Use a second queued file. Verify acceptance/cancellation, one settlement and normal queue progression. |
| R. Progression | Queue three files with cap 2 and a finite global rate. Complete a short one and verify that the third receives the spare admission slot and its first payload is charged. |
| S. Restart persistence | Set non-default global and individual caps, close normally, and restart with startup resume enabled. Verify restored UI values, job intent and first transmissions under the restored rates. |
| T. Startup resume off | Repeat S with startup resume disabled. Observe no managed dispatch until **Start Restored Ready Downloads**, then verify the first capped payload. |
| U. Held and Paused | In Manual mode hold one job and pause another active job, then restart. Both remain dormant and retain their rate fields. Explicitly release or resume each. |
| V. Playback and seek | Start capped managed transfers and play, seek or enter picture-in-picture on a video. Test several previously uncached positions. Playback remains responsive subject to native network capacity. |
| W. Shared and cached | Preview known ranges of a video and manage a save of the same video. Observe shared and cached useful bytes, no duplicate managed network attribution and a correct final hash. |
| X. Reconnect | Briefly disconnect and reconnect Windows networking while a request is outstanding. Verify continued progress, no duplicate permit and charging for any observable selected retry. |
| Y. Natural server waits | If `server_wait` or `premium_wait` occurs naturally, record its deadline and corresponding replay. Confirm no early send or substituted parallel request. Use another unaffected job to check progress. |
| Z. CDN | If CDN redirection occurs naturally, correlate initial, redirect and CDN attempts. Verify charged CDN payload and unaffected control requests, then compare the final hash. |
| AA. Cross-DC contention | With two or more observed serving DCs and two accounts, set a shared finite cap. Verify each compatible backlogged job is served and all admitted bytes fit the global envelope. |
| AB. Opt-out drain | Start managed jobs, leave more queued, then turn Advanced mode off. Existing accepted work continues at its caps and Ready jobs remain dormant. Re-enable and check preserved state. |
| AC. Ordinary saves | With mode off and finite preferences retained, save an eligible file using the ordinary path. Verify native progress and absence of M5 job/worker events for that transfer. |
| AD. Durable write fails | Set a known individual cap, use the disposable registry write-lock procedure linked below, and try changing the individual cap for one or several jobs. Confirm the failure message, previous displayed and effective rates, and atomic bulk rollback. Release the lock and retry. |
| AE. Integrity | Pause, restart, resume and finish a capped fixture, then compare with the original using `Get-FileHash -Algorithm SHA256`. Check the verified checkpoint counters never advance on failed writes. |
| AF. Unlimited comparison | With all caps Unlimited, compare the same route and fixture set with accepted M4 in a clean test profile. Record repeated sustained windows and available transport capacity. Compare throughput and time-to-completion without attributing route variability to the limiter. |
| AG. Speed and ETA | Sample the header and rows during a saturated window, a low-rate period, pause and verification. Compare the header with received bytes, row speed and ETA with unique written bytes, and confirm they change or disappear as evidence becomes stale. |

[Registry write-lock procedure](advanced-download-manager-m2-validation-windows.md).

## Acceptance before M6

Confirm the Debug build and standalone suite, then supply the production
matrix results and quantitative evidence for both caps, low-rate progress,
global sharing, live rate changes, durable rollback and integrity. Record
any server-dependent case without a trigger as unobserved. Investigate
unexplained envelope excess, leaked capacity, playback regressions or
scope misattribution before approving M5.
