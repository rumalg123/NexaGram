# test_download_diagnostics

[Harness guide](../../README.md) · [Helper index](README.md)

The [source contract](../../test_download_diagnostics.h) is used by the
download manager, native transfer classes, MTProto callback handling and
the app shutdown path. The hooks observe the main-thread lifecycle.
Diagnostic state lives in the helper. The hooks do not change product data.
Use fixed event and category literals and numeric observations. Pointers,
document IDs and job UUIDs map to sequential aliases within one process.

In a Debug build set `TDESKTOP_DOWNLOAD_DIAGNOSTICS=1` before launch.
The harness scenario runner is optional and unnecessary for this capture.
The writer starts while tracking the first account, observes the native
app-config producer, and flushes a bounded separate log. Clean app destruction
closes the capture. Compare the trace with timing in a run without the flag
when investigating observer overhead.

The [event reference](../../../../../docs/advanced-download-manager-m1-diagnostics.md)
defines the meaning and boundaries of each reading. Use the
[maintainer’s Windows procedure](../../../../../docs/advanced-download-manager-manual-validation.md)
for activation, verification, and cleanup. The maintainer tested and accepted
M1. Individual results and captures were not supplied.
