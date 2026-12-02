# Resumable downloads in NexaGram

## Set up downloads

Open **Settings → Advanced → Resumable Downloads**, enable **Enable resumable downloads**, and restart NexaGram. The initial setting is off. Open **Downloads** from Advanced or the chat-list download indicator.

Use **Save As** on a document you have permission to save. Pick an unused filename in a private folder you control. Native Telegram file saves can preserve progress, including eligible video and audio saves. Watching, playing or buffering media alone does not create a resumable save. Automatic caching, protected or disappearing media, web transfers, Mini Apps, exports and uploads are outside this feature.

Turn on **Enable Advanced Download Manager** in Advanced to use the managed queue and its scheduling controls. Add files one at a time or select messages and choose **Download Selected**. Review the selection and expected storage use before choosing **Add to Download Queue**. The result distinguishes files added to the queue, files already queued or saved, ordinary downloads started, and files that could not be handled. Unresolved messages stay selected for another try. The queue has no fixed pending-file count cap per account.

## Manage the queue

- In **Automatic** mode, newly queued files are ready to start. In **Manual** mode, new files start on hold. Switching modes keeps existing holds in place.
- **Hold** keeps a queued file, its priority, its position, and any saved progress. NexaGram skips the file while it is held. **Release from Hold** makes it ready to run at its saved priority and position. To release eligible holds together, open **Filter → Release All Held in This Account**.
- **Pause** stops an active file transfer and keeps its partial data. **Resume** checks the source and saved chunks before fetching what is missing. Use **Retry** when available to try again after a recoverable error. **Cancel** removes the job from the queue and discards its verified incomplete files. Completed files are separate.
- Drag a queued row by its handle onto another reorderable row in the same priority group. Dragging is available in the unfiltered list with search cleared. To move a job between priority groups, use its row menu. **Download with High Priority** and **Download Now** influence which eligible file gets the next slot. Transfers already running can finish, and all capacity and retry checks still apply.

Search by filename, filter by status, or select rows to act on them together. **Pause All** and **Resume All** apply to the current account. Bulk cancellation asks for confirmation.

## Download slots and data center capacity

**Maximum simultaneous downloads** sets a ceiling of up to eight managed download slots shared across all accounts. **Managed slots across accounts: 2 / 8** means two of those slots are occupied. A job can hold a slot while preparing, verifying saved data, or briefly waiting to retry. The **transferring** count shows how many files in the current account are transferring.

**Waiting for data center capacity** means the file is queued until the Telegram data center serving it has room for another transfer in its size group. Telegram supplies separate concurrency limits for small and large files from the same data center, and other Telegram file transfers can share that capacity. If the large-file limit is two and both places are occupied, a third large file from that data center waits for one to finish even with six app-wide slots free. The value can vary with Telegram's configuration. [Telegram's download documentation](https://core.telegram.org/api/files#downloading-files)

**Waiting for an app-wide download slot** means the NexaGram ceiling has been reached. **Waiting for Telegram** with a countdown means Telegram has asked the app to retry later. **Checking destination storage** means NexaGram is checking the original folder or drive before admitting the file.

Set a **Global managed speed limit** in Advanced or choose **Set file speed limit** from a download's menu. The global limit is shared across accounts for managed file saves. Playback and ordinary downloads use their own transfer paths.

## Read batch progress

The Downloads header shows the current account's downloaded and total batch size, remaining size, and remaining files. Completed files stay in the batch totals so progress continues as individual files finish. Added files can increase the total, and cancelled files reduce the work still counted. Unresolved failures are shown separately. The chat-list indicator can show the app-wide batch size and the number of files remaining.

Rows show speed and estimated time remaining when available. Open **Download details** or **Show Download Issue** from a row's menu for the full filename, destination, and status.

## Resume after a restart

Turn on **Resume interrupted downloads on startup** in Advanced to let eligible saves continue automatically. The setting defaults to Off. With Advanced Download Manager enabled, unstarted files can also continue once NexaGram has saved and rechecked their original drive and folder. Paused files still need **Resume**, and held files still need **Release from Hold**.

Use **Resume All** to resume eligible saves manually. If older queued jobs show **Confirm the original destination before starting**, check that their original drives and folders are available, then choose **Continue** in the confirmation. Jobs with verified destinations can start while the remaining destinations are reviewed. A large partial file may spend time verifying before its progress appears. Playback and file downloads have separate controls.

## Protect your files and disk space

The bulk confirmation estimates how much space the queued files will need on each destination drive. Actual free space can change before the files start. If **Protect destination volumes** is enabled, NexaGram checks the configured free-space reserve before starting a transfer.

Partial data and a small checkpoint occupy disk space beside the chosen destination. Keep both in place. NexaGram can fetch damaged or missing chunks again. If the drive is disconnected, reconnect it to retry. If ownership or the checkpoint cannot be verified, restore the matching files from your own backup or choose a new empty destination for a fresh save. If the final name is occupied, move the existing file yourself before retrying. The completed file appears only after verification.

Use a local filesystem with reliable file identity and rename support. Saved media and partial files inherit filesystem privacy. Successful checkpoints help after a process interruption. Power loss, device failure and storage that does not honor flushes can lose recent work. Keep completed files you need backed up.

Turning resumable downloads off takes effect after a restart. Your incomplete saves remain manageable in Downloads. Re-enable and restart to resume. You can hide the idle indicator and still open Downloads through Settings. Logging out retires that account's incomplete saves. Files on an unavailable drive or files whose identity has changed can require manual attention. Review them individually before removal.

## Upgrading and downgrading

Managed queues carry over when you upgrade to **1.0.5.beta**. Use this beta or a newer compatible build to manage the queue once it is saved in the new format. Before downgrading, finish or cancel those jobs in a compatible build. If you already downgraded, close the older client and return to a compatible build with the same intact profile and files. Use one client per profile.

NexaGram uses a separate profile from 64Gram. Within a compatible NexaGram profile, historical v1 jobs can still be read. Those jobs use checksums, so resume them only from a trusted folder. Newer jobs authenticate their checkpoints.

Report problems in [NexaGram Issues](https://github.com/rumalg123/NexaGram/issues) with the build version, operating system, filesystem, and steps to reproduce. Share only relevant, redacted logs.
