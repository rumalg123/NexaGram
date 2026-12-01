/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/download_presentation.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <algorithm>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace Storage {

inline constexpr auto kStorageMiB = qint64(1024) * 1024;
inline constexpr auto kDefaultDownloadReserve = 512 * kStorageMiB;
inline constexpr auto kMinDownloadReserve = 128 * kStorageMiB;
inline constexpr auto kMaxDownloadReserve = 10240 * kStorageMiB;
inline constexpr auto kDownloadCheckpointAllowance = 2 * kStorageMiB;
inline constexpr auto kDownloadStorageFreshMs = qint64(15000);

enum class DownloadStorageIssue {
	None,
	Checking,
	Space,
	Unavailable,
	ReadOnly,
	Permission,
	Replaced,
	Write,
	Checkpoint,
	Collision,
	Profile,
	Unregistered,
};

struct DownloadVolumeLocation {
	QByteArray volume;
	QByteArray directory;
	QByteArray device;

	[[nodiscard]] bool valid() const {
		return !volume.isEmpty() && !directory.isEmpty() && !device.isEmpty();
	}
	friend bool operator==(const DownloadVolumeLocation &, const DownloadVolumeLocation &) = default;
};

struct DownloadStorageObservation {
	DownloadVolumeLocation location;
	DownloadStorageIssue issue = DownloadStorageIssue::Unavailable;
	qint64 available = -1;
	qint64 unit = 65536;
	qint64 physicallyCovered = 0;
	bool remote = false;
	QString volumePath;
};

struct DownloadStorageWork {
	QString destination;
	qint64 size = 0;
	QString stage;
	QString checkpoint;
	QByteArray stageIdentity;
	qint64 verified = 0;
};

struct DownloadStorageProjection {
	QString destination;
	DownloadStorageIssue issue = DownloadStorageIssue::Unavailable;
	qint64 available = -1;
	qint64 reserve = 0;
	qint64 after = -1;
	qint64 outstanding = 0;
	qint64 added = 0;
	bool fits = false;
};

[[nodiscard]] std::vector<DownloadStorageProjection> ProjectDownloadStorage(
	const std::vector<DownloadStorageWork> &planned,
	const std::vector<DownloadStorageWork> &queued,
	qint64 reserve);


[[nodiscard]] DownloadVolumeLocation DownloadStorageLocation(const QString &destination);
[[nodiscard]] QByteArray DownloadStorageDestinationProof(const DownloadVolumeLocation &location);
[[nodiscard]] bool DownloadStorageMatchesDestination(
	const QByteArray &proof,
	const DownloadVolumeLocation &location);
[[nodiscard]] DownloadStorageObservation ObserveDownloadStorage(
	const QString &destination,
	const QString &stage,
	const QString &checkpoint,
	const QByteArray &stageIdentity,
	qint64 acknowledged,
	bool allowDestination,
	bool allowMissingStage = false);
[[nodiscard]] bool IsDownloadVolumeMount(const QString &directory);

[[nodiscard]] constexpr bool ValidDownloadReserve(qint64 bytes) {
	return bytes >= kMinDownloadReserve && bytes <= kMaxDownloadReserve;
}

[[nodiscard]] constexpr bool DownloadStorageFresh(qint64 now, qint64 observed) {
	return observed > 0 && now >= observed && now - observed <= kDownloadStorageFreshMs;
}

[[nodiscard]] constexpr qint64 AddStorageBytes(qint64 a, qint64 b) {
	a = std::max(a, qint64(0));
	b = std::max(b, qint64(0));
	const auto max = std::numeric_limits<qint64>::max();
	return (a > max - b) ? max : a + b;
}

[[nodiscard]] constexpr qint64 DownloadStorageClaim(
		qint64 total, qint64 physical, qint64 unit) {
	unit = std::clamp(unit, qint64(1), qint64(2) * kStorageMiB);
	total = std::max(total, qint64(0));
	physical = std::clamp(physical, qint64(0), total);
	const auto last = total % unit;
	const auto aligned = AddStorageBytes(total, last ? (unit - last) : 0);
	return AddStorageBytes(aligned - (physical / unit) * unit,
		kDownloadCheckpointAllowance + 4 * unit);
}

[[nodiscard]] constexpr bool DownloadStorageFits(
		qint64 available, qint64 reserve, qint64 outstanding, qint64 requested) {
	return available >= 0 && reserve >= 0 && outstanding >= 0 && requested >= 0
		&& available >= reserve && available - reserve >= outstanding
		&& available - reserve - outstanding >= requested;
}

struct DownloadStorageLease {
	DownloadVolumeLocation location;
};

class DownloadStorageReservations {
public:
	[[nodiscard]] qint64 outstanding(const QByteArray &volume) const {
		auto result = qint64(0);
		for (const auto &entry : _entries) {
			if (entry.volume == volume && !entry.lease.expired()) {
				result = AddStorageBytes(result, entry.bytes);
			}
		}
		return result;
	}

	[[nodiscard]] bool busy(const PendingDownloadId &id) const {
		return std::any_of(begin(_entries), end(_entries), [&](const auto &entry) {
			return entry.id == id && !entry.lease.expired();
		});
	}

	[[nodiscard]] std::shared_ptr<const DownloadStorageLease> acquire(
			PendingDownloadId id,
			const DownloadStorageObservation &observation,
			qint64 bytes,
			qint64 reserve,
			bool preventive) {
		if (!id.account || id.job.isNull() || busy(id) || !observation.location.valid()
			|| observation.issue != DownloadStorageIssue::None || bytes < 0
			|| (preventive && !DownloadStorageFits(observation.available, reserve,
				outstanding(observation.location.volume), bytes))) {
			return {};
		}
		prune();
		auto lease = std::make_shared<const DownloadStorageLease>(
			DownloadStorageLease{ observation.location });
		_entries.push_back({ std::move(id), observation.location.volume, bytes, lease });
		return lease;
	}

	void adjust(const PendingDownloadId &id, const QByteArray &volume, qint64 bytes) {
		for (auto &entry : _entries) {
			if (entry.id == id && entry.volume == volume && !entry.lease.expired()) {
				entry.bytes = std::max(qint64(0), bytes);
				break;
			}
		}
	}

	void prune() {
		std::erase_if(_entries, [](const auto &entry) { return entry.lease.expired(); });
	}

private:
	struct Entry {
		PendingDownloadId id;
		QByteArray volume;
		qint64 bytes = 0;
		std::weak_ptr<const DownloadStorageLease> lease;
	};
	std::vector<Entry> _entries;

};

} // namespace Storage
