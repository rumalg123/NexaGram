/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "storage/pending_downloads.h"

#include "storage/download_policy.h"

#include <QtCore/QDataStream>
#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QLockFile>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QHash>

#include <limits>

#include <algorithm>
#include <utility>

namespace Storage {
namespace {

using namespace Qt::StringLiterals;
using State = PendingDownloadState;
using Disposition = DownloadQueueDisposition;
using Priority = DownloadQueuePriority;
constexpr auto kMagic = quint32(0x36475052);
constexpr auto kLegacyVersion = quint32(1);
constexpr auto kAuthenticatedVersion = quint32(2);
constexpr auto kBackupSourceVersion = quint32(3);
constexpr auto kQueueVersion = quint32(4);
constexpr auto kDestinationProofVersion = quint32(5);
constexpr auto kDestinationProofSize = 32;
constexpr auto kMaximumFileSize = qint64(4000) * 1024 * 1024;

bool Valid(const PendingDownload &job) {
	const auto state = quint8(job.state);
	return !job.file.id.isNull()
		&& (job.file.checkpointKey.isEmpty() || job.file.checkpointKey.size() == 32)
		&& job.file.size > 0 && job.file.size <= kMaximumFileSize
		&& job.file.destination.size() <= 4096
		&& ValidPersistentDownloadPath(job.file.destination)
		&& !IsPendingDownloadArtifactName(QFileInfo(job.file.destination).fileName())
		&& job.displayName.size() <= 512
		&& job.peer && job.message > 0 && job.message <= 0x7FFFFFFF
		&& (job.backupPeer
			? (job.backupMessage > 0 && job.backupMessage <= 0x7FFFFFFF)
			: (!job.backupMessage && !job.backupChannelAccess))
		&& job.document && job.started > 0 && job.updated > 0
		&& (job.stagingIdentity.isEmpty()
			|| job.stagingIdentity.size() == 16
			|| job.stagingIdentity.size() == 24)
		&& state >= quint8(State::Initializing)
		&& state <= quint8(State::Cancelling)
		&& (!job.stagingIdentity.isEmpty() || job.state == State::Initializing
			|| job.state == State::Unavailable || job.state == State::Cancelling);
}

bool ValidDisposition(Disposition disposition) {
	return disposition >= Disposition::Ready && disposition <= Disposition::Paused;
}

bool ValidQueue(const PendingDownload &job, bool legacy = false) {
	const auto &queue = *job.queue;
	return queue.order > 0 && (!legacy || queue.order <= kLegacyPendingDownloadLimit)
		&& ValidDownloadQueuePriority(queue.priority)
		&& ValidDisposition(queue.disposition)
		&& ValidDownloadQueueRate(queue.bytesPerSecond)
		&& (!queue.deferred
			|| (job.stagingIdentity.isEmpty() && !job.file.replace
				&& (job.state == State::Initializing || job.state == State::Cancelling)))
		&& (job.state != State::Paused || queue.disposition == Disposition::Paused)
		&& ((job.state != State::Downloading && job.state != State::Finalizing)
			|| queue.disposition == Disposition::Ready);
}


} // namespace

QString PendingDownloadDestinationKey(const QString &path) {
#ifdef Q_OS_WIN
	return path.toCaseFolded();
#else
	return path;
#endif
}

bool HasPendingDownloadQueue(const PendingDownloadList &jobs) {
	return std::any_of(begin(jobs), end(jobs), [](const PendingDownload &job) {
		return job.queue.has_value();
	});
}

bool ValidDownloadQueuePriority(Priority priority) {
	return priority >= Priority::Low && priority <= Priority::High;
}

bool ValidDownloadQueueRate(qint64 bytesPerSecond) {
	return !bytesPerSecond
		|| (bytesPerSecond >= kMinDownloadQueueRate
			&& bytesPerSecond <= kMaxDownloadQueueRate);
}

bool AllowsManagedQueueControl(
		const PendingDownloadQueue &queue,
		ManagedQueueAction action,
		ManagedQueueControlState state) {
	using Action = ManagedQueueAction;
	if (action == Action::Pause) {
		return state.canPause;
	} else if (action == Action::Cancel) {
		return state.canCancel;
	} else if (!state.enabled || !state.editable) {
		return false;
	}
	switch (action) {
	case Action::High: return queue.priority != Priority::High;
	case Action::Normal: return queue.priority != Priority::Normal;
	case Action::Low: return queue.priority != Priority::Low;
	case Action::Now: return !state.permit && !state.mandatoryWait
		&& state.status != DownloadStatus::Unavailable;
	case Action::Hold: return !state.permit && queue.disposition == Disposition::Ready;
	case Action::Release: return state.canResume && queue.disposition == Disposition::Held;
	case Action::Resume: return state.canResume && queue.disposition == Disposition::Paused;
	case Action::Retry: return state.canResume && !state.mandatoryWait
		&& state.status == DownloadStatus::Failed;
	default: return false;
	}
}

bool PendingDownloadQueueEligible(const PendingDownload &job) {
	return job.queue && job.queue->disposition == Disposition::Ready
		&& (job.state == State::Initializing
			|| job.state == State::Downloading
			|| job.state == State::Interrupted);
}

bool PendingDownloadNeedsInspection(const PendingDownload &job) {
	return !job.queue || !job.queue->deferred || job.state == State::Cancelling;
}

bool PendingDownloadManuallyPaused(const PendingDownload &job) {
	return job.queue
		? (job.queue->disposition == Disposition::Paused)
		: (job.state == State::Paused);
}

std::vector<const PendingDownload*> OrderedPendingDownloads(
		const PendingDownloadList &jobs) {
	auto result = std::vector<const PendingDownload*>();
	result.reserve(jobs.size());
	for (const auto &job : jobs) {
		result.push_back(&job);
	}
	std::sort(begin(result), end(result), [](const auto a, const auto b) {
		const auto left = a->queue ? a->queue->priority : Priority::Normal;
		const auto right = b->queue ? b->queue->priority : Priority::Normal;
		if (left != right) {
			return left > right;
		} else if (a->queue && b->queue) {
			return a->queue->order < b->queue->order;
		} else if (a->queue.has_value() != b->queue.has_value()) {
			return a->queue.has_value();
		} else if (a->started != b->started) {
			return a->started < b->started;
		}
		return a->file.id < b->file.id;
	});
	return result;
}

namespace {

quint32 CompactPendingDownloadQueue(PendingDownloadList &jobs) {
	auto managed = std::vector<PendingDownloadQueue*>();
	for (auto &job : jobs) {
		if (job.queue) {
			managed.push_back(&*job.queue);
		}
	}
	std::sort(begin(managed), end(managed), [](const auto a, const auto b) {
		return a->order < b->order;
	});
	auto rank = quint32(0);
	for (const auto queue : managed) {
		queue->order = ++rank;
	}
	return rank;
}

} // namespace

quint32 NextPendingDownloadOrder(PendingDownloadList &jobs) {
	auto rank = quint32(0);
	for (const auto &job : jobs) {
		if (job.queue) {
			rank = std::max(rank, job.queue->order);
		}
	}
	if (rank == std::numeric_limits<quint32>::max()) {
		rank = CompactPendingDownloadQueue(jobs);
	}
	return rank < std::numeric_limits<quint32>::max() ? rank + 1 : 0;
}

bool ReorderPendingDownloadQueue(
		PendingDownloadList &jobs,
		Priority priority,
		const std::vector<QUuid> &order) {
	if (!ValidDownloadQueuePriority(priority)) {
		return false;
	}
	auto current = QHash<QUuid, PendingDownloadQueue*>();
	for (auto &job : jobs) {
		if (job.queue && job.queue->priority == priority) {
			current.insert(job.file.id, &*job.queue);
		}
	}
	auto ranks = std::vector<quint32>();
	for (const auto job : OrderedPendingDownloads(jobs)) {
		if (job->queue && job->queue->priority == priority) {
			ranks.push_back(job->queue->order);
		}
	}
	if (order.size() != ranks.size()) {
		return false;
	}
	auto queues = std::vector<PendingDownloadQueue*>();
	queues.reserve(order.size());
	for (const auto &id : order) {
		const auto queue = current.take(id);
		if (!queue) {
			return false;
		}
		queues.push_back(queue);
	}
	for (auto index = size_t(0); index != queues.size(); ++index) {
		queues[index]->order = ranks[index];
	}
	return true;
}

DownloadQueueResult AppendPendingDownloadQueue(
		PendingDownloadList &jobs,
		PendingDownloadList added) {
	using Result = DownloadQueueResult;
	if (added.empty()) {
		return Result::Invalid;
	}
	auto ids = QSet<QUuid>();
	auto documents = QSet<quint64>();
	auto sources = QSet<std::pair<quint64, qint64>>();
	auto paths = QSet<QString>();
	const auto index = [&](const PendingDownload &job) {
		ids.insert(job.file.id);
		documents.insert(job.document);
		sources.insert({ job.peer, job.message });
		paths.insert(PendingDownloadDestinationKey(job.file.destination));
	};
	auto rank = quint32();
	for (const auto &job : jobs) {
		index(job);
		if (job.queue) {
			rank = std::max(rank, job.queue->order);
		}
	}
	for (auto i = begin(added); i != end(added); ++i) {
		if (!i->queue || !i->queue->deferred || i->state != State::Initializing || !Valid(*i)) {
			return Result::Invalid;
		}
		i->queue->order = 1;
		if (!ValidQueue(*i)) {
			return Result::Invalid;
		}
		if (ids.contains(i->file.id) || documents.contains(i->document)
			|| sources.contains({ i->peer, i->message })
			|| paths.contains(PendingDownloadDestinationKey(i->file.destination))) {
			return Result::Conflict;
		}
		index(*i);
	}
	if (added.size() > std::numeric_limits<quint32>::max() - rank) {
		if (quint64(jobs.size()) + added.size() > std::numeric_limits<quint32>::max()) {
			return Result::WriteFailed;
		}
		rank = CompactPendingDownloadQueue(jobs);
	}
	for (auto &job : added) {
		job.queue->order = ++rank;
		jobs.push_back(std::move(job));
	}
	return Result::Applied;
}

bool SetPendingDownloadDisposition(PendingDownload &job, Disposition disposition) {
	if (!job.queue || !ValidDisposition(disposition)
		|| job.state == State::Finalizing || job.state == State::Cancelling) {
		return false;
	}
	if (job.state == State::Downloading
		|| (job.state == State::Paused && disposition != Disposition::Paused)
		|| (job.state == State::Retryable && disposition == Disposition::Ready)) {
		job.state = State::Interrupted;
	}
	job.queue->disposition = disposition;
	return true;
}

bool PendingDownloadTransition(State from, State to) {
	if (from == to) {
		return true;
	}
	if (to == State::Cancelling) {
		return true;
	}
	switch (from) {
	case State::Initializing:
	case State::Paused:
		return to == State::Downloading || to == State::Unavailable;
	case State::Retryable:
		return to == State::Downloading || to == State::Unavailable
			|| to == State::Paused;
	case State::Downloading:
		return to == State::Paused || to == State::Interrupted
			|| to == State::Retryable || to == State::Unavailable
			|| to == State::Finalizing;
	case State::Interrupted:
		return to == State::Downloading || to == State::Retryable
			|| to == State::Unavailable || to == State::Paused;
	case State::Finalizing:
		return to == State::Downloading;
	case State::Unavailable:
	case State::Cancelling:
		return false;
	}
	return false;
}

namespace {

QByteArray SerializeRegistry(
		quint64 account,
		const PendingDownloadList &jobs,
		bool queueFormat,
		bool record) {
	if (!account || jobs.size() > (record ? 1 : kLegacyPendingDownloadLimit)) {
		return {};
	}
	auto bytes = QByteArray();
	auto stream = QDataStream(&bytes, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	const auto keyed = std::any_of(jobs.begin(), jobs.end(), [](const auto &job) {
		return !job.file.checkpointKey.isEmpty();
	});
	const auto hasBackup = std::any_of(jobs.begin(), jobs.end(), [](const auto &job) {
		return job.backupPeer != 0;
	});
	const auto destinationProof = record && !jobs.empty() && !jobs.front().destinationProof.isEmpty();
	if (destinationProof && (!jobs.front().queue || jobs.front().destinationProof.size() != kDestinationProofSize)) {
		return {};
	}
	const auto version = destinationProof ? kDestinationProofVersion
		: (queueFormat || HasPendingDownloadQueue(jobs)) ? kQueueVersion
		: hasBackup ? kBackupSourceVersion
		: keyed ? kAuthenticatedVersion
		: kLegacyVersion;
	stream << kMagic << version << account << quint32(jobs.size());
	auto ids = QSet<QUuid>();
	for (const auto &job : jobs) {
		if (!Valid(job) || ids.contains(job.file.id)) {
			return {};
		}
		ids.insert(job.file.id);
		stream << job.file.id << job.file.destination << job.file.size
			<< quint8(job.file.replace) << job.stagingIdentity << job.peer
			<< job.message << job.channelAccess << job.document
			<< job.displayName << job.started << job.updated << quint8(job.state);
		if (version >= kAuthenticatedVersion) {
			stream << job.file.checkpointKey;
		}
		if (version >= kBackupSourceVersion) {
			stream << job.backupPeer << job.backupMessage << job.backupChannelAccess;
		}
	}
	if (version >= kQueueVersion) {
		const auto count = std::count_if(begin(jobs), end(jobs), [](const auto &job) {
			return job.queue.has_value();
		});
		stream << quint32(count);
		auto ranks = QSet<quint32>();
		for (const auto &job : jobs) {
			if (!job.queue) {
				continue;
			}
			const auto &queue = *job.queue;
			if (!ValidQueue(job, !record) || ranks.contains(queue.order)) {
				return {};
			}
			ranks.insert(queue.order);
			stream << job.file.id << queue.order << quint8(queue.priority)
				<< quint8(queue.disposition) << quint8(queue.deferred) << queue.bytesPerSecond;
		}
	}
	if (destinationProof) {
		stream << jobs.front().destinationProof;
	}
	return (stream.status() == QDataStream::Ok
		&& bytes.size() <= kPendingDownloadRegistrySize)
		? bytes
		: QByteArray();
}

std::optional<PendingDownloadRegistry> ParseRegistry(
		quint64 account,
		const QByteArray &bytes,
		bool record) {
	if (!account || bytes.isEmpty() || bytes.size() > kPendingDownloadRegistrySize) {
		return std::nullopt;
	}
	auto stream = QDataStream(bytes);
	stream.setVersion(QDataStream::Qt_5_1);
	auto magic = quint32();
	auto version = quint32();
	auto owner = quint64();
	auto count = quint32();
	stream >> magic >> version >> owner >> count;
	if (stream.status() != QDataStream::Ok || magic != kMagic
		|| version < kLegacyVersion
		|| version > (record ? kDestinationProofVersion : kQueueVersion)
		|| owner != account || count > (record ? 1 : kLegacyPendingDownloadLimit)
		|| (version == kDestinationProofVersion && count != 1)) {
		return std::nullopt;
	}
	auto jobs = PendingDownloadList();
	jobs.reserve(count);
	auto ids = QSet<QUuid>();
	for (auto i = quint32(); i != count; ++i) {
		auto job = PendingDownload();
		auto replace = quint8();
		auto state = quint8();
		stream >> job.file.id;
		if (!FitsPersistentDownloadField(stream, 8192)) {
			return std::nullopt;
		}
		stream >> job.file.destination >> job.file.size >> replace;
		if (!FitsPersistentDownloadField(stream, 24)) {
			return std::nullopt;
		}
		stream >> job.stagingIdentity >> job.peer >> job.message
			>> job.channelAccess >> job.document;
		if (!FitsPersistentDownloadField(stream, 1024)) {
			return std::nullopt;
		}
		stream >> job.displayName >> job.started >> job.updated >> state;
		if (version >= kAuthenticatedVersion) {
			if (!FitsPersistentDownloadField(stream, 32)) {
				return std::nullopt;
			}
			stream >> job.file.checkpointKey;
		}
		if (version >= kBackupSourceVersion) {
			stream >> job.backupPeer >> job.backupMessage >> job.backupChannelAccess;
		}
		job.file.replace = (replace == 1);
		job.state = State(state);
		if (stream.status() != QDataStream::Ok || replace > 1 || !Valid(job)) {
			return std::nullopt;
		}
		if (ids.contains(job.file.id)) {
			return std::nullopt;
		}
		ids.insert(job.file.id);
		jobs.push_back(std::move(job));
	}
	if (version >= kQueueVersion) {
		auto metadataCount = quint32();
		stream >> metadataCount;
		if (stream.status() != QDataStream::Ok || metadataCount > count) {
			return std::nullopt;
		}
		auto ranks = QSet<quint32>();
		for (auto i = quint32(0); i != metadataCount; ++i) {
			auto id = QUuid();
			auto queue = PendingDownloadQueue();
			auto priority = quint8();
			auto disposition = quint8();
			auto flags = quint8();
			stream >> id >> queue.order >> priority >> disposition >> flags >> queue.bytesPerSecond;
			const auto job = std::find_if(begin(jobs), end(jobs), [&](const auto &job) {
				return job.file.id == id;
			});
			if (stream.status() != QDataStream::Ok || job == end(jobs)
				|| job->queue || flags > 1 || ranks.contains(queue.order)) {
				return std::nullopt;
			}
			queue.priority = Priority(priority);
			queue.disposition = Disposition(disposition);
			queue.deferred = (flags == 1);
			job->queue = queue;
			if (!ValidQueue(*job, !record)) {
				return std::nullopt;
			}
			ranks.insert(queue.order);
		}
	}
	if (version == kDestinationProofVersion) {
		auto &job = jobs.front();
		if (!job.queue || !FitsPersistentDownloadField(stream, kDestinationProofSize)) {
			return std::nullopt;
		}
		stream >> job.destinationProof;
		if (job.destinationProof.size() != kDestinationProofSize) {
			return std::nullopt;
		}
	}
	if (stream.status() != QDataStream::Ok || !stream.atEnd()) {
		return std::nullopt;
	}
	return PendingDownloadRegistry{ std::move(jobs), version >= kQueueVersion };
}

} // namespace

QByteArray SerializePendingDownloads(
		quint64 account,
		const PendingDownloadList &jobs,
		bool queueFormat) {
	return SerializeRegistry(account, jobs, queueFormat, false);
}

std::optional<PendingDownloadRegistry> ParsePendingDownloads(
		quint64 account,
		const QByteArray &bytes) {
	return ParseRegistry(account, bytes, false);
}

QByteArray SerializePendingDownloadRecord(quint64 account, const PendingDownload &job) {
	return SerializeRegistry(account, { job }, false, true);
}

std::optional<PendingDownload> ParsePendingDownloadRecord(
		quint64 account,
		const QByteArray &bytes) {
	auto decoded = ParseRegistry(account, bytes, true);
	return (decoded && decoded->jobs.size() == 1)
		? std::make_optional(std::move(decoded->jobs.front()))
		: std::nullopt;
}

std::shared_ptr<QLockFile> LockPendingDownloadRegistry(const QString &path) {
	const auto lockPath = path + u".lock"_s;
	if (!SafePersistentDownloadPath(lockPath)
		|| !QDir().mkpath(QFileInfo(path).absolutePath())
		|| !SafePersistentDownloadPath(lockPath)) {
		return nullptr;
	}
	auto lock = std::make_shared<QLockFile>(lockPath);
	lock->setStaleLockTime(0);
	return lock->tryLock(0) ? lock : nullptr;
}

bool ReplacePendingDownloadRegistry(const QString &path, QByteArrayView encrypted) {
	if (encrypted.isEmpty() || encrypted.size() > kPendingDownloadRegistrySize + 64
		|| !SafePersistentDownloadPath(path)
		|| !QDir().mkpath(QFileInfo(path).absolutePath())
		|| !SafePersistentDownloadPath(path)) {
		return false;
	}
	auto file = QSaveFile(path);
	file.setDirectWriteFallback(false);
	return file.open(QIODevice::WriteOnly)
		&& file.write(encrypted.data(), encrypted.size()) == encrypted.size()
		&& FlushPersistentDownloadFile(file)
		&& file.commit();
}

bool PendingDownloadsTrace() {
	return DownloadOverrideValue(PersistentDownloadOverrides().trace).value_or(false);
}

void TracePendingDownload(const QUuid &id, const char *event, int detail) {
	if (PendingDownloadsTrace()) {
		qInfo() << "Persistent download" << id << event << detail;
	}
}

} // namespace Storage
