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
#include "ui/boxes/single_choice_box.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

namespace Info::Downloads {
namespace {

using Action = Data::ManagedQueueAction;
using Move = Data::DownloadQueueMove;

constexpr auto kKiB = qint64(1024);
constexpr auto kMiB = kKiB * 1024;

void EditBandwidth(
		not_null<Window::SessionController*> window,
		bool global,
		qint64 current,
		Fn<void(qint64)> apply) {
	static constexpr auto rates = std::array{
		qint64(0), 128 * kKiB, 256 * kKiB, 512 * kKiB, kMiB,
		2 * kMiB, 5 * kMiB, 10 * kMiB, 20 * kMiB,
	};
	const auto title = global ? tr::lng_downloads_bandwidth_global()
		: tr::lng_downloads_bandwidth_file();
	const auto initial = ranges::find(rates, current);
	window->show(Box([=](not_null<Ui::GenericBox*> box) {
		auto options = std::vector<QString>();
		for (const auto rate : rates) {
			options.push_back(BandwidthLimitText(rate));
		}
		options.push_back(tr::lng_downloads_bandwidth_custom_kib(tr::now));
		options.push_back(tr::lng_downloads_bandwidth_custom_mib(tr::now));
		SingleChoiceBox(box, {
			.title = title,
			.options = std::move(options),
			.initialSelection = (initial == end(rates)) ? -1 : int(initial - begin(rates)),
			.callback = crl::guard(window.get(), [=](int choice) {
				if (choice < int(rates.size())) {
					apply(rates[choice]);
					return;
				}
				const auto mib = (choice > int(rates.size()));
				const auto unit = mib ? kMiB : kKiB;
				crl::on_main(window.get(), [=] {
					window->show(Box([=](not_null<Ui::GenericBox*> box) {
						box->setTitle(title);
						const auto input = box->addRow(object_ptr<Ui::InputField>(
							box,
							st::settingsAddReplyField,
							mib ? tr::lng_downloads_bandwidth_input_mib()
								: tr::lng_downloads_bandwidth_input_kib(),
							(current && !(current % unit)) ? QString::number(current / unit) : QString()));
						input->setInputMethodHints(Qt::ImhDigitsOnly);
						box->setFocusCallback([=] { input->setFocusFast(); });
						input->selectAll();
						const auto save = [=] {
							const auto rate = Storage::ParseDownloadBandwidth(
								input->getLastText(), unit);
							if (!rate || !*rate) {
								input->showError();
								return;
							}
							const auto weak = base::make_weak(box);
							apply(*rate);
							if (weak) {
								box->closeBox();
							}
						};
						input->submits() | rpl::on_next(save, input->lifetime());
						box->addButton(tr::lng_settings_save(), save);
						box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
					}));
				});
			}),
		});
	}));
}

} // namespace

QString BandwidthLimitText(qint64 rate) {
	if (!rate) {
		return tr::lng_downloads_bandwidth_unlimited(tr::now);
	}
	return !(rate % kMiB)
		? tr::lng_downloads_bandwidth_mib(tr::now, lt_rate, QString::number(rate / kMiB))
		: tr::lng_downloads_bandwidth_kib(tr::now, lt_rate, !(rate % kKiB)
			? QString::number(rate / kKiB) : QString::number(double(rate) / kKiB, 'f', 2));
}

void EditGlobalBandwidth(not_null<Window::SessionController*> window) {
	auto &settings = Core::App().downloadSettings();
	EditBandwidth(window, true, settings.managedBandwidthLimit(),
		crl::guard(window.get(), [=](qint64 rate) {
			if (!Core::App().downloadSettings().setManagedBandwidthLimit(rate)) {
				window->showToast(tr::lng_settings_resumable_save_failed(tr::now));
			}
		}));
}

void EditDownloadBandwidth(
		not_null<Window::SessionController*> window,
		std::vector<Storage::PendingDownloadId> ids) {
	const auto account = window->session().uniqueId();
	const auto single = (ids.size() == 1);
	const auto view = single ? Core::App().downloadManager().pendingView(ids.front()) : std::nullopt;
	if (ids.empty() || (single && (!view || !view->queue || !view->queueEditable
		|| ids.front().account != account))) {
		return;
	}
	EditBandwidth(window, false, single ? view->queue->bytesPerSecond : -1,
		crl::guard(window.get(), [=, ids = std::move(ids)](qint64 rate) {
			if (window->session().uniqueId() != account) {
				return;
			}
			const auto result = Core::App().downloadManager().setManagedBandwidth(account, ids, rate);
			if (!single || result.failed || result.skipped) {
				window->showToast((result.failed ? tr::lng_downloads_queue_write_failed(tr::now)
					+ u"\n"_q : QString()) + ActionSummary(result));
			}
		}));
}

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
	if (view->queueEditable) {
		add(tr::lng_downloads_bandwidth_file(tr::now), crl::guard(window.get(), [=] {
			EditDownloadBandwidth(window, { id });
		}), &st::menuIconDownload);
	}
	for (const auto action : { Action::Now, Action::Release, Action::Hold, Action::Pause,
			Action::Resume, Action::Retry, Action::High, Action::Normal, Action::Low, Action::Cancel }) {
		if (Data::AllowsManagedQueueAction(*view, action, enabled)) {
			add(ManagedActionText(action), crl::guard(window.get(), [=] {
				ExecuteManagedActions(window, { id }, action);
			}), (action == Action::Cancel) ? &st::menuIconCancel : &st::menuIconDownload);
		}
	}
	if (enabled && Data::CanReorderQueuedDownload(*view)) {
		const auto &manager = Core::App().downloadManager();
		const auto band = view->queue->priority;
		const auto queue = manager.queuedDownloads(id.account);
		const auto canTarget = [&](const auto &job) {
			if (job.id != id && job.queue.priority == band
				&& job.admission == Data::DownloadAdmissionState::Queued) {
				const auto target = manager.pendingView(job.id);
				return target && Data::CanReorderQueuedDownload(*target);
			}
			return false;
		};
		const auto before = ranges::any_of(queue, [&](const auto &job) {
			return job.queue.order < view->queue->order && canTarget(job);
		});
		const auto after = ranges::any_of(queue, [&](const auto &job) {
			return job.queue.order > view->queue->order && canTarget(job);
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
