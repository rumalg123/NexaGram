/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/pending_downloads.h"

#include <cmath>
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
	return (value >= 1 && value <= kPendingDownloadLimit && std::floor(value) == value)
		? int(value)
		: previous;
}

inline bool DownloadUsesDc(int logical, int routed, int dc) {
	return logical == dc || routed == dc;
}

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
