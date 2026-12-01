# S4 updater trust persistence

## Finding and trust boundaries

T13 was revalidated at `dcc30368a71cb9873c33215d1766cb082bfdc3eb`. `AdoptManifest()` called a writer that logged failures and returned no result. `HeldManifest()` reconstructed trust from the embedded and profile files, so the next check could lose an observed revocation. V2 verification on the unpack worker also queued adoption while it continued staging. The protected installers independently reverified packages against embedded trust without seeing the profile’s newer policy. Linux writable installs could promote an unpacked tree after the signed package had been retired.

The build pins a product-specific public Ed25519 root and a root-signed embedded manifest. The release feed offers platform and channel candidates. The feed does not authorize a package. The canary metadata path and the V2 envelope can carry a root-signed manifest. The V2 verifier authenticates the manifest and checks the target, channel, version, and required signer groups against the applicable trust state. Signatures cover the envelope and payload hash before unpacking. The configured root is the product trust boundary. V2 has no independent product-ID field. NexaGram’s existing rejection of legacy packages, release discovery, public trust assets, and signing tools remain in place.

`Manifest::expires` is advisory in the existing protocol. The Packer reports it through its build-time watchdog, and the existing verifier test explicitly accepts otherwise valid packages with an expired aggregate manifest. Individual release-key expiry is enforced at verification. S4 preserves both behaviors. The existing serialized manifest, detached signature, signed V2 package, and profile snapshot encodings are unchanged.

## Durable adoption and staged packages

`UpdateTrust` distinguishes the current verified policy from the last confirmed store. At each fork trust boundary the process refreshes compatible durable evidence. A higher verified version remains authoritative in memory when a write fails or an older file is encountered. A different policy at the same version or a successor that omits a held revocation is refused. The process retains newly authenticated metadata even when the package carrying it fails release authorization. The guarded checked writer retries on a subsequent applicable update check, writes only the latest held policy, and rechecks the on-disk version under a nonblocking profile write lock. The stored format is still a 64-byte root signature followed by the signed JSON. The writer checks both write lengths and the `QSaveFile` commit and disables direct-write fallback. A failed write closes the update path that needs the new policy. Normal application use remains available. [Qt QSaveFile](https://doc.qt.io/qt-6/qsavefile.html) · [TUF trusted metadata reference](https://theupdateframework.github.io/specification/latest/#53-update-the-root-role)

- **Windows portable and macOS.** The signed package is retained until final preparation. Startup and preparation verify it against the current trust. Extraction checks the same durable policy again before marking the update ready. The platform updater continues to handle the existing installation and relaunch flow.
- **Linux writable.** The standalone fork’s staging retains the original V2 package. Readiness verifies it and installation preparation verifies it again before extraction. A fork stage without its signed package is discarded on restart. Packaging-managed update flows keep their existing handling.
- **Protected Windows and Linux.** The unprivileged preparation verifies the retained package and computes a digest over those exact bytes and the chosen root signature. The privileged entry point reopens the regular file through the existing bounded platform reader, loads the root-authenticated trust associated with the staging profile, checks the digest, and repeats full signature and eligibility checks before extraction. Changed package bytes, changed trust, and an unpersisted required manifest are refused. The digest binds the handoff and authenticating signatures authorize the content. Existing privilege and destination checks still apply.

## Storage failures and residual limits

- A short write or failed replacement leaves the prior committed snapshot intact. The live process holds the newer policy and refuses affected updates until verification can use durable trust. An existing unreadable or unauthentic snapshot fails closed when its presence can be established. Restore a verified snapshot from the same test profile and recheck. The live process keeps a storage fence if an unreadable snapshot simply disappears.
- A process killed before a successful write can restart with only the prior durable or embedded policy. A fresh process or profile cannot reconstruct a revocation when no authenticated copy reached disk and the feed has yet to deliver it again. Automatic failure handling attempts to clear staging, but a process kill or inaccessible filesystem can prevent cleanup. This is a profile trust store. It supplies no machine-wide history across deliberately different profiles and no absolute filesystem or power-loss durability guarantee. A local principal who can erase or replace all profile evidence is outside the recoverable persistence guarantee.
- The protected verifier snapshots the package and current profile policy at verification. Manual privileged invocations, concurrent changes after final authorization, and complete profile loss cannot establish a stronger revocation history than the available authenticated evidence. The full application, privilege handoff, real updater restart behavior, and Linux and macOS wiring require platform validation. Linux and macOS public distribution remain blocked under S1. All S2 and S3 application checks still apply.

## Standalone validation

Run these commands in the configured Windows checkout. The existing cache had `TDESKTOP_BUILD_UPDATE_TESTS=OFF`. Enabling only that option exposes the updater fixtures. After validation, set it back to `OFF` if it was originally disabled.

```powershell
cmake -S . -B out -DTDESKTOP_BUILD_UPDATE_TESTS=ON
cmake --build out --config Debug --target test_update_verify test_update_unpack test_updater_win test_persistent_file_sink test_bulk_member_policy
& .\out\Debug\test_update_verify.exe --s4-trust-only
& .\out\Debug\test_update_verify.exe
& .\out\Debug\test_update_unpack.exe
& .\out\Debug\test_updater_win.exe
$sink = '.\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe'
& $sink --s1-integrity-only
& $sink --m6-recovery-only
& $sink --m7-storage-only
& $sink --s2-requests-only
& $sink --s3-performance-only
& $sink
& .\out\test_bulk_member_policy\Debug\test_bulk_member_policy.exe
cmake -S . -B out -DTDESKTOP_BUILD_UPDATE_TESTS=OFF
```

The S4 fixture generates throwaway keys, signs test envelopes, and drives the same `UpdateTrust`, protected verification, and atomic writer used in production. It exercises write refusal, short writes, a discarded uncommitted write, Windows locked and read-only metadata, restoration, live refresh, rollback, key revocation, and changes between preflight and protected verification. The V2 suite adds existing signed channel, version, target, expiry, corruption, and signature cases. Unpacking uses synthetic archives. The Windows updater helper suite exercises file replacement and test-owned process handling; the elevated application entry point remains a manual integration check. The existing stale beta assertion disagreed with the shipped setting semantics, where a beta build defaults to beta and can opt out. The fixture now checks both setting values. The production eligibility rule remains unchanged.

| Windows x64 Debug run | Passed checks | Failed | Skipped fixtures | Process exit |
| --- | ---: | ---: | ---: | ---: |
| S4 trust | 52 | 0 | 0 | 0 |
| Full V2 verification | 109 | 0 | 0 | 0 |
| Update unpack, 56 cases | 494 | 0 | 0 | 0 |
| Windows updater helper | 108 | 0 | 0 | 0 |
| S1 integrity | 97 | 0 | 0 | 0 |
| M6 recovery | 159 | 0 | 0 | 0 |
| M7 storage | 122 | 0 | 0 | 0 |
| S2 requests | 253 | 0 | 0 | 0 |
| S3 performance policy | 35 | 0 | 0 | 0 |
| Full persistent-file-sink | 1,821 | 0 | 1 | 0 |
| Bulk member policy | 21 | 0 | 0 | 0 |

The five standalone targets built with exit `0`. The existing full persistent-file-sink fixture skipped a Windows directory symlink with error `1314`. Focused runs overlap their full suites. The S3 timing benchmark was left unchanged and its previous evidence remains applicable. Full application compilation and runtime validation are pending maintainer verification.

## Maintainer acceptance checklist

Use an offline disposable VM and profiles with synthetic trust provisioned in the test build. Keep fixture manifests, feed, packages, and installed executables separate from production. Record the starting and ending manifest versions, staging state, install outcome, and executable hashes. Use the existing signed-update workflow for the test build. [Release tooling](../Telegram/build/updates.md)

| Scenario | Expected result |
| --- | --- |
| Download and install on Windows portable with a higher root-signed policy and a qualifying V2 package. Restart once before installing. | The new snapshot survives restart, the signed package is reverified and the eligible update installs. The profile remains usable. |
| Stage a package under policy A and present policy B revoking its signer. Repeat with policy B embedded in a package signed by the revoked key. | The old stage is refused and policy B remains effective. A compatible higher package signed by an authorized key succeeds after persistence. |
| Deny `tdata/update-manifest` replacement or hold it open without delete sharing. Repeat with a held `update-manifest.lock` and restore access afterward. | The older snapshot survives, new trust stays in memory, and updates requiring it fail closed. A later check can commit the signed successor. |
| Restore an older valid file, corrupt a copy, then restore the correct signed snapshot while the app is running. | Memory does not roll back. Corrupt evidence blocks updating. A compatible restored snapshot or successful checked write restores eligibility. |
| Interrupt the application before persistence, then restart once with only prior evidence and once with the signed successor available. | The new process can enforce only verified evidence it can obtain. Restoring or redelivering the successor reinstates the revocation. No physical power-loss guarantee is inferred. |
| Repeat with a protected Windows installation in the VM. Swap the package or trust snapshot after confirmation but before the privileged process reads it. | The elevated process rejects changed bytes before extraction. A fresh matching pair can install. UAC denial and helper failure leave the current app usable. |
| Check stable, beta opt-in and opt-out, invalid root, wrong target, expired signing key, equal version, and legacy format. | Existing eligibility decisions and rejection behavior remain. The manifest expiry watchdog still reports aggregate expiration. |
| Check Linux writable/protected and macOS preparation in separate test environments if those builds are being considered. | The native installer validates the retained package and rejects a revoked stage. Record platform-specific outcomes and preserve the S1 distribution gates. |
