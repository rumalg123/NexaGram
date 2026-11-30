/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "info/downloads/info_downloads_actions.h"

#include "core/application.h"
#include "core/core_download_settings.h"
#include "data/data_file_click_handler.h"
#include "data/data_user.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"

namespace Info::Downloads {
namespace {

using Action = Data::ManagedQueueAction;
using Move = Data::DownloadQueueMove;

} // namespace

QString ManagedActionText(Action action) {
	switch (action) {
	case Action::Now: return tr::lng_downloads_now(tr::now);
	case Action::Hold: return tr::lng_downloads_hold(tr::now);
	case Action::Release: return tr::lng_downloads_release(tr::now);
	case Action::Pause: return tr::lng_downloads_pause(tr::now);
	case Action::Resume: return tr::lng_downloads_resume(tr::now);
	case Action::Retry: return tr::lng_downloads_retry(tr::now);
	case Action::Cancel: return tr::lng_context_cancel_download(tr::now);
	case Action::High: return tr::lng_downloads_priority_high(tr::now);
	case Action::Normal: return tr::lng_downloads_priority_normal(tr::now);
	case Action::Low: return tr::lng_downloads_priority_low(tr::now);
	}
	return {};
}

QString ActionSummary(const Data::DownloadActionResult &result) {
	return tr::lng_downloads_bulk_accepted(tr::now, lt_result_count, QString::number(result.accepted))
		+ u" · "_q + tr::lng_downloads_bulk_skipped(tr::now, lt_result_count, QString::number(result.skipped))
		+ u" · "_q + tr::lng_downloads_bulk_failed(tr::now, lt_result_count, QString::number(result.failed));
}

void ExecuteManagedActions(
		not_null<Window::SessionController*> window,
		std::vector<Storage::PendingDownloadId> ids,
		Action action) {
	const auto account = window->session().uniqueId();
	ids = Storage::ScopedDownloadIds(account, ids);
	if (ids.empty()) {
		return;
	}
	const auto notify = crl::guard(window.get(), [=](Data::DownloadActionResult result) {
		if (ids.size() > 1 || result.failed || result.skipped) {
			window->showToast((result.failed && !result.accepted
				? tr::lng_downloads_queue_write_failed(tr::now) + u"\n"_q : QString())
				+ ActionSummary(result));
		}
	});
	const auto run = crl::guard(window.get(), [=] {
		auto &manager = Core::App().downloadManager();
		if (action == Action::Cancel || action == Action::Pause) {
			manager.actOnPendingBatch(account, ids, (action == Action::Cancel)
				? Storage::DownloadAction::Cancel : Storage::DownloadAction::Pause, notify);
		} else {
			notify(manager.editManagedQueue(account, ids, action));
		}
	});
	if (action == Action::Cancel && Storage::ConfirmDownloadCancellation(true, ids.size() > 1,
		Core::App().downloadSettings().preferences().confirmCancellation)) {
		window->show(Ui::MakeConfirmBox({
			.text = ids.size() == 1 ? tr::lng_downloads_cancel_individual(tr::now)
				: tr::lng_downloads_bulk_confirm(tr::now, lt_count, ids.size(), lt_user, window->session().user()->name()),
			.confirmed = [=](Fn<void()> close) {
				close();
				run();
			},
			.confirmText = tr::lng_context_cancel_download(tr::now),
			.confirmStyle = &st::attentionBoxButton,
		}));
	} else {
		run();
	}
}

void AddManagedDownloadActions(
		const Ui::Menu::MenuCallback &add,
		not_null<Window::SessionController*> window,
		const Storage::PendingDownloadId &id) {
	const auto view = Core::App().downloadManager().pendingView(id);
	if (!view || !view->queue || id.account != window->session().uniqueId()) {
		return;
	}
	const auto enabled = Core::App().downloadSettings().advancedQueueMode().has_value();
	for (const auto action : { Action::Now, Action::Release, Action::Hold, Action::Pause,
			Action::Resume, Action::Retry, Action::High, Action::Normal, Action::Low, Action::Cancel }) {
		if (Data::AllowsManagedQueueAction(*view, action, enabled)) {
			add(ManagedActionText(action), crl::guard(window.get(), [=] {
				ExecuteManagedActions(window, { id }, action);
			}), (action == Action::Cancel) ? &st::menuIconCancel : &st::menuIconDownload);
		}
	}
	if (enabled && view->queueEditable && !view->managedPermit) {
		const auto &manager = Core::App().downloadManager();
		const auto band = view->queue->priority;
		const auto queue = manager.queuedDownloads(id.account);
		const auto before = ranges::any_of(queue, [&](const auto &job) {
			return job.queue.priority == band && job.queue.order < view->queue->order;
		});
		const auto after = ranges::any_of(queue, [&](const auto &job) {
			return job.queue.priority == band && job.queue.order > view->queue->order;
		});
		const auto move = [&](Move where, QString text, bool available) {
			if (available) {
				add(text, crl::guard(window.get(), [=] {
					const auto result = Core::App().downloadManager().moveQueuedDownload(id, where);
					if (result != Storage::DownloadQueueResult::Applied) {
						window->showToast(Data::ManagedDownloadError(result));
					}
				}), &st::menuIconDownload);
			}
		};
		move(Move::Up, tr::lng_downloads_move_up(tr::now), before);
		move(Move::Down, tr::lng_downloads_move_down(tr::now), after);
		move(Move::First, tr::lng_downloads_move_first(tr::now), before);
		move(Move::Last, tr::lng_downloads_move_last(tr::now), after);
	}
}

} // namespace Info::Downloads
