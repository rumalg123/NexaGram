/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QString>

#include <algorithm>
#include <utility>
#include <vector>

namespace Api {

inline constexpr auto kBulkMemberLimit = 100;

enum class BulkMemberResult { Removed, Absent, Skipped, Failed, RateLimited, Uncertain, AccessLost, Stopped };

[[nodiscard]] inline QString BulkMemberQuery(QString query) {
	query = query.trimmed();
	return query.startsWith(u'@') ? query.mid(1).trimmed() : query;
}

[[nodiscard]] inline qint64 BulkMemberFloodDelay(QStringView type) {
	const auto prefix = QStringView(u"FLOOD_WAIT_");
	const auto premium = QStringView(u"FLOOD_PREMIUM_WAIT_");
	if (!type.startsWith(prefix) && !type.startsWith(premium)) {
		return 0;
	}
	const auto seconds = type.sliced(type.startsWith(prefix) ? prefix.size() : premium.size());
	if (seconds.isEmpty() || !std::all_of(seconds.begin(), seconds.end(), [](QChar value) {
		return value >= u'0' && value <= u'9';
	})) {
		return 0;
	}
	auto valid = false;
	const auto value = seconds.toInt(&valid);
	return (valid && value >= 0) ? qint64(value) * 1000 + 10 : 0;
}

struct BulkMemberSummary {
	int requested = 0;
	int removed = 0;
	int absent = 0;
	int skipped = 0;
	int failed = 0;
	int uncertain = 0;
	int stopped = 0;

	[[nodiscard]] int processed() const {
		return removed + absent + skipped + failed + uncertain + stopped;
	}
};

class BulkMemberQueue {
public:
	BulkMemberQueue(std::vector<quint64> ids, int excluded)
	: _ids(std::move(ids)) {
		std::sort(begin(_ids), end(_ids));
		_ids.erase(std::unique(begin(_ids), end(_ids)), end(_ids));
		std::erase(_ids, quint64(0));
		if (_ids.size() > kBulkMemberLimit) {
			excluded += int(_ids.size()) - kBulkMemberLimit;
			_ids.resize(kBulkMemberLimit);
		}
		_summary.requested = int(_ids.size()) + excluded;
		_summary.skipped = excluded;
	}

	[[nodiscard]] quint64 take() {
		return (!_active && _index < _ids.size()) ? (_active = _ids[_index++]) : 0;
	}

	[[nodiscard]] bool settle(quint64 id, BulkMemberResult result) {
		if (!id || _active != id) {
			return false;
		}
		_active = 0;
		switch (result) {
		case BulkMemberResult::Removed: ++_summary.removed; break;
		case BulkMemberResult::Absent: ++_summary.absent; break;
		case BulkMemberResult::Skipped: ++_summary.skipped; break;
		case BulkMemberResult::Failed: ++_summary.failed; break;
		case BulkMemberResult::RateLimited: ++_summary.failed; stop(); break;
		case BulkMemberResult::Uncertain: ++_summary.uncertain; stop(); break;
		case BulkMemberResult::AccessLost: ++_summary.failed; stop(); break;
		case BulkMemberResult::Stopped: ++_summary.stopped; stop(); break;
		}
		return true;
	}

	void stop() {
		_summary.stopped += int(_ids.size() - _index);
		_index = _ids.size();
		_stopping = true;
	}

	[[nodiscard]] bool stopping() const { return _stopping; }
	[[nodiscard]] bool active() const { return _active != 0; }
	[[nodiscard]] bool finished() const { return !_active && _index == _ids.size(); }
	[[nodiscard]] const BulkMemberSummary &summary() const { return _summary; }

private:
	std::vector<quint64> _ids;
	size_t _index = 0;
	quint64 _active = 0;
	bool _stopping = false;
	BulkMemberSummary _summary;

};

} // namespace Api
