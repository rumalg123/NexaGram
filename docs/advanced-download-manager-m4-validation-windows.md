# NexaGram M4 production UI validation on Windows

The maintainer reported successful manual M4 testing and accepted the
milestone. Individual results and measurements were not supplied. The
procedure below uses the normal production interface without an overlay.

## Build and standalone tests

Use an x64 Visual Studio developer PowerShell matched to the configured
build tree. The Telegram target processes the localization source as part
of its normal build.

```powershell
Set-Location 'D:\TBuild\tdesktop'
cmake --build out --config Debug --target Telegram
if ($LASTEXITCODE -ne 0) { throw 'Debug app build failed' }
cmake --build out --config Debug --target test_persistent_file_sink
if ($LASTEXITCODE -ne 0) { throw 'Standalone build failed' }
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe
if ($LASTEXITCODE -ne 0) { throw 'Standalone tests failed' }
```

The suite covers save-route classification, managed action availability,
status filters and stable-ID drops, plus the existing atomic queue, persistence, chunk integrity and
admission policy cases. Gesture paths, application dialogs, account
switches and protected messages are exercised in the UI matrix below.

## Profile and evidence

Use a disposable workdir and dedicated download folders. Sign in with
authorized test accounts. Use Saved Messages containing distinct small
documents, several documents at least 20 MiB, a playable video, two distinct
documents with an identical filename, and a repeated instance of one file.
Use a channel or chat that forbids saving for the restriction case. Turn off
automatic media downloads in the isolated profile. Keep a second account
for Z and a M3-compatible executable for downgrade recovery. Compare known
local hashes when a case requires checking verified bytes or final files.

```powershell
$root = 'D:\TBuild\tdesktop'
$lab = Join-Path $env:LOCALAPPDATA 'NexaGram-M4-Validation'
$profile = Join-Path $lab 'profile'
$dest = Join-Path $lab 'downloads'
New-Item -ItemType Directory -Force -Path $profile, $dest | Out-Null
Remove-Item Env:TDESKTOP_EXPERIMENTAL_RESUMABLE_DOWNLOADS -ErrorAction SilentlyContinue
Remove-Item Env:TDESKTOP_EXPERIMENTAL_RESUME_ON_STARTUP -ErrorAction SilentlyContinue
$env:TDESKTOP_DOWNLOAD_DIAGNOSTICS = '1'
$exe = Join-Path $root 'out\Debug\NexaGram.exe'
Start-Process -FilePath $exe -ArgumentList ('-many -noupdate -workdir "{0}"' -f $profile)
```

Set the download folder in **Settings → Advanced** to the chosen lab folder.
Enable **Resumable Downloads** and restart for cases that require it. Enable
**Advanced Download Manager** after restart. Open the manager from that
section or the usual Downloads shortcut. Use separate clean profiles or the
cleanup between independent cases. Keep finished test files until the hash
and Open File checks are complete. To clean up, cancel only the test jobs in
the current account and wait for cleanup. Use a different new destination
for a repeated specimen or remove the lab's finished test files explicitly.

Record the case, settings and UI result. Correlate with the working
directory's `download-diagnostics-*.log` using its run-local aliases. Collect
`managed_save_action`, `managed_bulk_enqueue`, `queue_registered`,
`queue_disposition`, `queue_restored`, `queue_order`, `queue_priority`,
`queue_startup_authorized`, `permit_*`, `admission_*`, `first_send` and
`task_totals` when relevant. Keep raw profiles, message IDs, filenames and
regular application logs private. Use the schema and parser already provided.

```powershell
py -3 .\tools\analyze-download-diagnostics.py 'D:\M4-evidence\managed-m4.log'
py -3 .\tools\analyze-download-diagnostics.py 'D:\M4-evidence\managed-m4.log' --timeline |
    Select-String 'queue_|managed_save_action|managed_bulk_enqueue|permit_|admission_|first_send'
```

## Acceptance matrix A–AK

Each row uses the lab and cleanup above. A and B start in a fresh profile.
Unless specified, use Advanced on, startup resume off, cap 2, and Automatic
mode. Use Manual mode whenever a case needs strictly dormant rows. Use files
whose transfers are long enough to observe intermediate states. A live
Telegram cap below the app cap can reduce expected overlap. `first_send`
and `permit_route` identify the actual DC and route. When a required live
route or platform capability is unavailable, record the case as unobserved.

| Case | UI actions and expected evidence |
| --- | --- |
| A. Enable Advanced | With resumable downloads already active, turn on Advanced Download Manager, open Downloads and reopen Settings. Default 2 and Automatic mode persist. The summary shows account scope and application slots. |
| B. Dependency | Start with resumable downloads off. Toggle Advanced, dismiss confirmation and verify neither setting changes. Repeat and confirm enabling resumable downloads, then verify Advanced still awaits a restart and explicit opt-in. Use Restart Now and enable Advanced. |
| C. Five files, cap two | Select 2 in the maximum dialog, then add five compatible files through the selection menu. Expect five accepted IDs, one durable append and some queued rows. |
| D. Overlap | Continue C. The visible slots and `admission_success` stay at two or fewer. Compare `task_totals` for overlapping payload progression on two compatible files. The third waits for an opening. |
| E. Progression | Let one file finish. Expect one permit release, automatic admission of a waiter, one completed history row and a matching file hash. Test Open File and Show in Folder. |
| F. Manual | Toggle Manual queue mode, add a new file and open the Held filter. It remains Held, with a durable row and no payload. Changing back to Automatic leaves this row Held. |
| G. Release one | With other Held jobs present, use Release from Hold on one row. Only the specified job gains Ready intent. Verify `queue_disposition` and later dispatch. |
| H. Release several | Select Held rows in Downloads, use Selection Actions → Release from Hold, then check accepted/skipped/failed totals. Repeat with Filter → Release All Held in This Account. Other accounts and Paused jobs retain their intent. |
| I. Download Now | Fill both slots and queue two fresh waiters. Use Download Now on the second. Active jobs continue. The preferred row gets the next compatible opening unless aged work takes precedence. Capture `admission_now` and subsequent admission. |
| J. Priority | From an active row menu choose a different priority. The label and persisted priority change without rebuilding the loader. Check `queue_priority` and later weighted rounds. |
| K. Drag | With three dormant Normal rows and one High row, select All and clear search and selection. Drag the trailing handle within Normal and drop at the insertion line. `queue_order` changes once. A drop on High preserves both bands. |
| L. Keyboard reorder | Select one dormant row and focus the Downloads list. Use Alt+Up, Alt+Down, Alt+Home and Alt+End. Compare stored position labels with context menu Move Up/Down/First/Last. These actions resolve against the full band. |
| M. Persist order | Set priorities and reorder Held jobs. Quit, relaunch and compare IDs through `queue_restored`, priorities and rank labels. Jobs remain in their bands. |
| N. Preserve Held and Paused | Keep one job Held, pause a running job after a checkpoint, and restart. Compare verified bytes and labels. Neither job is admitted even with startup resume on. |
| O. Startup | Quit with an incomplete Ready job and startup resume off. Relaunch and check Waiting for startup authorization. Use Filter → Start Restored Ready Downloads. Repeat with startup resume on and verify eligible Ready admission without the menu action. |
| P. Standard selection | Multi-select documents in an ordinary chat. Right-click the selection, choose Add to Download Queue and select a folder. Check the batch appears in the current account. Repeat where the newer list implementation is used. |
| Q. Smart Select keywords | Use Smart Select by filename, enter a known substring, then use the selection menu to enqueue. Only the matched eligible documents appear. |
| R. Smart Select regex | Choose the regex option, enter a pattern that matches two fixtures, then enqueue through the same menu. Verify the expected source set and result summary. |
| S. Bulk subset | Select eligible files plus an unsupported item. Read the eligible and skipped counts after choosing a folder. Decline once, then approve. No rows are published on decline. Approval publishes the accepted batch once. |
| T. Duplicate identity | Select two messages sharing one document and add the batch. The review counts the duplicate. Try the same source again from its message menu and verify existing-job actions replace registration. |
| U. Duplicate filenames | Queue two distinct documents with the same filename to one folder. Verify two distinct names, no overwrite and matching final hashes. Occupy one destination before testing to exercise disk collisions. |
| V. Inventory cap | Use Manual mode and populate 63 pending records, then select at least two more distinct eligible files. The summary identifies overflow before approval. Approving retains only the reviewed eligible subset. No account exceeds 64. |
| W. Protected content | Open the menu for a protected document and verify no managed save action. In a mixed selection, protected items are excluded. No staged file, durable job or payload belongs to the protected item. |
| X. Save As | With Ask where to save enabled, select Save As, choose an unused destination, then verify correct extension and managed registration for the exact path. Try an occupied destination and verify it is preserved and the error is visible. Repeat with an eligible viewer or player save. |
| Y. Pause/Resume All | Start two files, retain one Held and leave a restored Ready item awaiting authorization. Pause All, confirm verified bytes remain and wait for Paused. Resume All continues only applicable paused or retryable work. Held and startup-held work remains dormant. |
| Z. Accounts | Run downloads in account A, switch to B while active and open Downloads. A's rows disappear from the list but its slots remain in the app count. B's actions target B only. Switch back and verify A's order and progress. |
| AA. Cap changes | Use at least five compatible files. Increase cap 2 to 4, then reduce it to 2. The summary may show 4 / 2 and Draining. Active transfers continue and no new job is admitted until below the cap. |
| AB. Filter and search | While transfers run, type a filename fragment and test every filter. Restore All and clear search. Compare ranks and priorities to the initial capture. Filtering causes no queue mutation or payload re-enqueue. |
| AC. Close panel | Close and reopen Downloads during transfer. Active jobs progress during closure and stay represented once. There are no duplicate registrations or permit acquisitions caused by opening the panel. |
| AD. Playback and seeking | Play and seek a queued or active video while other files save. Play an unrelated video too. Playback and seeking remain usable. Preview alone creates no managed job. Check shared work with M1/M3 request ownership events. |
| AE. Opt out | Turn Advanced off while one transfer and dormant jobs exist. The active job can finish. Held, Paused and Ready rows remain visible with their metadata. Check Pause and Cancel where available. No dormant job starts. |
| AF. Re-enable | Turn Advanced on again. Recheck V4 rank, priority and progress. Previously paused and held jobs keep their intent. Restored Ready jobs still require authorization when startup resume was off. |
| AG. Native downloads | With Advanced off, use a fresh eligible file via the usual Download and Save As paths. Verify native behavior and no managed registration for the new file. Repeat for a photo and an unsupported document. |
| AH. Theme and scaling | Test dark and light themes, 100% and high-DPI scaling, and narrow and wide Downloads. Check the labels, progress bar, drop indicator and long filenames. Counts, status and priority remain legible without color alone. |
| AI. Keyboard and accessibility | Tab through header and settings controls and into the Downloads list. Use Up/Down to select rows, then Context Menu or Shift+F10. Verify the action names and the current managed row description with a screen reader. Reorder via keys and menu alternatives. |
| AJ. Recovered source | Restart with a deferred or partial Held job and leave its source chat unopened. Open Downloads before navigating there. Metadata, progress and applicable management remain available. Open the source and verify Show in Chat when source validation succeeds. |
| AK. Refused registration | Use the M2 Windows write-lock technique on the existing account registry, then try Add to Queue and native Download. Confirm a failure notification, the old registry hash, no new job and no unmanaged payload from the denied action. Release the lock and retry. |

Also test deleting a source and changing the active account while a folder
or subset dialog is open. A deleted source is excluded on folder return or
causes atomic refusal if removed after approval UI was shown. An account
switch must never write to the newly active account. Repeat a failed reorder
under the registry lock and verify no persisted or visible reorder. Use a
stopped disposable copy for V4 downgrade validation. An older incompatible
reader must preserve the bytes. Restore a V4-capable build to manage the queue.
[Registry lock procedure](advanced-download-manager-m2-validation-windows.md)

## Gate for M5

Supply both Debug build results, the standalone suite result, the production
UI acceptance results and captures needed to resolve any admission, safety
or compatibility findings. Confirm protected and stale sources, duplicate
destinations, opt-out, account isolation and registry-failure rollback. M4
stays uncommitted until the maintainer gives explicit approval. M5 can then
begin bandwidth enforcement.
