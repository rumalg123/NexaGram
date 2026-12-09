/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "history/view/controls/history_view_channel_bar.h"

#include "api/api_chat_participants.h"
#include "api/api_news_feed.h"
#include "apiwrap.h"
#include "chat_helpers/compose/compose_show.h"
#include "core/application.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "history/history.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "menu/menu_mute.h"
#include "ui/boxes/confirm_box.h"
#include "ui/toast/toast.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/menu/menu_add_action_callback_factory.h"
#include "ui/widgets/popup_menu.h"
#include "ui/qt_object_factory.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"

#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtGui/QTextOption>

#include "styles/style_chat_helpers.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

namespace HistoryView {
namespace {

struct Feedback {
	QPointer<ChannelBarButton> owner;
	QPointer<QWidget> visit;
};

[[nodiscard]] ChannelBarState CurrentState(not_null<ChannelData*> channel) {
	if (!Api::UsesNewsSubscription(channel)
		|| channel->isForbidden()
		|| channel->isCommunity()) {
		return ChannelBarState::None;
	} else if (channel->inNews()) {
		return ChannelBarState::AddedToNews;
	} else if (!channel->amIn()) {
		return ChannelBarState::AddToNews;
	} else if (!channel->canPostMessages()) {
		return ChannelBarState::AddedToChats;
	}
	return ChannelBarState::None;
}

[[nodiscard]] QRect MenuBounds(not_null<QWidget*> widget) {
	const auto window = widget->window();
	const auto result = QRect(window->mapToGlobal(QPoint()), window->size());
	const auto screen = window->screen();
	const auto bounded = screen
		? result.intersected(screen->availableGeometry())
		: result;
	return bounded.isEmpty() ? result : bounded;
}

base::unique_qptr<Ui::PopupMenu> ShowBarMenu(
		not_null<Ui::RpWidget*> button,
		Fn<void(not_null<Ui::PopupMenu*>)> fill) {
	auto menu = base::make_unique_q<Ui::PopupMenu>(
		button,
		st::popupMenuWithIcons);
	fill(menu.get());
	menu->setForcedVerticalOrigin(Ui::PopupMenu::VerticalOrigin::Bottom);

	const auto bar = QRect(button->mapToGlobal(QPoint()), button->size());
	const auto bounds = MenuBounds(button);
	const auto anchor = QPoint(bar.x() + bar.width() / 2, bar.y());
	if (!menu->prepareGeometryFor(anchor)) {
		return nullptr;
	}
	if (menu->inner().width() > bounds.width()) {
		const auto &padding = st::popupMenuWithIcons.scrollPadding;
		const auto width = bounds.width() - padding.left() - padding.right();
		if (width <= 0) {
			return nullptr;
		}
		menu->setForceWidth(width);
		if (!menu->prepareGeometryFor(anchor)) {
			return nullptr;
		}
	}
	const auto inner = menu->inner();
	const auto left = std::clamp(
		bar.x() + (bar.width() - inner.width()) / 2,
		bounds.x(),
		std::max(bounds.x(), bounds.x() + bounds.width() - inner.width()));
	menu->move(left - inner.x(), bar.y() - inner.height() - inner.y());
	menu->popupPrepared();
	return menu;
}

void DismissOnChanges(
		not_null<Ui::PopupMenu*> menu,
		not_null<History*> history) {
	using PeerFlag = Data::PeerUpdate::Flag;
	const auto changes = &history->session().changes();
	rpl::merge(
		changes->peerUpdates(
			history->peer,
			PeerFlag::ChannelAmIn | PeerFlag::Rights | PeerFlag::Notifications
		) | rpl::to_empty,
		changes->historyUpdates(
			history,
			Data::HistoryUpdate::Flag::Folder
		) | rpl::to_empty
	) | rpl::on_next([=] {
		menu->hideMenu();
	}, menu->lifetime());
}

[[nodiscard]] ChannelBarButton *FeedbackOwner(
		const Feedback &feedback,
		not_null<ChannelData*> channel) {
	const auto owner = feedback.owner.data();
	return (owner
		&& feedback.visit
		&& owner->visit() == feedback.visit
		&& Api::UsesNewsSubscription(channel))
		? owner
		: nullptr;
}

[[nodiscard]] Ui::Toast::Config MoveToast(
		tr::phrase<> text,
		not_null<const style::icon*> icon) {
	return {
		.text = text(tr::now, tr::rich),
		.icon = icon,
		.attach = RectPart::Bottom,
	};
}

[[nodiscard]] Fn<void()> MoveDone(
		const Feedback &feedback,
		not_null<ChannelData*> channel,
		tr::phrase<> text,
		not_null<const style::icon*> icon) {
	return [=] {
		if (const auto owner = FeedbackOwner(feedback, channel)) {
			owner->showMoveToast(MoveToast(text, icon));
		}
	};
}

void AddToNews(
		not_null<ChannelData*> channel,
		const Feedback &feedback) {
	channel->session().api().joinChannel(
		channel,
		ApiWrap::JoinChannelMode::News,
		[=] {
			const auto owner = FeedbackOwner(feedback, channel);
			if (!owner) {
				return;
			}
			owner->showMoveToast(MoveToast(
				tr::lng_channel_added_to_news_toast,
				&st::historyChannelBarNewsToastIcon));
			channel->session().api().chatParticipants().applyInNews(
				channel,
				true);
		});
}

void AddToChats(
		not_null<ChannelData*> channel,
		const Feedback &feedback) {
	channel->session().api().joinChannel(
		channel,
		ApiWrap::JoinChannelMode::Chats,
		MoveDone(
			feedback,
			channel,
			tr::lng_channel_added_to_chats_toast,
			&st::historyChannelBarChatsToastIcon));
}

void RemoveFromNews(
		not_null<ChannelData*> channel,
		const Feedback &feedback,
		std::shared_ptr<ChatHelpers::Show> show) {
	if (CurrentState(channel) != ChannelBarState::AddedToNews) {
		return;
	}
	const auto leave = [=] {
		channel->session().api().leaveChannel(channel, [=] {
			const auto owner = FeedbackOwner(feedback, channel);
			if (!owner) {
				return;
			}
			channel->session().api().chatParticipants().applyInNews(
				channel,
				false);
			auto toast = MoveToast(
				tr::lng_channel_removed_from_news_toast,
				&st::historyChannelBarNewsRemoveToastIcon);
			// Losing access to a private channel closes its chat.
			if (!channel->amParticipant() && !channel->isPublic()) {
				const auto window = Core::App().findWindow(owner);
				const auto thread = window ? window->id().thread : nullptr;
				if (window && (!thread || thread->peer() != channel)) {
					window->showToast(std::move(toast));
					return;
				}
				toast.title = channel->name();
				const auto account = not_null(&channel->account());
				const auto primary = Core::App().windowFor(account);
				if (primary
					&& primary->maybeSession() == &channel->session()
					&& !primary->locked()) {
					primary->showToast(std::move(toast));
				}
			} else {
				owner->showMoveToast(std::move(toast));
			}
		});
	};
	if (channel->hasUsername()) {
		leave();
		return;
	}
	show->showBox(Ui::MakeConfirmBox({
		.text = tr::lng_channel_remove_from_news_sure(),
		.confirmed = [=](Fn<void()> close) {
			if (CurrentState(channel) == ChannelBarState::AddedToNews) {
				leave();
			}
			close();
		},
		.confirmText = tr::lng_box_remove(),
		.confirmStyle = &st::attentionBoxButton,
		.title = tr::lng_channel_remove_from_news(),
	}));
}

void FillChatsMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<History*> history,
		not_null<ChannelData*> channel,
		const Feedback &feedback,
		std::shared_ptr<ChatHelpers::Show> show) {
	const auto allowed = [=] {
		return (CurrentState(channel) == ChannelBarState::AddedToChats);
	};
	const auto canArchive = [=] {
		return Window::CanArchive(history, channel);
	};
	const auto addAction = Ui::Menu::CreateAddActionCallback(menu);
	const auto muted = history->muted();
	addAction((muted
		? tr::lng_channel_notify(tr::now)
		: tr::lng_channel_do_not_notify(tr::now)), [=] {
		if (allowed() && history->muted() == muted) {
			MuteMenu::ToggleMuteForever(history);
		}
	}, muted ? &st::menuIconUnmute : &st::menuIconMute);
	const auto archived = Window::IsArchived(history);
	const auto archive = addAction((archived
		? tr::lng_archived_remove(tr::now)
		: tr::lng_archived_add(tr::now)), [=] {
		if (allowed()
			&& canArchive()
			&& Window::IsArchived(history) == archived) {
			Window::ToggleHistoryArchived(show, history, !archived);
		}
	}, archived ? &st::menuIconUnarchive : &st::menuIconArchive);
	archive->setEnabled(canArchive());
	if (!channel->amCreator()) {
		addAction({
			.text = tr::lng_channel_move_to_news(tr::now),
			.handler = [=] {
				if (allowed()) {
					channel->session().api().moveChannelToNews(
						channel,
						MoveDone(
							feedback,
							channel,
							tr::lng_channel_removed_from_chats_toast,
							&st::historyChannelBarChatsToastIcon));
				}
			},
			.icon = &st::menuIconNews,
		});
	}
}

} // namespace

ChannelBarButton::ChannelBarButton(
	QWidget *parent,
	const QString &text,
	const style::FlatButton &st)
: FlatButton(parent, text, st)
, _st(st) {
	setFocusPolicy(Qt::TabFocus);
}

ChannelBarButton::~ChannelBarButton() = default;

ChannelBarState ChannelBarButton::channelState() const {
	return _channelState;
}

void ChannelBarButton::setChannelState(ChannelBarState state, bool muted) {
	hideMenu();
	if (state == ChannelBarState::None) {
		hideMoveToast();
	}
	_muted = muted;
	if (_channelState != state) {
		_channelState = state;
		setIsMenuButton(state == ChannelBarState::AddedToChats);
		if (state == ChannelBarState::None) {
			_labelLifetime.destroy();
		} else {
			_labelLifetime = tr::lng_channel_added_to_chats(
				tr::upper
			) | rpl::on_next([=](const QString &label) {
				_label = label;
				setText(label);
			});
		}
	}
	update();
}

void ChannelBarButton::showMenu(Fn<void(not_null<Ui::PopupMenu*>)> fill) {
	if (!_menu) {
		_menu = ShowBarMenu(this, std::move(fill));
	}
}

void ChannelBarButton::hideMenu() {
	if (_menu) {
		_menu->hideMenu();
	}
}

void ChannelBarButton::bindVisit(not_null<QWidget*> list) {
	_visit = list.get();
	hideMoveToast();
}

QWidget *ChannelBarButton::visit() const {
	return _visit.data();
}

void ChannelBarButton::showMoveToast(Ui::Toast::Config &&config) {
	hideMoveToast();
	_toast = Ui::Toast::Show(_visit->parentWidget(), std::move(config));
}

void ChannelBarButton::hideMoveToast() {
	if (const auto strong = base::take(_toast).get()) {
		strong->hide();
	}
}

void ChannelBarButton::paintEvent(QPaintEvent *e) {
	if (_channelState == ChannelBarState::None) {
		FlatButton::paintEvent(e);
		return;
	}
	auto p = QPainter(this);

	const auto over = isOver();
	const auto inner = QRect(0, height() - _st.height, width(), _st.height);
	p.fillRect(inner, over ? _st.overBgColor : _st.bgColor);

	paintRipple(p, 0, 0);

	const auto &font = over ? _st.overFont : _st.font;
	p.setFont(font);
	p.setRenderHint(QPainter::TextAntialiasing);

	const auto &leading = _muted
		? st::historyChannelBarMutedIcon
		: st::historyChannelBarUnmutedIcon;
	const auto &trailing = st::historyChannelBarArrowIcon;
	const auto leadingSkip = st::historyChannelBarBellSkip;
	const auto trailingSkip = st::historyChannelBarArrowSkip;
	const auto leadingWidth = leading.width();
	const auto trailingWidth = trailing.width();
	const auto edge = std::max(
		st::historyGiftToChannel.width,
		st::historyDirectMessage.width);
	const auto available = std::max(
		width()
			- 2 * edge
			- leadingWidth
			- leadingSkip
			- trailingSkip
			- trailingWidth,
		0);
	const auto full = font->width(_label);
	const auto fits = (full <= available);
	const auto label = fits ? _label : font->elided(_label, available);
	const auto labelWidth = fits ? full : font->width(label);
	const auto group = leadingWidth
		+ leadingSkip
		+ labelWidth
		+ trailingSkip
		+ trailingWidth;
	const auto outer = width();
	const auto left = (outer - group) / 2;
	const auto textLeft = left + leadingWidth + leadingSkip;
	leading.paint(
		p,
		left,
		inner.y() + (_st.height - leading.height()) / 2,
		outer);
	p.setPen(st::historyChannelBarFg);
	auto option = QTextOption(style::al_top);
	option.setWrapMode(QTextOption::NoWrap);
	p.drawText(
		style::rtlrect(
			textLeft,
			inner.y() + _st.textTop,
			labelWidth,
			_st.height - _st.textTop,
			outer),
		label,
		option);
	trailing.paint(
		p,
		textLeft + labelWidth + trailingSkip,
		inner.y() + (_st.height - trailing.height()) / 2,
		outer);
}

void ChannelBarButton::hideEvent(QHideEvent *e) {
	hideMenu();
	FlatButton::hideEvent(e);
}

ChannelJoinBar::ChannelJoinBar(
		QWidget *parent,
		Fn<std::shared_ptr<ChatHelpers::Show>()> show)
: RpWidget(parent)
, _show(std::move(show))
, _join(Ui::CreateChild<ChannelBarButton>(
	this,
	QString(),
	st::historyComposeButton))
, _news(Ui::CreateChild<Ui::FlatButton>(
	this,
	QString(),
	st::historyChannelJoinNews))
, _more(Ui::CreateChild<Ui::IconButton>(this, st::historyChannelJoinMore)) {
	setVisualTabOrder(true);
	_join->setFocusPolicy(Qt::TabFocus);
	_news->setFocusPolicy(Qt::TabFocus);
	_more->setFocusPolicy(Qt::TabFocus);
	_more->setIsMenuButton(true);
	_news->setClickedCallback([=] { addToNews(); });
	_more->setClickedCallback([=] { showNewsMenu(); });
	Lang::Updated(
	) | rpl::on_next([=] { setHistory(_history); }, lifetime());
	sizeValue(
	) | rpl::on_next([=] { updateButtonsGeometry(); }, lifetime());
	setHistory(nullptr);
}

ChannelJoinBar::~ChannelJoinBar() = default;

void ChannelJoinBar::setHistory(History *history) {
	const auto channel = history ? history->peer->asChannel() : nullptr;
	const auto state = channel
		? CurrentState(channel)
		: ChannelBarState::None;
	if (_menu && (_history != history || _state != state)) {
		_menu->hideMenu();
	}
	if (_history != history || _state != state) {
		clearState();
	}
	_history = history;
	_state = state;
	_join->setText(_state == ChannelBarState::AddedToNews
		? tr::lng_channel_add_to_chats(tr::now, tr::upper)
		: (!channel || channel->isBroadcast())
		? tr::lng_profile_join_channel(tr::now, tr::upper)
		: (channel->requestToJoin() && !channel->amCreator())
		? tr::lng_profile_apply_to_join_group(tr::now, tr::upper)
		: tr::lng_profile_join_group(tr::now, tr::upper));
	_news->setText(tr::lng_channel_add_to_news(tr::now, tr::upper));
	_more->setAccessibleName(tr::lng_chat_menu(tr::now));
	updateButtonsGeometry();
}

not_null<ChannelBarButton*> ChannelJoinBar::feedbackButton() const {
	return _join;
}

bool ChannelJoinBar::addToChats() {
	const auto channel = _history ? _history->peer->asBroadcast() : nullptr;
	if (!channel || CurrentState(channel) != ChannelBarState::AddedToNews) {
		return false;
	}
	AddToChats(channel, { .owner = _join.get(), .visit = _join->visit() });
	return true;
}

void ChannelJoinBar::setClickedCallback(Fn<void()> callback) {
	_join->setClickedCallback(std::move(callback));
}

void ChannelJoinBar::setOverlayWidth(Qt::AlignmentFlag side, int width) {
	auto &current = (side == Qt::AlignTrailing)
		? _trailingOverlayWidth
		: _leadingOverlayWidth;
	if (current != width) {
		current = width;
		updateButtonsGeometry();
	}
}

void ChannelJoinBar::clearState() {
	_join->clearState();
	_news->clearState();
	_more->clearState();
}

void ChannelJoinBar::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(e->rect(), st::historyComposeButton.bgColor);
}

void ChannelJoinBar::hideEvent(QHideEvent *e) {
	if (_menu) {
		_menu->hideMenu();
	}
	RpWidget::hideEvent(e);
}

void ChannelJoinBar::updateButtonsGeometry() {
	const auto left = std::min(_leadingOverlayWidth, width());
	const auto available = std::max(
		width() - left - _trailingOverlayWidth,
		0);
	const auto padding = 2 * st::historyChannelJoinPadding;
	const auto newsMinimum = _news->textWidth() + padding;
	const auto showNews = (_state == ChannelBarState::AddToNews)
		&& (available >= _join->textWidth() + padding + newsMinimum);
	const auto compactWidth = std::min(
		st::historyChannelJoinMore.width,
		available / 2);
	const auto showMore = (_state == ChannelBarState::AddedToNews
		|| (_state == ChannelBarState::AddToNews && !showNews))
		&& (compactWidth > 0);
	const auto moreFocused = _more->hasFocus();
	const auto newsFocused = _news->hasFocus();
	const auto secondaryWidth = showNews
		? std::max(newsMinimum, available / 3)
		: showMore
		? compactWidth
		: 0;
	const auto joinWidth = available - secondaryWidth;
	_join->setGeometry(myrtlrect(left, 0, joinWidth, height()));
	const auto secondaryRect = myrtlrect(
		left + joinWidth,
		0,
		secondaryWidth,
		height());
	_news->setGeometry(secondaryRect);
	_more->setGeometry(secondaryRect);
	_news->setVisible(showNews);
	_more->setVisible(showMore);
	if (!showMore && _menu) {
		_menu->hideMenu();
	}
	if (newsFocused && !showNews) {
		if (showMore) {
			_more->setFocus();
		} else {
			_join->setFocus();
		}
	} else if (moreFocused && !showMore) {
		if (showNews) {
			_news->setFocus();
		} else {
			_join->setFocus();
		}
	}
}

void ChannelJoinBar::addToNews() {
	const auto channel = _history ? _history->peer->asBroadcast() : nullptr;
	if (channel && CurrentState(channel) == ChannelBarState::AddToNews) {
		AddToNews(channel, { .owner = _join.get(), .visit = _join->visit() });
	}
}

void ChannelJoinBar::showNewsMenu() {
	const auto history = _history;
	const auto channel = history ? history->peer->asBroadcast() : nullptr;
	if (_menu || !channel || CurrentState(channel) != _state) {
		return;
	} else if (_state != ChannelBarState::AddToNews
		&& _state != ChannelBarState::AddedToNews) {
		return;
	}
	_menu = ShowBarMenu(_more.get(), [=](not_null<Ui::PopupMenu*> menu) {
		const auto addAction = Ui::Menu::CreateAddActionCallback(menu);
		if (_state == ChannelBarState::AddToNews) {
			addAction(
				tr::lng_channel_add_to_news(tr::now),
				[=] {
					if (_history == history) {
						addToNews();
					}
				},
				&st::menuIconNews);
		} else {
			addAction({
				.text = tr::lng_channel_remove_from_news(tr::now),
				.handler = [=] {
					if (_history == history) {
						RemoveFromNews(
							channel,
							{ .owner = _join.get(), .visit = _join->visit() },
							_show());
					}
				},
				.icon = &st::menuIconNewsRemoveAttention,
				.isAttention = true,
			});
		}
		DismissOnChanges(menu, history);
	});
}

void UpdateMuteBarButton(
		not_null<ChannelBarButton*> button,
		not_null<History*> history) {
	const auto muted = history->muted();
	if (const auto channel = history->peer->asBroadcast()) {
		if (CurrentState(channel) == ChannelBarState::AddedToChats) {
			button->setChannelState(ChannelBarState::AddedToChats, muted);
			return;
		}
	}
	button->setChannelState(ChannelBarState::None);
	button->setText(muted
		? tr::lng_channel_unmute(tr::now, tr::upper)
		: tr::lng_channel_mute(tr::now, tr::upper));
}

bool HandleChannelBarClick(
		not_null<ChannelBarButton*> button,
		not_null<ChannelBarButton*> feedbackOwner,
		not_null<History*> history,
		std::shared_ptr<ChatHelpers::Show> show) {
	const auto channel = history->peer->asBroadcast();
	if (!channel) {
		return false;
	}
	const auto feedback = Feedback{
		.owner = feedbackOwner.get(),
		.visit = feedbackOwner->visit(),
	};
	const auto state = button->channelState();
	if (state != CurrentState(channel)) {
		return true;
	} else if (state == ChannelBarState::None) {
		return false;
	}
	button->showMenu([=](not_null<Ui::PopupMenu*> menu) {
		FillChatsMenu(menu, history, channel, feedback, show);
		DismissOnChanges(menu, history);
	});
	return true;
}

} // namespace HistoryView
