# Advanced Download Manager final acceptance

Record each run against its exact tree, build type, platform, filesystem and
account alias. Use only these results: **PASS**, **FAIL**, **BLOCKED**,
**NOT RUN**, **UNOBSERVED** and **NOT APPLICABLE**. PASS requires the evidence
specified in the row. UNOBSERVED is appropriate for a server event with no
natural trigger. A FAIL or BLOCKED on a release gate prevents approval for
the affected configuration. All rows start at NOT RUN.

## Windows build and fixtures

From the checkout in a native tools PowerShell matching the existing
Visual Studio 18 2026 x64 tree, execute these commands manually. The cache
points at Qt 6.12.0. Verify LTO remains OFF for comparisons. The CMake target
is named Telegram and generates NexaGram.exe in this checkout.

```powershell
Set-Location D:\TBuild\tdesktop
Select-String -LiteralPath .\out\CMakeCache.txt -Pattern 'CMAKE_GENERATOR:','CMAKE_GENERATOR_PLATFORM:','qt_requested:','DESKTOP_APP_ENABLE_LTO:'
cmake --build out --config Debug --target Telegram
cmake --build out --config Debug --target test_persistent_file_sink
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m6-recovery-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m7-storage-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe
cmake --build out --config Release --target Telegram
Get-Item -LiteralPath .\out\Debug\NexaGram.exe, .\out\Release\NexaGram.exe
```

Check the exit code after each build and test invocation. The full Debug
suite includes the M8 refusal and recovery-lane fixtures. Release is the
packaging candidate build and only the application target is required.
Existing CMake multi-config behavior is documented in the
[CMake manual](https://cmake.org/cmake/help/latest/manual/cmake.1.html).

## Common setup and cleanup

1. Use an empty profile per test set and controlled accounts. For upgrades,
   make offline copies of each old profile and its linked destination trees
   before testing. Use a fixed set of lawful files with trusted SHA-256
   references and names, sizes and DC assignments recorded under aliases.
   Keep real credentials and file paths outside the evidence.
2. Use the product Debug or Release build specified in each row. Start with
   the following Debug command in an existing empty profile directory.
   For a Release row substitute `Release` in the binary path. Run one
   client per profile. Release has no NDM1 recorder.

   ```powershell
   $admProfile = Join-Path $env:TEMP 'NexaGram-ADM-final'
   New-Item -ItemType Directory -Path $admProfile
   $env:TDESKTOP_DOWNLOAD_DIAGNOSTICS = '1'
   & .\out\Debug\NexaGram.exe -many -workdir "$admProfile"
   ```

3. For normal managed checks opt in, activate resumable downloads, turn
   startup resume off, and use Automatic queue, cap 2, Unlimited rates
   and the 512 MiB reserve. Override a setting only when the row calls for
   it. Use two current accounts for cross-account cases.
4. For faults use an isolated profile and disposable NTFS USB disk or
   VHDX. Follow the exact Disk Management setup and labels in the
   [M7 isolated storage procedure](advanced-download-manager-m7-validation-windows.md#isolated-profile-and-storage).
   Only add your own filler or sentinel fixture to the confirmed disposable
   volume. Leave the main system disk untouched. Let server waits,
   migration and CDN responses occur naturally.
5. After each row stop playback, remove only known test jobs through their
   owning account, restore caps, permissions, connectivity and preferences,
   and reconnect original disposable volumes for deferred cleanup. For
   upgrade/downgrade and abrupt-exit cases restore or discard the isolated
   clone as a unit. Preserve trace and hash evidence first.
   In particular, preserve unidentified artifacts for operator review.

An NDM1 capture is `download-diagnostics-*.log` under the Debug working
directory. Export only the opted-in capture and alias notes. The regular
application log may contain private information. At session end, run
these optional collection checks manually.

```powershell
$capture = Get-ChildItem -LiteralPath $admProfile -Filter 'download-diagnostics-*.log' |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
python .\tools\analyze-download-diagnostics.py "$($capture.FullName)"
Get-FileHash -Algorithm SHA256 -LiteralPath 'R:\fixture-downloads\known-fixture.bin'
Remove-Item Env:TDESKTOP_DOWNLOAD_DIAGNOSTICS
```

## Release gates

Each row uses the common setup and cleanup unless it specifies a
disposable clone or volume. Save UTC time, alias-based evidence and the
result in the last column.

| ID | Priority and preconditions | Exact action | Acceptance and required evidence | Result |
| --- | --- | --- | --- | --- |
| B01 | Blocker, configured Windows tree | Run the Debug build, both selectors and full suite above. | Exit 0 each, capture exit status and test output. | NOT RUN |
| B02 | Blocker, configured Release tree | Run the Release build above and open an isolated Release profile. | Exit 0, correct binary, UI opens and diagnostics file is absent even with the Debug capture flag. | NOT RUN |
| S01 | Blocker, old profiles and V4 clone | Open clones of native-only, V1/V2/V3 and V4. Resume existing resumable work, then queue a new file. Restart with Ready, Held and Paused entries. Try current V4 on a stopped clone using an older binary. | Stable identifiers and verified bytes, V4 created when required, legacy snapshots open, older build refuses V4 without modifying it. Ready without a stage requests destination confirmation. Keep hash, row and registry-version evidence. | NOT RUN |
| S02 | Blocker, controlled stage and existing final sentinel | During a save put the sentinel at the final name, then cancel or let finalization attempt to complete. Compare SHA-256 before and after. Move the sentinel outside the target, retry only in the controlled folder. | Prior file and unrelated sentinels unchanged. No false Completed, safe retry, one authenticated output with expected hash. On Unix also run the directory mode refusal fixture. | NOT RUN |
| S03 | Blocker, recovered finalization and cancellation | Let a save reach Finalizing, quit and reopen. Repeat with a controlled interruption during cancellation and reboot the isolated profile twice. | Exactly one completed history entry or the expected cancelling tombstone. No orphaned admission or deletion of unrelated sentinels. Collect `history_committed` and hash evidence. | NOT RUN |
| S04 | Blocker, disposable volumes A and B | Queue two files whose combined claim exceeds A's usable space, then one to B. Close a job on A to release capacity. Disconnect A and insert a different disk at its old path before reconnecting A. Repeat with separate accounts. | One shared reserve on A, work can progress on B, replacement refused, original resumes, no stray writes to replacement. With protection off, a real write refusal preserves verified data. Record case hashes and lease/claim traces. | NOT RUN |
| S05 | Blocker, same/different DC candidates | Queue at least three eligible files across two accounts. Change cap from 2 to 1 during transfer, then to 3. | App cap and logical/routed DC bounds hold for new work, active work drains safely, other account advances, and no wrong-account row or permit appears. Record admission, active counts and route evidence. | NOT RUN |
| S06 | Blocker, reproducible bottleneck | Start two transfers under a finite global cap, then set a lower per-file cap. Repeat at 32 KiB/s, change the global cap mid-transfer, and switch both back to Unlimited. | Each stable interval stays inside the actual burst envelope. Saved progress, cache/playback bytes and authorized RPC bytes are accounted separately. Capture the performance evidence template and traces for the Debug leg. | NOT RUN |
| S07 | Blocker, natural managed wait if available | After a natural wait, try Download Now, pause/resume, reconnect, change caps and restart promptly. For checked-write refusal use a disposable profile storage fault and watch the diagnostic. | No local replay before the current known deadline. In-memory enforcement remains during write refusal and retries the checked write. Preserve wait timestamps and successful-write/restart timing where observed. Natural conditions may be UNOBSERVED. | NOT RUN |
| S08 | Blocker, Advanced disabled | Disable Advanced with work present. Start native Download and Save As in the usual way, then play media. Re-enable for the dormant queue. | Native transfers and cache stay native, no managed restriction for new ordinary work, restored queue metadata survives, in-flight managed drain retains existing policy. Record routing and terminal results. | NOT RUN |
| S09 | Blocker, cancellation/settlement | Cancel a queued file, then a running file with a finite limit. Pause a third and log out one test account while another has waiting work. | Other jobs can progress. File/DC, bandwidth and storage reservations settle or hand off to owned worker work. No overwrites or callbacks touching the wrong account. Record complete traces. | NOT RUN |

## Production and reliability checks

| ID | Priority and preconditions | Exact action | Acceptance and required evidence | Result |
| --- | --- | --- | --- | --- |
| F01 | Feature, several source messages | Select via Smart Select, use bulk enqueue with duplicate, ineligible and protected messages, then compare result to rows. Use Add to Queue and Save As individually. | Only the correct authorized jobs and destinations, durable subset and accurate result summary. | NOT RUN |
| F02 | Feature, multiple priority bands | Change priority, drag within a band, use Alt+Up, Alt+Down, Alt+Home and Alt+End, then restart. Filter and clear search. | Order survives restart, visual row position and keyboard alternative agree, filtering does not change persisted positions. | NOT RUN |
| F03 | Feature, Manual and Automatic | Release one Held job, request Download Now for another, pause an active job, switch modes, restart, and try bulk startup confirmation. Decline once, then confirm after verifying original storage. | Ready eligibility correct, Held and Paused preserved, rows deduplicate and declining starts nothing. Default opt-out and startup resume off remain. | NOT RUN |
| F04 | Feature, settings | Edit custom rates and reserve, exercise minimum, maximum and invalid input, then restart. | Persisted correct and account-independent global settings, invalid input changes nothing, per-file rate belongs to owning job. | NOT RUN |
| F05 | Reliability, source error if available | Interrupt network, switch chat, trigger normal reference/alternate-source recovery when offered, then reopen the Downloads row. Observe naturally occurring CDN, migration or reupload. | Correct account/document, no stale completion or verified chunk loss, and same file hash. Mark missing protocol triggers UNOBSERVED. | NOT RUN |
| F06 | Feature, savable video | Play, start a managed save, seek, pause the save while playback continues. Resume, stop playback and finish the save. Repeat with save cancellation. | Independent consumers, no duplicate counted payload, existing playback stays usable, final verified hash. | NOT RUN |
| R01 | Reliability, disposable queue inventory | Prepare up to 64 jobs, across size bands and two accounts. Attempt the next registration, rotate priority and Download Now, vary cap and rates repeatedly. | Bound enforced, expected aged/weighted opportunities, no UI starvation or state leak. Keep run duration and latency evidence. | NOT RUN |
| R02 | Reliability, long transfer | Use sustained multi-file transfers, repeated pause, resume and rate/cap changes. Include a file above 2 GiB within the 4,000 MiB managed bound. If a larger file is legitimately available, try native routing separately. | Wide offsets correct; above 4,000 MiB cannot persist as a managed job. Integrity and settings preserved. Record hashes, offsets and native result. | NOT RUN |
| R03 | Reliability, slow/disconnected fixture | Start queued and staged recovery on two known volumes. Interrupt one volume or share during validation. Restart with startup authorization off, then enable for correct volumes. Quit with at least one busy save. | Independent known volume can progress, no stage on replacement, and bounded application wait followed by safe recovery. Record quiesce and exit separately. | NOT RUN |
| R04 | Reliability, isolated process and fixtures | Use Task Manager on the isolated process only after confirming its profile. Restart after an in-flight checkpoint or finalization. Keep old sidecar/hash evidence before modifying a test clone. | Last valid checkpoint and queue recover, damaged ranges redownload, unidentified partial bytes untouched, terminal history not duplicated. Exact crash edge requires fixture evidence. | NOT RUN |
| P01 | Platform, Windows x64 | Run release gates on standard NTFS and the selected storage paths. | Build and filesystem evidence from the actual x64 tree. | NOT RUN |
| P02 | Platform, Linux isolated checkout | Use the repository Docker Debug build entry `Telegram/build/docker/centos_env/build_debug.sh`. Build the same standalone target in the resulting compatible build tree. Run the full suite and S02–S04/R03 in owner-controlled directories. | Native compile and filesystem results recorded. Do not approve public Unix distribution with P0-U open. | NOT RUN |
| P03 | Platform, macOS isolated checkout | Use the configured Xcode tree. Run the Debug application and standalone targets, then S02–S04 and R03 on APFS and relevant removable storage. | Native compile and filesystem results recorded. Do not use Xcode clean on portable download profiles. P0-U still gates public distribution. | NOT RUN |
| P04 | Presentation, production profile clone | Switch accounts and themes, resize to narrow layout at high DPI, switch locale, use keyboard and available screen reader through core actions. | Focus, accessible names and transfer scope stay clear. No lost controls or truncated essential state. Record locale, scale and observations. | NOT RUN |

For Linux and macOS using an already configured platform-appropriate
build tree, use the following commands from that checkout. For Linux use
the same Docker toolchain if it owns the tree. Inspect the resulting test
path under `out/test_persistent_file_sink`; single-config generators place
it at the target root, while Xcode adds `Debug`. Follow the repository's
`AGENTS.md` build conventions for each platform.

```sh
cmake --build out --config Debug --target Telegram
cmake --build out --config Debug --target test_persistent_file_sink
# Single-config Debug
./out/test_persistent_file_sink/test_persistent_file_sink
# Xcode Debug
./out/test_persistent_file_sink/Debug/test_persistent_file_sink
```
