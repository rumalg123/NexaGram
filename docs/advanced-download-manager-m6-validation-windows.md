# NexaGram M6 validation on Windows

The maintainer reported successful manual testing and accepted M6.
Individual results, captures and server-dependent observations were
not supplied.

The maintainer runs all commands here. Use an x64 Visual Studio developer
PowerShell that matches the existing configured build tree.

```powershell
Set-Location 'D:\TBuild\tdesktop'
cmake --build out --config Debug --target Telegram
if ($LASTEXITCODE -ne 0) { throw 'Debug app build failed' }
cmake --build out --config Debug --target test_persistent_file_sink
if ($LASTEXITCODE -ne 0) { throw 'Standalone build failed' }
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m6-recovery-only
if ($LASTEXITCODE -ne 0) { throw 'M6 recovery fixtures failed' }
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe
if ($LASTEXITCODE -ne 0) { throw 'Standalone regression suite failed' }
```

## Isolated Debug faults

The recovery-only argument is available on the standalone test executable.
It uses fake monotonic times and no network. Record the fixture results
alongside the production observations. The route fixture blocks a queued
request, permits an earlier unresolved replay, parks a server-rejected
attempt, advances through its deadline, revokes its generation and checks
exactly-once settlement and an independent job. The playback fixture
simulates an in-flight takeover, seek-away, a charged replay and both
consumer detachments. The preference fixture covers live, stale,
malformed and future deadlines and accepts CDN data only for a matching
range and digest. The full suite adds sidecar integrity, source identity,
stale sink generations, rate windows and restart/publish fixtures.

For natural events, a debugger attached to the isolated Debug application
can observe DownloadMtprotoTask::fileMigrated(),
DownloadMtprotoTask::refreshFileReferenceFrom(),
DownloadMtprotoTask::getCdnFileHashesDone(), and
DownloadBandwidth::Request::transmit() in the named source files.
Use read-only breakpoints and watch the request aliases in a diagnostic
trace. Remove the breakpoints before timing validation. Deliberate
protocol fault injection against a Telegram server is outside this procedure.

## Profile and evidence

```powershell
$root = 'D:\TBuild\tdesktop'
$lab = Join-Path $env:LOCALAPPDATA 'NexaGram-M6-Validation'
$profile = Join-Path $lab 'profile'
$dest = Join-Path $lab 'downloads'
New-Item -ItemType Directory -Force -Path $profile, $dest | Out-Null
Remove-Item Env:TDESKTOP_EXPERIMENTAL_RESUMABLE_DOWNLOADS -ErrorAction SilentlyContinue
Remove-Item Env:TDESKTOP_EXPERIMENTAL_RESUME_ON_STARTUP -ErrorAction SilentlyContinue
$env:TDESKTOP_DOWNLOAD_DIAGNOSTICS = '1'
$exe = Join-Path $root 'out\Debug\NexaGram.exe'
Start-Process -FilePath $exe -ArgumentList ('-many -noupdate -workdir "{0}"' -f $profile)
```

Use authorized test accounts, distinct documents, a seekable video,
and a trusted SHA-256 for the integrity fixture. For alternate-source
tests, use two authorized messages that refer to the same file identity
and size. Include a different file of similar size and name for rejection.
Enable Resumable Downloads, restart, then enable Advanced Download
Manager. Set automatic queue mode, two active files, both rates Unlimited,
and the destination to the isolated folder. Turn off automatic media
downloads in the test profile. Open Downloads from Advanced settings.
Only change these defaults where a case calls for it.

Use separate captures for independent cases. Exit normally, then collect
the newest download-diagnostics log from the workdir. Record relevant
route and account aliases, settings, timeline bounds, before/after
checkpoint bytes, and final hashes where applicable.

```powershell
$trace = Get-ChildItem -LiteralPath $profile -Filter 'download-diagnostics-*.log' |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
python .\tools\analyze-download-diagnostics.py $trace.FullName
python .\tools\analyze-download-diagnostics.py $trace.FullName --timeline
Get-FileHash -LiteralPath 'C:\path\to\verified\fixture' -Algorithm SHA256
```

For each row below, use the common setup, collect the events listed and
record whether the expected behavior was observed. Restore connectivity
after interruption cases. Return limits and settings to the baseline,
stop lab playback and cancel or finish remaining test jobs before the next
case. Retain the queue for cases that explicitly require restart. Remove
or set TDESKTOP_DOWNLOAD_DIAGNOSTICS to 0 before launching without tracing.
Use the [M5 interval method](advanced-download-manager-m5-validation-windows.md)
for rate and regression comparisons. Report a server-dependent case as
unobserved if no usable event can be obtained naturally.

## Production acceptance

| Case | Exact actions and acceptance evidence |
| --- | --- |
| A. Unlimited concurrency | Queue three long documents with two compatible slots. Observe overlapping requests and permit release when one finishes. |
| B. Global cap | Repeat A with a 2 MiB/s global cap. Check the shared worker-authorized envelope and both progress counters. |
| C. Reconnect | Disconnect Windows networking with a request in flight. Reconnect after the UI records network wait. Observe restored connectivity, stable job identity and resumed progress. |
| D. Repeat interruptions | Perform three short disconnect/reconnect cycles. Compare RPC ordinals, permits and checkpoints. Expect bounded native replays and monotonic verified progress. |
| E. Pause offline | Disconnect, pause a managed transfer, then reconnect. Confirm it stays Paused. Resume explicitly and compare its checkpoint. |
| F. Change rates while reconnecting | Change from 2 MiB/s to 512 KiB/s during an interruption. The next worker-authorized payload uses current limits. |
| G. Blocked job | Use independent routes and interrupt or reproduce a legitimate prolonged wait on one. Confirm unrelated Ready work continues when capacity is available and a safely drained permit is released. |
| H. Unrelated playback | Play and seek a separate video while two files download. Inspect playback and save dispatch evidence and confirm both remain responsive. |
| I. Same video | Play a video and choose Download Now for it. Check a shared offset, one physical response, and separate managed/user progress counters. |
| J. Save first | Start saving before playback. Seek to a range in progress and correlate playback acquisition with the same live RPC alias. |
| K. Playback first | Pause the player on a buffer edge, then start the save and resume playback. Observe legitimate reuse of already-requested offsets. |
| L. Repeated seeks | Seek between unbuffered positions while saving. Check that abandoned playback interest returns shared offsets to managed authorization and verified data remains. |
| M. Pause only save | Pause the save from Downloads while video plays. Playback continues. Save-only attempts settle and checkpoints stay available. Resume the save explicitly. |
| N. Cancel only save | Cancel a separate shared save with confirmation. Playback continues on its surviving interests. Confirm permit and affected reservations settle once. |
| O. Stop only playback | Close the media viewer while retaining the save. Observe playback leave and continued managed progress under its limits. |
| P. Picture-in-picture | Move playback into picture-in-picture and seek during concurrent transfers. Record progress and responsiveness, then close it. |
| Q. Switch chats | Navigate across chats while shared playback and downloads remain active. Verify panel visibility leaves permits and scheduler identity intact. |
| R. Switch accounts | Switch between two accounts while the first has playback and managed downloads. Verify the global count, per-account view and authorization isolation. |
| S. File cap and sharing | Apply 512 KiB/s to the saved video. Seek away from shared work and check later managed attempts charge the file bucket. |
| T. Low global cap | Set 32 KiB/s with same-file playback. Check unrelated playback and genuine sharing. Use the long M5 measurement window. |
| U. Cached data | Replay a buffered range, then request a save. Compare cache/shared useful bytes with network receipt counts and check the final hash. |
| V. Reference expiry | Use an isolated retained job with a naturally expired file reference. Observe refresh, current owner validation and retry of the same missing offset. |
| W. Alternate source | Remove the authorized source in the disposable fixture with a compatible authorized backup present. Confirm recovery preserves verified bytes and selects the validated source. |
| X. Identity and access | Use a same-name incompatible document and a protected message. Confirm the offered backup/refreshed source cannot resume the protected or mismatched file. |
| Y. Migration | If FILE_MIGRATE_X occurs, record old and target routes. Confirm old ownership settles and compatible capacity authorizes the new payload. Use the offline fixture to cover denial deterministically. |
| Z. CDN and origin fallback | Observe a natural redirect and any token rejection. Check old context retirement and master DC fallback. Record unobserved transitions explicitly. |
| AA. CDN authentication | Use the offline fixtures to check wrong length and digest. If a native hash wait or reupload occurs, check control completion, no early verified progress, and the final hash. |
| AB. Flood wait | If a wait occurs naturally, collect its deadline and first eligible attempt. Confirm retries respect it. Avoid generating any deliberate flood. |
| AC. Premium wait | If naturally observed, record the native notification and retry deadline. Keep the existing account and subscription context. |
| AD. Pause under a wait | During an observed mandatory wait, pause, resume, change priority and request Download Now. Confirm no earlier attempt. Where time permits, restart after the account preference has had time to flush. |
| AE. Logout | In a disposable account, log out while it owns an active transfer. Confirm teardown and no later callbacks change its old UI, while another account can proceed. |
| AF. Restart queue intent | Restart with Ready, Held and Paused jobs. Verify the startup authorization setting, rate persistence and independent Held/Paused intent. |
| AG. File integrity | After a capped interruption, pause, resume and complete the trusted fixture. Compare SHA-256 and verified offsets. |
| AH. Permit leaks | After failed/cancelled jobs, queue a compatible sentinel job. Check acquisition and release pairs after the account becomes idle. |
| AI. Reservation leaks | Cancel under a finite cap while another file waits. Inspect reservation/settlement and terminal RPC evidence. A sampled or incomplete trace alone cannot establish a leak. |
| AJ. Advanced disabled | Turn off Advanced mode and start an ordinary save plus video playback. Confirm native behavior and no new managed admission. |
| AK. Unlimited regression | Compare matching routes and fixtures against accepted M5 with both caps Unlimited. Compare sustained windows and completion times and note route or server variation. |

## Acceptance before M7

Record the app build, both standalone runs and the applicable production
cases. Include SHA-256 identity, overlapping progress after reconnection,
consumer independence under a finite cap, deadline preservation, and
terminal ownership when each account returns idle. Investigate any early
retry, stale generation write, stranded permit, unverified CDN write or
replay envelope excess before approving M6. Mark missing natural events as
unobserved.
