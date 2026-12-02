/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/persistent_file_sink.h"
#include "storage/download_presentation.h"

#include <memory>
#include <optional>
#include <utility>
#include <vector>

class QLockFile;

namespace Storage {

enum class PendingDownloadState : quint8 {
	Initializing = 1,
	Downloading,
	Paused,
	Interrupted,
	Retryable,
	Unavailable,
	Finalizing,
	Cancelling,
};

enum class DownloadQueueDisposition : quint8 { Ready = 1, Held, Paused };
enum class DownloadQueuePriority : quint8 { Low = 1, Normal, High };

struct PendingDownloadQueue {
	quint32 order = 0;
	DownloadQueuePriority priority = DownloadQueuePriority::Normal;
	DownloadQueueDisposition disposition = DownloadQueueDisposition::Ready;
	qint64 bytesPerSecond = 0;
	bool deferred = false;
	bool operator==(const PendingDownloadQueue &) const = default;
};

struct ManagedQueueControlState {
	DownloadStatus status = DownloadStatus::Queued;
	bool enabled = false;
	bool editable = false;
	bool permit = false;
	bool canPause = false;
	bool canResume = false;
	bool canCancel = false;
	bool mandatoryWait = false;
};

[[nodiscard]] bool AllowsManagedQueueControl(
	const PendingDownloadQueue &queue, ManagedQueueAction action, ManagedQueueControlState state);

struct PendingDownload {
	PersistentFileSink::Job file;
	QByteArray stagingIdentity;
	quint64 peer = 0;
	qint64 message = 0;
	quint64 channelAccess = 0;
	quint64 document = 0;
	QString displayName;
	qint64 started = 0;
	qint64 updated = 0;
	PendingDownloadState state = PendingDownloadState::Initializing;
	quint64 backupPeer = 0;
	qint64 backupMessage = 0;
	quint64 backupChannelAccess = 0;
	std::optional<PendingDownloadQueue> queue;
	QByteArray destinationProof;
	bool operator==(const PendingDownload &) const = default;
};

[[nodiscard]] inline bool ShowsManagedDownloadInChat(const PendingDownload &job) {
	return job.queue.has_value() && job.state != PendingDownloadState::Cancelling;
}

using PendingDownloadList = std::vector<PendingDownload>;

struct PendingDownloadRegistry {
	PendingDownloadList jobs;
	bool queueFormat = false;
	DownloadBatchLedger batch;
	QUuid store;
	QUuid transaction;
};

inline constexpr auto kLegacyPendingDownloadLimit = 64;
inline constexpr auto kPendingDownloadRegistrySize = 2 * 1024 * 1024;
inline constexpr auto kMinDownloadQueueRate = qint64(32) * 1024;
inline constexpr auto kMaxDownloadQueueRate = qint64(256) * 1024 * 1024;

[[nodiscard]] bool PendingDownloadTransition(
	PendingDownloadState from,
	PendingDownloadState to);
[[nodiscard]] QByteArray SerializePendingDownloads(
	quint64 account,
	const PendingDownloadList &jobs,
	bool queueFormat = false);
[[nodiscard]] std::optional<PendingDownloadRegistry> ParsePendingDownloads(
	quint64 account,
	const QByteArray &bytes);
[[nodiscard]] QByteArray SerializePendingDownloadRecord(quint64 account, const PendingDownload &job);
[[nodiscard]] std::optional<PendingDownload> ParsePendingDownloadRecord(quint64 account, const QByteArray &bytes);
[[nodiscard]] QString PendingDownloadDestinationKey(const QString &path);
[[nodiscard]] bool HasPendingDownloadQueue(const PendingDownloadList &jobs);
[[nodiscard]] bool ValidDownloadQueuePriority(DownloadQueuePriority priority);
[[nodiscard]] bool ValidDownloadQueueRate(qint64 bytesPerSecond);
enum class BulkDownloadResume { Skip, Ready, ConfirmDestination };

[[nodiscard]] constexpr BulkDownloadResume ClassifyBulkDownloadResume(
		bool canResume,
		std::optional<DownloadQueueDisposition> disposition,
		bool confirmDestination) {
	return (!canResume || disposition == DownloadQueueDisposition::Held)
		? BulkDownloadResume::Skip
		: confirmDestination ? BulkDownloadResume::ConfirmDestination
		: BulkDownloadResume::Ready;
}

[[nodiscard]] constexpr bool AllowsBulkDownloadResume(
		BulkDownloadResume resume,
		bool destinationsConfirmed) {
	return resume == BulkDownloadResume::Ready
		|| (resume == BulkDownloadResume::ConfirmDestination && destinationsConfirmed);
}

[[nodiscard]] inline bool ManagedDownloadNeedsDestinationConfirmation(
		const PendingDownload &job) {
	return job.stagingIdentity.isEmpty() && job.destinationProof.isEmpty();
}

[[nodiscard]] inline bool ManagedDownloadStartupHeld(
		const PendingDownload &job,
		bool autoResume,
		bool enabled) {
	return job.queue
		&& (!autoResume || !enabled || ManagedDownloadNeedsDestinationConfirmation(job));
}

[[nodiscard]] bool PendingDownloadQueueEligible(const PendingDownload &job);
[[nodiscard]] bool PendingDownloadNeedsInspection(const PendingDownload &job);
[[nodiscard]] bool PendingDownloadManuallyPaused(const PendingDownload &job);
[[nodiscard]] std::vector<const PendingDownload*> OrderedPendingDownloads(
	const PendingDownloadList &jobs);
[[nodiscard]] quint32 NextPendingDownloadOrder(PendingDownloadList &jobs);
[[nodiscard]] bool ReorderPendingDownloadQueue(
	PendingDownloadList &jobs,
	DownloadQueuePriority priority,
	const std::vector<QUuid> &order);
enum class DownloadQueueResult {
	Applied, Disabled, Unavailable, NotFound, Invalid, Conflict, WriteFailed,
	AlreadyQueued,
};
[[nodiscard]] DownloadQueueResult AppendPendingDownloadQueue(
	PendingDownloadList &jobs,
	PendingDownloadList added);
[[nodiscard]] bool SetPendingDownloadDisposition(
	PendingDownload &job,
	DownloadQueueDisposition disposition);

template <typename Write>
[[nodiscard]] bool CommitPendingDownloadRegistry(
		PendingDownloadRegistry &current,
		PendingDownloadRegistry next,
		Write write) {
	next.queueFormat = next.queueFormat
		|| current.queueFormat
		|| HasPendingDownloadQueue(next.jobs);
	if (!write(next)) {
		return false;
	}
	current = std::move(next);
	return true;
}

[[nodiscard]] std::shared_ptr<QLockFile> LockPendingDownloadRegistry(const QString &path);
[[nodiscard]] bool ReplacePendingDownloadRegistry(
	const QString &path,
	QByteArrayView encrypted);
[[nodiscard]] constexpr bool PendingDownloadMayAutoResume(PendingDownloadState state) {
	return state == PendingDownloadState::Downloading
		|| state == PendingDownloadState::Interrupted
		|| state == PendingDownloadState::Finalizing;
}

[[nodiscard]] bool PendingDownloadsTrace();
void TracePendingDownload(const QUuid &id, const char *event, int detail = 0);

} // namespace Storage
