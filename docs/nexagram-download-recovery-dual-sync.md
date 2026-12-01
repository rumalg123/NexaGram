# Download recovery fix and upstream synchronization

## Confirmed defects

The managed-only sidebar subtitle comes from `DownloadBar::refreshInfo` and the English fallback `lng_downloads_sidebar_progress` in `Telegram/Resources/langs/lang.strings`. The fallback contained literal byte `3F` between its size and status placeholders. The corrected resource uses UTF-8 `C2 B7` for U+00B7. The surrounding translated phrase still controls the text and direction. Other English Download Manager question marks were genuine confirmation punctuation.

`loadPending` restored the durable disposition and then set a separate per-session startup authorization gate. With startup resume disabled, eligible recovered jobs stayed Ready behind this gate. Deferred jobs without registered partials were gated even when automatic startup resume was enabled. `makePendingView` exposed these jobs as resumable and the header counted them. `ManagementBar::eligible` then removed every `startupHeld` job from the actual Resume All selection. An empty selection returned before it reached the queue. Scheduler wakeup and durable queue mutation were already present in the downstream code.

Download Now reached `updateQueuedDownload` directly for the chosen job, cleared its startup gate, and woke the scheduler with a one-shot dispatch preference. Pause All operated on transfers already started this way. Their persisted Paused disposition could pass the old Resume All filter, since their startup gate had already been cleared. Other untouched startup-held entries remained excluded.

## Corrected paths

- `Storage::ClassifyBulkDownloadResume` is used by the count, the action snapshot, and the backend recheck. Manual Held jobs still use Release. Ready startup-held records and explicitly paused jobs can be resumed in either queue mode when otherwise eligible.
- `ManagementBar::dispatch` starts the safe subset first and asks the user to confirm the original destinations for the remaining snapshot. Cancel leaves that subset gated. Confirmation rechecks stable job IDs, selected scope and account. The existing Authorize startup action uses the same workflow. The existing per-file Download Now stays an explicit activation path.
- `DownloadManager::updateQueuedDownload` uses the existing Ready transition, clears the runtime gate once and wakes the scheduler. An unchanged record needs no additional disk write. Any actual durable disposition/state change still commits before its runtime gate clears. Startup publishes action eligibility after the completed registry load; neither the snapshot nor the confirmation can schedule another account?s work.
- Storage probes, partial verification, destination paths, bandwidth limits, DC admission, the eight-slot app ceiling, and mandatory waits are still checked by the scheduler and transport.

## Integration decisions

Official Telegram Desktop `upstream/dev` was fetched at `fe59d02db2e887905de550eb8df3a013efc6db70`. Its 13 previously unseen commits were repository hook and checker work. It merged first, cleanly, as `6f1efa82c0ef6cf93c2f3f12ce04551739a78c77`. Its previous common revision was `c73cc479c9fb6cb5ac2102933aebb97f5561af50`.

64Gram `64gram/dev` was fetched at `86931078b495c6edd6dd3a3fc4be03ff1da93138`. The common revision was `f799b4f5261d82b36e64f1984f9527d305ec0f79`. All three official second parents in its ten incoming commits were already contained in NexaGram. The second merge records 64Gram separately and retains the incoming video-preload size bound and size-safe arithmetic at NexaGram?s existing part size, explicit includes, and the Hide All Chats guard when opening the first filter. A standalone assertion covers the preload bound including record headers and padding.

The 43 conflict paths were resolved by scope:

- Product metadata, Windows resources, the README and canary/packaging conflicts retain NexaGram?s app name, version, channels, asset paths, and identity. The updater restoration targets a different product and does not replace NexaGram?s verified manifest or installation handoff.
- 64Gram?s global 1 MiB download-part setting and higher streaming concurrency were omitted. They do not compose with NexaGram?s fixed chunk size in managed bandwidth reservations, shared-stream attachment, replay and authenticated checkpoints. The incoming looser CDN span check was omitted. Preload accounting was incorporated with the fixed transfer geometry.
- History, dialog, profile, peer and settings overlaps were primarily header placement. Required headers are included once while existing moderation, forwarding, status, filter and selection behavior remains in place. The winning chat filter guard uses the inherited preference already used elsewhere.
- The Windows build retains its existing delay-load rules and Qt patch failure handling. Qt SQL, test targets, and the release trust files stay on the pre-merge configuration.
- No gitlinks or submodule URLs changed. Both incoming `tgcalls` and `lib_storage` trees are byte-identical to the checked-out fork pins. `lib_ui` already matched. The `lib_base` delta only moves an existing Linux MPRIS instance-hash read above application-name normalization. The local `cmake` pin retains Qt/OpenSSL and QML import handling missing from the incoming tip.

## Windows manual checklist

The full NexaGram build, UI and real network dispatch were not executed. Run in an isolated profile and use disposable download files and drives. The phase report and standalone logs provide the policy evidence.

| Scenarios | Steps after compiling | Expected |
| --- | --- | --- |
| R01?R05 and R16 | In Automatic mode queue 104 files, including an active partial and untouched jobs. Quit normally and restart with automatic startup resume off. Open Downloads, check old bytes/ranks, click Resume All immediately, and confirm the original destinations. | Registered partials begin scheduling before the confirmation. Confirmed unstarted files proceed when eligible. Jobs, progress, priorities and ranks are preserved. |
| R06 and R14 | Repeat across two accounts with a ceiling of eight. Resume one account at a time. | Other accounts remain independent. The shared managed slot ceiling and DC policy apply, even when fewer slots can transfer. |
| R07?R09 and R20 | Try per-file Download Now on a recovered file, then Pause All and Resume All. Double-click Resume All, press Enter repeatedly, and click it again while some transfers are active. | One activation per job. Active transfers keep their state. The explicit destination prompt focuses Cancel. |
| R10?R13 | In Manual mode include Held and explicitly Paused jobs. Cancel the confirmation for unstarted files and repeat with an unavailable disposable drive and a valid drive. Reconnect and approve. | Held requires Release. Safe jobs continue. Storage remains checked at the selected destination, with no fallback to another folder. |
| R15 | Use an authorized mocked or naturally observed Telegram cooldown. Invoke Resume All before and after expiry without deliberately provoking a rate limit. | The cooldown stays effective until expiry. No premature request dispatch. |
| R17 and R19 | Open Downloads as soon as the client opens. Repeat with startup resume Off and On, including a registry with verified partials and deferred jobs. | After registry load the header becomes actionable. Verified partials follow the startup setting; unstarted jobs still need original-destination authorization. |
| R18 | Open the Downloads sidebar while managed jobs are pending. Check light, dark and Arabic RTL in a narrow panel, then switch accounts. | One middle dot appears between size and remaining-files text, with localized layout and no question mark. |
| Integration | Check ordinary downloads with the manager disabled, video preload near its cache bound, chat filters, Smart Select, forwarding selection, bulk moderation in a disposable community, and the existing updater identity. | The existing functionality and Windows beta lane behave as before. |

Use the configured target and an isolated work directory.

```powershell
cmake --build out --config Debug --target Telegram
$profile = Join-Path $env:TEMP ('NexaGram-Recovery-' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $profile
& .\out\Debug\NexaGram.exe -workdir $profile
```

No release version, signing key, remote URL, upstream submodule checkout, or update feed was changed. The Linux and macOS distribution gates still apply.
