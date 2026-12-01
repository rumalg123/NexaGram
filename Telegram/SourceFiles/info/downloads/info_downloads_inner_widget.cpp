/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "info/downloads/info_downloads_inner_widget.h"

#include "info/downloads/info_downloads_widget.h"
#include "core/application.h"
#include "core/core_download_settings.h"
#include "data/data_file_click_handler.h"
#include "data/data_download_manager.h"
#include "info/downloads/info_downloads_provider.h"
#include "info/media/info_media_list_widget.h"
#include "info/info_controller.h"
#include "lang/lang_keys.h"
#include "ui/widgets/labels.h"
#include "ui/search_field_controller.h"

#include "styles/style_info.h"

namespace Info::Downloads {

class EmptyWidget : public Ui::RpWidget {
public:
	EmptyWidget(QWidget *parent);

	void setFullHeight(rpl::producer<int> fullHeightValue);
	void setSearchQuery(const QString &query);
	void setFiltered(bool filtered);

protected:
	int resizeGetHeight(int newWidth) override;

	void paintEvent(QPaintEvent *e) override;

private:
	object_ptr<Ui::FlatLabel> _text;
	int _height = 0;
	QString _query;
	bool _filtered = false;

};

EmptyWidget::EmptyWidget(QWidget *parent)
: RpWidget(parent)
, _text(this, st::infoEmptyLabel) {
}

void EmptyWidget::setFullHeight(rpl::producer<int> fullHeightValue) {
	std::move(
		fullHeightValue
	) | rpl::on_next([this](int fullHeight) {
		// Make icon center be on 1/3 height.
		auto iconCenter = fullHeight / 3;
		auto iconHeight = st::infoEmptyFile.height();
		auto iconTop = iconCenter - iconHeight / 2;
		_height = iconTop + st::infoEmptyIconTop;
		resizeToWidth(width());
	}, lifetime());
}

void EmptyWidget::setSearchQuery(const QString &query) {
	_query = query;
	_text->setText(_filtered
		? tr::lng_downloads_filter_empty(tr::now)
		: _query.isEmpty()
		? tr::lng_media_file_empty(tr::now)
		: tr::lng_media_file_empty_search(tr::now));
	resizeToWidth(width());
}

void EmptyWidget::setFiltered(bool filtered) {
	_filtered = filtered;
	setSearchQuery(_query);
}

int EmptyWidget::resizeGetHeight(int newWidth) {
	auto labelTop = _height - st::infoEmptyLabelTop;
	auto labelWidth = newWidth - 2 * st::infoEmptyLabelSkip;
	_text->resizeToNaturalWidth(labelWidth);

	auto labelLeft = (newWidth - _text->width()) / 2;
	_text->moveToLeft(labelLeft, labelTop, newWidth);

	update();
	return _height;
}

void EmptyWidget::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);

	const auto iconLeft = (width() - st::infoEmptyFile.width()) / 2;
	const auto iconTop = height() - st::infoEmptyIconTop;
	st::infoEmptyFile.paint(p, iconLeft, iconTop, width());
}

InnerWidget::InnerWidget(
	QWidget *parent,
	not_null<Controller*> controller)
: RpWidget(parent)
, _controller(controller)
, _empty(this) {
	_empty->heightValue(
	) | rpl::on_next(
		[this] { refreshHeight(); },
		_empty->lifetime());
	_list = setupList();
}

void InnerWidget::visibleTopBottomUpdated(
		int visibleTop,
		int visibleBottom) {
	setChildVisibleTopBottom(_list, visibleTop, visibleBottom);
}

void InnerWidget::setManagement(not_null<Ui::RpWidget*> management) {
	Expects(!_management);
	_management = management;
	_management->heightValue() | rpl::on_next([=] {
		refreshHeight();
	}, lifetime());
	resizeToWidth(width());
}

void InnerWidget::setManagementVisible(bool visible) {
	if (_management->isHidden() == visible) {
		_management->setVisible(visible);
		refreshHeight();
	}
}

bool InnerWidget::showInternal(not_null<Memento*> memento) {
	if (memento->section().type() == Section::Type::Downloads) {
		restoreState(memento);
		return true;
	}
	return false;
}

object_ptr<Media::ListWidget> InnerWidget::setupList() {
	auto provider = std::make_unique<Provider>(_controller);
	_provider = provider.get();
	auto result = object_ptr<Media::ListWidget>(this, _controller, std::move(provider));
	result->setAccessibleName(tr::lng_downloads_section(tr::now));
	result->setReorderDescriptor({
		.filter = [=](HistoryItem *item) { return _provider->canReorder(item); },
		.target = [=](HistoryItem *from, HistoryItem *to) { return _provider->canDrop(from, to); },
		.saveItems = [=](HistoryItem *from, HistoryItem *to) {
			auto &manager = Core::App().downloadManager();
			const auto outcome = manager.moveQueuedDownloadTo(manager.pendingIdForRow(from), manager.pendingIdForRow(to));
			if (outcome != Storage::DownloadQueueResult::Applied) {
				_controller->parentController()->showToast(Data::ManagedDownloadError(outcome));
			}
		},
		.keyMove = [=](const HistoryItem *item, int key) {
			using Move = Data::DownloadQueueMove;
			const auto move = (key == Qt::Key_Up) ? std::make_optional(Move::Up)
				: (key == Qt::Key_Down) ? std::make_optional(Move::Down)
				: (key == Qt::Key_Home) ? std::make_optional(Move::First)
				: (key == Qt::Key_End) ? std::make_optional(Move::Last) : std::nullopt;
			if (!item || !move || !Core::App().downloadSettings().advancedQueueMode()) {
				return false;
			}
			auto &manager = Core::App().downloadManager();
			const auto id = manager.pendingIdForRow(item);
			const auto view = manager.pendingView(id);
			if (!view || !view->queue || !view->queueEditable || view->managedPermit) {
				return false;
			}
			const auto outcome = manager.moveQueuedDownload(id, *move);
			if (outcome != Storage::DownloadQueueResult::Applied) {
				_controller->parentController()->showToast(Data::ManagedDownloadError(outcome));
			}
			return true;
		},
		.enabled = [=] { return _provider->canDragQueue(); },
	});
	result->heightValue(
	) | rpl::on_next(
		[this] { refreshHeight(); },
		result->lifetime());
	using namespace rpl::mappers;
	result->scrollToRequests(
	) | rpl::map([widget = result.data()](int to) {
		return Ui::ScrollToRequest {
			widget->y() + to,
			-1
		};
	}) | rpl::start_to_stream(
		_scrollToRequests,
		result->lifetime());
	_selectedLists.fire(result->selectedListValue());
	_listTops.fire(result->topValue());
	_controller->searchQueryValue(
	) | rpl::on_next([this](const QString &query) {
		_empty->setSearchQuery(query);
	}, result->lifetime());
	return result;
}

void InnerWidget::saveState(not_null<Memento*> memento) {
	_list->saveState(&memento->media());
}

void InnerWidget::restoreState(not_null<Memento*> memento) {
	_list->restoreState(&memento->media());
}

rpl::producer<SelectedItems> InnerWidget::selectedListValue() const {
	return _selectedLists.events_starting_with(
		_list->selectedListValue()
	) | rpl::flatten_latest();
}

void InnerWidget::selectionAction(SelectionAction action) {
	_list->selectionAction(action);
}

void InnerWidget::setDownloadFilter(Storage::DownloadFilter filter) {
	selectionAction(SelectionAction::Clear);
	_empty->setFiltered(filter != Storage::DownloadFilter::All);
	_provider->setDownloadFilter(filter);
}

void InnerWidget::selectAllResults() {
	_list->selectAll();
}

InnerWidget::~InnerWidget() = default;

int InnerWidget::resizeGetHeight(int newWidth) {
	_inResize = true;
	auto guard = gsl::finally([this] { _inResize = false; });

	_list->resizeToWidth(newWidth);
	_empty->resizeToWidth(newWidth);
	if (_management) {
		_management->resizeToWidth(newWidth);
	}
	return recountHeight();
}

void InnerWidget::refreshHeight() {
	if (_inResize) {
		return;
	}
	_inResize = true;
	const auto guard = gsl::finally([=] { _inResize = false; });
	resize(width(), recountHeight());
}

int InnerWidget::recountHeight() {
	auto top = (_management && !_management->isHidden())
		? _management->height()
		: 0;
	auto listHeight = 0;
	if (_list) {
		_list->moveToLeft(0, top);
		listHeight = _list->heightNoMargins();
		top += listHeight;
	}
	if (listHeight > 0) {
		_empty->hide();
	} else {
		_empty->show();
		_empty->moveToLeft(0, top);
		top += _empty->heightNoMargins();
	}
	return top;
}

void InnerWidget::setScrollHeightValue(rpl::producer<int> value) {
	using namespace rpl::mappers;
	_empty->setFullHeight(rpl::combine(
		std::move(value),
		_listTops.events_starting_with(
			_list->topValue()
		) | rpl::flatten_latest(),
		_1 - _2));
}

rpl::producer<Ui::ScrollToRequest> InnerWidget::scrollToRequests() const {
	return _scrollToRequests.events();
}

} // namespace Info::Downloads
