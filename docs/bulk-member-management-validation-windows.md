# Windows validation for bulk member removal

Use a disposable basic group, supergroup or forum supergroup, and
broadcast channel controlled by the maintainer. Use consenting test
accounts only. Do not induce flood limits. Mark server cases without
a natural trigger UNOBSERVED. Record build hash and outcomes separately
from the accepted Advanced Download Manager milestones.

From the configured Windows x64 tree, run manually:

```powershell
Set-Location D:\TBuild\tdesktop
cmake --build out --config Debug --target Telegram
cmake --build out --config Debug --target test_bulk_member_policy
& .\out\test_bulk_member_policy\Debug\test_bulk_member_policy.exe
```

The standalone fixtures use the production query and queue policy with
controlled replies. They cover ID deduplication, the cap, one active
target, stale/duplicate callbacks, flood duration, definite failure,
stopped and uncertain outcomes, and permission loss. The scenarios
below check UI, real permissions and authoritative reconciliation.
Every row starts at **NOT RUN**.

| Scenario | Procedure and acceptance |
| --- | --- |
| Basic group | Sign in as owner, as a member who invited a consenting account, and as an unrelated ordinary member. Select eligible members and confirm. Only the native targets are removable. Existing messages stay. |
| Supergroup and forum | Try as owner, admin with ban rights and admin without them. Search and select an ordinary member, bot, owner, self and administrator. Only eligible ordinary participants can be selected. Revoke the acting admin's rights while processing and confirm further requests stop. |
| Broadcast | Repeat in Subscribers with the same rights matrix. Verify native removal prevents the test subscriber from rejoining until manually unbanned. Keep existing messages. |
| Search and filters | Use first and last names, a full name, mixed case, a partial word and @username. Include duplicate display names. Switch categories and load more pages. Select Loaded Results must not add unseen pages. Compare the hidden count and review list with the selected identities. |
| Confirmation | Open confirmation, inspect community name, eligible/excluded/hidden counts and preview, then cancel. Verify zero removals. Repeat and confirm once. Try a second Member Actions box from the same account during the batch. |
| Reconciliation | Have a selected account leave before dispatch. Promote another selected account before its turn. Compare membership, admin status and outcome counters. Reopen member and banned lists. |
| Stop and closures | Stop with a request in flight. Check that pending selections are not dispatched and the current request may settle. Repeat and close the list, switch communities or accounts, and log out a test account. Selection must never follow the new community. |
| Wait and uncertainty | If Telegram returns a natural wait, compare the countdown and absence of further requests before the reported deadline. Stop during the wait. To test uncertainty, disconnect the test client during a confirmed operation and leave it disconnected past the watchdog. Check that no new targets are tried and recheck membership before another confirmed operation. |
| Presentation | Use Enter and ordinary keyboard navigation, then repeat with dark mode, high DPI and narrow width. Confirm state, membership effects and summary remain readable. Copy the summary and check that it contains only counts. |

After each case restore rights, unban or re-add consenting accounts as
appropriate, and verify the original message history. Remove only
disposable test profiles and communities you created.
