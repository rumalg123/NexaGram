/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/pending_downloads.h"

#include <QtCore/QSet>

#include <cmath>
#include <limits>
#include <utility>

namespace Storage {

constexpr auto kDefaultManagedDownloads = 2;
constexpr auto kMaxManagedDownloads = 8;
constexpr auto kManagedDownloadAging = qint64(30000);
constexpr auto kManagedDownloadPreparationLimit = 2;
constexpr auto kLargeDownloadBoundary = qint64(20) * 1024 * 1024;

inline bool ManagedFileSlotAvailable(int active, int cap, int preparing) {
	return active < cap && preparing < kManagedDownloadPreparationLimit;
}

inline bool SmallDownload(qint64 bytes) {
	return bytes > 0 && bytes < kLargeDownloadBoundary;
}

inline int DownloadDcLimit(double value, int previous) {
	return (value >= 1 && value <= std::numeric_limits<int>::max() && std::floor(value) == value)
		? int(value)
		: previous;
}

inline bool DownloadUsesDc(int logical, int routed, int dc) {
	return logical == dc || routed == dc;
}

inline bool DownloadFileFits(const QSet<quint64> &files, quint64 document, int limit) {
	return files.contains(document) || files.size() < limit;
}

struct DownloadPayloadPresence {
	bool queued = false;
	int requests = 0;

	[[nodiscard]] bool active() const {
		return queued && requests != 0;
	}
};

class DownloadFileOccupancy {
public:
	DownloadFileOccupancy(quint64 document, qint64 size, int logical, int route)
	: _document(document), _small(SmallDownload(size)), _logical(logical), _route(route) {
	}

	[[nodiscard]] bool competes(quint64 document, qint64 size, int logical, int route) const {
		return document && (document == _document || SmallDownload(size) == _small)
			&& (DownloadUsesDc(logical, route, _logical)
				|| (_route && DownloadUsesDc(logical, route, _route)));
	}

	void add(quint64 document, qint64 size, int logical, int route) {
		if (!competes(document, size, logical, route)) {
			return;
		}
		if (DownloadUsesDc(logical, route, _logical)) {
			_original.insert(document);
		}
		if (_route && _route != _logical && DownloadUsesDc(logical, route, _route)) {
			_routed.insert(document);
		}
	}

	void reserve(quint64 document, qint64 size, int logical, int route) {
		if (document != _document) {
			add(document, size, logical, route);
		}
	}

	[[nodiscard]] bool fits(int limit) const {
		return DownloadFileFits(_original, _document, limit)
			&& DownloadFileFits(_routed, _document, limit);
	}

private:
	quint64 _document = 0;
	bool _small = false;
	int _logical = 0;
	int _route = 0;
	QSet<quint64> _original;
	QSet<quint64> _routed;

};

inline int ManagedDownloadWeight(DownloadQueuePriority priority) {
	switch (priority) {
	case DownloadQueuePriority::High: return 4;
	case DownloadQueuePriority::Normal: return 2;
	case DownloadQueuePriority::Low: return 1;
	}
	return 1;
}

using DownloadDispatchTicket = std::pair<int, quint64>;

inline auto NextDownloadDispatchTicket(
		DownloadDispatchTicket cursor,
		quint64 sequence,
		int weight) {
	const auto round = cursor.first + (sequence <= cursor.second ? 1 : 0);
	return DownloadDispatchTicket{ (round < weight) ? round : 0, sequence };
}

inline bool EarlierDownloadDispatch(
		DownloadDispatchTicket cursor,
		DownloadDispatchTicket a,
		DownloadDispatchTicket b) {
	return std::pair{ a <= cursor, a } < std::pair{ b <= cursor, b };
}

struct DownloadAdmissionOrder {
	quint64 account = 0;
	qint64 since = 0;
	quint64 nowRequest = 0;
	DownloadQueuePriority priority = DownloadQueuePriority::Normal;
	quint32 rank = 0;
};

inline bool EarlierDownloadAdmission(
		DownloadAdmissionOrder a,
		DownloadAdmissionOrder b,
		qint64 now,
		quint64 lastAccount) {
	const auto aged = [&](DownloadAdmissionOrder entry) {
		return entry.since && now - entry.since >= kManagedDownloadAging;
	};
	if (aged(a) != aged(b)) {
		return aged(a);
	} else if (aged(a) && a.since != b.since) {
		return a.since < b.since;
	} else if (!aged(a) && a.nowRequest != b.nowRequest) {
		return a.nowRequest && (!b.nowRequest || a.nowRequest < b.nowRequest);
	} else if (a.account != b.account) {
		return std::pair{ a.account <= lastAccount, a.account }
			< std::pair{ b.account <= lastAccount, b.account };
	} else if (a.priority != b.priority) {
		return a.priority > b.priority;
	}
	return a.rank < b.rank;
}

} // namespace Storage
