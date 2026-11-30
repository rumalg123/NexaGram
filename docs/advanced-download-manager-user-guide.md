# NexaGram Advanced Download Manager

Open **Settings → Advanced → Advanced Download Manager**. Turn on Advanced
Download Manager and use **Open Download Manager** to enter Downloads. If
Resumable Downloads is off, NexaGram asks before enabling it. Restart to
activate resumable downloads, then turn on Advanced Download Manager.

**Maximum simultaneous downloads** is shared across accounts. It defaults
to 2 and accepts 1–8. Telegram can allow fewer concurrent downloads from
the same data center. Reducing the maximum lets already admitted files finish.

## Queue and controls

- In Automatic mode, eligible file saves enter the Ready queue. In Manual
  mode, they enter Held and wait for your approval.
- In a document's menu, open **Advanced Download Manager**. **Add to Download
  Queue** follows the current mode. **Download Now** requests the next
  compatible slot. **Download with High Priority** also sets High priority.
  Use the existing **Save As** action when you need to choose a filename.
- **Hold** keeps a queued item waiting. **Pause** stops active transfer and
  preserves verified progress. Use **Release from Hold** or **Resume** to
  make the item Ready again.
- In Downloads, use the row menu to change priority or move an item within
  its priority band. In **All** with the search box empty, drag by the row's
  trailing edge and release at the same-band insertion line. Select a row
  and use Alt+Up, Alt+Down, Alt+Home or Alt+End for the same moves by keyboard.
- **Selection Actions** applies compatible actions to selected rows. In the
  **Filter** menu, **Release All Held in This Account** is separate from
  **Resume All**. **Start Restored Ready Downloads** authorizes eligible jobs
  waiting after restart. Jobs manually held or paused retain that intent.
  The selection count includes selected rows hidden by a filter. Use
  **Clear Selection** before acting on a new set of results.

## Add selected files

Select messages normally or use Smart Select by filename or regular
expression. Open the selection menu, choose **Add to Download Queue**, and
select a folder. Check the summary when part of the selection is excluded.
Each account has room for up to 64 pending records. NexaGram assigns unique
names to files that would otherwise collide. Protected items are excluded.

## Speed limits and statistics

Open **Global managed speed limit** under Advanced Download Manager settings
or from the Downloads filter menu. Choose **Unlimited**, a preset, or a
custom whole number in KiB/s or MiB/s. The finite range is 32 KiB/s to
256 MiB/s. The global cap applies across accounts. For an individual cap,
use **Set file speed limit** in the row or selection menu. Individual caps
take effect after saving. A file must satisfy both of its applicable caps.

Downloads shows managed network speed across accounts and for the current
account. The rate in a row measures that file's useful progress, which can
include data reused from cache or playback. **Bandwidth limited** means
the transfer is waiting for payload credit or a rate-limited request slot.
Very low speeds may deliver one chunk every few seconds. The ETA appears
after enough useful progress has been observed.

The caps apply to managed document saves. Playback, automatic caching,
ordinary downloads, independent HTTP downloads, uploads, exports and
updates retain their native rates. Existing managed jobs finishing after
opt-out still use the configured caps. Both preferences survive restart.

## Accounts and recovery

Downloads shows the current account. Its header also shows the application
slot count. Closing Downloads leaves transfers running. Switching accounts
changes the rows shown and keeps each account's queue separate.

Startup resume is off by default. If it is on, eligible Ready jobs with an
authenticated partial can resume on launch. If a restored job has no
identified partial, Downloads asks you to confirm the destination first.
Check that the intended volume is mounted, then choose **Download Now** or
**Start Restored Ready Downloads** for the current account. Deferred jobs
can appear before their source chat is loaded. Use **Show in Chat** when
source navigation becomes available. Completed files can be opened or shown
in their folder through their usual Downloads menu.

If a row reports an unidentified partial file, the client found a stage
or checkpoint without a recorded identity. The client keeps those files
and cannot resume them automatically. Close the application and preserve
the profile and destination files together for recovery. A new save
can use a different verified destination once the old queue record is
resolved. Bulk startup
authorization asks you to check the original destinations of stage-free
jobs. It keeps existing Held and Paused jobs dormant.

Turning Advanced mode off preserves saved queue state and verified progress.
Already active managed files can finish. The queue stays visible, and
ordinary new downloads use the native path. Re-enable Advanced mode to
continue dormant managed jobs. Older builds can reject the V4 registry.
Keep a compatible build available to manage it.

When Telegram requires a retry wait, Downloads shows the time remaining
when available. Download Now still waits for Telegram's deadline.
During recovery, NexaGram can refresh a file reference or use a compatible
authorized source. Pause preserves verified progress. For a video being
played and saved at the same time, either activity can continue while
the other is stopped.

## Destination storage

**Protect destination volumes** is on by default. **Minimum free disk
space** starts at 512 MiB and can be set between 128 MiB and 10 GiB. Managed
downloads from every account share the reserve on the same destination
volume. Independent volumes have independent reserves. Setting changes
take effect during the current session. Ordinary downloads use the native
save path.

The **Waiting or Blocked** filter includes storage waits. Free space on the
destination volume, reconnect the original drive, or restore access to
the folder as indicated by the row. Eligible Ready jobs are rechecked
automatically. Held and Paused jobs stay dormant. If a different file is
already at the destination, move it yourself before continuing. Existing
files and partial downloads are kept when storage protection stops work.
Turning the reserve off still leaves filesystem errors and ownership
checks in effect.
