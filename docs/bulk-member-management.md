# Bulk member and subscriber removal

Open **Members** or **Subscribers** for a basic group, supergroup, forum
supergroup, or broadcast channel. Choose **Member Actions → Select
Members**. The existing **Filter Members** entry opens the same participant
controller with its Regular Members, Bots or Deleted Accounts filter.
These categories came from `511ef676e9` and use the same participant
models. Changing a category clears the text query and preserves selection.

Use the built-in participant search for names and usernames. Basic groups
search their loaded participant list with case-insensitive word-prefix
matching. Channels and supergroups also use Telegram's native paginated
participant search. A leading @ is accepted. Scope follows what the
authenticated account can view. **Select Loaded Results** considers only
eligible rows currently in the result set, up to 100 per batch.
[Participant retrieval](https://core.telegram.org/method/channels.getParticipants)
· [Participant search](https://core.telegram.org/constructor/channelParticipantsSearch)

Selection stays in this list and is keyed by stable peer ID. It survives
search, category changes and pagination. The title shows how many items
are hidden. Use **Review Selection** for the full list and **Clear
Selection** or **Exit Selection Mode** to reset it. Selecting a row or
using the native keyboard activation selects an eligible participant.
Owner, self, other admins and already removed entries are excluded.
Hidden selected entries remain included in the confirmation count.

**Remove Selected** previews the affected names and shows the community,
eligible, excluded and hidden counts. The account must have the existing
per-target removal permission. Basic groups use their native membership
and inviter rules. Channels and supergroups require the participant
visibility and ban permission already enforced by the client. Each
selected target is rechecked through native group or participant data
immediately before the request. A community migration or permission
loss stops further removals. Telegram makes the final decision.
[Administrator and ban rights](https://core.telegram.org/api/rights)

Basic groups use the native `messages.deleteChatUser` call with zero
flags, so message history is retained. Channel and supergroup removal
uses the same `channels.editBanned` rights as native Remove. That
prevents rejoining until an authorized moderator unbans the participant.
The batch applies the returned updates through the session API and removes
the row after a confirmed success or authoritative absence.
[Basic group removal](https://core.telegram.org/method/messages.deleteChatUser)
· [Channel removal](https://core.telegram.org/method/channels.editBanned)

One batch per signed-in account may be active. Validation and removal
requests run sequentially, with a short client-side gap between targets.
Explicit Telegram flood delays block further bulk requests for that
account for the reported duration. The rejected target is counted as
failed and is never retried automatically. **Stop Remaining** prevents
new requests. A sent request can still succeed. A 30-second mutation
timeout or ambiguous error stops the batch, records the target as
uncertain, and refreshes the community. A new, separately confirmed
operation rechecks authoritative membership. Closing the list stops
continuation. An in-flight result still updates the original session
model. Batch intent and cooldown bookkeeping are session-local.
Telegram remains authoritative across restart.
[RPC error handling](https://core.telegram.org/api/errors)

The result dialog reports requested, removed, already absent, skipped,
failed, uncertain and stopped totals. Failed and unresolved selections
remain available for review in the current list. **Copy Summary** copies
only counts. No account secrets, user credentials, or operation logs are
written by this feature.
