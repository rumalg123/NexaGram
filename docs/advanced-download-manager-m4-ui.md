# NexaGram M4 interface and native file actions

M4 adds managed rows and controls to the native `Info::Downloads` panel.
Its controller scopes visible loading and history entries to the current
account. The application-wide count is a count of managed file permits.
It includes a file during preparation and drain. Row status reflects the
observable transfer state. This distinction also lets a lowered cap show
an honest count such as 4 / 2 with a Draining label.

## Rows and ordering

`Data::DownloadManager::showPendingRow()` retains one synthetic item per
account and durable job UUID, including after restart and before a source
or stage exists. The native provider excludes the separate live save
entry for the same job. It continues to show native completed history and
uses the downloaded file's ordinary open and folder commands after the
managed row retires. Show in Chat appears when the permitted original or
alternate source is loaded.

Queue presentation combines V4 intent, inspection progress, M3 permits,
the startup latch, reachability, known retry deadlines, source state and
DC-capacity rejections. The format of the local registry and sidecars is
the M3 format. Rows use the native file layout, theme, progress bar and
speed/ETA formatters. Speed is derived from the existing transfer samples.
The header labels the measured account rate. M5 will provide independent
wire accounting where needed.

`Provider` uses durable priority and rank to render the managed rows.
The position label is the stored account rank and can have gaps. Filtering
and search only change what is shown. With the All filter and an empty
query, the existing trailing drag area accepts compatible same-band rows.
The native drag feedback draws an insertion line and does one V4 write on
drop. Menu moves and Alt+Up, Alt+Down, Alt+Home and Alt+End operate on the
full band by stable ID, including from a filtered view. Dragging is off
while search or filters hide possible targets. Existing selection and
scroll behavior apply. Jobs that remain displayed keep their row identity.

The panel consumes the existing coalesced pending-view and progress signals.
During a managed permit, the progress timer also inspects current request
wait state. It refreshes the list only for an observable status transition.
The `DownloadManagerMtproto` wait query is read-only. It recognizes cases
where all tracked managed requests for a job are parked until their recorded
deadline. The scheduler, request windows, retry policy and session ceilings
remain the M3 implementation.

## Save and selection entry points

`DocumentSaveClickHandler` is the shared path for explicit chat and overview
save buttons, Save As, media viewer saves and supported player saves. The
explicit `DocumentData::save` path also checks managed routing. A complete
local file or in-memory copy can use the existing native save behavior.
Playback/open-to-view, automatic cache loading, photos, unsupported sources,
temporary destinations and file exports keep their native paths. The managed
route checks the current item after a destination dialog and calls queue
registration. A refused durable registration is an error, and the original
managed request is consumed. Managed destinations must be unused, even when
the platform Save As dialog offered replacement. Choose another name.

Both chat layouts call `AddSaveDocumentAction()` for the same context menu.
The Advanced submenu offers Add to Download Queue, Download Now and
Download with High Priority. Existing managed jobs show the applicable
controls instead of a second registration. Save As stays in the native save
menu. A High-priority explicit save requests the next compatible opening.
Changing priority on an existing Held or Paused row preserves its intent.

Both selected-message menus call `Menu::AddDownloadFilesAction()`. Smart
Select uses those same selection lists, including filename and regex matches.
The managed path passes message IDs to the folder dialog and revalidates the
window account and sources on return. It excludes protected and unsupported
entries, counts duplicates and inventory overflow, and suffixes colliding
filenames. If part of the selection can be queued, it shows the proposed
subset counts before publishing one atomic per-account registration. A
stale entry or path that conflicts by commit time fails the accepted batch.
The user sees accepted, duplicate, skipped and failed counts.

Queue actions route to the existing M2/M3 manager. Multiple metadata changes
of one kind share a transaction. Download Now uses the existing preference
operation for each applicable job. Active Pause and Cancel use the existing
checkpoint and tombstone sequence. Cancelling multiple jobs always confirms.
Resume All excludes manually Held and startup-held jobs. Separate commands
release Held rows or authorize restored Ready rows in the current account.

## Settings, opt-out and evidence

Settings → Advanced contains Advanced Download Manager, default off,
maximum simultaneous downloads, default 2 and range 1–8, and Manual queue
mode, default off. Resumable downloads are a dependency with their own
confirmation and restart. The section also links to Downloads. Startup
resume and cancellation confirmation reuse their current settings. Turning
off Advanced admission keeps managed rows visible and lets active jobs
finish. Pause and Cancel remain available where safe. Re-enable to release,
resume, re-prioritize or reorder. Active ordinary downloads are never adopted
implicitly. The current account still shares the application-wide cap.

M1's opt-in diagnostics use process-local identifiers. `managed_save_action`
records intent and result, `managed_bulk_enqueue` records aggregate operation
result and `queue_startup_authorized` records an authorized job. Existing
queue, registry, dispatch and ownership events remain available. The
interface uses localized keys and native styles for light, dark and scaling.

The validation guide covers the production actions and source-level test
cases. It also records downgrade behavior. A V4-capable build is required
for the V4 registry even after its final managed job is removed. M5 owns
enforced bandwidth settings. M7 owns preventive storage reserves.
[Windows validation](advanced-download-manager-m4-validation-windows.md)
