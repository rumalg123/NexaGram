# M7 Windows validation

The maintainer reported successful manual testing and accepted M7.
Individual case results and platform evidence were not supplied.

Record the build configuration, Windows version, filesystems, queue
settings, scenario, result and relevant diagnostic aliases. A missing
trigger is **unobserved**. The maintainer runs all commands and scenarios.

## Build and deterministic fixtures

From the repository root in the matching Visual Studio 2022 Native Tools
PowerShell with the existing configured `out` tree, run:

```powershell
cmake --build out --config Debug --target Telegram
cmake --build out --config Debug --target test_persistent_file_sink
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m7-storage-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe
```

The build refreshes source lists and localization through its usual
generator. The M7 entry point combines injected ledger observations and
native ownership fixtures in a temporary folder. It reuses short write,
checkpoint refusal, corruption and interrupted publication fixtures.
The full suite adds existing V4, crash reconciliation, cancellation
and protocol checks. Use the production checks for real Windows volume
changes, quotas and shutdown timing.

## Isolated profile and storage

1. Create an empty Debug profile directory separate from the normal
   portable profile. Run PowerShell from the checkout.

   ```powershell
   $m7Profile = Join-Path $env:TEMP 'NexaGram-M7-profile'
   New-Item -ItemType Directory -Path $m7Profile
   $env:TDESKTOP_DOWNLOAD_DIAGNOSTICS = '1'
   & .\out\Debug\Telegram.exe -many -workdir "$m7Profile"
   ```

2. Enable Resumable Downloads and restart the isolated profile if
   prompted. Enable Advanced Download Manager and set concurrency to 2
   unless specified. Keep the default 512 MiB reserve, unlimited
   bandwidth and startup resume off. Use designated test accounts
   and small and large fixtures with trusted SHA-256 hashes.
3. Use a disposable USB drive or VHDX for storage faults. **Disk Management
   requires administrator access to create, initialize, mount and detach
   virtual storage.** Check the host has room for the full size of each
   disk image plus sufficient system and build space. In **Disk Management
   → Action → Create VHD**, choose a fresh path in an empty disposable
   directory, such as `E:\NexaGram-M7\destination-a.vhdx`, VHDX, fixed
   size 3 GiB. Identify the new disk by its size and backing file.
   Initialize only that disk as GPT and format a simple NTFS volume
   named `NEXAGRAM-M7-A` on an unused drive letter such as `R:`.
   Repeat for independent-volume tests. Create `R:\fixture-downloads`
   and its equivalent on the other disk. Confirm both labels in Explorer.
4. To reduce space, add sized copies of your own fixture files to a
   `fill` directory on the confirmed disposable volume. Measure space
   from the client account. Use a separate VHDX for the isolated profile
   in the registry-volume case. Use a non-admin fixture identity on
   isolated NTFS for the quota case. Record detach or quota scenarios
   as unobserved when Windows or the environment prevents them.
5. After each case, cancel remaining fixture jobs in Downloads with
   the existing confirmation. Reconnect the original destination
   for deferred cleanup. Remove only the filler and output fixtures
   you created. Restore permissions, quotas and settings. At the end,
   exit the isolated app and detach each positively identified test
   disk using Disk Management. Leave the option to delete its backing
   file unchecked. Save the diagnostics you need before removing
   the exact disposable backing files and test profile.

Look for `NDM1` lines in `download-diagnostics-XXXXXX.log` under the working directory.
Keep captures complete and correlate `storage_state`, `storage_observed`,
`storage_reserve`, `storage_release`, `storage_outstanding`,
`storage_sink_failure`, `storage_history_refused` and
`storage_shutdown*` with M3–M6 ownership events.

```powershell
$m7Capture = Get-ChildItem -LiteralPath $m7Profile -Filter 'download-diagnostics-*.log' |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
python .\tools\analyze-download-diagnostics.py "$($m7Capture.FullName)"
Remove-Item Env:TDESKTOP_DOWNLOAD_DIAGNOSTICS
```

## Production acceptance scenarios

Use the baseline setup and cleanup above for every row. Compare the
persisted queue after restart before clearing the profile. Missing
observations alone cannot prove a leak. Fixture behavior can vary by
filesystem. Process termination does not simulate physical power loss.

| ID | Preconditions and actions | Visible and persistent state, evidence and acceptance |
| --- | --- | --- |
| A | With ample room on NTFS, add and start two large files. | Both progress within the existing file/DC cap. Observe storage reserve before stage open and verify hashes. |
| B | Leave the default reserve. Select a file whose claim would leave slightly less than 512 MiB. | Waiting for free disk space, Ready unchanged, no stage or admitted payload. Retain the available-byte observation. |
| C | In B, choose 128 MiB and raise the reserve again during transfer. Try 127 and 10241 in Custom. | Lowering allows work, raising triggers a safe recheck and non-manual drain if required. Invalid entries preserve the setting. Check persistence. |
| D | Select a document larger than available space above the reserve. | Storage wait without stage, payload or a file/DC permit. The queue entry remains. |
| E | Select two files that individually fit but together exceed the same volume's remaining capacity. | Only compatible work is admitted. Free space and confirm another compatible claim is possible. |
| F | Repeat E on two accounts and switch between them. | Same volume alias across accounts, common capacity and separate rows and controls. |
| G | Select independent test volumes for E. | Distinct aliases. A blocked job on one volume leaves the other eligible within the global cap. |
| H | Pause a partially completed file on normal, non-sparse Windows NTFS. Change space, then resume. | Measurable verified allocation reduces the next claim. Verified bytes remain and hash matches. Sparse or compressed stages can use the full claim. |
| I | Start D, then remove enough filler from the destination volume. | Ready starts after the recheck without requeue. Observe a fresh quote and claim before payload. |
| J | Hold a queued job before removing the filler. | Held remains durable and dormant. Release explicitly to confirm space is checked. |
| K | Manually pause an admitted job, then reduce and restore available space. | Manual Pause stays durable and preserves verified progress. Resume explicitly. |
| L | Add filler while transferring until space is below the reserve plus remaining claims. | Saves detach and drain safely. Affected jobs wait with Ready intent. Playback and independent work continue. |
| M | With protection off, trigger a real write refusal using filler on the confirmed disposable VHDX only. | Storage fault appears. Verified checkpoint survives. Free space and verify resumed hash. |
| N | Apply a quota below required growth on isolated NTFS. Start a fixture with protection on, then off if needed. | Caller-available bytes may refuse admission. Actual quota failure preserves verified progress. Restore quota and observe recheck. |
| O | Write to removable test storage and detach where Windows permits. | Unavailable or changed destination. No new stage on the host. Observe worker and permit settlement where possible. |
| P | Reconnect the original storage at the original path. | Compatible directory/device and verified stage recover without losing committed data. Verify hash. |
| Q | After O, mount the second volume at the same path with an unrelated sentinel. | Entry remains blocked with zero replacement writes/deletes. Restore the original and verify recovery. |
| R | Queue to read-only test storage or a designated read-only share. | No stage. Read-only or permission reason as reported by Windows. Restore access and confirm recheck. |
| S | Select a writable fixture folder, then deny only the fixture identity's write permission before release. | Permission or write failure. Restore the exact fixture ACL and check partial integrity. |
| T | After start, create a distinct sentinel with the intended final filename. | Sentinel hash stays unchanged. Collision or storage wait. Move the sentinel and verify safe publication. |
| U | Run the deterministic sidecar-refusal fixture. To reproduce in the UI, refuse replacement of only a disposable sidecar. | Prior authenticated sidecar remains valid. Unblock and verify hash. Record UI case as unobserved without an exact fault. |
| V | Use a separate profile VHDX, refuse or exhaust profile storage, and add or release a fixture with ample destination space. | Durable mutation fails before new payload or stage. Previous encrypted snapshot remains readable. Free profile space and restart. |
| W | Cancel a Held job before its first start. | No stage and no unrelated destination removal. Tombstone retires when cleanup is safe. |
| X | Cancel a job after M or O with a sentinel beside it. | Only owned files are removed. A disconnected volume defers cleanup. Verify sentinel hash. |
| Y | Quit normally with two active jobs and startup resume off. | Ready/Interrupted survives, verified coverage retained. Explicitly authorize after restart and verify hashes. |
| Z | Repeat Y at 32 KiB/s. | Quit does not wait for tokens. Compare storage and bandwidth settlement events. |
| AA | Save and play the same video, then quit during overlapping work. | Accepted writes can checkpoint within the bounded window. No new payload admissions after shutdown. Resume and verify hash. |
| AB | Use Task Manager to end the isolated client only during active transfer, then restart. | Last authenticated checkpoint remains where committed. Recent uncheckpointed ranges can be requested again. |
| AC | Run the checkpoint-refusal fixture. In production repeat AB near a normal checkpoint boundary. | Valid checkpoint recovers. Exact interruption timing remains unobserved without proof. |
| AD | Run before/after publication subprocess fixtures. In the UI quit around Finalizing and reopen. | Full stage or published output reconciles with one history row and no replacement. |
| AE | Cancel a disconnected job, exit, reconnect, then restart. | Tombstone completes cleanup on original storage. Sentinels survive. |
| AF | With the isolated client closed, truncate or damage a disposable stage while leaving its sidecar intact. | Only observed damage is discarded on verification. Valid ranges are reused. Invalid sidecar is rejected by the fixture. |
| AG | After recovery completes, compare SHA-256 against the independently trusted fixture hash. | Output hash matches exactly. |
| AH | Reopen twice after AD. | A single completed record and no new stage or payload for that file. |
| AI | Compare sentinel hashes after Q, T and X. | Each unrelated file is unchanged. |
| AJ | Repeat progression after pause, cancel, fault and logout. | Compatible jobs can acquire file, DC, bandwidth and storage capacity. Investigate incomplete traces separately. |
| AK | Block one share or removable volume, then start a fixture targeting local storage. | The independent job can admit and progress. Record unreproducible share behavior as unobserved. |
| AL | Disable protection while D is queued, then repeat M or S. | Preventive rejection ceases. Ownership checks and actual filesystem errors still protect data. Restore protection. |
| AM | Turn Advanced mode off with running, Ready and Held jobs. Restart and re-enable. | Allowed active files finish with protection. V4 intent and partials survive. A restored stage-free job asks for destination confirmation. |
| AN | Disable Advanced mode and run an ordinary file save. | Native behavior with no managed storage lease. |
| AO | Exercise search, filtering, Smart Select, priorities, reorder, limits, Hold, Pause, Download Now and startup authorization. | Every action stays scoped to its owning account. Check persisted metadata and playback. |

```powershell
Get-FileHash -LiteralPath 'R:\fixture-downloads\known-fixture.bin' -Algorithm SHA256
```

Before M8, require a successful Debug build and fixture suite, correct
queue/volume isolation, no unsafe publication or cleanup, safe release
after storage faults and matching hashes. Record server, quota, network
share and exact crash boundaries separately when unobserved.
