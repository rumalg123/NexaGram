/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/unique_qptr.h"
#include "base/weak_ptr.h"
#include "ui/widgets/buttons.h"

class History;

namespace ChatHelpers {
class Show;
} // namespace ChatHelpers

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Ui::Toast {
struct Config;
class Instance;
} // namespace Ui::Toast

namespace HistoryView {

enum class ChannelBarState : uchar {
	None,
	AddToNews,
	AddedToNews,
	AddedToChats,
};

class ChannelBarButton final : public Ui::FlatButton {
public:
	ChannelBarButton(
		QWidget *parent,
		const QString &text,
		const style::FlatButton &st);
	~ChannelBarButton();

	[[nodiscard]] ChannelBarState channelState() const;
	void setChannelState(ChannelBarState state, bool muted = false);
	void showMenu(Fn<void(not_null<Ui::PopupMenu*>)> fill);

	void bindVisit(not_null<QWidget*> list);
	[[nodiscard]] QWidget *visit() const;
	void showMoveToast(Ui::Toast::Config &&config);

protected:
	void paintEvent(QPaintEvent *e) override;
	void hideEvent(QHideEvent *e) override;

private:
	void hideMenu();
	void hideMoveToast();

	const style::FlatButton &_st;
	base::unique_qptr<Ui::PopupMenu> _menu;
	QPointer<QWidget> _visit;
	base::weak_ptr<Ui::Toast::Instance> _toast;
	rpl::lifetime _labelLifetime;
	QString _label;
	ChannelBarState _channelState = ChannelBarState::None;
	bool _muted = false;

};

class ChannelJoinBar final : public Ui::RpWidget {
public:
	ChannelJoinBar(
		QWidget *parent,
		Fn<std::shared_ptr<ChatHelpers::Show>()> show);
	~ChannelJoinBar() override;

	void setHistory(History *history);
	[[nodiscard]] not_null<ChannelBarButton*> feedbackButton() const;
	[[nodiscard]] bool addToChats();
	void setClickedCallback(Fn<void()> callback);
	void setOverlayWidth(Qt::AlignmentFlag side, int width);
	void clearState();

protected:
	void paintEvent(QPaintEvent *e) override;
	void hideEvent(QHideEvent *e) override;

private:
	void updateButtonsGeometry();
	void addToNews();
	void showNewsMenu();

	const Fn<std::shared_ptr<ChatHelpers::Show>()> _show;
	const not_null<ChannelBarButton*> _join;
	const not_null<Ui::FlatButton*> _news;
	const not_null<Ui::IconButton*> _more;
	History *_history = nullptr;
	ChannelBarState _state = ChannelBarState::None;
	int _leadingOverlayWidth = 0;
	int _trailingOverlayWidth = 0;
	base::unique_qptr<Ui::PopupMenu> _menu;

};

void UpdateMuteBarButton(
	not_null<ChannelBarButton*> button,
	not_null<History*> history);
bool HandleChannelBarClick(
	not_null<ChannelBarButton*> button,
	not_null<ChannelBarButton*> feedbackOwner,
	not_null<History*> history,
	std::shared_ptr<ChatHelpers::Show> show);

} // namespace HistoryView
