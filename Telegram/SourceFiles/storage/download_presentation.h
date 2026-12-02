/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/download_policy.h"

#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringView>
#include <QtCore/QUuid>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace Storage {

struct PendingDownloadId {
	quint64 account = 0;
	QUuid job;

	friend bool operator==(const PendingDownloadId &, const PendingDownloadId &) = default;
};

enum class DownloadStatus {
	Preparing, Downloading, Pausing, Paused, Interrupted, Resolving,
	Verifying, Resuming, Waiting, Failed, Unavailable, Finalizing,
	Cancelling, Completed,
	Queued, Held, StartupHeld, Draining, WaitingNetwork, WaitingRetry,
	WaitingSource, WaitingCapacity, AdvancedDisabled, BandwidthLimited,
	RefreshingReference,
	WaitingStorage, WaitingSlot,
};

enum class DownloadFilter { All, Active, Paused, Interrupted, Failed, Completed, Queued, Held, Blocked };
enum class DownloadAction { Pause, Resume, Cancel };
enum class ManagedQueueAction { Now, Hold, Release, Pause, Resume, Retry, Cancel, High, Normal, Low };
enum class DownloadIssue {
	None, SourceLookup, MissingFile, ChangedFile, Checkpoint,
	Storage, Destination, Transfer,
};

enum class DownloadSaveRoute { Native, Queue, Refused };

enum class DownloadAdmissionOutcome {
	Queued,
	AlreadyQueued,
	AlreadyDownloaded,
	NativeStarted,
	NativePlanned,
	Unavailable,
	Ineligible,
	DestinationUnavailable,
	WriteFailed,
	Conflict,
	Count,
};

using DownloadAdmissionCounts = std::array<int, int(DownloadAdmissionOutcome::Count)>;

template <typename Outcomes>
[[nodiscard]] DownloadAdmissionCounts CountDownloadAdmissions(const Outcomes &outcomes) {
	auto counts = DownloadAdmissionCounts();
	for (const auto &[id, outcome] : outcomes) {
		++counts[int(outcome)];
	}
	return counts;
}

[[nodiscard]] constexpr bool ResolvedDownloadAdmission(
		DownloadAdmissionOutcome outcome) {
	using Outcome = DownloadAdmissionOutcome;
	return outcome == Outcome::Queued || outcome == Outcome::AlreadyQueued
		|| outcome == Outcome::AlreadyDownloaded || outcome == Outcome::NativeStarted;
}

class DownloadConfirmation final {
public:
	[[nodiscard]] bool begin() {
		return !std::exchange(_started, true);
	}

private:
	bool _started = false;

};

[[nodiscard]] constexpr DownloadSaveRoute SelectDownloadSaveRoute(
		bool enabled, bool eligible, bool explicitSave, bool requireQueue) {
	if (!explicitSave) {
		return DownloadSaveRoute::Native;
	}
	return (enabled && eligible) ? DownloadSaveRoute::Queue
		: requireQueue ? DownloadSaveRoute::Refused : DownloadSaveRoute::Native;
}

[[nodiscard]] constexpr bool AllowsDownloadReorder(
		DownloadStatus status,
		std::optional<DownloadQueueMode> mode,
		bool editable,
		bool queued) {
	return mode.has_value() && editable && queued
		&& status != DownloadStatus::Verifying
		&& status != DownloadStatus::WaitingSource;
}

[[nodiscard]] inline bool MoveDownloadToTargetRank(
		std::vector<QUuid> &order,
		const QUuid &from,
		const QUuid &to) {
	const auto source = std::find(begin(order), end(order), from);
	const auto target = std::find(begin(order), end(order), to);
	if (source == end(order) || target == end(order) || source == target) {
		return false;
	}
	const auto index = target - begin(order);
	order.erase(source);
	order.insert(begin(order) + index, from);
	return true;
}

[[nodiscard]] constexpr bool MatchesDownloadFilter(
		DownloadStatus status,
		DownloadFilter filter) {
	using Status = DownloadStatus;
	switch (filter) {
	case DownloadFilter::All: return true;
	case DownloadFilter::Paused: return status == Status::Paused;
	case DownloadFilter::Queued: return status == Status::Queued;
	case DownloadFilter::Held: return status == Status::Held;
	case DownloadFilter::Blocked:
		return status == Status::Waiting || status == Status::StartupHeld
			|| status == Status::WaitingNetwork || status == Status::WaitingRetry
			|| status == Status::WaitingSource || status == Status::WaitingCapacity
			|| status == Status::WaitingStorage
			|| status == Status::AdvancedDisabled || status == Status::BandwidthLimited
			|| status == Status::RefreshingReference || status == Status::WaitingSlot;
	case DownloadFilter::Interrupted:
		return status == Status::Interrupted || status == Status::Waiting;
	case DownloadFilter::Failed:
		return status == Status::Failed || status == Status::Unavailable;
	case DownloadFilter::Completed: return status == Status::Completed;
	case DownloadFilter::Active:
		return status == Status::Preparing || status == Status::Downloading
			|| status == Status::Pausing || status == Status::Resolving
			|| status == Status::Verifying || status == Status::Resuming
			|| status == Status::Finalizing || status == Status::Cancelling
			|| status == Status::Draining || status == Status::BandwidthLimited
			|| status == Status::RefreshingReference;
	}
	return false;
}

[[nodiscard]] constexpr bool AllowsDownloadAction(
		bool persistent,
		DownloadStatus status,
		DownloadAction action) {
	using Status = DownloadStatus;
	if (!persistent || status == Status::Completed || status == Status::Cancelling) {
		return false;
	}
	switch (action) {
	case DownloadAction::Pause:
		return status == Status::Downloading || status == Status::Resolving
			|| status == Status::Resuming || status == Status::BandwidthLimited;
	case DownloadAction::Resume:
		return status == Status::Paused || status == Status::Interrupted
			|| status == Status::Waiting || status == Status::Failed;
	case DownloadAction::Cancel:
		return status != Status::Finalizing;
	}
	return false;
}

[[nodiscard]] inline bool MatchesDownloadName(QStringView name, QStringView query) {
	return name.contains(query.trimmed(), Qt::CaseInsensitive);
}

[[nodiscard]] inline std::vector<PendingDownloadId> ScopedDownloadIds(
		quint64 account,
		const std::vector<PendingDownloadId> &ids) {
	auto result = std::vector<PendingDownloadId>();
	auto seen = QSet<QUuid>();
	for (const auto &id : ids) {
		if (account && id.account == account && !id.job.isNull() && !seen.contains(id.job)) {
			seen.insert(id.job);
			result.push_back(id);
		}
	}
	return result;
}

struct DownloadByteTotals {
	qint64 written = 0;
	qint64 total = 0;

	void add(qint64 ready, qint64 expected) {
		if (expected > 0) {
			const auto limit = std::numeric_limits<qint64>::max();
			written += std::min(std::clamp(ready, qint64(0), expected), limit - written);
			total += std::min(expected, limit - total);
		}
	}

	[[nodiscard]] int percent() const {
		return total ? int(100. * written / total) : 0;
	}

	void replaceWritten(qint64 previous, qint64 current) {
		written += current - previous;
	}
};

[[nodiscard]] inline double DownloadProgressFraction(qint64 ready, qint64 total) {
	return (total > 0) ? std::clamp(ready, qint64(0), total) / double(total) : 0.;
}

[[nodiscard]] inline int DownloadProgressArcLength(
		double displayed,
		double confirmed,
		int fullLength) {
	const auto progress = std::clamp(displayed, 0., confirmed);
	return std::min(int(progress * fullLength), fullLength - fullLength / 100);
}

[[nodiscard]] constexpr bool AnimateDownloadProgress(
		qint64 previousReady,
		qint64 previousTotal,
		qint64 ready,
		qint64 total,
		bool animationsEnabled) {
	return animationsEnabled && total > 0 && total == previousTotal && ready > previousReady;
}

struct DownloadBatchLedger {
	qint64 completedBytes = 0;
	qint64 completed = 0;
	qint64 cancelled = 0;
	bool operator==(const DownloadBatchLedger &) const = default;

	void finish(qint64 size) {
		auto bytes = DownloadByteTotals{ completedBytes, completedBytes };
		bytes.add(size, size);
		completedBytes = bytes.total;
		++completed;
	}
};

struct DownloadBatchProgress {
	DownloadByteTotals bytes;
	qint64 completed = 0;
	qint64 cancelled = 0;
	qint64 pending = 0;
	qint64 cancelling = 0;
	qint64 failed = 0;

	DownloadBatchProgress() = default;
	explicit DownloadBatchProgress(DownloadBatchLedger ledger)
	: bytes{ ledger.completedBytes, ledger.completedBytes }
	, completed(ledger.completed)
	, cancelled(ledger.cancelled) {
	}

	void add(qint64 ready, qint64 size, DownloadStatus status) {
		++pending;
		if (status == DownloadStatus::Cancelling) {
			++cancelling;
		} else {
			failed += MatchesDownloadFilter(status, DownloadFilter::Failed);
			bytes.add(ready, size);
		}
	}

	void addBatch(const DownloadBatchProgress &other) {
		bytes.add(other.bytes.written, other.bytes.total);
		completed += other.completed;
		cancelled += other.cancelled;
		pending += other.pending;
		cancelling += other.cancelling;
		failed += other.failed;
	}

	[[nodiscard]] int percent() const {
		return std::min(bytes.percent(), pending ? 99 : 100);
	}

	[[nodiscard]] qint64 remainingFiles() const {
		return pending - cancelling;
	}

	[[nodiscard]] bool successful() const {
		return completed && !cancelled && !pending;
	}
};

struct DownloadIndicatorRows {
	DownloadByteTotals bytes;
	int count = 0;
	int completed = 0;
	QSet<quint64> visibleCompletions;

	void add(
			const PendingDownloadId &pending,
			qint64 ready,
			qint64 total,
			bool done) {
		if (!pending.job.isNull()) {
			if (done) {
				visibleCompletions.insert(pending.account);
			}
			return;
		}
		bytes.add(ready, total);
		++count;
		completed += done;
	}

	void addAccountBatch(
			DownloadBatchProgress &result,
			quint64 account,
			const DownloadBatchProgress &batch,
			bool somePending) const {
		if (somePending ? (batch.remainingFiles() > 0) : visibleCompletions.contains(account)) {
			result.addBatch(batch);
		}
	}

	[[nodiscard]] bool showsBatch(
			const DownloadBatchProgress &batch,
			bool showPending) const {
		return showPending && (batch.remainingFiles() || batch.completed);
	}

	[[nodiscard]] DownloadByteTotals progress(
			const DownloadBatchProgress &batch,
			DownloadByteTotals transferring,
			bool showPending) const {
		auto result = bytes;
		if (showsBatch(batch, showPending)) {
			result.add(batch.bytes.written, batch.bytes.total);
		} else if (!showPending) {
			result.add(transferring.written, transferring.total);
		}
		return result;
	}
};

[[nodiscard]] inline QString JoinDownloadContext(
		const QString &first,
		const QString &second,
		const QString &separator) {
	return first.isEmpty() ? second
		: second.isEmpty() || first == second ? first
		: first + separator + second;
}

class DownloadRate final {
public:
	void accept(qint64 bytes, qint64 now) {
		if (_last && now - _last >= 2000) {
			*this = DownloadRate();
		}
		_last = now;
		if (!_started) {
			_started = now;
			return;
		}
		_bytes += bytes;
		if (now - _started >= 500) {
			const auto rate = _bytes * 1000 / (now - _started);
			_rate = _rate ? (_rate * 2 + rate) / 3 : rate;
			_bytes = 0;
			_started = now;
		}
	}

	[[nodiscard]] qint64 rate(qint64 now) const {
		return (_last && now - _last < 2000) ? _rate : 0;
	}

private:
	qint64 _started = 0;
	qint64 _last = 0;
	qint64 _bytes = 0;
	qint64 _rate = 0;
};

[[nodiscard]] inline std::optional<qint64> DownloadEta(
		qint64 ready,
		qint64 total,
		qint64 bytesPerSecond) {
	const auto remaining = total - ready;
	if (bytesPerSecond <= 0 || remaining <= bytesPerSecond) {
		return std::nullopt;
	}
	const auto seconds = remaining / bytesPerSecond;
	return (seconds < 24 * 60 * 60) ? std::make_optional(seconds) : std::nullopt;
}

struct DownloadTransferView {
	DownloadStatus status = DownloadStatus::Preparing;
	DownloadIssue issue = DownloadIssue::None;
	qint64 written = 0;
	qint64 committed = 0;
	qint64 bytesPerSecond = 0;
};

} // namespace Storage
