/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "history/view/media/history_view_save_document_action.h"

#include "base/call_delayed.h"
#include "data/data_document.h"
#include "core/application.h"
#include "core/core_download_settings.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "data/data_download_manager.h"
#include "main/main_session.h"
#include "info/downloads/info_downloads_status.h"
#include "info/downloads/info_downloads_actions.h"
#include "info/downloads/info_downloads_widget.h"
#include "info/info_memento.h"
#include "data/data_file_click_handler.h"
#include "data/data_file_origin.h"
#include "data/data_peer.h"
#include "data/data_saved_music.h"
#include "data/data_session.h"
#include "history/view/history_view_context_menu.h"
#include "history/view/history_view_list_widget.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "ui/toast/toast.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/menu/menu_add_action_callback_factory.h"
#include "ui/widgets/menu/menu_multiline_action.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"

#include "styles/style_chat.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

namespace HistoryView {

void AddDownloadPauseResumeAction(
		const Ui::Menu::MenuCallback &addAction,
		not_null<DocumentData*> document) {
	const auto id = Storage::PendingDownloadId{
		document->session().uniqueId(),
		document->persistentDownloadId(),
	};
	const auto view = Core::App().downloadManager().pendingView(id);
	if (!view || (!view->canPause && !view->canResume)) {
		return;
	}
	const auto action = view->canPause
		? Storage::DownloadAction::Pause
		: Storage::DownloadAction::Resume;
	addAction(Info::Downloads::ActionText(action,
		view->transfer.status), [=] {
		Core::App().downloadManager().actOnPending(id, action);
	}, &st::menuIconDownload);
}

void AddSaveDocumentAction(
		const Ui::Menu::MenuCallback &addAction,
		not_null<HistoryItem*> item,
		not_null<DocumentData*> document,
		not_null<Window::SessionController*> controller) {
	const auto contextId = item->fullId();
	const auto existing = Core::App().downloadManager().managedDownloadFor(
		controller->session().uniqueId(), document->id);
	const auto enabled = Core::App().downloadSettings().advancedQueueMode()
		&& Core::App().settings().downloadPath() != FileDialog::Tmp();
	if (!item->forbidsSaving() && ((!existing.job.isNull())
		|| (enabled && document->persistentSourceAllowed(contextId)))) {
		addAction(Ui::Menu::MenuCallback::Args{
			.text = tr::lng_downloads_advanced(tr::now),
			.handler = nullptr,
			.icon = &st::menuIconDownload,
			.fillSubmenu = [=](not_null<Ui::PopupMenu*> menu) {
				if (!existing.job.isNull()) {
					Info::Downloads::AddManagedDownloadActions(
						Ui::Menu::CreateAddActionCallback(menu), controller, existing);
				} else {
					const auto save = [&](QString text, Data::ManagedSave intent) {
						menu->addAction(text, crl::guard(controller.get(), [=] {
							DocumentSaveClickHandler::SaveAndTrack(contextId, document,
								DocumentSaveClickHandler::Mode::ToFile, nullptr, intent);
						}), &st::menuIconDownload);
					};
					save(tr::lng_downloads_add_queue(tr::now), Data::ManagedSave::Queue);
					save(tr::lng_downloads_now(tr::now), Data::ManagedSave::Now);
					save(tr::lng_downloads_high_download(tr::now), Data::ManagedSave::High);
				}
				menu->addAction(tr::lng_downloads_open_manager(tr::now), crl::guard(controller.get(), [=] {
					controller->showSection(Info::Downloads::Make(controller->session().user()));
				}), &st::menuIconDownload);
			},
			.submenuSt = &st::popupMenuWithIcons,
		});
	}
	const auto canSaveToSelf = !item->history()->peer->isSelf()
		&& (item->allowsForward() || item->isSavedMusicItem());
	const auto savedMusic = &document->owner().savedMusic();
	const auto show = controller->uiShow();
	const auto inProfile = savedMusic->has(document);
	const auto &ripple = st::defaultDropdownMenu.menu.ripple;
	const auto duration = ripple.hideDuration;
	const auto saveAs = base::fn_delayed(duration, controller, [=] {
		DocumentSaveClickHandler::SaveAndTrack(
			contextId,
			document,
			DocumentSaveClickHandler::Mode::ToNewFile);
	});
	if (!document->isMusicForProfile() || (!canSaveToSelf && inProfile)) {
		const auto text = document->isVideoFile()
			? tr::lng_context_save_video(tr::now)
			: document->isVoiceMessage()
			? tr::lng_context_save_audio(tr::now)
			: document->isAudioFile()
			? tr::lng_context_save_audio_file(tr::now)
			: document->sticker()
			? tr::lng_context_save_image(tr::now)
			: tr::lng_context_save_file(tr::now);
		addAction(text, saveAs, &st::menuIconDownload);
		return;
	}
	const auto fill = [&](not_null<Ui::PopupMenu*> menu) {
		if (!inProfile) {
			const auto saved = [=] {
				savedMusic->save(document, contextId);
				show->showToast({
					.text = { tr::lng_saved_music_added(tr::now) },
					.iconLottie = u"toast/save_to_music"_q,
					.iconLottieSize = st::toastLottieIconSize,
				});
			};
			menu->addAction(
				tr::lng_context_save_music_profile(tr::now),
				saved,
				&st::menuIconProfile);
		}
		if (canSaveToSelf) {
			menu->addAction(
				tr::lng_context_save_music_saved(tr::now),
				[=] { Window::ForwardToSelf(show, { { contextId } }); },
				&st::menuIconSavedMessages);
		}
		menu->addAction(
			tr::lng_context_save_music_folder(tr::now),
			saveAs,
			&st::menuIconDownload);

		menu->addSeparator(&st::expandedMenuSeparator);

		auto item = base::make_unique_q<Ui::Menu::MultilineAction>(
			menu->menu(),
			st::saveMusicInfoMenu,
			st::historyHasCustomEmoji,
			QPoint(
				st::saveMusicInfoMenu.itemPadding.left(),
				st::saveMusicInfoMenu.itemPadding.top()),
			TextWithEntities{ tr::lng_context_save_music_about(tr::now) });
		item->setAttribute(Qt::WA_TransparentForMouseEvents);

		item->setPointerCursor(false);
		menu->addAction(std::move(item));
	};
	addAction(Ui::Menu::MenuCallback::Args{
		.text = tr::lng_context_save_music_to(tr::now),
		.handler = nullptr,
		.icon = &st::menuIconSoundAdd,
		.fillSubmenu = fill,
		.submenuSt = &st::popupMenuWithIcons,
	});
}

void AddSaveDocumentAction(
		not_null<Ui::PopupMenu*> menu,
		HistoryItem *item,
		not_null<DocumentData*> document,
		not_null<ListWidget*> list) {
	if (!item || list->hasCopyMediaRestriction(item) || ItemHasTtl(item)) {
		return;
	}
	AddSaveDocumentAction(
		Ui::Menu::CreateAddActionCallback(menu),
		item,
		document,
		list->controller());
}

} // namespace HistoryView
