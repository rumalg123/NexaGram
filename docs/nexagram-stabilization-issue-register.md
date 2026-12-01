# NexaGram stabilization issue register

S1 starts from `dev` at `8bf369cfadf2713080d10576a0646f97983a8a2f` (NexaGram `1.0.3.beta`). This register tracks the NexaGram-specific stabilization scope and records inherited findings separately.

## S1 download integrity and filesystem safety

The maintainer conditionally accepted S1 for Windows based on the verified local NTFS implementation. Unix cleanup runtime verification, repeated checkpoint publication and source-name substitution remain open. Windows directory symlinks, network shares, physical power loss, the full application build and combined runtime validation remain outstanding. Linux and macOS distribution remains blocked. Stable release approval remains pending.

| Finding | Source evidence and trigger | S1 disposition |
| --- | --- | --- |
| T03 · Release blocker on Unix | The original `RemoveOwnedName()` in `persistent_file_sink.cpp` called `fstatat()` and then `unlinkat()` with the final name. The pinned directory, owner check and advisory stage lock did not prevent a process running as the same user from swapping that entry. | Fixed but partially verified. `PersistentFileSink::cancel()` and `removePublishedCheckpoint()` defer deletion of present artifacts on Unix. Unknown or replaced entries remain untouched. Authenticated partials and cancellation tombstones survive. The Unix fixture remains unexecuted. |
| T04 · Checkpoint replacement race | `PersistentFileSink::checkpoint()` checked the existing record and then called `QSaveFile::commit()`. Atomic publication could replace the file present at commit time even if it differed from the verified file. | Fixed and verified on local NTFS. `writeCheckpoint()` on Windows uses handle-based exclusive renames and retains the previous authenticated record through interruption. Not fixed on Unix, where the repeat path still uses `QSaveFile`. |

### Windows publication and recovery

`PersistentFileSink::writeCheckpoint()` reopens the current record with delete access, shares only read access and verifies the opened file against the current sink. A rename of that handle, with replacement disabled, moves the old proof to `.resume.previous`. Publication renames the flushed, exclusively created new file to `.resume`, also with replacement disabled. A competing file at either name prevents the corresponding rename. If publication fails, rollback can restore the previous record only to a vacant primary name. If it cannot, the previous authenticated record stays at `.resume.previous`.

An absent primary allows resume and finalization recovery to verify `.resume.previous` against the same job, stage identity and recorded chunks. A present untrusted primary blocks recovery. New admissions and destination checks treat the previous proof as a reserved artifact. Cancellation and finalization accept authenticated owned checkpoints on Windows and retain the existing refusal for unregistered artifacts. The registry and checkpoint encodings are unchanged.

NTFS can restore a recently vacated name's creation time during a rename. A checkpoint rename therefore records the post-rename identity from the same open handle and verifies that the name resolves to it. Final-file publication restores the original creation time through the stage handle when necessary so its registered identity remains valid. The standalone suite verifies publication at a name freed immediately before the retry. Process exit between the final rename and metadata restoration was outside the tested boundaries. [Windows file tunneling](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/fltkernel/nf-fltkernel-fltgettunneledname) · [Windows `SetFileTime`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-setfiletime)

Each rename is exclusive. There is a recoverable gap between renames, and abruptly terminating the process can leave a uniquely named checkpoint temporary file. Recovery ignores such a temporary file because it has no published ownership record. A compatible build is required if `.resume.previous` is the only valid checkpoint. Before downgrading, let the compatible client reconcile the checkpoint and back up the profile, stage and sidecars together. Handling a conflicting unrelated entry requires the operator to identify and move it independently while NexaGram is closed. Preserve the stage and both checkpoint files while investigating. Flush and process-exit tests give no guarantee of physical power-loss durability.

### Unix disposition and release gate

A retained artifact keeps cancellation pending until the relevant names are safely resolved. Completed history and the downloaded file remain intact when sidecar cleanup is deferred. Unresolved tombstones can consume registry capacity. Existing Deferred and Finalizing recovery paths remain available. The Unix repeat-checkpoint path still has the destination identity race. Exclusive Unix publication also still opens a source-name substitution window between `fstatat()` and the rename, despite refusing any overwrite at the target. Keep Linux and macOS public distribution blocked until these ownership risks, recovery behavior and native validation are reviewed. [Linux `unlinkat`](https://man7.org/linux/man-pages/man2/unlink.2.html) · [Linux exclusive rename](https://man7.org/linux/man-pages/man2/renameat2.2.html) · [Qt `QSaveFile`](https://doc.qt.io/qt-6/qsavefile.html) · [Windows handle rename](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/ns-ntifs-_file_rename_information)

### S1 validation

Run from the repository root in the configured Windows Debug tree:

```powershell
cmake --build out --config Debug --target test_persistent_file_sink
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --s1-integrity-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m6-recovery-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe --m7-storage-only
& .\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe
```

The Windows x64 Debug standalone build and all four invocations passed on local NTFS. The fixtures cover first and repeat publication, foreign primary and backup names, a pinned checkpoint, rollback refusal, abrupt exit in the checkpoint rename gap, authenticated recovery, hard-link refusal, final-destination collisions and exact output. The existing directory-symlink fixture skipped with Windows error 1314. Unix fail-closed cleanup and final-leaf substitution fixtures are prepared. The full client, Unix, network shares, removable storage and physical power interruption require separate evidence. See the [M7 Windows storage validation guide](advanced-download-manager-m7-validation-windows.md) for isolated manual storage scenarios.

## NexaGram findings scheduled after S1

| Workstream | Findings and scope |
| --- | --- |
| S2 | T05 mixed native and managed admission. T06 persistent mandatory waits. T07 Smart Select and bulk moderation cooldowns. T08 active transfer authorization. |
| S3 | T10 Smart Select performance. T14 download recovery and resource performance. |
| S4 | T13 durable updater trust and revocation persistence. |
| S5 | U01 chat-status toolbar. U02 chat-status badges. NexaGram styling and typography. |
| S6 | U01–U05 where applicable. Download text, sizing, DPI and localization. |
| S7 | U05 keyboard and reorder behavior. U06 Smart Select and forwarding. U07 member filters and bulk removal. |
| S8–S9 | Combined regression testing, then release candidate validation. |

## Deferred inherited issues

These findings remain open in the inherited issue register. Their deferral records scope only.

| Finding | Inherited component |
| --- | --- |
| T01 | View as JSON |
| T02 | Radio Controller |
| T09 | Blocked-user mirror |
| T11 | Enhanced settings and URL handling |
| T12 | Platform-policy divergences |
| U08 | Enhanced settings styling |
| U09 | Profile, clipboard, media and call interfaces |
