/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QRect>

#include <algorithm>
#include <array>

namespace Ui {

template <std::size_t Count>
[[nodiscard]] std::array<QRect, Count> ResponsiveActionRows(
		int width,
		int gap,
		int height,
		const std::array<int, Count> &preferred) {
	auto result = std::array<QRect, Count>();
	width = std::max(width, 0);
	auto top = 0;
	for (auto first = std::size_t(0); first != Count;) {
		auto used = std::min(preferred[first], width);
		auto end = first + 1;
		while (end != Count && preferred[end] <= width - used - gap) {
			used += gap + preferred[end++];
		}
		const auto count = int(end - first);
		const auto extra = width - used;
		auto left = 0;
		for (auto i = first; i != end; ++i) {
			const auto index = int(i - first);
			const auto size = std::min(preferred[i], width)
				+ int(qint64(index + 1) * extra / count
					- qint64(index) * extra / count);
			result[i] = QRect(left, top, size, height);
			left += size + gap;
		}
		first = end;
		top += height + gap;
	}
	return result;
}

} // namespace Ui
