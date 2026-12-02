/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "ui/controls/download_bar.h"

#include "lang/lang_keys.h"
#include "storage/download_presentation.h"
#include "ui/image/image_prepare.h"
#include "ui/text/format_values.h"
#include "ui/text/text_utilities.h"
#include "ui/widgets/buttons.h"
#include "ui/painter.h"

#include "styles/style_dialogs.h"

namespace Ui {
namespace {

constexpr auto kConfirmedProgressDuration = crl::time(180);

[[nodiscard]] QImage Make(const QImage &image, int size) {
	if (image.isNull()) {
		return QImage();
	}
	auto result = image.scaledToWidth(
		size * style::DevicePixelRatio(),
		Qt::SmoothTransformation);
	result.setDevicePixelRatio(style::DevicePixelRatio());
	return result;
}

} // namespace

DownloadBar::DownloadBar(
	not_null<QWidget*> parent,
	rpl::producer<DownloadBarProgress> progress)
: _button(
	parent,
	object_ptr<RippleButton>(parent, st::dialogsMenuToggle.ripple))
, _shadow(parent)
, _progress(std::move(progress))
, _radial([=](crl::time now) { radialAnimationCallback(now); }) {
	_button.hide(anim::type::instant);
	_shadow.showOn(_button.shownValue());
	_button.setDirectionUp(false);
	_button.entity()->resize(0, st::downloadBarHeight);
	_button.entity()->paintRequest(
	) | rpl::on_next([=](QRect clip) {
		auto p = Painter(_button.entity());
		paint(p, clip);
	}, lifetime());

	style::PaletteChanged(
	) | rpl::on_next([=] {
		refreshIcon();
	}, lifetime());
	refreshIcon();

	_progress.value(
	) | rpl::on_next([=](const DownloadBarProgress &progress) {
		refreshProgress();
		refreshInfo(progress);
	}, lifetime());
	anim::Disables() | rpl::on_next([=](bool disabled) {
		if (disabled && _confirmedProgress) {
			_confirmedAnimation.stop();
			repaintProgress();
		}
	}, lifetime());
}

DownloadBar::~DownloadBar() = default;

void DownloadBar::show(DownloadBarContent &&content) {
	if (!content.count) {
		_content = {};
		refreshProgress();
		_button.toggle(false, anim::type::normal);
		return;
	}
	_button.toggle(true, anim::type::normal);
	_content = content;
	const auto finished = (_content.done == _content.count);
	if (_finished != finished) {
		_finished = finished;
		_finishedAnimation.start(
			[=] { _button.update(); },
			_finished ? 0. : 1.,
			_finished ? 1. : 0.,
			st::widgetFadeDuration);
	}
	refreshThumbnail();
	_title.setMarkedText(
		st::defaultTextStyle,
		(content.count > 1
			? tr::bold(
				tr::lng_profile_files(tr::now, lt_count, content.count))
			: content.singleName));
	refreshProgress();
	refreshInfo(_progress.current());
	_button.entity()->update();
}

void DownloadBar::refreshThumbnail() {
	if (_content.singleThumbnail.isNull()) {
		_thumbnail = _thumbnailDone = QImage();
		_thumbnailCacheKey = 0;
		return;
	}
	const auto cacheKey = _content.singleThumbnail.cacheKey();
	if (_thumbnailCacheKey == cacheKey) {
		return;
	}
	_thumbnailCacheKey = cacheKey;
	_thumbnailLarge = _content.singleThumbnail;
	_thumbnailLarge.detach();
	const auto width = _thumbnailLarge.width();
	const auto height = _thumbnailLarge.height();
	if (width != height) {
		const auto size = std::min(width, height);
		_thumbnailLarge = _thumbnailLarge.copy(
			(width - size) / 2,
			(height - size) / 2,
			size,
			size);
	}
	const auto size = st::downloadLoadingSize;
	const auto added = 3 * st::downloadLoadingLine;
	const auto loadingsize = size;
	const auto donesize = size + (added - st::downloadLoadingLine) * 2;
	const auto make = [&](int size) {
		return Images::Circle(Make(_thumbnailLarge, size));
	};
	_thumbnail = make(loadingsize);
	_thumbnailDone = make(donesize);
	_thumbnailLarge = Images::Circle(std::move(_thumbnailLarge));
}

void DownloadBar::refreshIcon() {
	_documentIconLarge = st::downloadIconDocument.instance(
		st::windowFgActive->c,
		style::kScaleMax / style::DevicePixelRatio());
	_documentIcon = Make(_documentIconLarge, st::downloadIconSize);
	_documentIconDone = Make(_documentIconLarge, st::downloadIconSizeDone);
}

void DownloadBar::refreshInfo(const DownloadBarProgress &progress) {
	if (!_content.count) {
		return;
	}
	auto text = !_content.managedRemaining.isEmpty()
			? Text::Link(tr::lng_downloads_sidebar_progress(tr::now,
				lt_size, FormatDownloadText(progress.ready, progress.total),
				lt_status, _content.managedRemaining))
			: _content.pending && !_content.transferring
			? Text::Link(tr::lng_downloads_pending_tray(tr::now))
			: progress.ready < progress.total
			? tr::marked(
				FormatDownloadText(progress.ready, progress.total))
			: Text::Link((_content.count > 1)
				? tr::lng_downloads_view_in_section(tr::now)
				: tr::lng_downloads_view_in_chat(tr::now));
	if (_infoText == text) {
		return;
	}
	_infoText = std::move(text);
	_info.setMarkedText(st::downloadInfoStyle, _infoText);
	const auto button = _button.entity();
	const auto top = st::downloadInfoTop;
	button->update(0, top, button->width(), button->height() - top);
}

void DownloadBar::refreshProgress() {
	const auto progress = _progress.current();
	if (!_content.count || !progress.resumable) {
		if (_confirmedProgress) {
			_confirmedProgress.reset();
			_confirmedAnimation.stop();
			repaintProgress();
		}
		if (!_content.count || (_content.pending && !_content.transferring)) {
			_radial.stop();
		} else if (!_finished && !_radial.animating()) {
			_radial.start(computeProgress());
		}
		return;
	}
	if (_radial.animating()) {
		_radial.stop();
	}
	if (_confirmedProgress == progress) {
		return;
	}
	const auto previous = std::exchange(_confirmedProgress, progress);
	const auto target = computeProgress();
	if (previous && Storage::AnimateDownloadProgress(
			previous->ready, previous->total, progress.ready, progress.total,
			!anim::Disabled() && _button.entity()->isVisible()) && !_finished) {
		if (_confirmedAnimation.animating()) {
			_confirmedAnimation.change(target, kConfirmedProgressDuration);
		} else {
			_confirmedAnimation.start(
				[=] { repaintProgress(); },
				Storage::DownloadProgressFraction(previous->ready, previous->total),
				target,
				kConfirmedProgressDuration,
				anim::linear,
				Animations::Simple::Tracking::None);
		}
	} else {
		_confirmedAnimation.stop();
	}
	repaintProgress();
}

QRect DownloadBar::progressRect() const {
	const auto button = _button.entity();
	const auto size = st::downloadLoadingSize;
	const auto added = 3 * st::downloadLoadingLine;
	return QRect(st::downloadLoadingLeft - added,
		(button->height() - size) / 2 - added,
		size + added * 2, size + added * 2);
}

void DownloadBar::repaintProgress() {
	_button.entity()->update(progressRect());
}

bool DownloadBar::isHidden() const {
	return _button.isHidden();
}

int DownloadBar::height() const {
	return _button.height();
}

rpl::producer<int> DownloadBar::heightValue() const {
	return _button.heightValue();
}

rpl::producer<bool> DownloadBar::shownValue() const {
	return _button.shownValue();
}

void DownloadBar::setGeometry(int left, int top, int width, int height) {
	_button.resizeToWidth(width);
	_button.moveToLeft(left, top);
	_shadow.setGeometry(left, top - st::lineWidth, width, st::lineWidth);
}

rpl::producer<> DownloadBar::clicks() const {
	return _button.entity()->clicks() | rpl::to_empty;
}

rpl::lifetime &DownloadBar::lifetime() {
	return _button.lifetime();
}

void DownloadBar::paint(Painter &p, QRect clip) {
	const auto button = _button.entity();
	const auto outerw = button->width();
	const auto over = button->isOver() || button->isDown();
	const auto &icon = over ? st::downloadArrowOver : st::downloadArrow;
	p.fillRect(clip, st::windowBg);
	button->paintRipple(p, 0, 0);

	const auto finished = _finishedAnimation.value(_finished ? 1. : 0.);
	const auto added = 3 * st::downloadLoadingLine;
	const auto full = progressRect();
	if (full.intersects(clip)) {
		const auto done = (finished == 1.);
		const auto loading = [&] {
			if (!_confirmedProgress) {
				return _radial.animating() ? _radial.computeState() : RadialState{};
			}
			const auto target = computeProgress();
			const auto length = Storage::DownloadProgressArcLength(
				_confirmedAnimation.value(target), target, arc::kFullLength);
			return RadialState{ (length && !done) ? 1. - finished : 0.,
				arc::kQuarterLength - (style::RightToLeft() ? 0 : length), length };
		}();
		if (loading.shown > 0) {
			auto hq = PainterHighQualityEnabler(p);
			p.setOpacity(loading.shown);
			auto pen = st::windowBgActive->p;
			pen.setWidth(st::downloadLoadingLine);
			if (_confirmedProgress) {
				pen.setCapStyle(Qt::FlatCap);
			}
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
			const auto m = added / 2.;
			auto rect = QRectF(full).marginsRemoved({ m, m, m, m });
			if (loading.arcLength < arc::kFullLength) {
				p.drawArc(rect, loading.arcFrom, loading.arcLength);
			} else {
				p.drawEllipse(rect);
			}
			p.setOpacity(1.);
		}
		const auto shift = st::downloadLoadingLine
			+ (1. - finished) * (added - st::downloadLoadingLine);
		const auto ellipse = QRectF(full).marginsRemoved(
			{ shift, shift, shift, shift });
		if (_thumbnail.isNull()) {
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgActive);
			p.drawEllipse(ellipse);
			const auto sizeLoading = st::downloadIconSize;
			if (finished == 0. || done) {
				const auto size = done
					? st::downloadIconSizeDone
					: sizeLoading;
				const auto image = done ? _documentIconDone : _documentIcon;
				p.drawImage(
					full.x() + (full.width() - size) / 2,
					full.y() + (full.height() - size) / 2,
					image);
			} else {
				auto hq = PainterHighQualityEnabler(p);
				const auto size = sizeLoading
					+ (st::downloadIconSizeDone - sizeLoading) * finished;
				p.drawImage(
					QRectF(
						full.x() + (full.width() - size) / 2.,
						full.y() + (full.height() - size) / 2.,
						size,
						size),
					_documentIconLarge);
			}
		} else if (finished == 0. || done) {
			p.drawImage(
				base::SafeRound(ellipse.x()),
				base::SafeRound(ellipse.y()),
				done ? _thumbnailDone : _thumbnail);
		} else {
			auto hq = PainterHighQualityEnabler(p);
			p.drawImage(ellipse, _thumbnailLarge);
		}
	}

	const auto minleft = std::min(
		st::downloadTitleLeft,
		st::downloadInfoLeft);
	const auto maxwidth = outerw - minleft;
	if (!clip.intersects({ minleft, 0, maxwidth, st::downloadBarHeight })) {
		return;
	}
	const auto right = st::downloadArrowRight + icon.width();
	const auto available = button->width() - st::downloadTitleLeft - right;
	p.setPen(st::windowBoldFg);
	_title.drawLeftElided(
		p,
		st::downloadTitleLeft,
		st::downloadTitleTop,
		available,
		outerw);

	p.setPen(st::windowSubTextFg);
	p.setTextPalette(st::defaultTextPalette);
	_info.drawLeftElided(
		p,
		st::downloadInfoLeft,
		st::downloadInfoTop,
		available,
		outerw);

	const auto iconTop = (st::downloadBarHeight - icon.height()) / 2;
	icon.paint(p, outerw - right, iconTop, outerw);
}

float64 DownloadBar::computeProgress() const {
	const auto now = _progress.current();
	return Storage::DownloadProgressFraction(now.ready, now.total);
}

void DownloadBar::radialAnimationCallback(crl::time now) {
	const auto finished = (_content.done == _content.count);
	const auto updated = _radial.update(computeProgress(), finished, now);
	if (!anim::Disabled() || updated) {
		repaintProgress();
	}
}

} // namespace Ui
