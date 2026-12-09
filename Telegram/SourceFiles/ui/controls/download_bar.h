/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "ui/effects/radial_animation.h"
#include "ui/text/text.h"
#include "ui/widgets/shadow.h"
#include "ui/wrap/slide_wrap.h"

#include <optional>

class QPainter;

namespace Ui {

class RippleButton;

struct DownloadBarProgress {
	int64 ready = 0;
	int64 total = 0;
	bool resumable = false;
	bool operator==(const DownloadBarProgress &) const = default;
};

struct DownloadBarContent {
	TextWithEntities singleName;
	QImage singleThumbnail;
	int count = 0;
	int done = 0;
	int pending = 0;
	int transferring = 0;
	QString managedRemaining;
};

class DownloadBar final {
public:
	DownloadBar(
		not_null<QWidget*> parent,
		rpl::producer<DownloadBarProgress> progress);
	~DownloadBar();

	void show(DownloadBarContent &&content);

	[[nodiscard]] bool isHidden() const;
	[[nodiscard]] int height() const;
	[[nodiscard]] rpl::producer<int> heightValue() const;
	[[nodiscard]] rpl::producer<bool> shownValue() const;
	void setGeometry(int left, int top, int width, int height);

	[[nodiscard]] rpl::producer<> clicks() const;

	[[nodiscard]] rpl::lifetime &lifetime();

private:
	void paint(QPainter &p, QRect clip);
	void refreshIcon();
	void refreshThumbnail();
	void refreshInfo(const DownloadBarProgress &progress);
	void refreshProgress();
	void repaintProgress();
	[[nodiscard]] QRect progressRect() const;
	void radialAnimationCallback(crl::time now);
	[[nodiscard]] float64 computeProgress() const;

	SlideWrap<RippleButton> _button;
	PlainShadow _shadow;
	DownloadBarContent _content;
	rpl::variable<DownloadBarProgress> _progress;
	Ui::Animations::Simple _finishedAnimation;
	Ui::Animations::Simple _confirmedAnimation;
	std::optional<DownloadBarProgress> _confirmedProgress;
	bool _finished = false;
	QImage _documentIconLarge;
	QImage _documentIcon;
	QImage _documentIconDone;
	qint64 _thumbnailCacheKey = 0;
	QImage _thumbnailLarge;
	QImage _thumbnail;
	QImage _thumbnailDone;
	Text::String _title;
	Text::String _info;
	TextWithEntities _infoText;
	RadialAnimation _radial;

};

} // namespace Ui
