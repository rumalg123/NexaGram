/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "info/downloads/info_downloads_widget.h"

#include "base/weak_qptr.h"
#include "core/application.h"
#include "core/core_download_settings.h"
#include "data/data_download_manager.h"
#include "data/data_user.h"
#include "history/history_item_helpers.h"
#include "info/downloads/info_downloads_inner_widget.h"
#include "info/downloads/info_downloads_actions.h"
#include "info/downloads/info_downloads_status.h"
#include "info/info_controller.h"
#include "info/info_memento.h"
#include "info/info_wrap_widget.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/sections/settings_advanced.h"
#include "ui/boxes/confirm_box.h"
#include "ui/text/format_values.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "ui/painter.h"
#include "ui/search_field_controller.h"
#include "ui/controls/action_button_enabled.h"
#include "ui/controls/responsive_action_rows.h"
#include "ui/ui_utility.h"
#include "window/window_session_controller.h"

#include "styles/style_info.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_overview.h"
#include "styles/style_widgets.h"

#include <QtGui/QAction>
#include <QtGui/QPaintEvent>

namespace Info::Downloads {

class ManagementBar final : public Ui::RpWidget {
public:
	ManagementBar(
			QWidget *parent,
			not_null<Controller*> controller,
			not_null<InnerWidget*> inner,
			Fn<void(Ui::ScrollToRequest)> scrollTo)
	: RpWidget(parent)
	, _controller(controller)
	, _inner(inner)
	, _account(controller->session().uniqueId())
	, _scope(this, st::infoDownloadsScope)
	, _summary(this, st::infoDownloadsSummary)
	, _filter(this, rpl::single(QString()), st::infoDownloadsAction)
	, _first(this, rpl::single(QString()), st::infoDownloadsAction)
	, _second(this, rpl::single(QString()), st::infoDownloadsAction)
	, _settings(this, tr::lng_downloads_queue_settings(), st::infoDownloadsAction) {
		_scope->setBreakEverywhere(true);
		_summary->setBreakEverywhere(true);
		for (const auto button : { _filter.data(), _first.data(), _second.data(), _settings.data() }) {
			button->setTextTransform(Ui::RoundButtonTextTransform::NoTransform);
			button->setFocusPolicy(Qt::TabFocus);
			button->events() | rpl::on_next([=](not_null<QEvent*> event) {
				if (event->type() == QEvent::FocusIn) {
					const auto top = y() + button->y();
					scrollTo({ top, top + button->height() });
				}
			}, button->lifetime());
		}
		_filter->setClickedCallback([=] { showFilters(); });
		_settings->setClickedCallback([=] { _controller->parentController()->showSettings(::Settings::AdvancedId()); });
		_first->setClickedCallback([=] {
			if (_hasSelection) {
				showSelectedActions();
			} else {
				dispatch(Action::Pause, eligible(Action::Pause, false));
			}
		});
		_second->setClickedCallback([=] {
			if (_hasSelection) {
				_inner->selectionAction(SelectionAction::Clear);
			} else {
				dispatch(Action::Resume, eligible(Action::Resume, false));
			}
		});
		_inner->selectedListValue(
		) | rpl::on_next([=](const SelectedItems &selected) {
			_selectionCount = int(selected.list.size());
			_hasSelection = !selected.list.empty();
			auto &manager = Core::App().downloadManager();
			_selected.clear();
			for (const auto &row : selected.list) {
				if (row.globalId.sessionUniqueId == _account) {
					if (const auto item = MessageByGlobalId(row.globalId)) {
						const auto id = manager.pendingIdForRow(item);
						if (!id.job.isNull()) {
							_selected.push_back(id);
						}
					}
				}
			}
			refresh(true);
		}, lifetime());
		auto &manager = Core::App().downloadManager();
		manager.pendingViewsChanged(
		) | rpl::on_next([=] { refresh(true); }, lifetime());
		manager.pendingProgressChanged(
		) | rpl::on_next([=] { refresh(false); }, lifetime());
		Core::App().downloadSettings().changes() | rpl::on_next([=] { refresh(true); }, lifetime());
		Lang::Updated() | rpl::on_next([=] { refresh(true); }, lifetime());
		manager.pendingCleanupDeferred(
		) | rpl::on_next([=](uint64 account) {
			if (account == _account) {
				_controller->parentController()->showToast(
					tr::lng_downloads_cleanup_deferred(tr::now));
			}
		}, lifetime());
		style::PaletteChanged() | rpl::on_next([=] {
			for (const auto button : { _filter.data(), _first.data(), _second.data(), _settings.data() }) {
				updateButtonPalette(button);
			}
			_scope->update();
			_summary->update();
			update();
		}, lifetime());
		refresh(true);
	}

protected:
	int resizeGetHeight(int width) override {
		const auto gap = st::infoDownloadsToolbarSkip;
		auto top = gap;
		const auto available = std::max(width - 2 * gap, 0);
		_scope->resizeToWidth(available);
		_scope->moveToLeft(gap, top, width);
		top += _scope->height() + gap;
		const auto &st = st::infoDownloadsAction;
		const auto buttons = std::array{
			_filter.data(), _first.data(), _second.data(), _settings.data(),
		};
		const auto rects = Ui::ResponsiveActionRows(
			available, gap, st.height, _preferred);
		for (auto i = 0; i != int(buttons.size()); ++i) {
			const auto &rect = rects[i];
			const auto buttonWidth = std::max(rect.width(), 1);
			if (buttons[i]->width() != buttonWidth) {
				buttons[i]->setFullWidth(buttonWidth);
			}
			buttons[i]->moveToLeft(gap + rect.x(), top + rect.y(), width);
		}
		top += rects.back().bottom() + 1 + gap;
		_summary->resizeToWidth(available);
		_summary->moveToLeft(gap, top, width);
		return top + _summary->height() + gap;
	}

	void paintEvent(QPaintEvent *event) override {
		auto p = QPainter(this);
		p.fillRect(event->rect(), st::windowBg);
		p.fillRect(0, 0, width(), st::lineWidth, st::sliderBgInactive);
		if (_bytes.total > 0) {
			const auto fill = int(width() * (_bytes.written / float64(_bytes.total)));
			p.fillRect(style::rtlrect(0, 0, fill, st::lineWidth, width()), st::sliderBgActive);
		}
	}

private:
	using Filter = Storage::DownloadFilter;
	using Status = Storage::DownloadStatus;
	using Action = Storage::DownloadAction;
	using Id = Storage::PendingDownloadId;

	static QString CountLabel(QString label, qint64 count) {
		return label + u" ("_q + Lang::FormatCountDecimal(count) + u")"_q;
	}

	std::vector<Id> eligible(Action action, bool selected) const {
		auto result = std::vector<Id>();
		auto &manager = Core::App().downloadManager();
		if (manager.pendingBatchActive(_account)) {
			return result;
		}
		for (const auto &view : manager.pendingViews(_account)) {
			const auto allowed = (action == Action::Resume)
				? (view.bulkResume() != Storage::BulkDownloadResume::Skip)
				: view.allows(action);
			if (allowed && (!selected
				|| ranges::find(_selected, view.id) != end(_selected))) {
				result.push_back(view.id);
			}
		}
		return result;
	}

	bool setButton(int index, not_null<Ui::RoundButton*> button, QString text, bool enabled = true) {
		const auto changed = (button->toolTip() != text);
		if (changed) {
			const auto &st = st::infoDownloadsAction;
			_preferred[index] = st.style.font->width(text) + st.height;
			button->setText(rpl::single(text));
			button->setToolTip(text);
			button->setAccessibleName(text);
		}
		Ui::SetActionButtonEnabled(button, enabled);
		updateButtonPalette(button);
		return changed;
	}

	void updateButtonPalette(not_null<Ui::RoundButton*> button) {
		const auto disabled = button->isDisabled();
		button->setTextFgOverride(disabled
			? std::make_optional(st::windowSubTextFg->c)
			: std::nullopt);
		button->setBrushOverride(disabled
			? std::make_optional(st::lightButtonBg->b)
			: std::nullopt);
	}

	void refresh(bool controls) {
		auto &manager = Core::App().downloadManager();
		const auto &settings = Core::App().downloadSettings();
		const auto mode = settings.advancedQueueMode();
		const auto view = manager.pendingSummary(_account);
		const auto &batch = view.batch;
		const auto previousBytes = _bytes;
		_bytes = batch.bytes;
		const auto count = [](qint64 number) { return Lang::FormatCountDecimal(number); };
		auto scope = CountLabel(tr::lng_downloads_pending_scope(
			tr::now, lt_user, _controller->session().user()->name()), batch.remainingFiles());
		if (_bytes.total) {
			scope += u"\n"_q + tr::lng_downloads_batch_bytes(tr::now,
				lt_size, Ui::FormatDownloadText(_bytes.written, _bytes.total),
				lt_result_count, tr::lng_downloads_progress_percent(tr::now,
					lt_result_count, count(batch.percent())));
			scope += u"\n"_q + tr::lng_downloads_batch_remaining(tr::now,
				lt_size, Ui::FormatSizeText(_bytes.total - _bytes.written));
		}
		if (batch.successful()) {
			scope += u"\n"_q + tr::lng_downloads_batch_success(tr::now);
		}
		if (batch.cancelling) {
			scope += u"\n"_q + tr::lng_downloads_batch_cancelling(tr::now,
				lt_result_count, count(batch.cancelling));
		}
		if (batch.cancelled) {
			scope += u"\n"_q + tr::lng_downloads_batch_cancelled(tr::now,
				lt_result_count, count(batch.cancelled));
		}
		if (batch.failed) {
			scope += u"\n"_q + tr::lng_downloads_batch_failed(tr::now,
				lt_result_count, count(batch.failed));
		}
		auto summary = tr::lng_downloads_account_activity(tr::now,
			lt_result_count, count(view.transferring), lt_total, count(view.waiting));
		if (mode || view.managed) {
			const auto active = view.appSlots;
			const auto cap = settings.managedDownloadLimit();
			const auto usage = count(active) + u" / "_q + count(cap);
			scope += u"\n"_q + tr::lng_downloads_queue_app_count(tr::now, lt_result_count, usage);
			if (active > cap) {
				scope += u" · "_q + StatusText(Status::Draining);
			}
			if (view.waitingForDc) {
				summary += u"\n"_q + tr::lng_downloads_waiting_dc_count(tr::now,
					lt_result_count, count(view.waitingForDc));
			}
			if (view.waitingWithSlot) {
				summary += u"\n"_q + tr::lng_downloads_slots_waiting(tr::now,
					lt_result_count, count(view.waitingWithSlot));
			}
			const auto middle = u" · "_q;
			summary += u"\n"_q + (!mode ? tr::lng_downloads_advanced_mode_off(tr::now)
				: *mode == Storage::DownloadQueueMode::Manual ? tr::lng_downloads_advanced_mode_manual(tr::now)
				: tr::lng_downloads_advanced_mode_auto(tr::now))
				+ middle + tr::lng_downloads_queue_count_held(tr::now, lt_result_count, count(view.held))
				+ middle + tr::lng_downloads_queue_count_paused(tr::now, lt_result_count, count(view.paused));
			const auto speedText = [](qint64 speed) {
				return speed ? BandwidthLimitText(speed) : tr::lng_downloads_bandwidth_unmeasured(tr::now);
			};
			summary += u"\n"_q + tr::lng_downloads_bandwidth_app_rate(tr::now,
				lt_rate, speedText(manager.managedNetworkSpeed()));
			summary += middle + tr::lng_downloads_bandwidth_global_value(tr::now,
				lt_rate, BandwidthLimitText(settings.managedBandwidthLimit()));
			summary += u"\n"_q + tr::lng_downloads_bandwidth_account_rate(tr::now,
				lt_rate, speedText(manager.managedNetworkSpeed(_account)));
		} else if (!settings.activation().enabled) {
			summary = tr::lng_downloads_resumable_disabled(tr::now);
		}
		const auto oldScopeHeight = _scope->height();
		const auto oldSummaryHeight = _summary->height();
		const auto scopeChanged = (_scopeText != scope);
		const auto summaryChanged = (_summaryText != summary);
		if (scopeChanged) {
			_scopeText = std::move(scope);
			_scope->setText(_scopeText);
		}
		if (summaryChanged) {
			_summaryText = std::move(summary);
			_summary->setText(_summaryText);
		}
		auto relayout = (_scope->height() != oldScopeHeight)
			|| (_summary->height() != oldSummaryHeight);
		if (controls) {
			relayout |= setButton(0, _filter.data(), (_currentFilter == Filter::All)
				? tr::lng_downloads_filter_menu(tr::now)
				: FilterText(_currentFilter));
			if (_hasSelection) {
				relayout |= setButton(1, _first.data(), CountLabel(tr::lng_downloads_selection_actions(tr::now), _selectionCount),
					!Core::App().downloadManager().pendingBatchActive(_account));
				relayout |= setButton(2, _second.data(), tr::lng_downloads_clear_selection(tr::now));
			} else {
				const auto pauses = view.pauseActions;
				const auto resumes = view.resumeActions;
				relayout |= setButton(1, _first.data(), CountLabel(tr::lng_downloads_pause_all(tr::now), pauses), pauses > 0);
				relayout |= setButton(2, _second.data(), CountLabel(tr::lng_downloads_resume_all(tr::now), resumes), resumes > 0);
			}
			relayout |= setButton(3, _settings.data(), tr::lng_downloads_queue_settings(tr::now));
		}
		if (relayout) {
			resizeToWidth(width());
		}
		if (relayout || previousBytes.written != _bytes.written || previousBytes.total != _bytes.total) {
			update();
		}
	}

	void showFilters() {
		_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
		for (const auto filter : { Filter::All, Filter::Active, Filter::Queued, Filter::Held, Filter::Paused,
				Filter::Blocked, Filter::Interrupted, Filter::Failed, Filter::Completed }) {
			_menu->addAction(FilterText(filter), [=] {
				_currentFilter = filter;
				_inner->setDownloadFilter(filter);
				refresh(true);
			});
		}
		_menu->addSeparator();
		_menu->addAction(tr::lng_downloads_select_visible(tr::now), [=] {
			_inner->selectAllResults();
		}, &st::menuIconSelect);
		_menu->addAction(tr::lng_downloads_bandwidth_global(tr::now), [=] {
			EditGlobalBandwidth(_controller->parentController());
		}, &st::menuIconDownload);
		if (Core::App().downloadSettings().advancedQueueMode()) {
			using Managed = Data::ManagedQueueAction;
			auto held = std::vector<Id>();
			auto restored = std::vector<Id>();
			for (const auto &view : Core::App().downloadManager().pendingViews(_account)) {
				if (view.startupHeld && view.bulkResume() != Storage::BulkDownloadResume::Skip) {
					restored.push_back(view.id);
				}
				if (Data::AllowsManagedQueueAction(view, Managed::Release, true)) {
					held.push_back(view.id);
				}
			}
			if (!held.empty()) {
				_menu->addAction(tr::lng_downloads_release_all(tr::now), [=] {
					ExecuteManagedActions(_controller->parentController(), held, Managed::Release);
				}, &st::menuIconDownload);
			}
			if (!restored.empty()) {
				_menu->addAction(tr::lng_downloads_authorize_startup(tr::now), [=] {
					dispatch(Action::Resume, restored);
				}, &st::menuIconDownload);
			}
		}
		_menu->popup(_filter->mapToGlobal(QPoint(0, 0)));
	}

	void showSelectedActions() {
		_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
		const auto add = [&](Action action, QString title, const style::icon *icon) {
			auto ids = eligible(action, true);
			const auto count = int(ids.size());
			const auto item = _menu->addAction(CountLabel(std::move(title), count),
				[=, ids = std::move(ids)] { dispatch(action, ids, true); }, icon);
			item->setEnabled(count > 0);
		};
		add(Action::Pause, tr::lng_downloads_pause_selected(tr::now), &st::menuIconDownload);
		add(Action::Resume, tr::lng_downloads_resume_selected(tr::now), &st::menuIconDownload);
		add(Action::Cancel, tr::lng_downloads_cancel_selected(tr::now), &st::menuIconCancel);
		const auto editable = ranges::count_if(_selected, [&](const auto &id) {
			const auto view = Core::App().downloadManager().pendingView(id);
			return view && view->queueEditable;
		});
		if (editable) {
			_menu->addAction(CountLabel(tr::lng_downloads_bandwidth_file(tr::now), int(editable)), [=] {
				EditDownloadBandwidth(_controller->parentController(), _selected);
			}, &st::menuIconDownload);
		}
		using Managed = Data::ManagedQueueAction;
		const auto enabled = Core::App().downloadSettings().advancedQueueMode().has_value();
		for (const auto action : { Managed::Now, Managed::Hold, Managed::Release, Managed::Retry,
				Managed::High, Managed::Normal, Managed::Low }) {
			const auto count = ranges::count_if(_selected, [&](const auto &id) {
				const auto view = Core::App().downloadManager().pendingView(id);
				return view && Data::AllowsManagedQueueAction(*view, action, enabled);
			});
			if (count) {
				_menu->addAction(CountLabel(ManagedActionText(action), int(count)), [=] {
					ExecuteManagedActions(_controller->parentController(), _selected, action);
				}, &st::menuIconDownload);
			}
		}
		_menu->popup(_first->mapToGlobal(QPoint(0, 0)));
	}

	void reviewResumeDestinations(std::vector<Id> ids, bool selected) {
		if (_resumeReview || _controller->session().uniqueId() != _account) {
			return;
		}
		auto &manager = Core::App().downloadManager();
		std::erase_if(ids, [&](const auto &id) {
			const auto view = manager.pendingView(id);
			return !view || view->bulkResume() != Storage::BulkDownloadResume::ConfirmDestination
				|| (selected && ranges::find(_selected, id) == end(_selected));
		});
		if (ids.empty()) {
			return;
		}
		auto box = Ui::MakeConfirmBox({
			.text = tr::lng_downloads_storage_confirm_startup(),
			.confirmed = crl::guard(this, [=](Fn<void()> close) {
				if (_resumeReview) {
					const auto resume = crl::guard(this, [=] {
						dispatch(Action::Resume, ids, selected, true);
					});
					_resumeReview.reset();
					close();
					resume();
				}
			}),
			.confirmText = tr::lng_continue(),
			.confirmOnEnter = false,
		});
		_resumeReview = base::make_weak(box.get());
		_controller->parentController()->show(std::move(box));
	}

	void dispatch(
			Action action,
			std::vector<Id> ids,
			bool selected = false,
			bool destinationsConfirmed = false) {
		if (_resumeReview && action == Action::Resume) {
			return;
		}
		if (selected) {
			std::erase_if(ids, [&](const auto &id) {
				return ranges::find(_selected, id) == end(_selected);
			});
		}
		if (ids.empty()) {
			return;
		}
		auto needsReview = std::vector<Id>();
		if (action == Action::Resume && !destinationsConfirmed) {
			auto &manager = Core::App().downloadManager();
			std::erase_if(ids, [&](const auto &id) {
				const auto view = manager.pendingView(id);
				if (view && view->bulkResume() == Storage::BulkDownloadResume::ConfirmDestination) {
					needsReview.push_back(id);
					return true;
				}
				return !view || view->bulkResume() == Storage::BulkDownloadResume::Skip;
			});
			if (ids.empty()) {
				reviewResumeDestinations(std::move(needsReview), selected);
				return;
			}
		}
		const auto account = _account;
		const auto run = crl::guard(this, [=] {
			if (_controller->session().uniqueId() != account) {
				return;
			}
			auto chosen = ids;
			if (selected) {
				std::erase_if(chosen, [&](const auto &id) {
					return ranges::find(_selected, id) == end(_selected);
				});
			}
			const auto removed = int(ids.size() - chosen.size());
			Core::App().downloadManager().actOnPendingBatch(account, std::move(chosen), action,
				crl::guard(this, [=](Data::DownloadActionResult result) {
					result.skipped += removed;
					const auto middle = u" · "_q;
					_controller->parentController()->showToast(
						tr::lng_downloads_bulk_accepted(
							tr::now, lt_result_count, QString::number(result.accepted))
						+ middle + tr::lng_downloads_bulk_skipped(
							tr::now, lt_result_count, QString::number(result.skipped))
						+ middle + tr::lng_downloads_bulk_failed(
							tr::now, lt_result_count, QString::number(result.failed)));
					refresh(true);
					if (!needsReview.empty()) {
						reviewResumeDestinations(needsReview, selected);
					}
				}), destinationsConfirmed);
			refresh(true);
		});
		if (action == Action::Cancel && Storage::ConfirmDownloadCancellation(
			true, true, Core::App().downloadSettings().preferences().confirmCancellation)) {
			_controller->parentController()->show(Ui::MakeConfirmBox({
				.text = tr::lng_downloads_bulk_confirm(tr::now,
					lt_count, ids.size(), lt_user, _controller->session().user()->name()),
				.confirmed = crl::guard(this, [=](Fn<void()> close) {
					close();
					run();
				}),
				.confirmText = tr::lng_downloads_cancel_selected(tr::now),
				.confirmStyle = &st::attentionBoxButton,
			}));
		} else {
			run();
		}
	}

	const not_null<Controller*> _controller;
	const not_null<InnerWidget*> _inner;
	const uint64 _account;
	object_ptr<Ui::FlatLabel> _scope;
	object_ptr<Ui::FlatLabel> _summary;
	object_ptr<Ui::RoundButton> _filter;
	object_ptr<Ui::RoundButton> _first;
	object_ptr<Ui::RoundButton> _second;
	object_ptr<Ui::RoundButton> _settings;
	base::unique_qptr<Ui::PopupMenu> _menu;
	base::weak_qptr<Ui::GenericBox> _resumeReview;
	std::vector<Id> _selected;
	Storage::DownloadByteTotals _bytes;
	QString _scopeText;
	QString _summaryText;
	std::array<int, 4> _preferred = {};
	Filter _currentFilter = Filter::All;
	bool _hasSelection = false;
	int _selectionCount = 0;
};

Memento::Memento(not_null<Controller*> controller)
: ContentMemento(Tag{})
, _media(controller) {
}

Memento::Memento(not_null<UserData*> self)
: ContentMemento(Tag{})
, _media(self, 0, Media::Type::File) {
}

Memento::~Memento() = default;

Section Memento::section() const {
	return Section(Section::Type::Downloads);
}

object_ptr<ContentWidget> Memento::createWidget(
		QWidget *parent,
		not_null<Controller*> controller,
		const QRect &geometry) {
	auto result = object_ptr<Widget>(parent, controller);
	result->setInternalState(geometry, this);
	return result;
}

Widget::Widget(
	QWidget *parent,
	not_null<Controller*> controller)
: ContentWidget(parent, controller) {
	setScrollTopSkip(0);
	_inner = setInnerWidget(object_ptr<InnerWidget>(
		this,
		controller));
	_inner->setScrollHeightValue(scrollHeightValue());
	_inner->scrollToRequests(
	) | rpl::on_next([this](Ui::ScrollToRequest request) {
		scrollTo(request);
	}, _inner->lifetime());
	const auto management = Ui::CreateChild<ManagementBar>(
		_inner, controller, _inner, [=](Ui::ScrollToRequest request) {
			scrollTo(request);
		});
	_inner->setManagement(management);
	const auto refresh = [=] {
		_inner->setManagementVisible(Core::App().downloadSettings().activation().enabled
			|| !Core::App().downloadManager().pendingViews(controller->session().uniqueId()).empty());
	};
	Core::App().downloadManager().pendingViewsChanged(
	) | rpl::on_next(refresh, lifetime());
	refresh();
}

bool Widget::showInternal(not_null<ContentMemento*> memento) {
	if (auto downloadsMemento = dynamic_cast<Memento*>(memento.get())) {
		restoreState(downloadsMemento);
		return true;
	}
	return false;
}

void Widget::setInternalState(
		const QRect &geometry,
		not_null<Memento*> memento) {
	setGeometry(geometry);
	Ui::SendPendingMoveResizeEvents(this);
	restoreState(memento);
}

std::shared_ptr<ContentMemento> Widget::doCreateMemento() {
	auto result = std::make_shared<Memento>(controller());
	saveState(result.get());
	return result;
}

void Widget::saveState(not_null<Memento*> memento) {
	memento->setScrollTop(scrollTopSave());
	_inner->saveState(memento);
}

void Widget::restoreState(not_null<Memento*> memento) {
	_inner->restoreState(memento);
	scrollTopRestore(memento->scrollTop());
}

rpl::producer<SelectedItems> Widget::selectedListValue() const {
	return _inner->selectedListValue();
}

void Widget::selectionAction(SelectionAction action) {
	_inner->selectionAction(action);
}

void Widget::fillTopBarMenu(const Ui::Menu::MenuCallback &addAction) {
	AddDeleteAllAction(this, controller(), addAction);
}

void AddDeleteAllAction(
		not_null<QWidget*> widget,
		not_null<Controller*> controller,
		const Ui::Menu::MenuCallback &addAction) {
	const auto window = controller->parentController();
	const auto account = controller->session().uniqueId();
	const auto deleteAll = [=] {
		auto &manager = Core::App().downloadManager();
		const auto phrase = tr::lng_downloads_delete_account(tr::now);
		const auto added = manager.loadedHasNonCloudFile(account)
			? QString()
			: tr::lng_downloads_delete_in_cloud(tr::now);
		const auto deleteSure = [=, &manager](Fn<void()> close) {
			Ui::PostponeCall(widget, close);
			manager.deleteAll(account);
		};
		window->show(Ui::MakeConfirmBox({
			.text = phrase + (added.isEmpty() ? QString() : "\n\n" + added),
			.confirmed = deleteSure,
			.confirmText = tr::lng_box_delete(tr::now),
			.confirmStyle = &st::attentionBoxButton,
		}));
	};
	addAction(
		tr::lng_context_delete_all_files(tr::now),
		deleteAll,
		&st::menuIconDelete);
}

rpl::producer<QString> Widget::title() {
	return tr::lng_downloads_section();
}

std::shared_ptr<Info::Memento> Make(not_null<UserData*> self) {
	return std::make_shared<Info::Memento>(
		std::vector<std::shared_ptr<ContentMemento>>(
			1,
			std::make_shared<Memento>(self)));
}

} // namespace Info::Downloads

