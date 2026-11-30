# Advanced Download Manager integration and rollback

These commands are for the approved integration window. M8 review does
not change `dev`, publish work, create a tag or package a release.

## Verify and integrate

1. Finish the Windows [acceptance matrix](advanced-download-manager-m8-validation-windows.md)
   and [performance evaluation](advanced-download-manager-performance-validation.md).
   Resolve any release blocker within the intended platform scope. Obtain
   separate approval to commit M8 and record its full accepted hash.
   Verify the M1–M7 chain against the [audit inventory](advanced-download-manager-m8-final-audit.md).
   Ensure both worktrees are clean and that artifacts, private evidence and
   submodule changes are absent.
2. Review ancestry and inspect both sides using the accepted commit in
   place of the placeholder below. The audit found `dev` at the original
   baseline and M7 seven commits ahead. Verify again at integration time.

   ```powershell
   $candidate = '<validated M8 commit>'
   git rev-parse dev
   git merge-base --is-ancestor 5eca7c7b7cb94e82a67b82e5903b6bd193015f4f $candidate
   git log --left-right --oneline "dev...${candidate}"
   git diff --stat "dev...${candidate}"
   git diff --check "dev...${candidate}"
   git status --short --branch
   ```

3. Before the approved integration, record the exact pre-integration
   `dev` hash and create a local backup reference without rewriting
   history. Select a fresh backup name. Preserve any unrelated local
   work in its existing checkout.

   ```powershell
   git rev-parse dev
   git branch backup/nexagram-dev-before-adm dev
   git switch dev
   git merge-base --is-ancestor dev $candidate
   ```

4. If `dev` is an ancestor, use `git merge --ff-only $candidate`.
   If both sides have commits, review their changes separately, then use
   an approved reviewed merge on an integration branch starting at
   `dev`. Resolve conflicts against validated behavior and upstream
   contracts, preserving unrelated `dev` changes. Avoid an automatic
   rebase or cherry-pick. Review the final integration diff and milestone
   ancestry again before moving `dev`. If the candidate is already an
   ancestor, confirm the existing integration and skip a redundant merge.
5. Rebuild Debug and Release on the integrated tree. Rerun the full
   standalone suite, relevant focused selectors, and the integrated
   release-candidate acceptance check. Record the exact integrated hash
   and artifacts. Review any mismatch against the validated branch and
   the integration diff. Stop distribution if any release gate fails.
6. Push only after explicit authorization. Packaging, signing and
   release publication each require separate maintainer authorization.
   Keep release versions, updater settings and production signing material
   outside this milestone.

## Profile backup and rollback

Before upgrade, close the client and verify its exact test or production
process stopped. Securely copy the entire account profile including
encrypted settings and download registry. Separately capture the linked
destination trees including hidden stage and checkpoint files and
independent volumes. Record each original destination path and volume.
Keep verified outputs and a known compatible NexaGram binary. Use
filesystem snapshots where available, keeping the profile and destinations
from the same stopped state. Verify copies and hashes in private.

For a failed rollout, first stop new managed admissions and close the
client. Preserve the **current** stopped profile and all destination
artifacts before restoring anything. Prefer returning to the last
compatible build that understands V4 and keeping the current data
together. An older binary may refuse V4. To use one, restore a matching
pre-upgrade profile and destination snapshot together in an isolated
copy, then verify job identity, progress and completed files before use.
Avoid mixing a registry from one snapshot with partials from another,
editing encrypted registry bytes, or deleting files to make an older
binary accept the profile. Keep any downloads completed after the backup
separately when recovering the older snapshot.

For an unidentified stage, keep the client closed and preserve an offline
copy of the profile and the exact affected destination files. Inspect
their origin. If the old job has no persisted identity, create a new save
at a different verified destination once the queue permits it. Leave
ambiguous artifacts untouched. Storage loss on a volume that is no longer
available requires restoring the original volume or resolving it manually.

If source rollback is needed, freeze publishing and retain the integrated
hash and backup reference. Create a separate review branch from the
backup or prepare an explicitly reviewed revert atop the integrated
history. Rerun applicable checks and preserve unrelated history. Never
force-update a published branch as part of the normal rollback.
