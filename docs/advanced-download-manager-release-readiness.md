# Advanced Download Manager release readiness

## Current decision

The candidate is **pending validation and public release is blocked**.
The maintainer reported successful manual testing and accepted M1–M8. Individual test results, platform observations and performance measurements were not supplied.
Windows x64 has a locally inspected Visual Studio 18 2026 and Qt 6.12.0
configuration. Linux and macOS have source review only. Other
architectures and filesystems have no supplied validation evidence.

Windows distribution requires passing all applicable blocking cases in
the [final matrix](advanced-download-manager-m8-validation-windows.md),
including handle-relative NTFS publication, V4 compatibility, protected
sources and profile-write failures. Capture checked retry restoration
when a suitable wait occurs naturally. Record unavailable server cases as
UNOBSERVED and have the maintainer explicitly review the missing evidence.
An early replay with a current, valid wait snapshot blocks release.

Linux and macOS public distribution of the feature remains blocked by
P0-U, the same-user Unix final-leaf cleanup race. The tightened parent
checks protect against shared-writable directories and refuse ambiguous
artifacts. Unix native validation and a safe disposition of the residual
race are required before public distribution. See the
[risk register](advanced-download-manager-m8-final-audit.md#risk-register).

## Scope and compatibility

Advanced Download Manager is opt-in and requires the existing resumable
download activation. The V4 account queue contains up to 64 records.
Accepted settings include one to eight simultaneous managed files,
bounded by Telegram and storage policy, and global/per-file rates from
32 KiB/s to 256 MiB/s or Unlimited. Storage protection defaults to 512 MiB
per known destination volume and can be adjusted or turned off without
removing write safety. The managed persistent file size limit is 4,000 MiB.

Old profiles continue to use native downloads until opting in. The
application reads V1–V3 and moves to V4 on a queue mutation. Stage and
authenticated checkpoints keep their format. Stage-free restored jobs
require destination confirmation. A missing volume, unidentified artifact
or protected source can prevent automatic recovery. Preserve those files
and review their identity before relocating anything. Older binaries may
refuse the V4 queue. Keep the current compatible binary and back up the
stopped profile together with its destination trees. See the
[rollback procedure](advanced-download-manager-integration-plan.md#profile-backup-and-rollback).

The app-wide limiter covers managed payload authorization, and cached or
shared playback progress can exceed that measured managed rate. Weighted
behavior applies to fresh scheduling opportunities. Server time, native
replay, disk and connectivity affect observed throughput. Last published
verified checkpoints support restart recovery. Filesystems, remote storage
and hardware determine the practical durability boundary. Privately
collect only the bounded Debug opt-in diagnostics and alias notes. No
attachment traces or legacy application logs are required for distribution.

## Beta rollout

The next candidate is Windows-only. It also includes searchable bulk
member and subscriber removal. Validate it in disposable communities
with consenting accounts before approving the beta. Required gates
include permissions, confirmation, history retention, sequential
requests, Stop Remaining and authoritative reconciliation. The combined
candidate also needs Debug and Release builds, both download fixture
selectors, the full download regression suite, the bulk member policy
fixture and the M8 product matrix after upstream integration.
[Bulk member validation](bulk-member-management-validation-windows.md)

After the Windows gates pass and integration is approved, start with a
small Windows x64 opt-in cohort with profiles backed up before first
use. Keep the feature disabled by default. Request reports for migrated
profiles, writes to removable storage, concurrent saves and playback,
along with sanitized evidence. Review each lost-file, wrong-account,
early-replay, permit leak and native-regression report as a stop condition.
Compare measured cost using the [performance plan](advanced-download-manager-performance-validation.md).
Expand only after reviewing this evidence. Keep packaging, signing,
update-feed work, version selection and publishing in separate approvals.

## Draft release notes

NexaGram adds an opt-in **Advanced Download Manager** for supported
resumable document saves. Run simultaneous downloads, keep a persistent
queue in Automatic or Manual mode, and add multiple files with Smart
Select. Use priorities, drag or keyboard reordering, and per-file or bulk
actions to organize the queue.

Set a managed download speed limit across accounts or for an individual
file. Downloads shows queue status, speed and ETA. Playback continues
independently of supported managed saves, including while you seek or
pause a save. Restart recovery reuses verified partial data, and per-volume
disk protection can hold a save until space is available. Improved
handling of reconnection, temporary storage loss and shutdown helps
preserve progress. Telegram restrictions and available storage still
affect how many downloads can proceed.

Authorized moderators can search members and subscribers, apply the
existing filters and remove a reviewed selection in one confirmed
operation. The progress view reports individual outcomes by category and
offers Stop Remaining.

## Signoff record

| Gate | Evidence owner | Initial result |
| --- | --- | --- |
| M8 Windows Debug and Release builds, regression suite | Maintainer | NOT RUN |
| Windows production acceptance and upgrade/rollback | Maintainer | NOT RUN |
| Performance comparison | Maintainer | NOT RUN |
| Linux and macOS platform validation and P0-U disposition | Maintainer and engineering | BLOCKED |
| Accepted M8 commit and `dev` integration | Maintainer approval | NOT RUN |
| Packaging, signing and publishing | Separate maintainer approval | NOT RUN |
