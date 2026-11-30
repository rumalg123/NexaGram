# NexaGram Advanced Download Manager roadmap

## Scope and validation ownership

M0 traced the code on NexaGram `dev` at `f78d6c52ad`, with upstream
`fca0d08b68` (7.4.7 plus one commit). The current per-account, per-DC
scheduler chooses the first ready task and can refill its request window
from that task alone. Re-enqueue, playback priority, visibility and cache
activity can change observed progress. M1 collects evidence to distinguish
these conditions from transport and disk stalls.

The maintainer owns compilation, configuration, test execution, application
launch, live transfers, benchmarking, profiling and other runtime validation
for M1 through M8. Agents may inspect and edit relevant sources, prepare
unexecuted fixtures and commands, perform source review and run
`git diff --check`. Agents may not run build or test tools, configure a
build, install or rebuild dependencies, launch the client, trigger CI, or
run heavy analysis, sanitizers, stress tests or equivalent indirect
operations without explicit authorization. Record the results supplied by
the maintainer before changing validation status. See the repository
[agent guide](../AGENTS.md).

## Approved design

| Area | Initial decision |
| --- | --- |
| Admission | Default two managed downloads application-wide and a 1–8 setting. Apply validated per-account, serving-DC and size-class limits with provisional fallbacks of five small and two large. Preserve the existing 128 KiB part size, request windows and MTProto session ceilings. |
| Queue | Per-authenticated-account ownership and app-wide slot coordination. Default Automatic mode and support Manual mode. Download Now takes the next compatible slot without interrupting a transfer. Support High, Normal and Low with initial 4:2:1 chunk weights, 30-second eligible aging, and per-band manual ordering. Keep the initial 64-job per-account bound. Preserve manual hold and pause across restarts. |
| Persistence | Lazily write registry V4 after a durable advanced-queue mutation. Read V1–V3 with existing restart behavior and deterministic defaults. Preserve UUIDs, checkpoint keys, destination and verified sidecars. Older clients may reject V4 and leave it intact. Preserve cancellation and finalization recovery. |
| Bandwidth | An application-wide bucket for managed user-initiated document transfers plus optional per-job buckets. Unlimited defaults and a proposed 32 KiB/s–256 MiB/s range. Charge at payload admission with a bounded in-flight allowance and charge shared playback/save requests once. Playback-only, automatic cache, updates, exports and independent HTTP are outside the initial scope. State this in the settings and developer docs. |
| Adoption | Initially opt in and explicitly require the existing resumable feature for managed persistent jobs. Keep ordinary downloads on the existing path when Advanced mode is off. Keep startup resume off by default and retain cancellation confirmation. |
| Storage | Default 512 MiB preventive reserve on each destination volume. Proposed range 128 MiB–10 GiB, with an off setting. Preserve owned partial files and handle actual I/O errors in every mode. |

Extend `Data::DownloadManager` for file slots and durable user intent.
Extend the existing session `Storage::DownloadManagerMtproto` for fair chunk
selection and request admission. Keep disk writes and verified coverage in
`PersistentFileLoader` and `PersistentFileSink`. Reuse the streaming reader’s
offset ownership. Preserve native DC migration, authorization, file-reference
refresh, CDN verification, flood and Premium waits, and shutdown behavior.
Use the native Downloads area for queue actions, speed and ETA. Treat the
64Gram variable chunk boost as outside the approved design.

## Milestones and approval criteria

| Milestone | Work and acceptance evidence |
| --- | --- |
| M1 · Diagnose baseline | Correlate exact dispatch/receipt totals with sampled readiness, DC windows, source lookup, sink and UI. Reproduce or explain the reported stall on the current scheduler, record live app-config readings, and document missing observations. See the [diagnostics](advanced-download-manager-m1-diagnostics.md) and [Windows scenarios](advanced-download-manager-manual-validation.md). |
| M2 · Persist queue intent | Maintainer tested and accepted the V4 codec, deferred queue registration and internal operations. See the [persistence design](advanced-download-manager-m2-persistence.md) and [Windows procedure](advanced-download-manager-m2-validation-windows.md). |
| M3 · Admit and dispatch fairly | The maintainer tested and accepted managed admission and weighted native dispatch. See the [scheduling design](advanced-download-manager-m3-scheduling.md) and [Windows procedure](advanced-download-manager-m3-validation-windows.md). |
| M4 · Integrate actions and UI | The maintainer tested and accepted native Downloads, Advanced settings, document saves, and selected-file actions. See the [engineering notes](advanced-download-manager-m4-ui.md), [user guide](advanced-download-manager-user-guide.md) and [Windows checks](advanced-download-manager-m4-validation-windows.md). |
| M5 · Limit payload and report speed | The maintainer reported successful manual testing and accepted M5. See the [engineering notes](advanced-download-manager-m5-bandwidth.md) and [Windows checks](advanced-download-manager-m5-validation-windows.md). |
| M6 · Preserve protocol and streaming | The maintainer reported successful manual testing and accepted M6, including the video preload compatibility fix. See the [recovery design](advanced-download-manager-m6-protocol-recovery.md) and [Windows checks](advanced-download-manager-m6-validation-windows.md). |
| M7 · Protect disk and shutdown | The maintainer reported successful manual testing and accepted per-volume reservations, storage recovery and bounded shutdown. Verify low space, drive loss, checkpoint and rename failures, cancellation, logout and restart. See the [storage design](advanced-download-manager-m7-storage-safety.md) and [Windows acceptance guide](advanced-download-manager-m7-validation-windows.md). |
| M8 · Regression and rollout | The maintainer reported successful manual testing and accepted M8. The Unix final-name race remains a platform release blocker. See the [audit](advanced-download-manager-m8-final-audit.md), [final matrix](advanced-download-manager-m8-validation-windows.md) and [release readiness](advanced-download-manager-release-readiness.md). |

M1 was tested and accepted by the maintainer. Individual build and test
results, diagnostic captures, measurements and live configuration values
were not supplied. The maintainer approved starting M2.

The maintainer reported successful M2 manual testing, accepted M2, and
approved M3. Individual results, measurements and captures were not supplied.

The maintainer reported successful M3 manual testing, accepted M3, and
approved M4. Individual results, captures and measurements were not supplied.

The maintainer reported successful M4 manual testing, accepted M4 and
approved M5. Individual results, captures and measurements were not supplied.

The maintainer reported successful M5 manual testing, accepted M5 and
approved M6. Individual measurements, test outcomes and server-dependent
observations were not supplied.

The maintainer reported successful M6 manual testing, accepted M6 and
approved M7. Individual captures, protocol outcomes and server-dependent
observations were not supplied.

The maintainer reported successful M7 manual testing, accepted M7 and
approved M8. Individual case results, crash boundaries, platform results
and measurements were not supplied.

The maintainer reported successful M8 manual testing and accepted M8.
Individual test results, platform observations and performance measurements
were not supplied. The Unix cleanup blocker remains open.
