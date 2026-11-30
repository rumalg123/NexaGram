# NexaGram M3 validation on Windows

The maintainer reported successful manual M3 testing and accepted the
milestone. Individual results, captures and measurements were not supplied.
The maintainer owns execution of the procedure below.

## Build and run the policy suite

Use the x64 Visual Studio developer PowerShell for the configured `out` tree.

```powershell
$root = 'D:\TBuild\tdesktop'
Set-Location $root
cmake --build out --config Debug --target Telegram
if ($LASTEXITCODE -ne 0) { throw 'Debug application build failed' }
cmake --build out --config Debug --target test_persistent_file_sink
if ($LASTEXITCODE -ne 0) { throw 'Debug policy and sink suite build failed' }
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe
if ($LASTEXITCODE -ne 0) { throw 'Policy or persistent sink regression' }
```

The suite adds injected-time admission ordering and deterministic dispatch
tickets to the existing journal, chunk, atomic replacement, crash-boundary
and V4 tests. It exercises cap increases and reductions, source-independent
DC policy functions, account rotation, aging, priority, cursor stability,
unready files and rejected dispatch. The real account and network hooks are
exercised with the overlay and companion cases below.

## Prepare isolated profiles and the Debug overlay

Use disposable profiles with only authorized Telegram Test Server accounts.
Turn off automatic media downloads, use Saved Messages, and upload distinct
test files as documents without starting downloads. Use video for playback
cases and leave its source available. **Show Message ID** under NexaGram's
Messages settings exposes the IDs after restart. Keep IDs and raw profile
files private. For multiple accounts, supply one comma-separated list per
account in the order returned by the fixture's account list and open each
account's Saved Messages so its fixtures load. Keep a distinct profile and
destination directory per case or reuse the pair after confirmed cleanup.

```powershell
$exe = Join-Path $root 'out\Debug\NexaGram.exe'
$lab = Join-Path $env:LOCALAPPDATA 'NexaGram-M3-Validation'
$profile = Join-Path $lab 'case-a'
$dest = Join-Path $lab 'case-a-downloads'
$evidence = Join-Path $lab 'evidence'
$mailbox = Join-Path $lab 'case-a-command.txt'
New-Item -ItemType Directory -Force -Path $profile, $dest, $evidence | Out-Null
$env:TDESKTOP_EXPERIMENTAL_RESUMABLE_DOWNLOADS = '1'
$env:TDESKTOP_EXPERIMENTAL_RESUME_ON_STARTUP = '0'
$env:TDESKTOP_DOWNLOAD_DIAGNOSTICS = '1'
$env:TDESKTOP_TEST_WATCHDOG = '720'
$env:TDESKTOP_M3_LIMIT = '2'
$env:TDESKTOP_M3_IDS_1 = Read-Host 'Account one Saved Messages IDs, comma-separated'
# Set TDESKTOP_M3_IDS_2 for the multiple-account case.

$slot = 'Telegram/SourceFiles/test/test_scenario.cpp'
git diff --quiet HEAD -- $slot
if ($LASTEXITCODE -ne 0) { throw 'The scenario slot is already edited' }
$slotPath = (Resolve-Path -LiteralPath $slot).Path
$slotBytes = [IO.File]::ReadAllBytes($slotPath)
try {
    Copy-Item -LiteralPath "$root\tools\advanced-download-manager-m3-scenario.cpp" -Destination $slotPath -Force
    cmake --build out --config Debug --target Telegram
    if ($LASTEXITCODE -ne 0) { throw 'Debug overlay build failed' }
} finally {
    [IO.File]::WriteAllBytes($slotPath, $slotBytes)
}

function Start-M3([ValidateSet('seed','seed-auto','control')] [string] $phase) {
    if (Test-Path -LiteralPath $mailbox) { throw 'Remove or consume the previous fixture command first' }
    $env:TDESKTOP_M3_PHASE = $phase
    $env:TDESKTOP_M3_DEST = $dest
    $env:TDESKTOP_M3_COMMAND = $mailbox
    $env:TDESKTOP_TEST_EVIDENCE_DIR = Join-Path $evidence (
        $phase + '-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
    Start-Process -FilePath $exe -ArgumentList (
        '-many -noupdate -testagent -workdir "{0}"' -f $profile) -PassThru
}

function Send-M3Command([string] $command) {
    if (Test-Path -LiteralPath $mailbox) { throw 'Wait for the fixture to consume the previous command' }
    $temporary = "$mailbox.new"
    [IO.File]::WriteAllText($temporary, $command, [Text.UTF8Encoding]::new($false))
    [IO.File]::Move($temporary, $mailbox)
}

$client = Start-M3 'seed'
```

In `seed`, jobs start Held. Scroll the fixture messages into view if the
readiness stage is waiting. `seed-auto` uses Ready initial intent. `control`
loads existing jobs. The fixture names destinations `a1-f1.bin`, `a1-f2.bin`,
and so on. `show` prints the matching aliases and state in the evidence
log. Dispositions 1–3 mean Ready, Held, Paused. Admission values 0–4 mean
Queued, Preparing, Active, Blocked, Draining. The mailbox accepts one command
at a time. The process runs until `finish` or the harness timeout.

```powershell
Send-M3Command 'show'
# After the mailbox is consumed, use commands such as:
Send-M3Command 'release a1-f1'
# Other commands include limit 4, advanced off, now a1-f3, pause a1-f1,
# hold a1-f2, cancel a1-f1, priority a1-f2 low and release all.
Send-M3Command 'finish'
$client.WaitForExit()
Get-Content -LiteralPath (Join-Path $env:TDESKTOP_TEST_EVIDENCE_DIR 'test_log.txt')
```

Send each command separately after the preceding mailbox file disappears.
Require `SCENARIO_RESULT: PASS` for fixture actions. Runtime acceptance
also requires the evidence below. For restart cases, use `finish`, retain
the profile and destinations, set the requested environment override, then
launch `control`. Cleanup for each case uses `cancel all` while the overlay
is running, checks that tombstones retire, then `finish`. Keep final files
until hashes are checked. Remove only the disposable artifacts you own.
Restore the no-op scenario, then rebuild the ordinary Debug executable with
the same `Telegram` build command before using any non-lab profile.

## Acceptance cases A–T

Use cap 2, Manual seed and startup resume off unless a row specifies a
different setting. Release and pause refer to the fixture commands above.
Each case uses the same cleanup unless it explicitly spans a restart.
Confirm actual logical and routed DC from `first_send`, `task_totals`,
`permit_acquire` and `permit_route`. A case awaiting fixtures on another
DC, a live server cap change, a flood deadline or a CDN route remains
unobserved until suitable evidence exists.

| Case | Actions and acceptance evidence |
| --- | --- |
| A. Three files, cap two | Seed three sufficiently large-duration files with compatible slots and `release all`. Use `expect-active 2` once both are Active. `admission_success` reaches two, never three. Both file aliases advance in overlapping batches. The third has no `first_send` before an opening. |
| B. Completion | Continue A until the shorter active file completes. Its permit settles once and the waiting file starts automatically. Verify the completed file hash. |
| C. Pause | Release three. Once one is Active, run `pause a1-f1` or target its active alias. Capture `sink_suspend` and `permit_release` before the waiter starts. After another opening, `release a1-f1` must reuse verified chunks. |
| D. Cancel | Cancel an active alias while a third waits. Check its RPC settlement, single permit release, tombstone retirement, and no changes to other partials or final files. |
| E. Two large files, same DC | Pick two files at least 20 MiB with matching confirmed DC and live Large allowance of at least two. Release them. Check overlap before either completes. If the live limit is one, expect one and obtain another fixture for overlap. |
| F. Small files, same DC | Use at least three under 20 MiB, then `limit 8` and release them. Confirm same DC and no managed overshoot of the validated Small cap. Use files long enough to observe overlapping batches. |
| G. Mixed classes | Seed both classes from one known DC. Use cap 4. Confirm both classes obtain slots and that the class taking longer does not block available slots in the other class. |
| H. Different DCs | Release jobs from two demonstrably different logical or serving DCs. Confirm concurrent progress under the shared app cap. If a route changes, compare `permit_route` with requests and slot accounting. |
| I. Multiple accounts | Seed at least two authorized Test accounts with three or more jobs total. Release all at cap 2. Observe one shared cap and account rotation as openings recur. Each registry retains its own queue and IDs. |
| J. Priority | Set one file each High, Normal and Low, use cap at least three and compatible classes or routes. During uninterrupted readiness, compare `managed_dispatch` rounds and received chunks. Check Low service and runtime priority changes using `priority a1-f3 high`. Ratios refer to request opportunities. |
| K. Aging | Cap 1. Start a long file, set a waiting Ready row Low, and retain several Held High rows. Release the High rows later, leaving the Low row eligible for at least 30 s before the first opening. Confirm an aged attempt starts before fresh High rows. |
| L. Runtime cap | With at least five compatible long-lived jobs, increase `limit 2` to `limit 4`, then reduce it to `limit 2`. Check extra admissions when DC capacity permits and `admission_cap_drain` after the reduction. Existing transfers continue and no new file starts until usage is below the cap. Repeat in the opposite order. |
| M. Manual release | Use `seed`. Verify Held rows have no payload, then release one. Restart with startup resume on and confirm other Held rows remain dormant. |
| N. Download Now | Cap 2 with both permits occupied. Have two eligible or Held waiters, use `now a1-f4`, and verify no interruption. At a compatible opening the selected row wins over fresh rows. Aged eligible work keeps precedence. |
| O. Navigation | During E, switch chats, click an already downloading row, and background/foreground the window. Correlate UI and enqueue events with actual managed dispatch and bytes. Each eligible task should continue receiving opportunities. |
| P. Playback | While A runs, play and seek within the managed video and a separate video. Include playback from a shared reader where possible. Verify seek and playback continuity, separate save dispatch and no duplicate payload request for a shared offset. Repeat with pause and cancel of the save. |
| Q. Network recovery | During A, disconnect and reconnect the isolated test network. Record native wait or settlement events and eventual progression. If a server wait occurs, record replay with retained ownership and confirm no retry before its deadline. |
| R. Restart | With startup resume off, release a long-running job, keep another Held and pause a third. `finish` while the first has verified chunks. Restart in `control` and confirm no managed starts. Turn startup resume on for the next restart. Only the Ready job may be admitted. Verify previously committed chunks are reused. |
| S. Advanced disabled | In `control`, use `advanced off`, restart with startup resume on, and check all managed rows remain without new payload. Start an ordinary download in the native UI and compare its selection and recovery to baseline. |
| T. Resumable regressions | With mode off and on, follow the existing Windows recovery guide. Verify partial integrity, restart, alternate source, finalization, cancellation and streaming. When the live route exposes CDN, migration or reference refresh, record settlement and replay for both ordinary and managed cases. |

After E or F establishes overlap, use `dc-large 1` or `dc-small 1` to lower
that class to one via the existing Debug AppConfig test seam. Verify new
chunks stop for excess managed work, its outstanding requests settle, and
it checkpoints and releases. Use `dc-large invalid` or `dc-small invalid`
to verify that a malformed refresh retains the lower valid value. Use
`dc-live` to restore live policy and confirm progression when the server
has supplied a valid value. The fixture
only narrows capacity. A simulated cap is separate from a live server
refresh in the acceptance notes.

For fault coverage, reuse the M2 locked file procedure. Hold the exact
registry with Windows read sharing before the first durable admission write.
The old V4 snapshot and existing file hashes must survive the refused write,
and the trace must show release without a loader. A fixture can leave Ready
jobs behind at cap 1 and restart with startup resume on under that read lock.
After refusal, free the lock and restart or explicitly release the blocked
row. Use a separate disposable profile to test source deletion, account
logout, a real app-config refresh and nonreproducible transport cases.
[M2 persistence validation](advanced-download-manager-m2-validation-windows.md)
[Resumable recovery guide](persistent-download-recovery-windows.md)

## Compare M1 and M3 evidence

Keep one `download-diagnostics-*.log` in the workdir per run and its separate
`test_log.txt` under the evidence directory. Use the same fixtures, accounts,
commands and connection where compatible. For the M1 baseline start native
downloads. For M3 start managed jobs and include an M3 Advanced-off control.
Choose matching files by fixture order and events. Run-local aliases are
unique to a capture. Compare overlap, traced request windows, successful
dispatch gaps, blocked time and bytes. Read route changes and transport or
sink waits before attributing inactivity to scheduling. Preserve gap and
trace-limit markers when sharing a filtered capture.

```powershell
py -3 .\tools\analyze-download-diagnostics.py 'D:\M3-evidence\baseline-m1.log'
py -3 .\tools\analyze-download-diagnostics.py 'D:\M3-evidence\managed-m3.log'
py -3 .\tools\analyze-download-diagnostics.py 'D:\M3-evidence\managed-m3.log' --timeline |
    Select-String 'admission_|permit_|managed_dispatch|rpc_replay|sink_'
```

M4 acceptance requires both Debug builds, the standalone suite and manual
evidence for overlap, progression, slot settlement, priority and aging,
startup, account limits and native playback. Document protocol cases whose
trigger was unavailable and resolve any safety findings before committing
M3. M4 begins after explicit maintainer approval.
