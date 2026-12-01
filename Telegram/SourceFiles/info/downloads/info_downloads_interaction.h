/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <algorithm>
#include <ranges>
#include <vector>

namespace Info::Downloads {

template <typename Row, typename Key, typename Projection>
[[nodiscard]] auto VisibleSelectionRange(
		const std::vector<Row> &rows,
		const Key &anchor,
		const Key &target,
		Projection key) {
	const auto first = std::ranges::find(rows, anchor, key);
	const auto last = std::ranges::find(rows, target, key);
	return (first == rows.end() || last == rows.end())
		? std::ranges::subrange(rows.end(), rows.end())
		: std::ranges::subrange(std::min(first, last), std::max(first, last) + 1);
}

} // namespace Info::Downloads
