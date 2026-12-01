# S5 native UI styling

## Baselines and scope

S5 starts from the conditionally accepted S4 commit `5cd839d1738429b6e6f6d4af22d9d28c8725ed88`. The local Telegram Desktop reference is `upstream/dev` at `c73cc479c9fb6cb5ac2102933aebb97f5561af50`. The local 64Gram comparison is `64gram/dev` at `71d935bcedec83d6b6eacc2bd8be2216805219ca`. For the status UI, the relevant historical fork state is `142998eaad9006de363e16ee9974b87be5008429`, the parent of the first local status-filter commit. The toolbar and badges arrived in `bb191a2d09`. Comparing those changes separately from upstream merges distinguishes the fork controls from Telegram’s folder tabs, row badges, and native search. The inherited issues remain on their separate register.

S5 uses the generated style definitions and the checked-out native palette. Use the application’s scaled style metrics and native text layout in device-independent coordinates. [Telegram Desktop repository guidance](https://github.com/telegramdesktop/tdesktop/blob/dev/AGENTS.md) · [Qt high DPI](https://doc.qt.io/qt-6/highdpi.html) · [Qt font metrics](https://doc.qt.io/qt-6/qfontmetrics.html)

## UI inventory

The locations below are under `Telegram/SourceFiles`. The inventory records how each fork interface inherits typography, painting, and interaction from its native component. The visual inspection column records source evidence and pending runtime work.

| NexaGram surface | Source and native rendering | Source assessment |
| --- | --- | --- |
| Chat-status toolbar and main-menu shortcuts | `dialogs/dialogs_widget.cpp` hosts `ChatStatusToolbar`; `window/window_main_menu.cpp` opens the local queries through native icon rows. The toolbar now uses `RoundButton`, `FlatLabel`, `style_dialogs_widget`, and dialog palette roles. Child widgets own their text and state, and lifetime-bound language and palette subscriptions refresh open views. | U01 reproduced in source. The old fixed 58 px toolbar, Qt stylesheet, fixed padding, and English labels are replaced. The existing button order, count sources, account binding, and search actions stay in place. |
| Chat-status badges | `dialogs/dialogs_inner_widget.cpp` paints a narrow text overlay after the standard row, through `Ui::UnreadBadgeStyle` and `Ui::PaintUnreadBadge`. It uses `dialogsUnreadFont`, the muted unread palette, and the avatar rectangle from the actual row style. The overlay is painted outside the row raster cache. | U02 reproduced in source. The old 9 px bold font, fixed size, fixed RGB fill, and white pen are replaced. Native unread, mute, and verification decorations retain their own drawing paths. |
| Downloads navigation, management toolbar, counters and filters | `info/downloads/info_downloads_widget.cpp` contains `ManagementBar` in the native Info panel. `info/info.style` supplies the title, secondary label, light action button, and spacing. The strip uses native active and inactive progress colors. The account scope, three-action row, settings row, and S3 change guards are retained. | Identical body typography for scope and statistics, 18 px table buttons used as toolbar actions, and an unrelated divider role used as progress track were corrected. Header wrapping, dense counts, and narrow control overflow remain S6. |
| Downloads search, sorting, filtering, and rows | `info/downloads/info_downloads_provider.cpp`, `info_downloads_inner_widget.cpp`, `info/media/info_media_list_widget.cpp`, and `overview/overview_layout.cpp`. The Info search field and media list supply native inputs, selection, scrollbars and file layout. `Overview::Layout::Document` uses `st::overviewFileLayout` for filename, secondary text, icons, radial progress, and drag affordances. | Progress status, priority, and account data already use the native file row. No isolated palette or font defect warranted changing row painting. Duplicated percentages and clipped status and filenames remain S6. Keyboard reorder remains S7. |
| Download queue actions, Save As, and cancellation | `info/downloads/info_downloads_actions.cpp`, `info_downloads_widget.cpp`, `info/media/info_media_list_widget.cpp`, `window/window_peer_menu.cpp`, and `media/view/media_view_overlay_widget.cpp` surface native `PopupMenu`, `MakeConfirmBox`, `attentionBoxButton`, existing menu icons, and file-pickers. `ui/controls/download_bar.cpp` retains the native progress strip and style metrics. | Existing native foreground, icon sizes and destructive confirmation retained. Queue labels and action semantics stay in place. Layout and long values remain S6. |
| Downloads and resumable Advanced settings | `settings/sections/settings_advanced.cpp` owns `BuildResumableDownloadsSection()` and `BuildManagedDownloadsSection()`. `SectionBuilder`, `settingsButtonNoIcon`, divider text, `SingleChoiceBox`, native switches and input fields provide fonts, line heights, palette, and dimensions. Bandwidth dialogs use the same input and validation styles. | Native settings styling already present. Field and unit expansion remain S6. |
| Smart Select menu, filename and regex dialogs, range dialog, progress, and results | `history/history_smart_selection_box.cpp`, `history_smart_selection_box.h`, `history/history_inner_widget.cpp`, `history/view/history_view_list_widget.cpp`, and `history/view/history_view_context_menu.cpp`. Uses native `PopupMenu`, `menuIconSelect`, `GenericBox`, `factcheckField`, `boxLabel`, standard buttons and `Ui::Toast`, with box-owned callbacks. | Existing controls already inherit Telegram fonts and palette. Long input, progress, and translation expansion remain S6. Fine-grained selection and focus interactions remain S7. |
| Keep Selection After Forward, Forward as Copy, and caption controls | `history/history_inner_widget.cpp`, `history/view/history_view_context_menu.cpp`, `window/window_peer_menu.cpp`, `boxes/share_box.cpp`, and `ui/chat/forward_options_box.cpp`. Uses native context and forwarding menus, share dialog, choice rows, native text and action icons. | No independent style layer found. Menu scans and interaction parity remain S7. |
| Member filters, selection, review, progress, and results | `boxes/peers/edit_participants_box.cpp` and `boxes/peer_list_box.cpp`. The single and bulk paths share native peer rows, checkbox rendering, search, popup menus, `GenericBox` and `MakeInformBox`. Text and selection are tied to the participant controller and peer-list lifetimes. | The destructive popup entry and confirmation used neutral styles. They now use the native attention menu icon, attention foreground and `attentionBoxButton`. Permission, confirmation and Stop Remaining paths stay in place. Progress feedback polish remains S7. |
| NexaGram update controls and restart/failure dialogs | `settings/sections/settings_advanced.cpp`, `dialogs/dialogs_widget.cpp`, `core/crash_report_window.cpp`, and `core/update_checker.cpp`. Normal and restart controls use native settings rows, dialogs update button, toast/box styles and updater labels. | UI reviewed at source level. S4 still owns updater behavior and installation validation. |
| Branding, About, and onboarding | `boxes/about_box.cpp`, `intro/intro_start.cpp`, `window/window_main_menu.cpp`, `window/main_window.cpp`, and application/icon resources. NexaGram name, links, and identity sit in the existing native layers, title, menu and tray surfaces. | Product naming and branded assets retained. Existing app styles own geometry and text. |
| Other NexaGram behavior changes on native surfaces | `dialogs/dialogs_row.cpp`, `data/data_chat_filters.cpp`, `window/window_filters_menu.cpp` and `window/window_session_controller.cpp` honor Hide Stories and Hide All Chats. `window/window_peer_menu.cpp` and `info/profile/info_profile_top_bar.cpp` cover View Profile and opening visible stories. `history/view/history_view_top_bar_widget.cpp`, `history/view/media/history_view_photo.cpp`, `media/view/media_view_overlay_widget.cpp`, `ui/controls/compose_ai_button_factory.cpp`, and `ui/chat/message_sending_animation_controller.cpp` retain the existing status header, media buttons, AI Tools visibility, and send animation. | These deltas alter visibility, routing, or state on native-painted controls. Existing styles, icons, and lifetimes remain the reference. The inherited Enhanced settings and profile/media/call controls remain deferred. |
| Profile photo and clipboard additions adjacent to the earlier participant changes | `boxes/peers/edit_peer_info_box.cpp`, `editor/photo_editor_layer_widget.cpp`, `editor/video/video_editor_layer.cpp`, `info/profile/info_profile_top_bar.cpp`, and `ui/controls/userpic_button.cpp`. Existing photo/editor and profile control styles own layout, buttons and icons. | Covered by the inherited/profile compatibility boundary. No confirmed S5 styling correction in these paths. |

## Implementation and source checks

- The toolbar uses `dialogsStatusToolbarMargin`, `dialogsStatusToolbarGap`, `dialogsStatusButtonMinWidth`, `dialogsStatusButton`, and `dialogsStatusSummary` in `dialogs_widget.style`. Generated button geometry provides a 28 px pill and 12 px semibold text at base scale. Selected and focused states use the existing action palette and focus outline. The buttons expose native keyboard activation and checked accessibility state. At narrower widths the four buttons stay reachable in two rows. Full translated labels and summary remain available by tooltip. The scroll view uses the toolbar’s calculated height.
- The row overlay uses the existing unread badge font, size, width measurement, text painting and cache invalidation. `dialogsStatusBadgeInset` is a generated avatar inset. The label fits the avatar bounds and is mirrored by the native RTL rectangle transform. It sits away from the trailing unread counter and the lower avatar corner badges. Classification order is unchanged. The compact status labels are dedicated translation keys.
- `infoDownloadsScope`, `infoDownloadsSummary`, `infoDownloadsAction` and `infoDownloadsToolbarSkip` are in `info.style`. The header uses primary and secondary text styles, 24 px native light buttons, and existing progress palette roles. Palette changes repaint the presentation while existing progress paths remain coalesced. The bulk removal menu and confirm button reuse the native remove icon and attention styles.
- All three edited `.style` files are already registered in `Telegram/cmake/td_ui.cmake`. The checked-out `ui/colors.palette` contains the reused roles. S5 adds no palette entries, font resources, icons, or build rules. The existing language file provides English fallbacks, plural count forms, compact badge labels, and localized main-menu actions. Query tokens and underlying status identifiers are preserved.

## Standalone validation

Run from the configured Windows checkout. The code generators can write to an isolated directory under `out` for a lightweight source check. The main application build generates its normal headers through the existing build wiring.

```powershell
$telegram = (Resolve-Path Telegram).Path
$src = (Resolve-Path Telegram/SourceFiles).Path
$validation = Join-Path (Resolve-Path out).Path ('s5-style-validation/' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path "$validation/styles", "$validation/lang" | Out-Null
& .\out\Telegram\codegen\codegen\style\Debug\codegen_style.exe "-I$src" "-I$telegram/lib_ui" "-I$telegram/Resources" "-o$validation/styles" "-t$validation/styles/s5" "-w$telegram" "$src/dialogs/dialogs.style" "$src/dialogs/dialogs_widget.style" "$src/info/info.style"
& .\out\Telegram\codegen\codegen\lang\Debug\codegen_lang.exe "-o$validation/lang" "$telegram/Resources/langs/lang.strings"
cmake --build out --config Debug --target test_persistent_file_sink test_bulk_member_policy
$sink = '.\out\test_persistent_file_sink\Debug\test_persistent_file_sink.exe'
& $sink --s1-integrity-only
& $sink --m6-recovery-only
& $sink --m7-storage-only
& $sink --s2-requests-only
& $sink --s3-performance-only
& $sink
& .\out\test_bulk_member_policy\Debug\test_bulk_member_policy.exe
```

| Windows x64 Debug run | Passed checks | Failed | Skipped fixtures | Process exit |
| --- | ---: | ---: | ---: | ---: |
| S1 integrity | 97 | 0 | 0 | 0 |
| M6 recovery | 159 | 0 | 0 | 0 |
| M7 storage | 122 | 0 | 0 | 0 |
| S2 requests | 253 | 0 | 0 | 0 |
| S3 performance policy | 35 | 0 | 0 | 0 |
| Full persistent-file-sink | 1,821 | 0 | 1 | 0 |
| Bulk member policy | 21 | 0 | 0 | 0 |

The two standalone targets built with exit `0`. The full persistent-file-sink suite skipped the existing Windows directory-symlink fixture with error `1314`. The focused runs overlap the full suite. Both generators exited `0`. The generated outputs contained 10 new style symbols and all 13 referenced language keys, including the pluralized keys. The source check resolved the native palette roles and exercised 35 width calculations around the one-row/two-row boundary at the five requested scales. It verified positive button widths and non-overlapping bounds for the sampled sizes. Updater verification and installation code was outside S5, so its standalone suites were not rerun. Rendered layout, theme contrast, focus traversal, clipping, and actual scaling need the full application.

## Maintainer visual acceptance checklist

Use an isolated account with representative chats, a populated download queue, and a test group. For each changed surface, capture light, dark or Night, and one imported theme. Switch live between themes with the surface open and capture the before and after state. Record OS DPI and Telegram interface scale separately. Check 100%, 125%, 150%, 175%, and 200% where available. Capture a normal-width layout, the minimum supported width, keyboard focus, and selected or disabled states as applicable. Record representative translated and RTL cases. No screenshots or rendered runtime results were produced during S5.

| Open | Compare and verify | Evidence to capture |
| --- | --- | --- |
| Main chat list and main menu | Compare button text and states with native list actions and folder controls. Verify hover, pressed, checked, focus and keyboard activation with Tab, Space and Enter. Try all four filters, a typed query, archive and contacts counts, the three menu shortcuts, and switching accounts. Navigate into a folder, forum, community and child list. Resize across the one-row/two-row breakpoint and confirm all four buttons stay reachable. | Wide and narrow toolbar with visible checked/focused states, matching menu labels, and before/after live theme switch. |
| Chat rows in the normal list and filtered results | Compare the status pill with the native muted unread badge. Check an inactive, hovered, current, and rapidly scrolled row. Verify avatar alignment, compact text, and separation from unread counts, mute, verification, story rings and lower-corner decorations. | All three badge texts, one row with other decorations, one post-switch frame, and one high-scale or RTL case. |
| Downloads from the Info panel or Settings → Advanced | Compare the scope heading, secondary statistics, and action buttons with native Info controls. Verify disabled Pause/Resume with empty and populated queues, hover/pressed/selected actions, tooltips, and progress movement. Change theme while transfers are active and compare panel stability. | Empty, active, and selected Downloads states. Include the progress track and a narrow case to record S6 issues. |
| Test group Members → bulk actions → Remove Selected | Compare with Telegram’s destructive menu and confirmation buttons. Verify the icon, attention color, focus, confirmation text, and cancellation behavior. Check permission-restricted states and leave the operation unconfirmed if testing appearance only. | Popup action and confirmation, with private names redacted. |

S6 owns full-label access for compact badges, dense and expanded translations, long filenames and paths, duplicate percentage removal, Downloads row clipping, header control overflow, and comprehensive RTL and DPI validation. S7 owns the broader interaction work. S1 platform gates and all pending S2 through S4 integration checks remain in force.
