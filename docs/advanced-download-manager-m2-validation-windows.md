# NexaGram M2 validation on Windows

The maintainer reported successful M2 manual testing and accepted M2.
Individual results and diagnostic measurements were not supplied. The
maintainer owns the commands and manual checks below.

## Build and run the standalone suite

Use an x64 Visual Studio developer PowerShell matching the configured
generator in `out/CMakeCache.txt`. Run from the M2 checkout.

```powershell
$root = 'D:\TBuild\tdesktop'
Set-Location $root
cmake --build "$root\out" --config Debug --target Telegram
if ($LASTEXITCODE -ne 0) { throw 'NexaGram Debug build failed' }
cmake --build "$root\out" --config Debug --target test_persistent_file_sink
if ($LASTEXITCODE -ne 0) { throw 'Persistent file sink test build failed' }

& "$root\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe"
if ($LASTEXITCODE -ne 0) { throw 'Persistent file sink regression failed' }
```

Expected result is exit code 0 and `Persistent file sink tests passed.`
Use NTFS or another filesystem that supports the existing sparse-file
tests. M2 extends the same target. It checks V1–V3, deterministic defaults,
V4 and all metadata fields, malformed and wrong-account input, inventory
and byte bounds, queue order, invalid and conflicting bulk changes,
registry lock and replacement failure, staged-byte preservation, and
abrupt exits before and after registry publication. The former V3 layout
is exercised with a V4 appendix in the standalone suite. Use an actual M1
build for the separate downgrade check below.

## Prepare the isolated runtime fixture

Use disposable profiles and authorized accounts on Telegram's **Test
Server** for the supplied overlay. The [harness session gate](../Telegram/SourceFiles/test/docs/helpers/test_session_gate.md)
refuses an active Production session. From an existing lab account, Debug
**Add Account** has a right-click **Test Server** choice. Keep original
profiles and download directories outside the lab.

In a normal client launch, select the Test account, turn off automatic
downloads, and upload three distinct small files as documents to its
**Saved Messages**. Leave none downloading. In NexaGram settings under
**Messages**, the existing **Show Message ID** preference shows each ID
beside its timestamp after restart. Record those three IDs privately.
For the separate adoption profile, prepare one ordinary direct transfer,
wait for a checkpoint, pause it in Downloads, and quit. Use the existing
[resumable recovery guide](persistent-download-recovery-windows.md) for
the staged-file preparation and baseline checks.

```powershell
$exe = Join-Path $root 'out\Debug\NexaGram.exe'
$lab = Join-Path $env:LOCALAPPDATA 'NexaGram-M2-Validation'
$profile = Join-Path $lab 'profile'
$adoptionProfile = Join-Path $lab 'adoption-profile'
$dest = Join-Path $lab 'downloads'
$evidence = Join-Path $lab 'evidence'
New-Item -ItemType Directory -Force -Path $profile, $adoptionProfile, $dest, $evidence | Out-Null
New-Item -ItemType File -Path (Join-Path $dest 'occupied.bin') | Out-Null
$env:TDESKTOP_EXPERIMENTAL_RESUMABLE_DOWNLOADS = '1'
$env:TDESKTOP_EXPERIMENTAL_RESUME_ON_STARTUP = '0'
$env:TDESKTOP_DOWNLOAD_DIAGNOSTICS = '1'
$env:TDESKTOP_TEST_WATCHDOG = '180'
$env:TDESKTOP_M2_DEST = $dest
$env:TDESKTOP_M2_MSG_A = Read-Host 'First Saved Messages document ID'
$env:TDESKTOP_M2_MSG_B = Read-Host 'Second Saved Messages document ID'
$env:TDESKTOP_M2_MSG_C = Read-Host 'Third Saved Messages document ID'
```

The fixture calls production-only internal queue interfaces through a
disposable Debug overlay. The checked-in `test_scenario.cpp` stays a no-op.
Close the lab client first. Install the overlay for the Debug build, then
restore the source immediately after building. A later ordinary build
uses the restored no-op scenario.

```powershell
$slot = 'Telegram/SourceFiles/test/test_scenario.cpp'
git diff --quiet HEAD -- $slot
if ($LASTEXITCODE -ne 0) { throw 'The harness overlay slot is already edited' }
$slotPath = (Resolve-Path -LiteralPath $slot).Path
$slotBytes = [IO.File]::ReadAllBytes($slotPath)
try {
    Copy-Item -LiteralPath "$root\tools\advanced-download-manager-m2-scenario.cpp" -Destination $slotPath -Force
    cmake --build "$root\out" --config Debug --target Telegram
    if ($LASTEXITCODE -ne 0) { throw 'NexaGram M2 overlay build failed' }
} finally {
    [IO.File]::WriteAllBytes($slotPath, $slotBytes)
}

function Invoke-M2Scenario([string] $phase, [string] $workdir = $profile) {
    $env:TDESKTOP_M2_PHASE = $phase
    $env:TDESKTOP_TEST_EVIDENCE_DIR = Join-Path $evidence (
        $phase + '-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
    Start-Process -FilePath $exe -ArgumentList (
        '-many -noupdate -testagent -workdir "{0}"' -f $workdir) -Wait
    Get-Content -LiteralPath (Join-Path $env:TDESKTOP_TEST_EVIDENCE_DIR 'test_log.txt')
}

Invoke-M2Scenario 'seed'
Invoke-M2Scenario 'restore'
```

During `seed`, open the isolated Test account's Saved Messages and scroll
the three fixtures into the loaded chat history if the readiness stage
waits. The runner quits after testing. Require `SCENARIO_RESULT: PASS`.
Keep each phase's private evidence directory and the corresponding
`download-diagnostics-*.log` from its working directory. The capture
contains run-local aliases. Avoid sharing ordinary app logs or raw profile
files.

## Runtime cases

| Case | Steps and acceptance |
| --- | --- |
| Queue operations | `seed` verifies opt-in, single and bulk enqueue, destination and batch conflicts, Manual hold and release, priority, per-file rate, pause and reorder. All three destinations and their stage and sidecar paths remain absent. There must be no file payload requests attributable to seeding. |
| Restart and startup policy | `restore` expects the same order, hold, pause and speed cap. Run it with startup resume `0`, then set the override to `1` and repeat. Ready eligibility reflects the runtime latch. Neither run starts managed payloads. Keep startup resume off for the remaining cases. |
| Discovery and opt-out | After seeding and before cleanup, hash the closed account registry shown under a `pending-downloads` directory. Compare the hash after `restore`, then after two `disabled` runs. The second run starts with Advanced already disabled. Queue entries remain and Advanced mutations refuse. These runs should leave the registry bytes unchanged. |
| Failed encrypted write | With the seeded client stopped, hold its exact registry file with Windows read sharing only and run `blocked` using the snippet below. The file is readable and atomic replacement fails. The old rate and queue order stay in memory and on disk. |
| Account isolation | In a normal launch of the lab profile, activate a second authorized Test account and quit. Run `empty`. It sees an independent empty queue while the first account's registry retains the seeded entries. Switch to the first account in a normal launch before the next operation. |
| Paused legacy partial | On a separate prepared profile, record the original registry, part and sidecar hashes. Launch ordinarily with startup resume disabled and quit once Downloads shows the paused entry. Discovery leaves the hashes unchanged. Then run `Invoke-M2Scenario 'adopt' $adoptionProfile`. Expect one V4 paused record with the same UUID, key, destination, stage identity, and alternate-source fields. Compare the part and sidecar hashes again and verify no managed source lookup or payload start. |
| Legacy regression | On a profile with ordinary interrupted and paused jobs, exercise the existing Download and Resume actions with Advanced disabled, including restart with startup resume both off and on. Verify a paused file waits and an eligible interrupted file can recover with the correct final hash. Exercise finalization/cancellation and alternate source recovery using the existing guide where the fixtures apply. |
| Downgrade and return | Use a stopped disposable copy of the seeded profile with an archived validated M1 executable. Keep the account and destination data together and startup resume off. Expect M1 to report invalid/unsupported pending storage and preserve the V4 byte hash. Close M1, return to M2 and run `restore` on the copy. The three rows and metadata must return. |
| Cancellation before staging | Run `cleanup` on the original seeded account. It records cancellation through the existing worker and waits for tombstone retirement. Confirm all destinations and deferred artifacts remain absent. The serialized envelope stays V4. Unknown artifacts must survive; the deterministic standalone case covers that path. |

Before adding a second account, the single seeded registry can be selected
for the write-failure check without exposing its name in a report.

```powershell
$candidates = @(Get-ChildItem -LiteralPath $profile -Recurse -Filter '*.bin' |
    Where-Object { $_.Directory.Name -eq 'pending-downloads' })
if ($candidates.Count -ne 1) { throw 'Select the exact isolated seeded registry' }
$registry = $candidates[0].FullName
$oldHash = (Get-FileHash -LiteralPath $registry).Hash
$handle = [IO.File]::Open($registry, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
try {
    Invoke-M2Scenario 'blocked'
} finally {
    $handle.Dispose()
}
if ((Get-FileHash -LiteralPath $registry).Hash -ne $oldHash) {
    throw 'A refused registry write changed the previous snapshot'
}
```

Use the standalone registry lock test to verify refusal by a second writer.
The `blocked` phase tests a different failure after reading and acquiring
the registry lock, at atomic publication. The standalone child cases are
the deterministic crash checks and the active client need not be killed
for them. If a case lacks a suitable fixture or old executable, identify
the missing evidence in the result.

## Gate for M3

Supply the two Debug build results, standalone suite result, and the
runtime fixture outcomes. Confirm opt-in, deferred jobs with no artifacts
or payload starts, persistence across restart, atomic refusal preserving
the previous snapshot, and legacy staged-byte preservation. Confirm the
account-isolation and downgrade cases or resolve their missing evidence
with the maintainer. An explicit maintainer approval is required before
committing M2 or starting M3.
