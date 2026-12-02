![NexaGram](docs/assets/nexagram-horizontal-color.svg)

# Features

## Downloads

- Pause, resume, retry, or cancel eligible Telegram file saves. Downloads can recover verified progress after a restart or interruption.
- Direct MTProto files and streaming-backed videos and audio use the same Downloads panel. Playback can continue while a file download is paused or cancelled.
- Enable Advanced Download Manager to add eligible files individually or in bulk to a persistent queue with no fixed pending-file cap. Review the selected size and estimated storage impact before adding a batch.
- Use Automatic or Manual queue mode, hold or release jobs, change priority, and reorder eligible jobs within the same priority group using the drag handle, keyboard, or row menu.
- Set a maximum of up to eight managed slots across all accounts, plus global and per-file speed limits. A file can wait for data center capacity even when app-wide slots are free. [How download slots work](docs/resumable-downloads.md#download-slots-and-data-center-capacity)
- Use Pause All, Resume All, and selected actions for the current account. Search by filename, filter by status, and check batch totals, files remaining, or a row's full filename, destination, and status.
- Configure automatic startup resume, the free-space reserve, individual cancellation confirmation, and the pending indicator in Advanced. [Read the download guide](docs/resumable-downloads.md)

## Message selection and forwarding

- Use smart selection and regex filters to select messages by filename or file type.
- Forward as a copy without attribution, forward to multiple chats, or send to Saved Messages. Choose to keep the selection after forwarding.
- Use **Alt+F** or **Alt+C** for quick forwarding and copying. Ctrl-click enables the quick-forward shortcut in supported menus.
- Show message IDs, service message times, and timestamps with seconds. Search messages from a member or repeat a message in the current group.

## Chat list and profiles

- Filter deleted accounts and unavailable or restricted chats. Use the chat status toolbar, badges, and counts to see which chats match.
- Hide stories, messages from blocked users, or the All Chats folder. Mark all chats as read, disable global search, or rearrange filters by dragging them.
- View chat IDs, restriction reasons, admin titles, bot privacy status, and online counts. Jump to a linked discussion or channel from group information.
- Choose whether to share your phone number when adding a contact. Open supported user, chat, and message links from profiles and messages.

## Group administration and messaging

- Open Recent Actions and administrator lists from the chat header. Ban from Recent Actions or Join Requests and access additional chat permission controls.
- Create or convert to a supergroup, see migration messages, and open linked discussions.
- See a sender's message count when deleting a message. Customize deletion defaults, the scheduled-message button, cloud drafts, and pinned-message behavior.

## Media, calls, and preferences

- Adjust native upload and download boost settings within Telegram's transport limits.
- Configure voice chat bitrate, radio mode, auto-unmute, and always-on-top voice chat. Choose whether closing the one-to-one call window hides the panel.
- Show member avatars in groups, configure the recent sticker limit, and view sticker pack owner information. The fork also carries sticker, reaction, and message context-menu improvements.
- Send and view locations, use screenshot privacy mode, show uncolored quotes, disable Premium animations, manage saved proxies, and optionally skip link warnings.
- Use up to ten accounts where supported by the client and account configuration.

NexaGram includes inherited features from [64Gram](https://github.com/TDesktop-x64/tdesktop) and [Kotatogram](https://github.com/kotatogram/kotatogram-desktop).
