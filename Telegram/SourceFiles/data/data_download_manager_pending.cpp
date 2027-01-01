/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "data/data_download_manager.h"

#include "apiwrap.h"
#include "base/call_delayed.h"
#include "base/random.h"
#include "base/network_reachability.h"
#include "base/unixtime.h"
#include "core/application.h"
#include "core/core_download_settings.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "core/file_location.h"
#include "data/data_channel.h"
#include "data/data_changes.h"
#include "data/data_chat.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_session.h"
#include "data/data_types.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "platform/platform_file_utilities.h"
#include "storage/download_policy.h"
#include "storage/download_manager_mtproto.h"
#include "storage/storage_account.h"
#include "test/test_download_diagnostics.h"

#include <QtCore/QDir>
#include <QtCore/QDebug>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>

#include <algorithm>
#include <limits>
#include <type_traits>
#include <utility>

namespace Data {
namespace {

using Job = Storage::PendingDownload;
using State = Storage::PendingDownloadState;
using Sink = Storage::PersistentFileSink;
using QueueResult = Storage::DownloadQueueResult;
using QueuePriority = Storage::DownloadQueuePriority;
using QueueDisposition = Storage::DownloadQueueDisposition;

void RepaintManagedDocument(not_null<Main::Session*> session, const Job &job) {
	if (job.queue) {
		if (const auto document = session->data().documentIfExists(job.document)) {
			session->data().requestDocumentViewRepaint(document);
		}
	}
}

FullMsgId SourceId(const Job &job) {
	return { PeerId(job.peer), MsgId(job.message) };
}

FullMsgId BackupSourceId(const Job &job) {
	return { PeerId(job.backupPeer), MsgId(job.backupMessage) };
}

quint64 SourceChannelAccess(not_null<HistoryItem*> item) {
	const auto channel = item->history()->peer->asChannel();
	return channel ? channel->accessHash() : 0;
}

bool SameDestination(const QString &a, const QString &b) {
#ifdef Q_OS_WIN
	const auto normalize = [](QStringView path) {
		const auto separator = path.lastIndexOf(u'/');
		if (const auto stream = path.indexOf(u':', separator + 1); stream > 1) {
			path = path.left(stream);
		}
		while (!path.isEmpty() && (path.back() == u'.' || path.back() == u' ')) {
			path.chop(1);
		}
		return path;
	};
	return normalize(a).compare(normalize(b), Qt::CaseInsensitive) == 0;
#else
	return a == b;
#endif
}

auto FindJob(auto &jobs, const QUuid &id) {
	return std::find_if(begin(jobs), end(jobs), [&](const Job &job) {
		return job.file.id == id;
	});
}

std::optional<bool> PeerAllowsSaving(
		const MTPVector<MTPChat> &peers,
		PeerId peer) {
	if (peerIsUser(peer)) {
		return true;
	}
	for (const auto &entry : peers.v) {
		auto matches = false;
		const auto allowed = entry.match([&](const auto &data) -> std::optional<bool> {
			using Type = std::decay_t<decltype(data)>;
			if constexpr (std::is_same_v<Type, MTPDchat>
				|| std::is_same_v<Type, MTPDchatEmpty>
				|| std::is_same_v<Type, MTPDchatForbidden>) {
				matches = peerFromChat(data.vid().v) == peer;
			} else {
				matches = peerFromChannel(data.vid().v) == peer;
			}
			if constexpr (std::is_same_v<Type, MTPDchannel>) {
				return data.is_min() ? std::nullopt : std::optional(!data.is_noforwards());
			} else if constexpr (std::is_same_v<Type, MTPDcommunity>) {
				return data.is_min() ? std::nullopt : std::optional(true);
			} else if constexpr (std::is_same_v<Type, MTPDchat>) {
				return !data.is_noforwards() && !data.is_deactivated() && !data.is_left();
			} else {
				return false;
			}
		});
		if (matches) {
			return allowed;
		}
	}
	return std::nullopt;
}

std::optional<QByteArray> SourceReference(
		const MTPmessages_Messages &result,
		const Job &job) {
	return result.match([](const MTPDmessages_messagesNotModified &)
	-> std::optional<QByteArray> {
		return std::nullopt;
	}, [&](const auto &data) -> std::optional<QByteArray> {
		for (const auto &message : data.vmessages().v) {
			if (IdFromMessage(message) != MsgId(job.message)
				|| PeerFromMessage(message) != PeerId(job.peer)
				|| message.type() != mtpc_message) {
				continue;
			}
			const auto &entry = message.c_message();
			const auto media = entry.vmedia();
			if (entry.is_noforwards() || entry.vttl_period()
				|| !media || media->type() != mtpc_messageMediaDocument) {
				continue;
			}
			const auto &file = media->c_messageMediaDocument();
			const auto document = file.vdocument();
			if (file.vttl_seconds() || !document || document->type() != mtpc_document) {
				continue;
			}
			const auto matches = [&](const MTPDocument &candidate) {
				return candidate.type() == mtpc_document
					&& candidate.c_document().vid().v == job.document
					&& candidate.c_document().vsize().v == job.file.size;
			};
			const auto selected = matches(*document)
				? &*document
				: [&]() -> const MTPDocument* {
					const auto variants = file.valt_documents();
					if (!variants) {
						return nullptr;
					}
					const auto &documents = variants->v;
					const auto i = std::find_if(
						documents.cbegin(),
						documents.cend(),
						matches);
					return (i == documents.cend()) ? nullptr : &*i;
				}();
			if (selected) {
				const auto permission = PeerAllowsSaving(data.vchats(), PeerId(job.peer));
				if (!permission) {
					return QByteArray();
				}
				return *permission
					? std::make_optional(selected->c_document().vfile_reference().v)
					: std::nullopt;
			}
		}
		return std::nullopt;
	});
}

DocumentData *PendingSourceDocument(HistoryItem *item, const Job &job) {
	const auto media = item ? item->media() : nullptr;
	const auto primary = media ? media->document() : nullptr;
	if (!primary || primary->id == job.document) {
		return primary;
	}
	const auto &variants = primary->resolveQualities(item);
	const auto i = ranges::find_if(variants, [&](const auto &variant) {
		return variant->id == job.document;
	});
	return (i == end(variants)) ? nullptr : i->get();
}

bool RecordBackupSource(Job &job, not_null<HistoryItem*> item) {
	const auto source = item->fullId();
	if (source.peer == SourceId(job).peer || source == BackupSourceId(job)) {
		return false;
	}
	const auto document = PendingSourceDocument(item, job);
	if (!document || document->size != job.file.size
		|| !document->persistentSourceAllowed(source)) {
		return false;
	}
	job.backupPeer = source.peer.value;
	job.backupMessage = source.msg.bare;
	job.backupChannelAccess = SourceChannelAccess(item);
	return true;
}

Job MakePendingJob(
		not_null<DocumentData*> document,
		not_null<HistoryItem*> item,
		QString destination,
		bool replace,
		DownloadDate started) {
	const auto origin = item->fullId();
	auto key = QByteArray(32, Qt::Uninitialized);
	base::RandomFill(key.data(), key.size());
	auto job = Job{
		.file = { QUuid::createUuid(), std::move(destination), document->size, replace, std::move(key) },
		.peer = origin.peer.value,
		.message = origin.msg.bare,
		.channelAccess = SourceChannelAccess(item),
		.document = document->id,
		.displayName = document->filename().left(512),
		.started = started,
		.updated = started,
	};
	const auto media = item->media();
	if (const auto primary = media ? media->document() : nullptr) {
		document->session().data().enumerateDocumentItems(primary, [&](auto candidate) {
			if (RecordBackupSource(job, candidate)) {
				Storage::TracePendingDownload(job.file.id, "backup source found");
			}
		});
	}
	return job;
}

struct ScanResult {
	Sink::Result result = Sink::Result::Ok;
	int64 ready = 0;
	bool published = false;
	bool completeStage = false;
};

ScanResult InspectJob(
		const Job &job,
		bool alreadyCompleted,
		bool automatic,
		const std::atomic<bool> &stop) {
	auto sink = Sink(job.file);
	if (job.queue && !job.stagingIdentity.isEmpty()
		&& Storage::DownloadStorageLocation(job.file.destination).device
			!= job.stagingIdentity.left(8)) {
		return { .result = Sink::Result::Replaced };
	}
	if (job.state == State::Cancelling) {
		return { .result = sink.purge(job.stagingIdentity) };
	} else if (job.state == State::Finalizing) {
		const auto published = (alreadyCompleted && Storage::PersistentDownloadCheckpointsMissing(
				sink.checkpointPath()))
			? sink.matchesPublished(job.stagingIdentity)
			: (sink.inspectPublished(job.stagingIdentity, &stop) == Sink::Result::Ok);
		if (published) {
			Platform::File::PostprocessDownloaded(job.file.destination);
			return { .ready = job.file.size, .published = true };
		}
	}
	if (job.stagingIdentity.isEmpty()) {
		return { .result = (Storage::PersistentDownloadPathMissing(sink.stagingPath())
				&& Storage::PersistentDownloadCheckpointsMissing(sink.checkpointPath()))
			? Sink::Result::Missing : Sink::Result::Replaced };
	}
	const auto initializing = (job.state == State::Initializing);
	if (initializing
		|| (automatic && (job.state == State::Downloading || job.state == State::Interrupted))) {
		return { .result = sink.inspectForResume(job.stagingIdentity, initializing) };
	}
	const auto result = sink.open(true, job.stagingIdentity, false, false, &stop);
	const auto ready = sink.writtenSize();
	return {
		.result = result,
		.ready = ready,
		.completeStage = job.state == State::Finalizing && result == Sink::Result::Ok
			&& ready == job.file.size,
	};
}

} // namespace

void DownloadManager::SessionData::indexPending() {
	pendingIndexes.clear();
	pendingDocuments.clear();
	pendingDestinations.clear();
	for (auto i = size_t(0); i != pending.jobs.size(); ++i) {
		const auto &job = pending.jobs[i];
		pendingIndexes.insert(job.file.id, i);
		pendingDocuments.insert(job.document, i);
		pendingDestinations.insert(
			Storage::PendingDownloadDestinationKey(job.file.destination), job.file.id);
	}
}

const Storage::PendingDownload *DownloadManager::findPending(
		not_null<Main::Session*> session,
		const QUuid &id) const {
	const auto owner = _sessions.find(session);
	if (id.isNull() || owner == end(_sessions)) {
		return nullptr;
	}
	const auto &data = owner->second;
	const auto i = data.pendingIndexes.constFind(id);
	return i == data.pendingIndexes.cend() ? nullptr : &data.pending.jobs[*i];
}

bool DownloadManager::managedSourceCurrent(
		not_null<Main::Session*> session,
		const QUuid &id,
		uint64 documentId,
		int64 size) const {
	const auto job = findPending(session, id);
	if (!job || !job->queue || job->document != documentId || job->file.size != size) {
		return false;
	}
	const auto source = SourceId(*job);
	const auto item = session->data().message(source);
	if (!item) {
		return false;
	}
	const auto peer = item->history()->peer;
	if (const auto channel = peer->asChannel()) {
		if (channel->isForbidden() || (!channel->amIn() && !channel->isPublic())) {
			return false;
		}
	} else if (const auto chat = peer->asChat()) {
		if (!chat->amIn()) {
			return false;
		}
	}
	const auto document = PendingSourceDocument(item, *job);
	return document && document->id == documentId && document->size == size
		&& document->persistentSourceAllowed(source);
}

bool DownloadManager::watchManagedSource(
		not_null<Main::Session*> session,
		const QUuid &id,
		Fn<void()> revoked,
		rpl::lifetime &lifetime) {
	const auto job = findPending(session, id);
	if (!job || !job->queue) {
		return false;
	}
	const auto origin = SourceId(*job);
	const auto item = session->data().message(origin);
	if (!item || !managedSourceCurrent(session, id, job->document, job->file.size)) {
		return false;
	}
	const auto check = [=, document = job->document, size = job->file.size] {
		if (!managedSourceCurrent(session, id, document, size)) {
			revoked();
		}
	};
	const auto peer = item->history()->peer;
	if (const auto channel = peer->asChannel()) {
		channel->flagsValue() | rpl::skip(1) | rpl::on_next(check, lifetime);
	} else if (const auto chat = peer->asChat()) {
		chat->flagsValue() | rpl::skip(1) | rpl::on_next(check, lifetime);
	}
	using Flag = MessageUpdate::Flag;
	session->changes().messageUpdates(Flag::Edited | Flag::Destroyed
	) | rpl::on_next([=](const MessageUpdate &update) {
		if (update.item->fullId() == origin) {
			if (update.flags & Flag::Destroyed) {
				revoked();
			} else {
				check();
			}
		}
	}, lifetime);
	return true;
}

bool DownloadManager::savePending(
		not_null<Main::Session*> session,
		Storage::PendingDownloadList changed,
		bool queueFormat,
		std::optional<Storage::DownloadBatchLedger> batch) {
	if (!pendingRegistryWritable(session.get())) {
		return false;
	}
	auto &pending = sessionData(session).pending;
	const auto wasQueueFormat = pending.queueFormat;
	const auto startsBatch = pending.jobs.empty() && !changed.empty();
	auto timer = QElapsedTimer();
	if (Storage::PersistentDownloadPerformanceLog()) {
		timer.start();
	}
	const auto count = changed.size();
	const auto result = Storage::CommitPendingDownloadRegistry(
		pending,
		{
			.jobs = std::move(changed),
			.queueFormat = queueFormat,
			.batch = batch.value_or(startsBatch ? Storage::DownloadBatchLedger() : pending.batch),
		},
		[&](Storage::PendingDownloadRegistry &next) {
			return session->local().pendingDownloadFile(session->uniqueId()).write(pending, next);
		});
	if (result) {
		sessionData(session).indexPending();
	}
	if (timer.isValid()) {
		qInfo() << "Download perf registry jobs" << count
			<< "saved" << result << "ms" << timer.elapsed();
	}
	Storage::TracePendingDownload({}, result ? "registry saved" : "registry save failed");
	if (!result || (!wasQueueFormat && pending.queueFormat)) {
		Test::DownloadDcEvent(session.get(), 0,
			result ? "registry_queue_format" : "registry_write_failure", int(count));
	}
	return result;
}

bool DownloadManager::pendingRegistryWritable(Main::Session *session) const {
	if (!session) {
		return false;
	}
	const auto i = _sessions.find(session);
	return i != end(_sessions) && i->second.pendingReady && i->second.pendingLock;
}

void DownloadManager::loadPending(
		not_null<Main::Session*> session,
		bool restoredFromStorage) {
	auto &data = sessionData(session);
	if (data.pendingReadStarted) {
		return;
	}
	data.pendingReadStarted = true;
	const auto file = session->local().pendingDownloadFile(session->uniqueId());
	data.pendingLock = Storage::LockPendingDownloadRegistry(file.path);
	if (!data.pendingLock) {
		data.pendingStorageUnavailable = Core::App().downloadSettings().activation().enabled
			|| !Storage::PersistentDownloadPathMissing(file.path)
			|| !Storage::PersistentDownloadPathMissing(file.path + u".lock"_q);
		Storage::TracePendingDownload({}, "registry lock unavailable");
		Test::DownloadDcEvent(session.get(), 0, "registry_locked", 0);
		return;
	}
	if (file.key && Storage::PersistentDownloadPathMissing(file.path)) {
		data.pendingReady = true;
		Storage::TracePendingDownload({}, "pending registry absent");
		Test::DownloadDcEvent(session.get(), 0, "registry_absent", 0);
		return;
	}
	data.pendingReading = true;
	Test::DownloadDcEvent(session.get(), 0, "registry_read", 0);
	const auto strong = base::make_weak(session.get());
	auto done = crl::guard(this, [=](std::optional<Storage::PendingDownloadRegistry> registry) {
		const auto session = strong.get();
		if (!session || !_sessions.contains(session) || _pendingQuitting) {
			return;
		}
		Storage::TracePendingDownload({}, registry ? "registry loaded, account validated"
			: "registry invalid, preserved");
		auto &data = sessionData(session);
		data.pendingReading = false;
		Test::DownloadDcEvent(
			session, 0, "registry_read_done", registry ? int(registry->jobs.size()) : -1);
		if (!registry) {
			data.pendingStorageUnavailable = true;
			return;
		}
		const auto &settings = Core::App().downloadSettings();
		const auto autoResume = restoredFromStorage && settings.activation().startupResume;
		const auto enabled = settings.advancedQueueMode().has_value();
		data.pendingReady = true;
		auto ids = std::make_shared<std::vector<QUuid>>();
		auto records = Storage::OrderedPendingDownloads(registry->jobs);
		ids->reserve(records.size());
		for (const auto record : records) {
			const auto &job = *record;
			Test::RegisterDownloadJob(session, job.file.id, job.document,
				int(job.state), "job_discovered");
			if (job.queue) {
				Test::DownloadJobEvent(session, job.file.id, "queue_restored",
					int(job.queue->disposition), job.queue->order);
			}
			ids->push_back(job.file.id);
			data.pendingRuntime.emplace(job.file.id, PendingRuntime{
				.queueStartupHeld = Storage::ManagedDownloadStartupHeld(job, autoResume, enabled),
				.inspected = !Storage::PendingDownloadNeedsInspection(job),
				.startupResume = !job.queue && autoResume,
				.managedNeedsSource = job.queue.has_value(),
			});
		}
		data.pending = std::move(*registry);
		data.indexPending();
		for (const auto &job : data.pending.jobs) {
			if (Storage::ShowsManagedDownloadInChat(job)) {
				RepaintManagedDocument(session, job);
			}
		}
		pendingLoaderUpdated(true);
		Storage::TracePendingDownload({}, "pending jobs discovered", int(ids->size()));
		if (data.pendingRowsRequested) {
			showPendingPage(strong, std::move(ids), 0);
		}
		scanPending();
		wakeManagedDownloads();
	});
	crl::async([file, lock = data.pendingLock, done = std::move(done)]() mutable {
		auto jobs = file.read();
		crl::on_main([lock = std::move(lock), done = std::move(done), jobs = std::move(jobs)]() mutable {
			done(std::move(jobs));
		});
	});
}

std::optional<Storage::PendingDownload> DownloadManager::reservePending(
		not_null<DocumentData*> document,
		FullMsgId origin,
		const QString &destination,
		bool replace) {
	const auto session = &document->session();
	const auto item = session->data().message(origin);
	if (!item || _pendingQuitting || !sessionData(session).pendingReady
		|| !Core::App().downloadSettings().activation().enabled
		|| pendingDestination(destination) != PendingDestination::Available) {
		return std::nullopt;
	}
	const auto clean = QDir::cleanPath(QFileInfo(destination).absoluteFilePath());
	for (const auto &job : sessionData(session).pending.jobs) {
		if (job.document == document->id || SourceId(job) == origin) {
			Storage::TracePendingDownload(job.file.id, "duplicate job refused");
			return std::nullopt;
		}
	}
	if (pendingDestinationActive(clean)) {
		return std::nullopt;
	}
	auto job = MakePendingJob(document, item, clean, replace, computeNextStartDate());
	auto changed = sessionData(session).pending.jobs;
	changed.push_back(job);
	if (!savePending(session, std::move(changed))) {
		return std::nullopt;
	}
	Test::RegisterDownloadJob(session, job.file.id, job.document,
		int(job.state), "job_registered");
	auto &runtime = sessionData(session).pendingRuntime[job.file.id];
	runtime.active = document;
	runtime.inspected = true;
	showPendingRow(session, job);
	Storage::TracePendingDownload(job.file.id, "job registered");
	return job;
}

EnqueueDownloadResult DownloadManager::enqueueDownload(
		uint64 account,
		EnqueueDownloadRequest request) {
	return enqueueDownloads(account, { std::move(request) });
}

EnqueueDownloadResult DownloadManager::enqueueDownloads(
		uint64 account,
		const std::vector<EnqueueDownloadRequest> &requests) {
	const auto mode = Core::App().downloadSettings().advancedQueueMode();
	if (!mode) {
		return { QueueResult::Disabled };
	}
	const auto session = pendingSession(account);
	if (_pendingQuitting || !pendingRegistryWritable(session)) {
		return { QueueResult::Unavailable };
	}
	const auto &current = sessionData(session).pending.jobs;
	if (requests.empty()) {
		return { QueueResult::Invalid };
	} else if (requests.size() == 1 && hasPendingDocument(account, requests.front().document)) {
		return { QueueResult::AlreadyQueued };
	}
	const auto disposition = (*mode == Storage::DownloadQueueMode::Manual)
		? QueueDisposition::Held
		: QueueDisposition::Ready;
	if (Core::App().settings().downloadPath() == FileDialog::Tmp()) {
		return { QueueResult::Invalid };
	}
	auto added = Storage::PendingDownloadList();
	auto ids = std::vector<Storage::PendingDownloadId>();
	auto locations = std::vector<Storage::DownloadVolumeLocation>();
	auto directories = base::flat_map<QString, Storage::DownloadVolumeLocation>();
	added.reserve(requests.size());
	ids.reserve(requests.size());
	locations.reserve(requests.size());
	for (const auto &request : requests) {
		const auto item = session->data().message(request.source);
		const auto document = PendingSourceDocument(item, Job{ .document = request.document });
		if (!document || document->id != request.document
			|| !document->persistentSourceAllowed(request.source)
			|| !Storage::SafePersistentDownloadPath(request.destination)) {
			return { QueueResult::Invalid };
		}
		const auto file = QFileInfo(request.destination);
		const auto directory = file.absoluteDir();
		const auto parent = directory.canonicalPath();
		if (parent.isEmpty() || !directory.exists()) {
			return { QueueResult::Invalid };
		}
		const auto destination = QDir(parent).filePath(file.fileName());
		const auto available = pendingDestination(destination);
		if (available == PendingDestination::Checking || available == PendingDestination::Unavailable) {
			return { QueueResult::Unavailable };
		} else if (available != PendingDestination::Available || document->loading()
			|| pendingDestinationActive(destination)
			|| !Storage::PersistentDownloadPathMissing(destination)) {
			return { QueueResult::Conflict };
		}
		const auto [location, inserted] = directories.try_emplace(parent);
		if (inserted) {
			location->second = Storage::DownloadStorageLocation(destination);
		}
		if (!location->second.valid()) {
			return { QueueResult::Unavailable };
		}
		auto job = MakePendingJob(
			document, item, destination, false, computeNextStartDate());
		job.queue = Storage::PendingDownloadQueue{
			.priority = request.priority,
			.disposition = request.now ? QueueDisposition::Ready : disposition,
			.deferred = true,
		};
		job.destinationProof = Storage::DownloadStorageDestinationProof(location->second);
		ids.push_back({ account, job.file.id });
		locations.push_back(location->second);
		added.push_back(std::move(job));
	}
	auto changed = current;
	const auto result = Storage::AppendPendingDownloadQueue(changed, std::move(added));
	if (result != QueueResult::Applied) {
		return { result };
	} else if (!savePending(session, std::move(changed))) {
		return { QueueResult::WriteFailed };
	}
	auto rows = std::make_shared<std::vector<QUuid>>();
	rows->reserve(ids.size());
	for (auto index = size_t(0); index != ids.size(); ++index) {
		const auto &id = ids[index];
		const auto job = findPending(session, id.job);
		Assert(job && job->queue);
		sessionData(session).pendingRuntime.emplace(id.job, PendingRuntime{
			.inspected = true,
			.managedNow = requests[index].now ? ++_managedNowSequence : 0,
			.storageAnchor = std::move(locations[index]),
		});
		Test::RegisterDownloadJob(session, id.job, job->document, int(job->state), "queue_registered");
		Test::DownloadJobEvent(session, id.job, "queue_disposition", int(job->queue->disposition), job->queue->order);
		rows->push_back(id.job);
		RepaintManagedDocument(session, *job);
	}
	if (sessionData(session).pendingRowsRequested) {
		showPendingPage(base::make_weak(session), std::move(rows), 0);
	}
	pendingLoaderUpdated(true);
	return { QueueResult::Applied, std::move(ids) };
}

Storage::PendingDownloadId DownloadManager::managedDownloadFor(uint64 account, uint64 document) const {
	if (const auto session = pendingSession(account)) {
		const auto &data = sessionData(session);
		const auto index = data.pendingDocuments.constFind(document);
		if (index != data.pendingDocuments.cend()) {
			const auto &job = data.pending.jobs[*index];
			if (job.queue) {
				return { account, job.file.id };
			}
		}
	}
	return {};
}

bool DownloadManager::hasManagedDownloadInChat(
		not_null<Main::Session*> session,
		uint64 document) const {
	const auto owner = _sessions.find(session);
	if (owner == end(_sessions)) {
		return false;
	}
	const auto &data = owner->second;
	const auto index = data.pendingDocuments.constFind(document);
	return index != data.pendingDocuments.cend()
		&& Storage::ShowsManagedDownloadInChat(data.pending.jobs[*index]);
}

std::vector<Storage::DownloadStorageWork> DownloadManager::pendingStorageWork() const {
	auto result = std::vector<Storage::DownloadStorageWork>();
	for (const auto &[session, data] : _sessions) {
		for (const auto &job : data.pending.jobs) {
			if (job.state == State::Cancelling) {
				continue;
			}
			auto work = Storage::DownloadStorageWork{
				.destination = job.file.destination,
				.size = job.file.size,
			};
			const auto i = data.pendingRuntime.find(job.file.id);
			if (i != data.pendingRuntime.end() && !job.stagingIdentity.isEmpty()) {
				const auto &runtime = i->second;
				const auto view = runtime.active
					? runtime.active->persistentTransferView()
					: std::nullopt;
				work.verified = view ? view->committed : runtime.inspectedBytes;
				if (work.verified > 0) {
					work.stage = Sink(job.file).stagingPath();
					work.checkpoint = Sink::CheckpointPath(job.file);
					work.stageIdentity = job.stagingIdentity;
				}
			}
			result.push_back(std::move(work));
		}
	}
	return result;
}

PendingDownloadSummary DownloadManager::pendingSummary(uint64 account) const {
	if (!account) {
		return _pendingSummary;
	}
	const auto session = pendingSession(account);
	auto result = session ? sessionData(session).pendingSummary : PendingDownloadSummary();
	result.appSlots = _pendingSummary.appSlots;
	return result;
}

Storage::DownloadBatchProgress DownloadManager::downloadBarBatch(
		const Storage::DownloadIndicatorRows &rows) const {
	auto result = Storage::DownloadBatchProgress();
	const auto somePending = (_pendingSummary.batch.remainingFiles() > 0);
	for (const auto &[session, data] : _sessions) {
		rows.addAccountBatch(result, session->uniqueId(), data.pendingSummary.batch, somePending);
	}
	return result;
}

Main::Session *DownloadManager::pendingDownloadBarSession(
		not_null<Main::Session*> current) const {
	const auto showPending = Core::App().downloadSettings().preferences().pendingIndicator;
	auto owner = static_cast<Main::Session*>(nullptr);
	for (const auto &[session, data] : _sessions) {
		const auto &summary = data.pendingSummary;
		if (showPending ? !summary.batch.remainingFiles() : !summary.transferring) {
			continue;
		} else if (session.get() == current.get()) {
			return current.get();
		}
		if (!owner) {
			owner = session.get();
		}
	}
	return owner;
}

bool DownloadManager::hasPendingDocument(uint64 account, uint64 document) const {
	const auto session = pendingSession(account);
	return session && sessionData(session).pendingDocuments.contains(document);
}

int DownloadManager::managedPermitCount(uint64 account) const {
	auto active = 0;
	for (const auto &[session, data] : _sessions) {
		if (!account || session->uniqueId() == account) {
			for (const auto &[id, runtime] : data.pendingRuntime) {
				active += runtime.managedPermit;
			}
		}
	}
	return active;
}

QueueResult DownloadManager::moveQueuedDownloadTo(
		const Storage::PendingDownloadId &from,
		const Storage::PendingDownloadId &to) {
	if (from.account != to.account || from == to) {
		return QueueResult::Invalid;
	}
	const auto sourceView = pendingView(from);
	const auto targetView = pendingView(to);
	if (!sourceView || !targetView || !sourceView->canReorder
		|| !targetView->canReorder
		|| sourceView->queue->priority != targetView->queue->priority) {
		return QueueResult::Invalid;
	}
	const auto priority = sourceView->queue->priority;
	auto order = std::vector<QUuid>();
	for (const auto &job : queuedDownloads(from.account)) {
		if (job.queue.priority == priority) {
			order.push_back(job.id.job);
		}
	}
	return Storage::MoveDownloadToTargetRank(order, from.job, to.job)
		? reorderQueuedDownloads(from.account, priority, order)
		: QueueResult::Invalid;
}

bool AllowsManagedQueueAction(
		const PendingDownloadView &view,
		ManagedQueueAction action,
		bool enabled) {
	return view.queue && Storage::AllowsManagedQueueControl(*view.queue, action, {
		.status = view.transfer.status,
		.enabled = enabled,
		.editable = view.queueEditable,
		.permit = view.managedPermit,
		.canPause = view.canPause,
		.canResume = view.canResume,
		.canCancel = view.canCancel,
		.mandatoryWait = view.retryUntil > crl::now(),
	});
}

DownloadActionResult DownloadManager::editManagedQueue(
		uint64 account,
		const std::vector<Storage::PendingDownloadId> &ids,
		ManagedQueueAction action) {
	using Action = ManagedQueueAction;
	const auto session = pendingSession(account);
	const auto scoped = Storage::ScopedDownloadIds(account, ids);
	auto result = DownloadActionResult{ .skipped = int(ids.size() - scoped.size()) };
	if (_pendingQuitting || !pendingRegistryWritable(session) || !Core::App().downloadSettings().advancedQueueMode()) {
		result.failed = int(scoped.size());
		return result;
	}
	if (action == Action::Now) {
		for (const auto &id : scoped) {
			const auto view = pendingView(id);
			if (!view || !AllowsManagedQueueAction(*view, action, true)) {
				++result.skipped;
			} else if (downloadQueuedNow(id) == QueueResult::Applied) {
				++result.accepted;
			} else {
				++result.failed;
			}
		}
		return result;
	}
	const auto priority = (action == Action::High) ? std::make_optional(QueuePriority::High)
		: (action == Action::Normal) ? std::make_optional(QueuePriority::Normal)
		: (action == Action::Low) ? std::make_optional(QueuePriority::Low) : std::nullopt;
	const auto disposition = (action == Action::Hold) ? QueueDisposition::Held : QueueDisposition::Ready;
	auto &data = sessionData(session);
	auto changed = data.pending.jobs;
	auto accepted = std::vector<Storage::PendingDownloadId>();
	for (const auto &id : scoped) {
		const auto view = pendingView(id);
		if (!view || !AllowsManagedQueueAction(*view, action, true) || action == Action::Pause || action == Action::Cancel) {
			++result.skipped;
			continue;
		}
		const auto job = FindJob(changed, id.job);
		if (priority) {
			auto queue = *job->queue;
			job->queue.reset();
			queue.order = Storage::NextPendingDownloadOrder(changed);
			queue.priority = *priority;
			job->queue = queue;
		} else if (!Storage::SetPendingDownloadDisposition(*job, disposition)) {
			++result.skipped;
			continue;
		}
		accepted.push_back(id);
	}
	if (accepted.empty()) {
		return result;
	} else if (!savePending(session, std::move(changed))) {
		result.failed = int(accepted.size());
		return result;
	}
	auto inspect = false;
	for (const auto &id : accepted) {
		const auto &queue = *findPending(session, id.job)->queue;
		auto &runtime = data.pendingRuntime[id.job];
		if (priority) {
			session->downloader().setManagedPriority(id.job, *priority);
			Test::DownloadJobEvent(session, id.job, "queue_priority", int(*priority), queue.order);
		} else {
			if (disposition == QueueDisposition::Ready) {
				runtime.queueStartupHeld = runtime.managedBlocked = false;
				if (runtime.inspectionFailed) {
					inspect = true;
					runtime.inspected = false;
				}
			}
			Test::DownloadJobEvent(session, id.job, "queue_disposition", int(disposition), queue.order);
		}
	}
	if (inspect) {
		scanPending();
	}
	result.accepted = int(accepted.size());
	pendingLoaderUpdated(true);
	return result;
}

std::vector<QueuedDownload> DownloadManager::queuedDownloads(uint64 account) const {
	auto result = std::vector<QueuedDownload>();
	const auto session = pendingSession(account);
	if (!session) {
		return result;
	}
	const auto &data = sessionData(session);
	const auto operational = !_pendingQuitting && pendingRegistryWritable(session)
		&& Core::App().downloadSettings().advancedQueueMode().has_value();
	for (const auto job : Storage::OrderedPendingDownloads(data.pending.jobs)) {
		if (!job->queue) {
			continue;
		}
		const auto runtime = data.pendingRuntime.find(job->file.id);
		const auto known = runtime != end(data.pendingRuntime);
		result.push_back({
			.id = { account, job->file.id },
			.state = job->state,
			.queue = *job->queue,
			.source = SourceId(*job),
			.document = job->document,
			.destination = job->file.destination,
			.size = job->file.size,
			.eligible = operational && known && runtime->second.inspected
				&& !runtime->second.inspectionFailed && !runtime->second.managedPermit
				&& !runtime->second.managedBlocked && !runtime->second.managedNeedsSource
				&& (runtime->second.managedRetryAt <= crl::now())
				&& !session->downloader().managedRetryUntil(job->document)
				&& !runtime->second.queueStartupHeld
				&& Storage::PendingDownloadQueueEligible(*job),
			.startupHeld = known && runtime->second.queueStartupHeld,
			.admission = known ? managedAdmission(session, *job, runtime->second)
				: DownloadAdmissionState::Queued,
		});
	}
	return result;
}

DownloadActionResult DownloadManager::setManagedBandwidth(
		uint64 account,
		const std::vector<Storage::PendingDownloadId> &ids,
		qint64 rate) {
	const auto scoped = Storage::ScopedDownloadIds(account, ids);
	auto result = DownloadActionResult{ .skipped = int(ids.size() - scoped.size()) };
	const auto session = pendingSession(account);
	if (_pendingQuitting || !pendingRegistryWritable(session)
		|| !Storage::ValidDownloadQueueRate(rate)) {
		result.failed = int(scoped.size());
		return result;
	}
	auto changed = sessionData(session).pending.jobs;
	auto jobs = std::vector<QUuid>();
	for (const auto &id : scoped) {
		const auto job = FindJob(changed, id.job);
		if (job == end(changed) || !job->queue
			|| job->state == State::Finalizing || job->state == State::Cancelling) {
			++result.skipped;
		} else if (job->queue->bytesPerSecond == rate) {
			++result.accepted;
		} else {
			job->queue->bytesPerSecond = rate;
			jobs.push_back(id.job);
		}
	}
	if (jobs.empty()) {
		return result;
	} else if (!savePending(session, std::move(changed))) {
		result.failed = int(jobs.size());
		return result;
	}
	for (const auto &job : jobs) {
		session->downloader().setManagedBandwidth(job, rate);
		Test::DownloadJobEvent(session, job, "queue_rate", rate);
	}
	result.accepted += int(jobs.size());
	pendingLoaderUpdated(true);
	return result;
}

QueueResult DownloadManager::updateQueuedDownload(
		const Storage::PendingDownloadId &id,
		const DownloadQueueUpdate &update) {
	if (!Core::App().downloadSettings().advancedQueueMode()) {
		return QueueResult::Disabled;
	}
	const auto session = pendingSession(id.account);
	if (_pendingQuitting || !pendingRegistryWritable(session)) {
		return QueueResult::Unavailable;
	} else if ((!update.priority && !update.disposition && !update.bytesPerSecond)
		|| (update.priority && !Storage::ValidDownloadQueuePriority(*update.priority))
		|| (update.bytesPerSecond && !Storage::ValidDownloadQueueRate(*update.bytesPerSecond))) {
		return QueueResult::Invalid;
	}
	auto &data = sessionData(session);
	auto changed = data.pending.jobs;
	const auto job = FindJob(changed, id.job);
	if (job == end(changed)) {
		return QueueResult::NotFound;
	}
	const auto runtime = data.pendingRuntime.find(id.job);
	const auto adopting = !job->queue;
	const auto owned = runtime != end(data.pendingRuntime) && runtime->second.managedPermit;
	if (owned && update.disposition == QueueDisposition::Paused
		&& !update.priority && !update.bytesPerSecond && runtime->second.active
		&& runtime->second.active->canPauseDownload()) {
		runtime->second.active->pauseDownload();
		const auto saved = findPending(session, id.job);
		return saved && Storage::PendingDownloadManuallyPaused(*saved)
			? QueueResult::Applied : QueueResult::WriteFailed;
	}
	if (job->state == State::Finalizing || job->state == State::Cancelling
		|| runtime == end(data.pendingRuntime)
		|| (owned && update.disposition)
		|| (adopting && (runtime->second.active || runtime->second.releasingSource
			|| runtime->second.resolving || runtime->second.start || runtime->second.resolve))
		|| (adopting && (!update.disposition || !runtime->second.inspected
			|| job->stagingIdentity.isEmpty()))) {
		return QueueResult::Invalid;
	}
	const auto before = *job;
	if (adopting || (update.priority && *update.priority != job->queue->priority)) {
		auto queue = job->queue.value_or(Storage::PendingDownloadQueue());
		job->queue.reset();
		queue.order = Storage::NextPendingDownloadOrder(changed);
		queue.priority = update.priority.value_or(queue.priority);
		job->queue = queue;
	}
	if (update.disposition && !Storage::SetPendingDownloadDisposition(*job, *update.disposition)) {
		return QueueResult::Invalid;
	}
	if (update.bytesPerSecond) {
		job->queue->bytesPerSecond = *update.bytesPerSecond;
	}
	const auto queue = *job->queue;
	if (*job != before && !savePending(session, std::move(changed))) {
		return QueueResult::WriteFailed;
	}
	if (update.disposition == QueueDisposition::Ready) {
		if (std::exchange(runtime->second.queueStartupHeld, false)) {
			Test::DownloadJobEvent(session, id.job, "queue_startup_authorized");
			if (before.destinationProof.isEmpty()) {
				runtime->second.storageWanted = true;
				scheduleStorageChecks();
			}
		}
		runtime->second.managedBlocked = false;
		if (runtime->second.inspectionFailed) {
			runtime->second.inspected = false;
			scanPending();
		}
	}
	runtime->second.startupResume = false;
	if (adopting) {
		if (const auto updated = findPending(session, id.job)) {
			showPendingRow(session, *updated);
		}
	}
	if (update.priority) {
		session->downloader().setManagedPriority(id.job, queue.priority);
		Test::DownloadJobEvent(session, id.job, "queue_priority", int(queue.priority), queue.order);
	}
	if (update.disposition) {
		Test::DownloadJobEvent(session, id.job, "queue_disposition", int(queue.disposition), queue.order);
	}
	if (update.bytesPerSecond) {
		session->downloader().setManagedBandwidth(id.job, queue.bytesPerSecond);
		Test::DownloadJobEvent(session, id.job, "queue_rate", queue.bytesPerSecond);
	}
	pendingLoaderUpdated(true);
	return QueueResult::Applied;
}

QueueResult DownloadManager::reorderQueuedDownloads(
		uint64 account,
		QueuePriority priority,
		const std::vector<QUuid> &order) {
	if (!Core::App().downloadSettings().advancedQueueMode()) {
		return QueueResult::Disabled;
	}
	const auto session = pendingSession(account);
	if (_pendingQuitting || !pendingRegistryWritable(session)) {
		return QueueResult::Unavailable;
	}
	auto changed = sessionData(session).pending.jobs;
	if (order.empty() || !Storage::ReorderPendingDownloadQueue(changed, priority, order)) {
		return QueueResult::Invalid;
	} else if (!savePending(session, std::move(changed))) {
		return QueueResult::WriteFailed;
	}
	for (const auto &id : order) {
		const auto job = findPending(session, id);
		Assert(job && job->queue);
		Test::DownloadJobEvent(session, id, "queue_order", job->queue->order, int(priority));
	}
	pendingLoaderUpdated(true);
	return QueueResult::Applied;
}

QueueResult DownloadManager::moveQueuedDownload(
		const Storage::PendingDownloadId &id,
		DownloadQueueMove move) {
	const auto session = pendingSession(id.account);
	if (!Core::App().downloadSettings().advancedQueueMode()) {
		return QueueResult::Disabled;
	} else if (_pendingQuitting || !pendingRegistryWritable(session)) {
		return QueueResult::Unavailable;
	}
	const auto view = pendingView(id);
	if (!view || !view->queue) {
		return QueueResult::NotFound;
	} else if (!view->canReorder) {
		return QueueResult::Invalid;
	}
	const auto forward = (move == DownloadQueueMove::Down || move == DownloadQueueMove::Last);
	const auto farthest = (move == DownloadQueueMove::First || move == DownloadQueueMove::Last);
	const auto queue = queuedDownloads(id.account);
	auto target = Storage::PendingDownloadId();
	for (const auto &candidate : queue) {
		if (candidate.queue.priority != view->queue->priority
			|| candidate.queue.order == view->queue->order
			|| (candidate.queue.order > view->queue->order) != forward) {
			continue;
		}
		const auto other = pendingView(candidate.id);
		if (!other || !other->canReorder) {
			continue;
		}
		if (target.job.isNull() || forward == farthest) {
			target = candidate.id;
		}
	}
	return target.job.isNull()
		? QueueResult::Applied
		: moveQueuedDownloadTo(id, target);
}

QueueResult DownloadManager::cancelQueuedDownload(const Storage::PendingDownloadId &id) {
	const auto session = pendingSession(id.account);
	if (_pendingQuitting || !pendingRegistryWritable(session)) {
		return QueueResult::Unavailable;
	}
	const auto job = findPending(session, id.job);
	if (!job || !job->queue) {
		return QueueResult::NotFound;
	} else if (job->state == State::Cancelling) {
		return QueueResult::Applied;
	}
	const auto runtime = sessionData(session).pendingRuntime.find(id.job);
	if (runtime == end(sessionData(session).pendingRuntime)
		|| (job->state == State::Finalizing
			&& (!runtime->second.inspected || runtime->second.stopPublication))) {
		return QueueResult::Invalid;
	}
	cancelPending(session, id.job);
	const auto remaining = findPending(session, id.job);
	return (!remaining || remaining->state == State::Cancelling)
		? QueueResult::Applied
		: QueueResult::WriteFailed;
}

bool DownloadManager::identifyPending(
		not_null<Main::Session*> session,
		const QUuid &id,
		QByteArray identity) {
	auto changed = sessionData(session).pending.jobs;
	const auto i = FindJob(changed, id);
	if (i == end(changed) || i->state != State::Initializing || identity.isEmpty()
		|| !i->stagingIdentity.isEmpty() || !Storage::PendingDownloadNeedsInspection(*i)) {
		return false;
	}
	i->stagingIdentity = std::move(identity);
	i->updated = computeNextStartDate();
	return savePending(session, std::move(changed));
}

bool DownloadManager::updatePending(
		not_null<Main::Session*> session,
		const QUuid &id,
		State state) {
	const auto jobId = id;
	const auto found = findPending(session, jobId);
	if (!found || !Storage::PendingDownloadTransition(found->state, state)) {
		return false;
	} else if (found->state == state) {
		return true;
	}
	auto changed = sessionData(session).pending.jobs;
	const auto i = FindJob(changed, jobId);
	i->state = state;
	if (i->queue) {
		if (state == State::Paused) {
			i->queue->disposition = QueueDisposition::Paused;
		} else if (state == State::Unavailable) {
			i->queue->deferred = false;
		} else if (state == State::Downloading && i->queue->disposition != QueueDisposition::Ready) {
			return false;
		}
	}
	i->updated = computeNextStartDate();
	const auto saved = savePending(session, std::move(changed));
	Storage::TracePendingDownload(jobId, saved ? "job state" : "job state write failed", int(state));
	Test::DownloadJobEvent(session.get(), jobId, "job_state", int(state), saved);
	if (saved) {
		if (state == State::Cancelling) {
			if (const auto job = findPending(session, jobId)) {
				RepaintManagedDocument(session, *job);
			}
		}
		pendingLoaderUpdated(true);
	}
	return saved;
}

void DownloadManager::requestPendingRows(uint64 account) {
	const auto session = pendingSession(account);
	if (!session || _pendingQuitting) {
		return;
	}
	auto &data = sessionData(session);
	if (!std::exchange(data.pendingRowsRequested, true) && !data.pending.jobs.empty()) {
		auto ids = std::make_shared<std::vector<QUuid>>();
		const auto jobs = Storage::OrderedPendingDownloads(data.pending.jobs);
		ids->reserve(jobs.size());
		for (const auto job : jobs) {
			ids->push_back(job->file.id);
		}
		showPendingPage(base::make_weak(session), std::move(ids), 0);
	}
}

void DownloadManager::showPendingPage(
		base::weak_ptr<Main::Session> owner,
		std::shared_ptr<std::vector<QUuid>> ids,
		size_t index) {
	const auto session = owner.get();
	if (!session || !_sessions.contains(session) || _pendingQuitting) {
		return;
	}
	const auto till = std::min(index + 32, ids->size());
	auto added = false;
	for (; index != till; ++index) {
		if (const auto job = findPending(session, (*ids)[index])) {
			added = showPendingRow(session, *job, false) || added;
		}
	}
	if (added) {
		_loadingListChanges.fire({});
		pendingLoaderUpdated(true);
	}
	if (index != ids->size()) {
		crl::on_main(this, [=] { showPendingPage(owner, ids, index); });
	}
}

bool DownloadManager::showPendingRow(
		not_null<Main::Session*> session,
		const Job &record,
		bool notify) {
	const auto job = record;
	auto &data = sessionData(session);
	if (!data.pendingRowsRequested || (!job.queue && job.state == State::Cancelling)) {
		return false;
	}
	auto &runtime = data.pendingRuntime[job.file.id];
	if (runtime.row) {
		return false;
	}
	const auto name = QFileInfo(job.file.destination).fileName();
	const auto document = session->data().document(
		base::RandomValue<DocumentId>(),
		0,
		QByteArray(),
		TimeId(job.started / 1000),
		QVector<MTPDocumentAttribute>(1, MTP_documentAttributeFilename(MTP_string(name))),
		u"application/octet-stream"_q,
		InlineImageLocation(),
		ImageWithLocation(),
		ImageWithLocation(),
		false,
		0,
		job.file.size);
	const auto row = generateExternalItem(document);
	runtime.row = row;
	data.pendingRowIds.insert(row.get(), job.file.id);
	const auto id = Storage::PendingDownloadId{ session->uniqueId(), job.file.id };
	addLoadingExternal({ .item = row, .document = document }, {}, 0,
		[=] { actOnPending(id, Storage::DownloadAction::Cancel); }, id, job.started, notify);
	Test::DownloadJobEvent(session.get(), job.file.id, "pending_row_shown");
	if (notify) {
		pendingLoaderUpdated(true);
	}
	return true;
}

void DownloadManager::hidePendingRow(
		not_null<Main::Session*> session,
		const QUuid &id) {
	const auto i = sessionData(session).pendingRuntime.find(id);
	if (i == end(sessionData(session).pendingRuntime) || !i->second.row) {
		return;
	}
	const auto row = i->second.row;
	i->second.row = nullptr;
	sessionData(session).pendingRowIds.remove(row);
	Test::DownloadJobEvent(session.get(), id, "pending_row_hidden");
	const auto [data, entry] = lookupExternal(row);
	if (data) {
		remove(*data, entry);
	}
	pendingLoaderUpdated(true);
}

QUuid DownloadManager::pendingRowId(not_null<const HistoryItem*> item) const {
	const auto i = _sessions.find(&item->history()->session());
	return i == end(_sessions) ? QUuid() : i->second.pendingRowIds.value(item.get());
}

Storage::PendingDownloadId DownloadManager::pendingIdForRow(
		not_null<const HistoryItem*> item) const {
	const auto job = pendingRowId(item);
	return job.isNull()
		? Storage::PendingDownloadId()
		: Storage::PendingDownloadId{ item->history()->session().uniqueId(), job };
}

bool DownloadManager::pendingRow(not_null<const HistoryItem*> item) const {
	return !pendingRowId(item).isNull();
}

void DownloadManager::cancelPendingRow(not_null<const HistoryItem*> item) {
	actOnPending(pendingIdForRow(item), Storage::DownloadAction::Cancel);
}

Main::Session *DownloadManager::pendingSession(uint64 account) const {
	for (const auto &[session, data] : _sessions) {
		if (session->uniqueId() == account) {
			return session.get();
		}
	}
	return nullptr;
}

PendingDownloadView DownloadManager::makePendingView(
		not_null<Main::Session*> session,
		const Job &job,
		const PendingRuntime &runtime) const {
	using Status = Storage::DownloadStatus;
	using Issue = Storage::DownloadIssue;
	using Action = Storage::DownloadAction;
	auto result = PendingDownloadView{
		.id = { session->uniqueId(), job.file.id },
		.filename = QFileInfo(job.file.destination).fileName(),
		.accountName = session->user()->name(),
		.destination = job.file.destination,
		.total = job.file.size,
	};
	if (const auto source = session->data().message(SourceId(job))) {
		result.sourceName = source->history()->peer->name();
	}
	if (runtime.active && runtime.active->persistentDownloadId() == job.file.id) {
		if (const auto view = runtime.active->persistentTransferView()) {
			result.transfer = *view;
		}
	} else {
		result.transfer.written = result.transfer.committed = runtime.inspectedBytes;
		switch (job.state) {
		case State::Initializing:
			result.transfer.status = runtime.active ? Status::Preparing : Status::Interrupted;
			break;
		case State::Downloading:
		case State::Interrupted: result.transfer.status = Status::Interrupted; break;
		case State::Paused: result.transfer.status = Status::Paused; break;
		case State::Retryable: result.transfer.status = Status::Failed; break;
		case State::Unavailable: result.transfer.status = Status::Unavailable; break;
		case State::Finalizing: result.transfer.status = Status::Failed; break;
		case State::Cancelling: result.transfer.status = Status::Cancelling; break;
		}
	}
	if (runtime.issue != Issue::None) {
		result.transfer.issue = runtime.issue;
	}
	if (runtime.releasingSource) {
		result.transfer.status = runtime.start ? Status::Resuming : Status::Paused;
		return result;
	}
	if (job.state == State::Cancelling) {
		result.transfer.status = Status::Cancelling;
	} else if (job.state == State::Unavailable) {
		result.transfer.status = Status::Unavailable;
		result.transfer.issue = Issue::None;
	} else if (runtime.stopPublication) {
		result.transfer.status = Status::Finalizing;
	} else if (!runtime.inspected) {
		result.transfer.status = Status::Verifying;
	} else if (runtime.start && (runtime.resolving || runtime.resolve)) {
		result.transfer.status = runtime.resolving ? Status::Resolving : Status::Resuming;
	} else if (runtime.issue == Issue::SourceLookup) {
		result.transfer.status = Status::Waiting;
	} else if (runtime.inspectionFailed) {
		result.transfer.status = Status::Failed;
	}
	const auto status = result.transfer.status;
	if (job.queue) {
		const auto mode = Core::App().downloadSettings().advancedQueueMode();
		const auto enabled = mode.has_value();
		const auto terminal = job.state == State::Cancelling || job.state == State::Finalizing;
		const auto running = runtime.active && runtime.active->persistentDownloadId() == job.file.id
			&& runtime.active->canPauseDownload();
		result.queue = job.queue;
		result.storageIssue = runtime.storageIssue;
		result.queueEditable = !terminal;
		result.managedPermit = runtime.managedPermit;
		result.startupHeld = runtime.queueStartupHeld && Storage::PendingDownloadQueueEligible(job);
		result.confirmStorage = runtime.queueStartupHeld
			&& Storage::ManagedDownloadNeedsDestinationConfirmation(job);
		result.retryUntil = std::max(runtime.managedRetryAt,
			session->downloader().managedRetryUntil(job.document));
		if (job.state == State::Finalizing && (runtime.stopPublication || status == Status::Finalizing)) {
			result.transfer.status = Status::Finalizing;
		} else if (job.state == State::Finalizing && runtime.resolve
			&& result.retryUntil > crl::now()) {
			result.transfer.status = Status::WaitingRetry;
		} else if (!terminal && job.state != State::Unavailable && status != Status::Pausing) {
			if (job.queue->disposition == QueueDisposition::Paused) {
				result.transfer.status = Status::Paused;
			} else if (job.queue->disposition == QueueDisposition::Held) {
				result.transfer.status = Status::Held;
			} else if (result.retryUntil > crl::now()
				|| (running && session->downloader().managedRequestsWaiting(job.file.id))) {
				result.transfer.status = Status::WaitingRetry;
			} else if ((runtime.inspectionFailed || runtime.managedBlocked || job.state == State::Retryable)
				&& runtime.storageIssue == Storage::DownloadStorageIssue::None) {
				result.transfer.status = Status::Failed;
			} else if (!runtime.managedPermit && !enabled) {
				result.transfer.status = Status::AdvancedDisabled;
			} else if (result.startupHeld) {
				result.transfer.status = Status::StartupHeld;
			} else if (runtime.storageIssue != Storage::DownloadStorageIssue::None) {
				result.transfer.status = Status::WaitingStorage;
			} else if ((!runtime.managedPermit || running) && !base::NetworkReachability::Instance()->available()) {
				result.transfer.status = Status::WaitingNetwork;
			} else if (runtime.managedDraining) {
				result.transfer.status = Status::Draining;
			} else if (runtime.managedPermit && session->downloader().managedRefreshing(job.file.id)) {
				result.transfer.status = Status::RefreshingReference;
			} else if (status == Status::Downloading && runtime.managedPermit
				&& session->downloader().managedBandwidthBlock(job.file.id)) {
				result.transfer.status = Status::BandwidthLimited;
			} else if (!runtime.inspected || runtime.managedPermit) {
				result.transfer.status = status;
			} else if (runtime.managedNeedsSource || runtime.resolving || !session->data().message(SourceId(job))) {
				result.transfer.status = Status::WaitingSource;
			} else if (runtime.managedCapacityWaiting) {
				result.transfer.status = Status::WaitingCapacity;
			} else if (_pendingSummary.appSlots >= Core::App().downloadSettings().managedDownloadLimit()) {
				result.transfer.status = Status::WaitingSlot;
			} else {
				result.transfer.status = Status::Queued;
			}
		}
		if (job.state == State::Finalizing && !runtime.stopPublication
			&& status != Status::Finalizing
			&& runtime.storageIssue != Storage::DownloadStorageIssue::None) {
			result.transfer.status = Status::WaitingStorage;
		}
		result.canReorder = !_pendingQuitting && pendingRegistryWritable(session)
			&& !runtime.managedPermit
			&& Storage::AllowsDownloadReorder(
				result.transfer.status,
				mode,
				result.queueEditable,
				managedAdmission(session, job, runtime) == DownloadAdmissionState::Queued);
		result.canPause = !terminal && running;
		result.canResume = enabled && !terminal && !runtime.managedPermit && job.state != State::Unavailable
			&& (result.startupHeld || result.transfer.status == Status::Failed
				|| job.queue->disposition != QueueDisposition::Ready);
		result.canCancel = !terminal;
		if (result.transfer.status != Status::Downloading
			&& result.transfer.status != Status::BandwidthLimited
			&& result.transfer.status != Status::Draining) {
			result.transfer.bytesPerSecond = 0;
		}
		return result;
	}
	result.canPause = Storage::AllowsDownloadAction(true, status, Action::Pause)
		&& (status == Status::Downloading
			|| Storage::PendingDownloadTransition(job.state, State::Paused));
	result.canResume = Core::App().downloadSettings().activation().enabled
		&& Storage::AllowsDownloadAction(true, status, Action::Resume);
	result.canCancel = Storage::AllowsDownloadAction(true, status, Action::Cancel)
		&& (job.state != State::Finalizing || runtime.inspected);
	return result;
}

std::optional<PendingDownloadView> DownloadManager::pendingView(
		const Storage::PendingDownloadId &id) const {
	if (id.job.isNull()) {
		return std::nullopt;
	}
	const auto owner = pendingSession(id.account);
	const auto job = owner ? findPending(owner, id.job) : nullptr;
	if (!job) {
		return std::nullopt;
	}
	const auto &runtime = sessionData(owner).pendingRuntime;
	const auto i = runtime.find(id.job);
	return (i != end(runtime))
		? std::make_optional(makePendingView(owner, *job, i->second))
		: std::nullopt;
}

std::vector<PendingDownloadView> DownloadManager::pendingViews(uint64 account) const {
	auto result = std::vector<PendingDownloadView>();
	if (const auto session = pendingSession(account)) {
		const auto &data = sessionData(session);
		result.reserve(data.pending.jobs.size());
		for (const auto &job : data.pending.jobs) {
			const auto i = data.pendingRuntime.find(job.file.id);
			if (i != end(data.pendingRuntime)) {
				result.push_back(makePendingView(session, job, i->second));
			}
		}
	}
	return result;
}

HistoryItem *DownloadManager::pendingSourceItem(const Storage::PendingDownloadId &id) const {
	const auto session = pendingSession(id.account);
	const auto job = session ? findPending(session, id.job) : nullptr;
	if (!job || job->state == State::Unavailable || job->state == State::Cancelling) {
		return nullptr;
	}
	const auto origin = SourceId(*job);
	const auto item = session->data().message(origin);
	const auto document = PendingSourceDocument(item, *job);
	return (document && document->size == job->file.size
		&& document->persistentSourceAllowed(origin)) ? item : nullptr;
}

rpl::producer<> DownloadManager::pendingViewsChanged() const {
	return _pendingViewsChanged.events();
}

rpl::producer<> DownloadManager::pendingProgressChanged() const {
	return _pendingProgressChanged.events();
}

rpl::producer<uint64> DownloadManager::pendingCleanupDeferred() const {
	return _pendingCleanupDeferred.events();
}

void DownloadManager::pendingLoaderUpdated(
		bool transition,
		Storage::PendingDownloadId id) {
	if (_pendingQuitting) {
		return;
	}
	_pendingViewsDirty = _pendingViewsDirty || transition;
	if (transition) {
		wakeManagedDownloads();
	}
	if (!id.job.isNull()) {
		if (const auto session = pendingSession(id.account)) {
			auto &runtime = sessionData(session).pendingRuntime;
			if (const auto i = runtime.find(id.job); i != runtime.end()) {
				i->second.rowDirty = true;
				if (!transition) {
					_pendingByteChanges.emplace(id.account, id.job);
					if (!_pendingBytesTimer.isActive()) {
						_pendingBytesTimer.callOnce(crl::time(180));
					}
				}
			}
		}
	}
	if (!_pendingViewTimer.isActive()) {
		_pendingViewTimer.callOnce(crl::time(350));
	}
}

void DownloadManager::flushPendingBytes() {
	const auto changes = base::take(_pendingByteChanges);
	if (_pendingViewsDirty) {
		return;
	}
	using Status = Storage::DownloadStatus;
	auto changed = false;
	for (const auto &[account, id] : changes) {
		const auto session = pendingSession(account);
		const auto job = session ? findPending(session, id) : nullptr;
		if (!job) {
			continue;
		}
		auto &data = sessionData(session);
		const auto i = data.pendingRuntime.find(id);
		if (i == end(data.pendingRuntime)) {
			continue;
		}
		auto &runtime = i->second;
		if (!runtime.summaryStatus || *runtime.summaryStatus == Status::Cancelling
			|| !runtime.active || runtime.active->persistentDownloadId() != id
			|| _pendingSummary.batch.bytes.total == std::numeric_limits<qint64>::max()) {
			continue;
		}
		const auto view = runtime.active->persistentTransferView();
		if (!view) {
			continue;
		}
		const auto ready = std::clamp(view->written, int64(0), job->file.size);
		const auto previous = std::exchange(runtime.summaryWritten, ready);
		if (ready == previous) {
			continue;
		}
		data.pendingSummary.batch.bytes.replaceWritten(previous, ready);
		_pendingSummary.batch.bytes.replaceWritten(previous, ready);
		if (*runtime.summaryStatus == Status::Downloading) {
			data.pendingSummary.transferringBytes.replaceWritten(previous, ready);
			_pendingSummary.transferringBytes.replaceWritten(previous, ready);
		}
		changed = true;
		runtime.rowDirty = false;
		if (runtime.row) {
			session->data().requestItemRepaint(runtime.row);
		}
	}
	if (changed) {
		_pendingProgressChanged.fire({});
	}
}

void DownloadManager::flushPendingViews() {
	_pendingBytesTimer.cancel();
	_pendingByteChanges.clear();
	auto transitioned = base::take(_pendingViewsDirty);
	const auto structural = transitioned;
	auto hasRate = false;
	auto observingManaged = false;
	const auto now = crl::now();
	using Status = Storage::DownloadStatus;
	using Filter = Storage::DownloadFilter;
	using Disposition = Storage::DownloadQueueDisposition;
	_pendingSummary = {};
	_pendingSummary.appSlots = managedPermitCount();
	for (auto &[session, data] : _sessions) {
		auto summary = PendingDownloadSummary{
			.batch = Storage::DownloadBatchProgress(data.pending.batch),
		};
		for (const auto &job : data.pending.jobs) {
			const auto id = job.file.id;
			const auto i = data.pendingRuntime.find(id);
			if (i == end(data.pendingRuntime)) {
				summary.batch.add(0, job.file.size, Status::Verifying);
				continue;
			}
			auto &runtime = i->second;
			const auto view = runtime.active
				? runtime.active->persistentTransferView()
				: std::nullopt;
			const auto rate = view && view->bytesPerSecond > 0;
			auto dirty = base::take(runtime.rowDirty);
			const auto retrying = job.queue && runtime.managedRetryAt > now;
			if (std::exchange(runtime.observingManagedRetry, retrying) != retrying) {
				dirty = transitioned = true;
			}
			const auto managedWait = job.queue && (runtime.managedPermit || retrying
				|| session->downloader().managedRetryUntil(job.document)
				|| runtime.lastManagedStatus == Status::WaitingRetry);
			if (structural || dirty || !runtime.summaryStatus || managedWait) {
				const auto pending = makePendingView(session, job, runtime);
				runtime.summaryStatus = pending.transfer.status;
				runtime.summaryCanPause = pending.canPause;
				runtime.summaryCanResume = pending.bulkResume() != Storage::BulkDownloadResume::Skip;
			}
			const auto status = *runtime.summaryStatus;
			if (managedWait) {
				observingManaged = observingManaged || runtime.managedPermit
					|| retrying || status == Status::WaitingRetry;
				dirty = dirty || status == Status::WaitingRetry;
				const auto previous = std::exchange(runtime.lastManagedStatus, status);
				if (previous != status) {
					if (status == Status::BandwidthLimited || previous == Status::BandwidthLimited) {
						const auto waiting = status == Status::BandwidthLimited;
						Test::DownloadJobEvent(session, id, "bandwidth_wait", waiting,
							waiting ? session->downloader().managedBandwidthBlock(id) : 0);
					}
					dirty = transitioned = true;
				}
			} else {
				runtime.lastManagedStatus.reset();
			}
			runtime.summaryWritten = std::clamp(
				view ? view->written : runtime.inspectedBytes, int64(0), job.file.size);
			summary.batch.add(runtime.summaryWritten, job.file.size, status);
			const auto transferring = status == Status::Downloading;
			if (transferring) {
				summary.transferringBytes.add(runtime.summaryWritten, job.file.size);
			}
			summary.transferring += transferring;
			summary.waiting += status == Status::Queued || Storage::MatchesDownloadFilter(status, Filter::Blocked);
			summary.waitingForDc += status == Status::WaitingCapacity;
			summary.slots += runtime.managedPermit;
			summary.waitingWithSlot += runtime.managedPermit && !transferring;
			summary.pauseActions += runtime.summaryCanPause;
			summary.resumeActions += runtime.summaryCanResume;
			if (job.queue) {
				summary.managed = true;
				summary.held += job.queue->disposition == Disposition::Held;
				summary.paused += job.queue->disposition == Disposition::Paused;
			}
			const auto changedRate = std::exchange(runtime.displayingRate, rate) != rate;
			if (runtime.row && (dirty || transitioned || changedRate)) {
				session->data().requestItemRepaint(runtime.row);
			}
			hasRate = hasRate || rate;
		}
		data.pendingSummary = summary;
		_pendingSummary.batch.addBatch(summary.batch);
		_pendingSummary.transferringBytes.add(
			summary.transferringBytes.written, summary.transferringBytes.total);
		_pendingSummary.transferring += summary.transferring;
		_pendingSummary.managed = _pendingSummary.managed || summary.managed;
	}
	if (transitioned) {
		_pendingViewsChanged.fire({});
		resolvePending();
	}
	_pendingProgressChanged.fire({});
	Test::DownloadDiagnosticsEvent("pending_ui_flush", transitioned);
	if ((hasRate || observingManaged || managedNetworkSpeed() > 0)
		&& !_pendingViewTimer.isActive()) {
		_pendingViewTimer.callOnce(crl::time(350));
	}
}

struct DownloadManager::PendingBatch {
	base::weak_ptr<Main::Session> owner;
	std::vector<Storage::PendingDownloadId> ids;
	Storage::DownloadAction action;
	Fn<void(DownloadActionResult)> done;
	bool destinationsConfirmed = false;
	DownloadActionResult result;
	size_t next = 0;
};

bool DownloadManager::pendingBatchActive(uint64 account) const {
	return _pendingBatches.contains(account);
}

void DownloadManager::actOnPendingBatch(
		uint64 account,
		std::vector<Storage::PendingDownloadId> ids,
		Storage::DownloadAction action,
		Fn<void(DownloadActionResult)> done,
		bool destinationsConfirmed) {
	const auto session = pendingSession(account);
	const auto count = int(ids.size());
	if (!session || _pendingQuitting || pendingBatchActive(account)) {
		Storage::TracePendingDownload({}, "bulk scope unavailable or busy", count);
		done({ .skipped = count });
		return;
	}
	auto scoped = Storage::ScopedDownloadIds(account, ids);
	const auto eligible = int(scoped.size());
	Storage::TracePendingDownload({}, "bulk current account started action", int(action));
	Storage::TracePendingDownload({}, "bulk snapshot size", eligible);
	_pendingBatches.emplace(account, std::make_shared<PendingBatch>(PendingBatch{
		.owner = base::make_weak(session),
		.ids = std::move(scoped),
		.action = action,
		.done = std::move(done),
		.destinationsConfirmed = destinationsConfirmed,
		.result = { .skipped = count - eligible },
	}));
	pendingLoaderUpdated(true);
	base::call_delayed(crl::time(1), this, [=] { continuePendingBatch(account); });
}

void DownloadManager::continuePendingBatch(uint64 account) {
	const auto i = _pendingBatches.find(account);
	if (i == end(_pendingBatches)) {
		return;
	}
	const auto batch = i->second;
	const auto owner = batch->owner.get();
	if (!owner || pendingSession(account) != owner || _pendingQuitting) {
		batch->result.skipped += int(batch->ids.size() - batch->next);
		batch->next = batch->ids.size();
		Storage::TracePendingDownload({}, "bulk owner changed or closing");
	}
	if (batch->next == batch->ids.size()) {
		_pendingBatches.remove(account);
		Storage::TracePendingDownload({}, "bulk accepted", batch->result.accepted);
		Storage::TracePendingDownload({}, "bulk skipped", batch->result.skipped);
		Storage::TracePendingDownload({}, "bulk failed", batch->result.failed);
		pendingLoaderUpdated(true);
		batch->done(batch->result);
		return;
	}
	switch (applyPendingAction(
		batch->ids[batch->next++], batch->action, batch->destinationsConfirmed)) {
	case PendingActionOutcome::Accepted: ++batch->result.accepted; break;
	case PendingActionOutcome::Skipped: ++batch->result.skipped; break;
	case PendingActionOutcome::Failed: ++batch->result.failed; break;
	}
	base::call_delayed(crl::time(1), this, [=] { continuePendingBatch(account); });
}

void DownloadManager::actOnPending(
		const Storage::PendingDownloadId &id,
		Storage::DownloadAction action) {
	applyPendingAction(id, action);
}

DownloadManager::PendingActionOutcome DownloadManager::applyPendingAction(
		const Storage::PendingDownloadId &id,
		Storage::DownloadAction action,
		std::optional<bool> bulkDestinationsConfirmed) {
	using Action = Storage::DownloadAction;
	const auto session = pendingSession(id.account);
	const auto view = session ? pendingView(id) : std::nullopt;
	if (_pendingQuitting || !view || !view->allows(action)) {
		Storage::TracePendingDownload(id.job, "job action skipped, stale or ineligible", int(action));
		return PendingActionOutcome::Skipped;
	}
	if (action == Action::Resume && bulkDestinationsConfirmed) {
		if (!Storage::AllowsBulkDownloadResume(view->bulkResume(), *bulkDestinationsConfirmed)) {
			return PendingActionOutcome::Skipped;
		}
	}
	if (view->queue && action == Action::Resume) {
		const auto result = updateQueuedDownload(id, { .disposition = QueueDisposition::Ready });
		return (result == QueueResult::Applied) ? PendingActionOutcome::Accepted : PendingActionOutcome::Failed;
	}
	auto &runtime = sessionData(session).pendingRuntime[id.job];
	auto accepted = false;
	if (action == Action::Resume) {
		requestPending(session, id.job);
		accepted = true;
	} else if (action == Action::Cancel) {
		cancelPending(session, id.job);
		const auto current = findPending(session, id.job);
		accepted = !current || current->state == State::Cancelling;
	} else if (view->queue || view->transfer.status == Storage::DownloadStatus::Downloading) {
		if (const auto document = runtime.active) {
			document->pauseDownload();
			const auto current = findPending(session, id.job);
			accepted = current && current->state == State::Paused;
		}
	} else if (updatePending(session, id.job, State::Paused)) {
		runtime.start = runtime.resolve = false;
		runtime.issue = Storage::DownloadIssue::None;
		accepted = true;
	}
	Storage::TracePendingDownload(id.job,
		accepted ? "job action accepted" : "job action failed",
		int(action));
	if (findPending(session, id.job)) {
		sessionData(session).pendingRuntime[id.job].issue = accepted
			? Storage::DownloadIssue::None
			: Storage::DownloadIssue::Checkpoint;
	}
	pendingLoaderUpdated(true);
	return accepted ? PendingActionOutcome::Accepted : PendingActionOutcome::Failed;
}

bool DownloadManager::resumePending(not_null<DocumentData*> document, FullMsgId origin) {
	if (!Core::App().downloadSettings().activation().enabled) {
		return false;
	}
	const auto session = &document->session();
	const auto &data = sessionData(session);
	for (const auto &job : data.pending.jobs) {
		if (job.document != document->id || job.file.size != document->size) {
			continue;
		} else if (job.queue) {
			return true;
		} else if (job.state == State::Cancelling) {
			continue;
		}
		const auto item = session->data().message(origin);
		if (job.state == State::Unavailable && item
			&& document->persistentSourceAllowed(origin)) {
			return switchPendingSource(
				session,
				job.file.id,
				origin,
				SourceChannelAccess(item),
				true);
		} else if (SourceId(job) == origin) {
			requestPending(session, job.file.id);
			return true;
		}
	}
	return false;
}

void DownloadManager::rememberPendingSource(not_null<HistoryItem*> item) {
	if (_pendingQuitting || !IsServerMsgId(item->id) || item->isScheduled()
		|| item->isEphemeral() || !item->media() || !item->media()->document()) {
		return;
	}
	const auto session = &item->history()->session();
	const auto &current = sessionData(session).pending.jobs;
	auto changed = Storage::PendingDownloadList();
	for (const auto &job : current) {
		if (job.state == State::Cancelling || job.state == State::Finalizing) {
			continue;
		}
		if (job.state == State::Unavailable) {
			const auto source = item->fullId();
			const auto document = job.queue && source == SourceId(job)
				? PendingSourceDocument(item, job) : nullptr;
			if (document && document->size == job.file.size && document->persistentSourceAllowed(source)) {
				if (changed.empty()) {
					changed = current;
				}
				const auto entry = FindJob(changed, job.file.id);
				entry->state = job.stagingIdentity.isEmpty() ? State::Initializing : State::Interrupted;
				entry->updated = computeNextStartDate();
			}
			continue;
		}
		auto next = job;
		if (!RecordBackupSource(next, item)) {
			continue;
		}
		if (changed.empty()) {
			changed = current;
		}
		*FindJob(changed, job.file.id) = std::move(next);
	}
	if (!changed.empty()) {
		const auto saved = savePending(session, std::move(changed));
		Storage::TracePendingDownload({}, "backup sources recorded", int(saved));
	}
}

bool DownloadManager::switchPendingSource(
		not_null<Main::Session*> session,
		const QUuid &id,
		FullMsgId source,
		quint64 channelAccess,
		bool resume) {
	const auto jobId = id;
	const auto current = findPending(session, jobId);
	if (_pendingQuitting || !current || !source.peer || !IsServerMsgId(source.msg)
		|| current->state == State::Finalizing || current->state == State::Cancelling) {
		return false;
	}
	auto &data = sessionData(session);
	auto &runtime = data.pendingRuntime[jobId];
	if (runtime.releasingSource) {
		return false;
	}
	const auto active = runtime.active;
	if (active && active->persistentDownloadId() == jobId) {
		const auto view = active->persistentTransferView();
		if (view && view->status == Storage::DownloadStatus::Finalizing) {
			return false;
		}
	}
	auto changed = data.pending.jobs;
	const auto job = FindJob(changed, jobId);
	job->peer = source.peer.value;
	job->message = source.msg.bare;
	job->channelAccess = channelAccess;
	job->backupPeer = 0;
	job->backupMessage = 0;
	job->backupChannelAccess = 0;
	job->state = job->stagingIdentity.isEmpty() ? State::Initializing
		: (!resume && job->state == State::Paused) ? State::Paused
		: State::Interrupted;
	const auto managed = job->queue.has_value();
	if (managed && job->state == State::Paused) {
		job->queue->disposition = QueueDisposition::Paused;
	}
	job->updated = computeNextStartDate();
	if (!savePending(session, std::move(changed))) {
		return false;
	}
	runtime.resolving = false;
	runtime.start = runtime.resolve = resume && !managed;
	runtime.managedNeedsSource = managed;
	runtime.managedBlocked = false;
	runtime.issue = Storage::DownloadIssue::None;
	runtime.inspectionFailed = false;
	runtime.sourceChanged = true;
	Test::DownloadJobEvent(session.get(), jobId, "source_switch", resume);
	Storage::TracePendingDownload(jobId, "switched pending source");
	if (active && active->persistentDownloadId() == jobId) {
		runtime.releasingSource = true;
		const auto row = ranges::find_if(data.downloading, [&](const DownloadingId &entry) {
			return !entry.externalCancel && entry.object.document == active;
		});
		if (row != end(data.downloading)) {
			remove(data, row);
		}
		const auto weak = base::make_weak(session.get());
		active->releasePendingSource(crl::guard(this, [=](
				Storage::DownloadIssue issue, QByteArray identity, int64 bytes) {
			const auto session = weak.get();
			const auto current = session ? findPending(session, jobId) : nullptr;
			if (!current) {
				return;
			}
			if (current->stagingIdentity.isEmpty() && !identity.isEmpty()
				&& !identifyPending(session, jobId, std::move(identity))) {
				issue = Storage::DownloadIssue::Checkpoint;
			}
			auto &runtime = sessionData(session).pendingRuntime[jobId];
			runtime.active = nullptr;
			runtime.releasingSource = false;
			runtime.inspectedBytes = bytes;
			if (issue != Storage::DownloadIssue::None) {
				runtime.start = runtime.resolve = false;
				runtime.inspectionFailed = true;
				runtime.issue = issue;
			}
			pendingLoaderUpdated(true);
			resolvePending();
		}));
	} else {
		runtime.active = nullptr;
	}
	pendingLoaderUpdated(true);
	resolvePending();
	return true;
}

bool DownloadManager::hasActivePendingDownloads() const {
	for (const auto &[session, data] : _sessions) {
		for (const auto &[id, runtime] : data.pendingRuntime) {
			const auto transfer = runtime.active
				? runtime.active->persistentTransferView()
				: std::nullopt;
			if (runtime.start || runtime.stopPublication || (transfer
				&& Storage::MatchesDownloadFilter(transfer->status, Storage::DownloadFilter::Active))) {
				return true;
			}
		}
	}
	return false;
}

bool DownloadManager::hasPendingDownloads() const {
	for (const auto &[session, data] : _sessions) {
		for (const auto &[id, runtime] : data.pendingRuntime) {
			if (runtime.row) {
				return true;
			}
		}
	}
	return false;
}

bool DownloadManager::pendingDestinationActive(
		const QString &clean, const Storage::PendingDownloadId &except) const {
	for (const auto &[owner, data] : _sessions) {
		for (const auto &loading : data.downloading) {
			if ((except.job.isNull() || loading.pending != except) && !loading.done && !loading.path.isEmpty()
				&& SameDestination(QDir::cleanPath(QFileInfo(loading.path).absoluteFilePath()), clean)) {
				return true;
			}
		}
	}
	return false;
}

DownloadManager::PendingDestination DownloadManager::pendingDestination(const QString &path) const {
	if (path.isEmpty()) {
		return PendingDestination::Available;
	}
	const auto file = QFileInfo(path);
	if (Storage::IsPendingDownloadArtifactName(file.fileName())) {
		return PendingDestination::Reserved;
	}
	const auto absolute = QDir::cleanPath(file.absoluteFilePath());
	auto reading = false;
	auto canonical = std::optional<QString>();
	auto identity = QByteArray();
	for (const auto &[session, data] : _sessions) {
		if (data.pendingStorageUnavailable) {
			return PendingDestination::Unavailable;
		}
		reading = reading || data.pendingReading;
		if (data.pending.jobs.empty()) {
			continue;
		}
		if (!canonical) {
			auto resolved = file.canonicalFilePath();
			if (resolved.isEmpty()) {
				const auto directory = file.absoluteDir().canonicalPath();
				if (!directory.isEmpty()) {
					resolved = QDir(directory).filePath(file.fileName());
				}
			}
			canonical = resolved;
			if (file.exists()) {
				identity = Storage::PersistentDownloadAliasIdentity(resolved);
			}
			if (Storage::IsPendingDownloadArtifactName(QFileInfo(resolved).fileName())) {
				return PendingDestination::Reserved;
			}
		}
		const auto &destinations = data.pendingDestinations;
		if (destinations.contains(Storage::PendingDownloadDestinationKey(absolute))
			|| destinations.contains(Storage::PendingDownloadDestinationKey(*canonical))) {
			return PendingDestination::Reserved;
		}
		if (identity.isEmpty()) {
			continue;
		}
		for (const auto &job : data.pending.jobs) {
			const auto checkpoint = Sink::CheckpointPath(job.file);
			const auto previous = Storage::PreviousDownloadCheckpointPath(checkpoint);
			if (identity == job.stagingIdentity
				|| identity == Storage::PersistentDownloadAliasIdentity(job.file.destination)
				|| identity == Storage::PersistentDownloadAliasIdentity(checkpoint)
				|| identity == Storage::PersistentDownloadAliasIdentity(previous)) {
				return PendingDestination::Reserved;
			}
		}
	}
	return reading ? PendingDestination::Checking : PendingDestination::Available;
}

bool DownloadManager::hasCompletedPending(
		not_null<Main::Session*> session,
		const Job &job) const {
	const auto &list = sessionData(session).downloaded;
	return std::any_of(begin(list), end(list), [&](const DownloadedId &done) {
		return done.download.objectId == job.document
			&& done.download.type == DownloadType::Document
			&& done.path == job.file.destination
			&& done.started == job.started
			&& done.size == job.file.size
			&& done.itemId == SourceId(job);
	});
}

void DownloadManager::scanPending() {
	if (_pendingQuitting || _pendingScanVolumes.full()) {
		return;
	}
	for (auto &[session, data] : _sessions) {
		for (const auto &job : data.pending.jobs) {
			const auto i = data.pendingRuntime.find(job.file.id);
			if (i == end(data.pendingRuntime)) {
				continue;
			}
			auto &runtime = i->second;
			if (runtime.stopInspection || runtime.stopPublication || runtime.storageReinspect) {
				continue;
			}
			if (job.state == State::Finalizing && runtime.recoveredStageComplete) {
				if (!runtime.resolve && !runtime.resolving && !runtime.managedBlocked) {
					publishRecoveredPending(session, job);
					if (_pendingScanVolumes.full()) {
						return;
					}
				}
				continue;
			}
			if (runtime.inspected) {
				continue;
			}
			if (job.queue && !job.stagingIdentity.isEmpty() && !runtime.storageAnchor.valid()) {
				runtime.storageReinspect = true;
				updateStorageIssue(session, job.file.id, runtime, Storage::DownloadStorageIssue::Checking);
				scheduleStorageChecks();
				continue;
			}
			const auto volume = runtime.storageAnchor.volume;
			if (!_pendingScanVolumes.acquire(volume)) {
				continue;
			}
			Test::DownloadJobEvent(session, job.file.id, "scan_start",
				int(job.state), runtime.startupResume);
			const auto stop = std::make_shared<std::atomic<bool>>(false);
			runtime.stopInspection = stop;
			const auto weak = base::make_weak(session.get());
			const auto alreadyCompleted = job.state == State::Finalizing && hasCompletedPending(session, job);
			auto done = crl::guard(this, [=, id = job.file.id, state = job.state,
					identity = job.stagingIdentity, destination = job.file.destination](ScanResult scan) {
				_pendingScanVolumes.release(volume);
				const auto session = weak.get();
				const auto found = session ? findPending(session, id) : nullptr;
				if (!_pendingQuitting && found) {
					auto &runtime = sessionData(session).pendingRuntime[id];
					if (runtime.stopInspection != stop) {
						scanPending();
						return;
					}
					runtime.stopInspection.reset();
					if (found->stagingIdentity != identity || found->file.destination != destination) {
						scanPending();
						return;
					}
					Test::DownloadJobEvent(
						session, id, "scan_end", int(scan.result), scan.ready);
					const auto current = *found;
					runtime.inspected = true;
					if (current.queue && (scan.result == Sink::Result::Replaced
						|| scan.result == Sink::Result::WriteFailed
						|| scan.result == Sink::Result::RemoveFailed
						|| scan.result == Sink::Result::CheckpointFailed)) {
						runtime.storageReinspect = true;
						pendingStorageFault(session, id, Storage::DownloadStorageIssueFromSink(scan.result));
					}
					Storage::TracePendingDownload(id, "staging recovery", int(scan.result));
					if (current.state == State::Cancelling) {
						if (state == State::Cancelling) {
							pendingCancelled(session, id, scan.result);
						} else {
							runtime.inspected = false;
						}
					} else if (scan.published && current.state == State::Finalizing) {
						completePending(session, id);
					} else if (scan.completeStage && current.state == State::Finalizing) {
						runtime.inspectedBytes = scan.ready;
						runtime.recoveredStageComplete = true;
						runtime.issue = Storage::DownloadIssue::None;
					} else {
						const auto currentState = current.state;
						const auto startupResume = std::exchange(runtime.startupResume, false);
						const auto automatic = startupResume && !current.queue
							&& scan.result == Sink::Result::Ok
							&& Storage::PendingDownloadMayAutoResume(currentState);
						runtime.resolve = runtime.resolve || automatic;
						runtime.start = runtime.start || automatic;
						runtime.inspectionFailed = scan.result != Sink::Result::Ok
							&& (currentState != State::Initializing || scan.result != Sink::Result::Missing);
						runtime.inspectedBytes = scan.ready;
						runtime.issue = runtime.inspectionFailed
							? Storage::DownloadIssueFromSink(scan.result)
							: Storage::DownloadIssue::None;
						Storage::TracePendingDownload(id, "startup resume decision", int(runtime.start));
					}
				}
				pendingLoaderUpdated(true);
				scanPending();
				resolvePending();
			});
			const auto automatic = runtime.startupResume;
			crl::async([job, alreadyCompleted, automatic, stop, done = std::move(done)]() mutable {
				const auto result = InspectJob(job, alreadyCompleted, automatic, *stop);
				crl::on_main([done = std::move(done), result]() mutable { done(result); });
			});
			if (_pendingScanVolumes.full()) {
				return;
			}
		}
	}
}

void DownloadManager::publishRecoveredPending(
		not_null<Main::Session*> session,
		const Job &job) {
	auto &runtime = sessionData(session).pendingRuntime[job.file.id];
	if (job.queue && !managedSourceCurrent(session, job.file.id, job.document, job.file.size)) {
		runtime.managedNeedsSource = true;
		runtime.issue = Storage::DownloadIssue::SourceLookup;
		runtime.resolve = runtime.start = true;
		pendingLoaderUpdated(true);
		return;
	}
	const auto volume = runtime.storageAnchor.volume;
	if (!_pendingScanVolumes.acquire(volume)) {
		return;
	}
	if (job.queue && !reserveManagedStorage(session, job, runtime, true)) {
		_pendingScanVolumes.release(volume);
		return;
	}
	runtime.recoveredStageComplete = false;
	const auto weak = base::make_weak(session.get());
	const auto stop = std::make_shared<std::atomic<bool>>(false);
	const auto authorization = std::make_shared<rpl::lifetime>();
	if (job.queue && !watchManagedSource(session, job.file.id, [=] {
		stop->store(true);
	}, *authorization)) {
		stop->store(true);
	}
	runtime.stopPublication = stop;
	runtime.resolve = runtime.start = false;
	Storage::TracePendingDownload(job.file.id, "retrying committed publication");
	pendingLoaderUpdated(true);
	auto done = crl::guard(this, [=](Sink::Result result) {
		authorization->destroy();
		_pendingScanVolumes.release(volume);
		const auto session = weak.get();
		const auto current = session ? findPending(session, job.file.id) : nullptr;
		const auto runtimeEntry = current ? &sessionData(session).pendingRuntime : nullptr;
		if (current && current->state == State::Finalizing && runtimeEntry->contains(job.file.id)
			&& runtimeEntry->find(job.file.id)->second.stopPublication == stop) {
			auto &runtime = runtimeEntry->find(job.file.id)->second;
			runtime.stopPublication.reset();
			releaseManagedStorage(session, job.file.id, runtime);
			runtime.inspectionFailed = (result != Sink::Result::Ok);
			runtime.issue = Storage::DownloadIssueFromSink(result);
			if (result == Sink::Result::Ok) {
				completePending(session, job.file.id);
			} else {
				runtime.inspectedBytes = job.file.size;
				if (job.queue) {
					pendingStorageFault(session, job.file.id, Storage::DownloadStorageIssueFromSink(result));
				}
			}
		}
		Storage::TracePendingDownload(job.file.id, "recovered publication", int(result));
		pendingLoaderUpdated(true);
		scanPending();
		resolvePending();
	});
	crl::async([stop, job, lease = runtime.storageLease, done = std::move(done)]() mutable {
		auto sink = Sink(job.file);
		sink.setStorageLease(std::move(lease));
		auto result = sink.open(true, job.stagingIdentity, false, false, stop.get());
		if (result == Sink::Result::Ok) {
			result = sink.publish(true, stop.get());
		}
		if (result == Sink::Result::Ok) {
			Platform::File::PostprocessDownloaded(job.file.destination);
		}
		crl::on_main([done = std::move(done), result]() mutable { done(result); });
	});
}

void DownloadManager::requestPending(
		not_null<Main::Session*> session,
		const QUuid &id) {
	const auto job = findPending(session, id);
	const auto view = job ? pendingView({ session->uniqueId(), id }) : std::nullopt;
	if (_pendingQuitting || !job || job->queue || !view || !view->canResume) {
		return;
	}
	auto &runtime = sessionData(session).pendingRuntime[id];
	if (runtime.stopPublication) {
		return;
	}
	runtime.resolve = runtime.start = true;
	Test::DownloadJobEvent(session.get(), id, "resume_requested");
	runtime.issue = Storage::DownloadIssue::None;
	runtime.inspectionFailed = false;
	pendingLoaderUpdated(true);
	if (job->state == State::Finalizing && !runtime.active) {
		runtime.inspected = false;
		scanPending();
	}
	resolvePending();
}

QueueResult DownloadManager::downloadQueuedNow(const Storage::PendingDownloadId &id) {
	if (!Core::App().downloadSettings().advancedQueueMode()) {
		return QueueResult::Disabled;
	}
	const auto session = pendingSession(id.account);
	if (_pendingQuitting || !pendingRegistryWritable(session)) {
		return QueueResult::Unavailable;
	}
	const auto job = findPending(session, id.job);
	if (!job || !job->queue) {
		return QueueResult::NotFound;
	} else if (job->state == State::Unavailable) {
		return QueueResult::Unavailable;
	}
	if (const auto &records = sessionData(session).pendingRuntime; records.contains(id.job)
		&& records.find(id.job)->second.managedPermit) {
		return QueueResult::Applied;
	}
	const auto result = updateQueuedDownload(id, { .disposition = QueueDisposition::Ready });
	if (result == QueueResult::Applied) {
		sessionData(session).pendingRuntime[id.job].managedNow = ++_managedNowSequence;
		Test::DownloadJobEvent(session, id.job, "admission_now");
		wakeManagedDownloads();
	}
	return result;
}

void DownloadManager::wakeManagedDownloads() {
	if (_pendingQuitting || std::exchange(_managedWakePending, true)) {
		return;
	}
	crl::on_main(this, [=] {
		_managedWakePending = false;
		scheduleManagedDownloads();
	});
}

DownloadAdmissionState DownloadManager::managedAdmission(
		not_null<Main::Session*> session,
		const Job &job,
		const PendingRuntime &runtime) const {
	using Admission = DownloadAdmissionState;
	if (runtime.managedDraining) {
		return Admission::Draining;
	} else if (runtime.managedPermit) {
		const auto view = runtime.active ? runtime.active->persistentTransferView() : std::nullopt;
		return (view && view->status == Storage::DownloadStatus::Downloading)
			? (session->downloader().managedCanSend(job.file.id) ? Admission::Active : Admission::Blocked)
			: Admission::Preparing;
	} else if (runtime.managedBlocked || runtime.managedRetryAt > crl::now()) {
		return Admission::Blocked;
	}
	return runtime.resolving ? Admission::Preparing : Admission::Queued;
}

void DownloadManager::releaseManagedPermit(not_null<Main::Session*> session, const QUuid &id) {
	auto &records = sessionData(session).pendingRuntime;
	if (const auto i = records.find(id); i != end(records) && std::exchange(i->second.managedPermit, false)) {
		auto &runtime = i->second;
		runtime.managedRoute = session->downloader().managedRoute(id);
		runtime.managedDraining = false;
		session->downloader().releaseManaged(id);
		releaseManagedStorage(session, id, runtime);
		wakeManagedDownloads();
	}
}

void DownloadManager::releaseManagedStorage(
		not_null<Main::Session*> session,
		const QUuid &id,
		PendingRuntime &runtime) {
	if (runtime.storageLease) {
		const auto &volume = runtime.storageLease->location.volume;
		if (Test::DownloadDiagnosticsActive()) {
			Test::DownloadJobEvent(session, id, "storage_release", _storageAliases[volume],
				runtime.storageLease.use_count() > 1);
		}
		const auto copy = Test::DownloadDiagnosticsActive() ? volume : QByteArray();
		runtime.storageLease.reset();
		_storageReservations.prune();
		if (!copy.isEmpty()) {
			Test::DownloadJobEvent(session, id, "storage_outstanding", _storageAliases[copy],
				_storageReservations.outstanding(copy));
		}
	}
}

std::shared_ptr<const Storage::DownloadStorageLease> DownloadManager::managedStorageLease(
		const Storage::PendingDownloadId &id) const {
	const auto session = pendingSession(id.account);
	if (!session || _pendingQuitting) {
		return {};
	}
	const auto &records = sessionData(session).pendingRuntime;
	const auto i = records.find(id.job);
	return (i != end(records)) ? i->second.storageLease : nullptr;
}

bool DownloadManager::managedStorageBlocked(const Storage::PendingDownloadId &id) const {
	const auto owner = pendingSession(id.account);
	if (!owner) {
		return true;
	}
	const auto &records = sessionData(owner).pendingRuntime;
	const auto i = records.find(id.job);
	return i == end(records) || !i->second.storageLease
		|| i->second.storageIssue != Storage::DownloadStorageIssue::None;
}

void DownloadManager::updateStorageIssue(
		not_null<Main::Session*> session,
		const QUuid &id,
		PendingRuntime &runtime,
		Storage::DownloadStorageIssue issue) {
	if (std::exchange(runtime.storageIssue, issue) != issue) {
		Test::DownloadJobEvent(session, id, "storage_state", int(issue));
		pendingLoaderUpdated(true, { session->uniqueId(), id });
	}
}

void DownloadManager::pendingStorageFault(
		not_null<Main::Session*> session,
		const QUuid &id,
		Storage::DownloadStorageIssue issue) {
	if (_pendingQuitting || issue == Storage::DownloadStorageIssue::None) {
		return;
	}
	const auto job = findPending(session, id);
	if (!job) {
		return;
	}
	auto &runtime = sessionData(session).pendingRuntime[id];
	if (job->state == State::Finalizing || job->state == State::Cancelling) {
		runtime.storageReinspect = true;
	}
	runtime.storageWanted = true;
	runtime.storageNeedsFresh = true;
	runtime.storageProbe = 0;
	runtime.storageRetryAt = crl::now() + 15000;
	updateStorageIssue(session, id, runtime, issue);
	scheduleStorageChecks();
}

void DownloadManager::scheduleStorageChecks() {
	const auto &settings = Core::App().downloadSettings();
	const auto policy = std::pair(settings.diskProtectionEnabled(), settings.minimumDownloadReserve());
	if (!_pendingQuitting && (!_storageTimer.isActive() || _observedStoragePolicy != policy)) {
		_storageTimer.callOnce(crl::time(250));
	}
}

bool DownloadManager::reserveManagedStorage(
		not_null<Main::Session*> session,
		const Job &job,
		PendingRuntime &runtime,
		bool publication) {
	using Issue = Storage::DownloadStorageIssue;
	const auto now = crl::now();
	const auto id = Storage::PendingDownloadId{ session->uniqueId(), job.file.id };
	runtime.storageWanted = true;
	scheduleStorageChecks();
	if (runtime.storageNeedsFresh || !Storage::DownloadStorageFresh(now, runtime.storageObserved)) {
		if (runtime.storageIssue == Issue::None) {
			updateStorageIssue(session, id.job, runtime, Issue::Checking);
		}
		return false;
	}
	if (runtime.storage.issue != Issue::None || now < runtime.storageRetryAt
		|| _storageReservations.busy(id)) {
		return false;
	}
	auto observation = runtime.storage;
	const auto cap = _storageCapacity.find(observation.location.volume);
	if (cap != end(_storageCapacity) && Storage::DownloadStorageFresh(now, cap->second.second)) {
		observation.available = std::min(observation.available, cap->second.first);
	}
	const auto &settings = Core::App().downloadSettings();
	const auto bytes = Storage::DownloadStorageClaim(
		publication ? 0 : job.file.size, observation.physicallyCovered, observation.unit);
	runtime.storageLease = _storageReservations.acquire(id, observation, bytes,
		settings.minimumDownloadReserve(), settings.diskProtectionEnabled());
	updateStorageIssue(session, id.job, runtime,
		runtime.storageLease ? Issue::None : Issue::Space);
	if (runtime.storageLease && Test::DownloadDiagnosticsActive()) {
		Test::DownloadJobEvent(session, id.job, "storage_reserve",
			_storageAliases[observation.location.volume], bytes);
		Test::DownloadJobEvent(session, id.job, "storage_outstanding",
			_storageAliases[observation.location.volume],
			_storageReservations.outstanding(observation.location.volume));
	}
	return bool(runtime.storageLease);
}

void DownloadManager::checkManagedStorage() {
	using Issue = Storage::DownloadStorageIssue;
	if (_pendingQuitting) {
		return;
	}
	struct Probe {
		Storage::PendingDownloadId id;
		Storage::PersistentFileSink::Job file;
		QByteArray identity;
		qint64 acknowledged = 0;
		crl::time observed = 0;
		quint64 serial = 0;
		bool active = false;
		bool finalizing = false;
		bool cancelling = false;
		Storage::DownloadStorageObservation result;
	};
	struct Group {
		bool remote = false;
		crl::time oldest = std::numeric_limits<crl::time>::max();
		std::vector<Probe> probes;
	};
	auto groups = base::flat_map<QByteArray, Group>();
	const auto now = crl::now();
	const auto &settings = Core::App().downloadSettings();
	const auto enabled = settings.advancedQueueMode().has_value();
	const auto policy = std::pair(settings.diskProtectionEnabled(), settings.minimumDownloadReserve());
	const auto policyChanged = std::exchange(_observedStoragePolicy, policy) != policy;
	for (auto i = begin(_storageCapacity); i != end(_storageCapacity);) {
		i = Storage::DownloadStorageFresh(now, i->second.second)
			? std::next(i) : _storageCapacity.erase(i);
	}
	auto again = false;
	for (auto &[session, data] : _sessions) {
		for (const auto &job : data.pending.jobs) {
			const auto i = data.pendingRuntime.find(job.file.id);
			if (!job.queue || i == end(data.pendingRuntime)) {
				continue;
			}
			auto &runtime = i->second;
			const auto checkingPublication = job.state == State::Finalizing
				&& runtime.recoveredStageComplete && runtime.storageWanted && !runtime.managedBlocked;
			if (!runtime.storageLease && !runtime.storageReinspect && !checkingPublication
				&& !(enabled && runtime.storageWanted && !runtime.queueStartupHeld
					&& Storage::PendingDownloadQueueEligible(job))) {
				continue;
			}
			again = true;
			if (runtime.storageProbe || now < runtime.storageRetryAt
				|| (!policyChanged && runtime.storageObserved && !runtime.storageNeedsFresh
					&& now - runtime.storageObserved < 5000)) {
				continue;
			}
			const auto directory = QFileInfo(job.file.destination).absolutePath();
			const auto key = runtime.storageAnchor.valid()
				? QByteArray("v") + runtime.storageAnchor.volume : QByteArray("p") + directory.toUtf8();
			if (_storageProbes.contains(key)) {
				continue;
			}
			auto &group = groups[key];
			group.remote |= runtime.storage.remote || directory.startsWith(QStringView(u"//"));
			group.oldest = std::min(group.oldest, runtime.storageObserved);
			const auto view = runtime.active && runtime.active->persistentDownloadId() == job.file.id
				? runtime.active->persistentTransferView() : std::nullopt;
			group.probes.push_back({
				.id = { session->uniqueId(), job.file.id },
				.file = job.file,
				.identity = job.stagingIdentity,
				.acknowledged = view ? view->committed : runtime.inspectedBytes,
				.observed = runtime.storageObserved,
				.active = bool(runtime.storageLease),
				.finalizing = (job.state == State::Finalizing),
				.cancelling = (job.state == State::Cancelling),
			});
		}
	}
	auto remote = int(std::count_if(begin(_storageProbes), end(_storageProbes),
		[](const auto &entry) { return entry.second; }));
	auto local = int(_storageProbes.size()) - remote;
	auto keys = std::vector<QByteArray>();
	keys.reserve(groups.size());
	for (const auto &entry : groups) {
		keys.push_back(entry.first);
	}
	std::stable_sort(begin(keys), end(keys), [&](const auto &a, const auto &b) {
		return groups[a].oldest < groups[b].oldest;
	});
	for (const auto &key : keys) {
		auto &group = groups[key];
		auto &count = group.remote ? remote : local;
		if (count >= (group.remote ? 2 : 4)) {
			continue;
		}
		++count;
		_storageProbes.emplace(key, group.remote);
		std::stable_sort(begin(group.probes), end(group.probes), [](const auto &a, const auto &b) {
			return (a.active != b.active) ? a.active : a.observed < b.observed;
		});
		if (group.probes.size() > 16) {
			group.probes.resize(16);
		}
		for (auto &probe : group.probes) {
			if (const auto owner = pendingSession(probe.id.account)) {
				probe.serial = ++_storageProbeSequence;
				sessionData(owner).pendingRuntime[probe.id.job].storageProbe = probe.serial;
			}
		}
		auto done = crl::guard(this, [=](std::vector<Probe> probes) {
			_storageProbes.remove(key);
			if (_pendingQuitting) {
				return;
			}
			const auto &settings = Core::App().downloadSettings();
			auto capacities = base::flat_map<QByteArray, qint64>();
			auto verifiedDestinations = base::flat_map<uint64, Storage::PendingDownloadList>();
			auto affected = std::vector<Storage::PendingDownloadId>();
			const auto finished = crl::now();
			for (const auto &probe : probes) {
				const auto owner = pendingSession(probe.id.account);
				const auto job = owner ? findPending(owner, probe.id.job) : nullptr;
				if (!job) {
					continue;
				}
				auto &runtime = sessionData(owner).pendingRuntime[probe.id.job];
				if (runtime.storageProbe != probe.serial) {
					continue;
				}
				runtime.storageProbe = 0;
				if (job->file.destination != probe.file.destination || job->stagingIdentity != probe.identity
					|| ((job->state == State::Finalizing) != probe.finalizing)
					|| ((job->state == State::Cancelling) != probe.cancelling)) {
					continue;
				}
				auto observation = probe.result;
				if (!Storage::DownloadStorageFresh(finished, now) && observation.issue == Issue::None) {
					observation.issue = Issue::Checking;
				}
				if (observation.location.valid()) {
					if (!Storage::DownloadStorageMatchesDestination(
							job->destinationProof, observation.location)
						|| (runtime.storageAnchor.valid() && runtime.storageAnchor != observation.location)) {
						observation.issue = Issue::Replaced;
					} else if (observation.issue == Issue::None) {
						runtime.storageAnchor = observation.location;
					}
				}
				runtime.storage = observation;
				runtime.storageObserved = now;
				runtime.storageNeedsFresh = false;
				runtime.storageRetryAt = 0;
				if (observation.issue == Issue::None) {
					const auto &volume = observation.location.volume;
					const auto [at, added] = capacities.emplace(volume, observation.available);
					if (!added) {
						at->second = std::min(at->second, observation.available);
					}
					if (Test::DownloadDiagnosticsActive() && !_storageAliases.contains(volume)) {
						_storageAliases.emplace(volume, _storageAliases.size() + 1);
					}
					if (runtime.managedPermit) {
						_storageReservations.adjust(probe.id, volume, Storage::DownloadStorageClaim(
							job->file.size, observation.physicallyCovered, observation.unit));
					}
					if (Test::DownloadDiagnosticsActive()) {
						Test::DownloadJobEvent(owner, probe.id.job, "storage_observed",
							_storageAliases[volume], observation.available);
						Test::DownloadJobEvent(owner, probe.id.job, "storage_outstanding",
							_storageAliases[volume], _storageReservations.outstanding(volume));
					}
					if (runtime.storageReinspect) {
						runtime.inspected = runtime.inspectionFailed = runtime.storageReinspect = false;
					}
					if (job->destinationProof.isEmpty() && !runtime.queueStartupHeld
						&& Storage::PendingDownloadQueueEligible(*job)) {
						const auto [account, added] = verifiedDestinations.try_emplace(probe.id.account);
						auto &data = sessionData(owner);
						if (added) {
							account->second = data.pending.jobs;
						}
						account->second[data.pendingIndexes.value(probe.id.job)].destinationProof
							= Storage::DownloadStorageDestinationProof(observation.location);
					}
				}
				affected.push_back(probe.id);
			}
			for (auto &[account, jobs] : verifiedDestinations) {
				if (const auto owner = pendingSession(account)) {
					const auto saved = savePending(owner, std::move(jobs));
					if (!saved) {
						Storage::TracePendingDownload({}, "destination proof not saved");
					}
				}
			}
			for (const auto &[volume, bytes] : capacities) {
				auto &last = _storageCapacity[volume];
				if (now >= last.second) {
					last = { bytes, now };
				}
			}
			for (const auto &id : affected) {
				const auto owner = pendingSession(id.account);
				const auto job = owner ? findPending(owner, id.job) : nullptr;
				if (!job) {
					continue;
				}
				auto &runtime = sessionData(owner).pendingRuntime[id.job];
				const auto &observation = runtime.storage;
				auto issue = observation.issue;
				const auto ready = Storage::PendingDownloadQueueEligible(*job);
				const auto additional = (!runtime.storageLease && ready)
					? Storage::DownloadStorageClaim(job->file.size,
						observation.physicallyCovered, observation.unit)
					: 0;
				if (issue == Issue::None && (runtime.storageLease || ready)
					&& settings.diskProtectionEnabled()
					&& !Storage::DownloadStorageFits(
						std::min(observation.available, _storageCapacity[observation.location.volume].first),
						settings.minimumDownloadReserve(),
						_storageReservations.outstanding(observation.location.volume), additional)) {
					issue = Issue::Space;
				}
				updateStorageIssue(owner, id.job, runtime, issue);
				if (issue != Issue::None && issue != Issue::Checking
					&& runtime.storageLease && runtime.active
					&& runtime.active->persistentDownloadId() == id.job) {
					runtime.storageRetryAt = finished + 15000;
					runtime.active->suspendPendingForCapacity();
				}
			}
			wakeManagedDownloads();
			scanPending();
		});
		crl::async([probes = std::move(group.probes), done = std::move(done)]() mutable {
			for (auto &probe : probes) {
				const auto sink = Sink(probe.file);
				const auto ownedDestination = probe.finalizing && !probe.identity.isEmpty()
					&& Storage::PersistentDownloadAliasIdentity(probe.file.destination) == probe.identity;
				probe.result = Storage::ObserveDownloadStorage(probe.file.destination,
					sink.stagingPath(), sink.checkpointPath(), probe.identity, probe.acknowledged,
					probe.cancelling || ownedDestination, probe.cancelling || ownedDestination);
			}
			crl::on_main([probes = std::move(probes), done = std::move(done)]() mutable {
				done(std::move(probes));
			});
		});
	}
	if (again) {
		_storageTimer.callOnce(crl::time(5000));
	}
}

void DownloadManager::scheduleManagedDownloads() {
	if (_pendingQuitting) {
		return;
	}
	if (std::exchange(_managedScheduling, true)) {
		_managedScheduleAgain = true;
		return;
	}
	const auto guard = gsl::finally([&] {
		_managedScheduling = false;
		if (std::exchange(_managedScheduleAgain, false)) {
			wakeManagedDownloads();
		}
	});
	const auto &settings = Core::App().downloadSettings();
	const auto enabled = settings.advancedQueueMode().has_value();
	const auto cap = settings.managedDownloadLimit();
	if (enabled && std::exchange(_managedLimitObserved, cap) != cap) {
		Test::DownloadDiagnosticsEvent("admission_cap", cap);
	}
	const auto now = crl::now();
	auto active = 0;
	auto preparing = 0;
	auto retryAt = crl::time(0);
	auto resolveFinalizing = false;
	struct Candidate {
		Storage::PendingDownloadId id;
		Storage::DownloadAdmissionOrder order;
	};
	auto candidates = std::vector<Candidate>();
	auto bandSince = base::flat_map<std::pair<uint64, QueuePriority>, crl::time>();
	auto drain = std::vector<Storage::PendingDownloadId>();
	using Status = Storage::DownloadStatus;
	for (auto &[session, data] : _sessions) {
		for (const auto &job : data.pending.jobs) {
			const auto i = data.pendingRuntime.find(job.file.id);
			if (!job.queue || i == end(data.pendingRuntime)) {
				continue;
			}
			auto &runtime = i->second;
			auto &transport = session->downloader();
			if (runtime.managedPermit) {
				const auto view = runtime.active && runtime.active->persistentDownloadId() == job.file.id
					? runtime.active->persistentTransferView() : std::nullopt;
				const auto storageDrain = view && view->status == Status::Pausing
					&& runtime.storageIssue != Storage::DownloadStorageIssue::None;
				if ((!view || view->status == Status::Paused || view->status == Status::Interrupted
					|| view->status == Status::Failed || view->status == Status::Unavailable
					|| view->status == Status::Finalizing || storageDrain)
					&& !transport.managedHasRequests(job.file.id)) {
					runtime.managedBlocked = view && view->status == Status::Failed
						&& runtime.storageIssue == Storage::DownloadStorageIssue::None;
					releaseManagedPermit(session, job.file.id);
				} else {
					++active;
					if (view && (view->status == Status::Preparing || view->status == Status::Verifying)) {
						++preparing;
					} else if (view && view->status == Status::Downloading) {
						const auto deadline = transport.managedRetryUntil(job.document);
						const auto blocked = !transport.managedCanSend(job.file.id);
						if (std::exchange(runtime.managedDraining, blocked) != blocked) {
							Test::DownloadJobEvent(session, job.file.id, "permit_drain", blocked);
						}
						if (blocked && (!deadline || deadline - now >= Storage::kDownloadRetryDrain)) {
							drain.push_back({ session->uniqueId(), job.file.id });
						}
					}
					runtime.managedEligibleSince = 0;
					continue;
				}
			}
			const auto finalizing = (job.state == State::Finalizing);
			const auto eligible = enabled && data.pendingReady && data.pendingLock && runtime.inspected
				&& !runtime.inspectionFailed && !runtime.managedBlocked
				&& (finalizing
					? runtime.resolve
					: (!runtime.queueStartupHeld && Storage::PendingDownloadQueueEligible(job)));
			const auto deadline = std::max(runtime.managedRetryAt, transport.managedRetryUntil(job.document));
			if (!eligible || deadline > now) {
				if (eligible && (!retryAt || deadline < retryAt)) {
					retryAt = deadline;
				}
				runtime.managedEligibleSince = 0;
				continue;
			}
			if (finalizing) {
				resolveFinalizing = true;
				continue;
			}
			if (runtime.managedNeedsSource || !session->data().message(SourceId(job))
				|| runtime.storageIssue != Storage::DownloadStorageIssue::None) {
				runtime.managedEligibleSince = 0;
			} else if (!runtime.managedEligibleSince) {
				runtime.managedEligibleSince = now;
				Test::DownloadJobEvent(session, job.file.id, "admission_eligible");
			}
			const auto account = session->uniqueId();
			if (runtime.managedEligibleSince) {
				auto &since = bandSince[{ account, job.queue->priority }];
				since = since ? std::min(since, runtime.managedEligibleSince) : runtime.managedEligibleSince;
			}
			candidates.push_back({ { account, job.file.id }, {
				account, runtime.managedEligibleSince, runtime.managedNow,
				job.queue->priority, job.queue->order,
			} });
		}
	}
	for (const auto &id : drain) {
		if (const auto session = pendingSession(id.account)) {
			auto &records = sessionData(session).pendingRuntime;
			if (const auto i = records.find(id.job)
				; i != end(records) && i->second.active && session->downloader().freezeManagedDrain(id.job)) {
				i->second.active->suspendPendingForCapacity();
			}
		}
	}
	_managedRetryTimer.cancel();
	if (retryAt) {
		_managedRetryTimer.callOnce(std::clamp(
			retryAt - now, crl::time(1), crl::time(Storage::kDownloadRetryTimerMaximum)));
	}
	if (resolveFinalizing) {
		resolvePending();
	}
	if (active > cap) {
		Test::DownloadDiagnosticsEvent("admission_cap_drain", active - cap);
	}
	if (active || !candidates.empty()) {
		Test::DownloadDiagnosticsEvent("admission_wake", active);
	}
	if (candidates.empty()) {
		return;
	}
	for (auto &candidate : candidates) {
		if (candidate.order.since) {
			candidate.order.since = bandSince[{ candidate.order.account, candidate.order.priority }];
		}
	}
	while (Storage::ManagedFileSlotAvailable(active, cap, preparing) && !candidates.empty()) {
		if (_pendingQuitting || settings.managedDownloadLimit() != cap || !settings.advancedQueueMode()) {
			return;
		}
		const auto best = std::min_element(begin(candidates), end(candidates), [&](const auto &a, const auto &b) {
			return Storage::EarlierDownloadAdmission(a.order, b.order, now, _lastManagedAccount);
		});
		const auto id = best->id;
		const auto aged = best->order.since && now - best->order.since >= Storage::kManagedDownloadAging;
		candidates.erase(best);
		const auto session = pendingSession(id.account);
		const auto found = session ? findPending(session, id.job) : nullptr;
		if (!found || !Storage::PendingDownloadQueueEligible(*found)) {
			continue;
		}
		const auto job = *found;
		auto &data = sessionData(session);
		const auto i = data.pendingRuntime.find(id.job);
		if (!pendingRegistryWritable(session) || i == end(data.pendingRuntime)
			|| i->second.managedPermit || !i->second.inspected || i->second.inspectionFailed
			|| i->second.queueStartupHeld || i->second.managedBlocked
			|| i->second.managedRetryAt > now || session->downloader().managedRetryUntil(job.document)) {
			continue;
		}
		auto &runtime = i->second;
		const auto origin = SourceId(job);
		const auto item = session->data().message(origin);
		if (runtime.managedNeedsSource || !item) {
			runtime.managedEligibleSince = 0;
			if (!runtime.resolving
				&& _managedSourceLookups < Storage::kManagedDownloadPreparationLimit) {
				runtime.resolve = runtime.start = true;
				resolvePending();
			}
			continue;
		}
		const auto document = PendingSourceDocument(item, job);
		if (!document || !managedSourceCurrent(session, id.job, job.document, job.file.size)) {
			runtime.managedNeedsSource = true;
			runtime.managedEligibleSince = 0;
			wakeManagedDownloads();
			continue;
		}
		const auto reuse = runtime.active == document && document->persistentDownloadId() == id.job;
		if (document->loading() && (!reuse || !document->canResumeDownload())) {
			runtime.managedEligibleSince = 0;
			continue;
		}
		const auto &path = job.file.destination;
		const auto key = Storage::PendingDownloadDestinationKey(path);
		const auto reserved = std::any_of(begin(_sessions), end(_sessions), [&](const auto &owner) {
			const auto other = owner.second.pendingDestinations.value(key);
			return !other.isNull() && (owner.first.get() != session || other != id.job);
		});
		if (reserved || pendingDestinationActive(path, id)) {
			runtime.managedBlocked = true;
			runtime.managedEligibleSince = 0;
			Test::DownloadJobEvent(session, id.job, "admission_destination");
			continue;
		}
		Test::DownloadJobEvent(session, id.job, "admission_attempt", int(job.queue->priority), aged);
		auto &transport = session->downloader();
		if (!reserveManagedStorage(session, job, runtime)) {
			continue;
		}
		if (!transport.reserveManaged(job, document->getDC(), runtime.managedRoute)) {
			releaseManagedStorage(session, id.job, runtime);
			if (!std::exchange(runtime.managedCapacityWaiting, true)) {
				pendingLoaderUpdated(true);
			}
			Test::DownloadJobEvent(session, id.job, "admission_dc_block", document->getDC(),
				Storage::SmallDownload(job.file.size));
			continue;
		}
		runtime.managedCapacityWaiting = false;
		runtime.managedPermit = true;
		auto changed = data.pending.jobs;
		const auto next = FindJob(changed, id.job);
		next->queue->deferred = false;
		if (next->destinationProof.isEmpty()) {
			next->destinationProof = Storage::DownloadStorageDestinationProof(runtime.storageAnchor);
		}
		if (next->state == State::Downloading) {
			next->state = State::Interrupted;
		}
		const auto admitted = *next;
		if (!savePending(session, std::move(changed))) {
			runtime.managedBlocked = true;
			releaseManagedPermit(session, id.job);
			Test::DownloadJobEvent(session, id.job, "admission_write_failure");
			continue;
		}
		runtime.active = document;
		const auto started = reuse ? (document->resumeValidatedPendingDownload(), true)
			: document->restorePendingDownload(admitted, runtime.sourceChanged);
		if (!started) {
			runtime.active = nullptr;
			runtime.managedBlocked = true;
			releaseManagedPermit(session, id.job);
			Test::DownloadJobEvent(session, id.job, "admission_loader_failure");
			continue;
		}
		runtime.managedNow = 0;
		runtime.managedEligibleSince = 0;
		if (std::exchange(_lastManagedAccount, id.account) != id.account) {
			Test::DownloadJobEvent(session, id.job, "admission_rotate");
		}
		++active;
		++preparing;
		Test::DownloadJobEvent(session, id.job, "admission_success", active, cap);
		if (!reuse) {
			addLoading({ .item = item, .document = document });
		}
	}
}

void DownloadManager::resolvePending() {
	if (_pendingQuitting
		|| !Core::App().downloadSettings().activation().enabled) {
		return;
	}
	auto opening = 0;
	for (const auto &[session, data] : _sessions) {
		for (const auto &[id, runtime] : data.pendingRuntime) {
			const auto view = runtime.active
				? runtime.active->persistentTransferView() : std::nullopt;
			if (view && (view->status == Storage::DownloadStatus::Preparing
				|| view->status == Storage::DownloadStatus::Verifying)
				&& ++opening == 2) {
				return;
			}
		}
	}
	for (auto &[session, data] : _sessions) {
		for (const auto &job : data.pending.jobs) {
			const auto i = data.pendingRuntime.find(job.file.id);
			const auto managed = job.queue.has_value();
			if (i == end(data.pendingRuntime) || !i->second.inspected
				|| (managed && ((job.state != State::Finalizing
					&& (!Storage::PendingDownloadQueueEligible(job) || i->second.queueStartupHeld))
					|| !Core::App().downloadSettings().advancedQueueMode()
					|| _managedSourceLookups >= Storage::kManagedDownloadPreparationLimit))
				|| (!managed && _pendingResolveBusy) || i->second.releasingSource
				|| (managed && (i->second.managedRetryAt > crl::now()
					|| session->downloader().managedRetryUntil(job.document)))
				|| !i->second.resolve || job.state == State::Cancelling
				|| job.state == State::Unavailable) {
				continue;
			}
			i->second.resolve = false;
			i->second.resolving = true;
			Test::DownloadJobEvent(session, job.file.id, "source_start", int(job.state));
			pendingLoaderUpdated(true);
			if (managed) {
				++_managedSourceLookups;
			} else {
				_pendingResolveBusy = true;
			}
			const auto weak = base::make_weak(session.get());
			const auto complete = std::make_shared<bool>(false);
			const auto resolved = crl::guard(this, [=](
					const MTPmessages_Messages *result, bool unavailable) {
				if (std::exchange(*complete, true)) {
					return;
				}
				const auto finish = [&] {
					if (managed) {
						--_managedSourceLookups;
					} else {
						_pendingResolveBusy = false;
					}
					pendingLoaderUpdated(true);
					resolvePending();
				};
				const auto session = weak.get();
				if (session) {
					Test::DownloadJobEvent(session, job.file.id, "source_end",
						result != nullptr, unavailable);
				}
				const auto available = [&] {
					const auto found = weak.get() ? findPending(session, job.file.id) : nullptr;
					return (_pendingQuitting || !found || found->state == State::Cancelling
						|| found->state == State::Unavailable
						|| SourceId(*found) != SourceId(job)) ? nullptr : found;
				};
				if (!available()) {
					finish();
					return;
				}
				auto &runtime = sessionData(session).pendingRuntime[job.file.id];
				runtime.resolve = false;
				runtime.resolving = false;
				if (!std::exchange(runtime.start, false)) {
					finish();
					return;
				}
				const auto origin = SourceId(job);
				const auto channelId = peerToChannel(origin.peer);
				const auto reference = result ? SourceReference(*result, job) : std::nullopt;
				if (result && reference) {
					session->data().processExistingMessages(
						channelId ? session->data().channel(channelId).get() : nullptr,
						*result);
				}
				const auto found = available();
				if (!found) {
					finish();
					return;
				}
				const auto current = *found;
				if (current.queue && ((!Storage::PendingDownloadQueueEligible(current)
					&& current.state != State::Finalizing)
					|| !Core::App().downloadSettings().advancedQueueMode())) {
					finish();
					return;
				}
				if (result && reference) {
					const auto item = session->data().message(origin);
					const auto document = PendingSourceDocument(item, job);
					if (!document || document->id != job.document || document->size != job.file.size
						|| !document->persistentSourceAllowed(origin)
						|| (current.queue && !managedSourceCurrent(session, job.file.id, job.document, job.file.size))) {
						unavailable = true;
					} else if (!reference->isEmpty()) {
						Test::DownloadJobEvent(session, job.file.id, "source_valid");
						document->refreshFileReference(*reference);
						Storage::TracePendingDownload(job.file.id, "source and permissions validated");
						if (current.queue) {
							auto &runtime = sessionData(session).pendingRuntime[job.file.id];
							runtime.managedNeedsSource = false;
							runtime.managedRetryAt = 0;
							if (current.state == State::Finalizing) {
								runtime.issue = Storage::DownloadIssue::None;
								scanPending();
							}
							finish();
							return;
						}
						const auto sourceChanged = sessionData(session).pendingRuntime[
							job.file.id].sourceChanged;
						if (!document->loading()
							&& document->restorePendingDownload(current, sourceChanged)) {
							if (available()) {
								sessionData(session).pendingRuntime[job.file.id].active = document;
								addLoading({ .item = item, .document = document });
							}
						} else if (sessionData(session).pendingRuntime[job.file.id].active == document) {
							document->resumeValidatedPendingDownload();
						}
					}
				} else if (result && result->type() != mtpc_messages_messagesNotModified) {
					unavailable = true;
				}
				if (!available()) {
					finish();
					return;
				}
				if (unavailable) {
					Test::DownloadJobEvent(session, job.file.id, "source_unavailable");
					if (current.backupPeer && switchPendingSource(
							session,
							job.file.id,
							BackupSourceId(current),
							current.backupChannelAccess,
							true)) {
						finish();
						return;
					}
					const auto saved = current.state != State::Finalizing
						&& updatePending(session, job.file.id, State::Unavailable);
					Storage::TracePendingDownload(job.file.id, "source unavailable", int(saved));
					auto &data = sessionData(session);
					if (current.queue && !saved) {
						data.pendingRuntime[job.file.id].managedBlocked = true;
					}
					if (const auto active = data.pendingRuntime[job.file.id].active; saved && active) {
						const auto row = std::find_if(begin(data.downloading), end(data.downloading),
							[&](const DownloadingId &entry) {
								return !entry.externalCancel && entry.object.document == active;
							});
						if (row != end(data.downloading)) {
							pendingSourceRemoved(data, row);
						}
					}
				} else if (!reference || reference->isEmpty()) {
					Test::DownloadJobEvent(session, job.file.id, "source_retry");
					Storage::TracePendingDownload(job.file.id, "source retryable");
					auto &runtime = sessionData(session).pendingRuntime[job.file.id];
					runtime.issue = Storage::DownloadIssue::SourceLookup;
					if (current.queue) {
						runtime.managedRetryAt = std::max(
							runtime.managedRetryAt,
							crl::now() + crl::time(10000));
						if (current.state == State::Finalizing) {
							runtime.resolve = runtime.start = true;
						}
					} else if (current.state == State::Interrupted || current.state == State::Downloading) {
						const auto saved = updatePending(session, job.file.id, State::Retryable);
						Storage::TracePendingDownload(job.file.id, "source retry recorded", int(saved));
					}
				}
				finish();
			});
			const auto done = [resolved](const MTPmessages_Messages &result) {
				resolved(&result, false);
			};
			const auto fail = [resolved](const MTP::Error &error) {
				resolved(nullptr, error.type() == u"CHANNEL_PRIVATE"_q
					|| error.type() == u"CHANNEL_INVALID"_q
					|| error.type() == u"MESSAGE_ID_INVALID"_q);
			};
			const auto source = SourceId(job);
			const auto messages = MTP_vector<MTPInputMessage>(
				1, MTP_inputMessageID(MTP_int(int(source.msg.bare))));
			const auto channel = peerToChannel(source.peer);
			const auto loaded = channel ? session->data().channelLoaded(channel) : nullptr;
			const auto access = loaded && loaded->accessHash()
				? loaded->accessHash() : job.channelAccess;
			Storage::TracePendingDownload(job.file.id, "resolve source");
			const auto request = channel
				? session->api().request(MTPchannels_GetMessages(
					MTP_inputChannel(MTP_long(channel.bare), MTP_long(access)),
					messages)).done(done).fail(fail).send()
				: session->api().request(MTPmessages_GetMessages(messages))
					.done(done).fail(fail).send();
			base::call_delayed(15 * crl::time(1000), this, [=] {
				if (!*complete) {
					if (const auto session = weak.get()) {
						if (job.queue && _sessions.contains(session)) {
							auto &records = sessionData(session).pendingRuntime;
							if (const auto i = records.find(job.file.id); i != end(records)) {
								const auto deadline = session->api().instance().fileDownloadRetryDeadline(request);
								i->second.managedRetryAt = std::max(i->second.managedRetryAt, deadline);
							}
						}
						Test::DownloadJobEvent(session, job.file.id, "source_timeout");
						session->api().request(request).cancel();
					}
					resolved(nullptr, false);
				}
			});
			return;
		}
	}
}

void DownloadManager::erasePending(
		not_null<Main::Session*> session,
		const QUuid &id) {
	auto changed = sessionData(session).pending.jobs;
	const auto i = FindJob(changed, id);
	if (i == end(changed)) {
		return;
	}
	const auto retired = *i;
	changed.erase(i);
	auto batch = sessionData(session).pending.batch;
	if (retired.state == State::Finalizing) {
		batch.finish(retired.file.size);
	} else if (retired.state == State::Cancelling) {
		++batch.cancelled;
	}
	if (savePending(session, std::move(changed), false, batch)) {
		releaseManagedPermit(session, id);
		hidePendingRow(session, id);
		Test::DownloadJobEvent(session.get(), id, "job_retire");
		sessionData(session).pendingRuntime.remove(id);
		pendingLoaderUpdated(true);
		RepaintManagedDocument(session, retired);
		Storage::TracePendingDownload(id, "job retired");
	} else if (const auto current = findPending(session, id); current && current->queue) {
		pendingStorageFault(session, id, Storage::DownloadStorageIssue::Profile);
	}
}

void DownloadManager::cancelPending(not_null<Main::Session*> session, const QUuid &id) {
	const auto jobId = id;
	const auto job = findPending(session, jobId);
	if (!job) {
		return;
	}
	auto &runtime = sessionData(session).pendingRuntime[jobId];
	if (runtime.active && runtime.active->persistentDownloadId() == jobId) {
		runtime.active->cancel();
		return;
	}
	if ((job->state != State::Finalizing || (runtime.inspected && !runtime.stopPublication))
		&& updatePending(session, jobId, State::Cancelling)) {
		if (runtime.stopInspection) {
			runtime.stopInspection->store(true);
		}
		runtime.inspected = false;
		scanPending();
	}
}

void DownloadManager::pendingSourceRemoved(
		SessionData &data,
		std::vector<DownloadingId>::iterator i) {
	const auto document = i->object.document;
	const auto session = &document->session();
	const auto id = document->persistentDownloadId();
	remove(data, i);
	const auto job = findPending(session, id);
	const auto view = document->persistentTransferView();
	if (!job || job->state == State::Finalizing || job->state == State::Cancelling
		|| (view && view->status == Storage::DownloadStatus::Finalizing)) {
		return;
	}
	const auto resume = (job->state == State::Downloading
		|| job->state == State::Initializing
		|| data.pendingRuntime[id].start);
	if (job->backupPeer && switchPendingSource(
			session, id, BackupSourceId(*job), job->backupChannelAccess, resume)) {
		return;
	}
	const auto changed = updatePending(session, id, State::Unavailable);
	Storage::TracePendingDownload(id, "source removed", int(changed));
	document->stopPendingForUnavailableSource();
	if (const auto updated = findPending(session, id)) {
		showPendingRow(session, *updated);
	}
}

void DownloadManager::pendingCancelled(
		not_null<Main::Session*> session,
		const QUuid &id,
		Sink::Result result) {
	const auto current = findPending(session, id);
	if (_pendingQuitting || !current || current->state != State::Cancelling) {
		return;
	}
	auto &runtime = sessionData(session).pendingRuntime[id];
	runtime.active = nullptr;
	runtime.inspected = true;
	if (current->queue && !session->downloader().managedHasRequests(id)) {
		releaseManagedPermit(session, id);
	}
	hidePendingRow(session, id);
	if (result == Sink::Result::Ok) {
		erasePending(session, id);
	} else {
		Storage::TracePendingDownload(id, "cancel cleanup deferred", int(result));
		if (current->queue) {
			runtime.storageReinspect = true;
			pendingStorageFault(session, id, Storage::DownloadStorageIssueFromSink(result));
		}
		_pendingCleanupDeferred.fire(session->uniqueId());
	}
}

void DownloadManager::completePending(not_null<Main::Session*> session, const QUuid &id) {
	const auto found = findPending(session, id);
	if (_pendingQuitting || !found || found->state != State::Finalizing) {
		return;
	}
	const auto job = *found;
	auto &data = sessionData(session);
	data.pendingRuntime[id].active = nullptr;
	if (job.queue && !session->downloader().managedHasRequests(id)) {
		releaseManagedPermit(session, id);
	}
	if (!hasCompletedPending(session, job)) {
		data.downloaded.push_back({
			.download = { job.document, DownloadType::Document },
			.started = job.started,
			.path = job.file.destination,
			.size = job.file.size,
			.itemId = SourceId(job),
			.peerAccessHash = job.channelAccess,
		});
		auto &done = data.downloaded.back();
		const auto item = session->data().message(done.itemId);
		const auto document = PendingSourceDocument(item, job);
		if (document && document->id == job.document && document->size == job.file.size
			&& document->persistentSourceAllowed(done.itemId)) {
			const auto location = Core::FileLocation(done.path);
			document->setLocation(location);
			session->local().writeFileLocation(document->mediaKey(), location);
			done.object = std::make_unique<DownloadObject>(DownloadObject{ item, document });
			_loaded.emplace(item);
		} else {
			generateEntry(session, done);
		}
		_loadedAdded.fire(&done);
	}
	hidePendingRow(session, id);
	writePostponed(session);
	if (!session->local().flushDownloads()) {
		Storage::TracePendingDownload(id, "completed history commit failed");
		Test::DownloadJobEvent(session, id, "storage_history_refused");
		if (job.queue) {
			pendingStorageFault(session, id, Storage::DownloadStorageIssue::Profile);
		}
		return;
	}
	Storage::TracePendingDownload(id, "completed history durable");
	Test::DownloadJobEvent(session.get(), id, "history_committed");
	const auto weak = base::make_weak(session.get());
	auto done = crl::guard(this, [=](bool cleaned) {
		if (const auto session = weak.get(); !_pendingQuitting && session && findPending(session, id)) {
			if (cleaned) {
				erasePending(session, id);
			} else if (job.queue) {
				pendingStorageFault(session, id, Storage::DownloadStorageIssue::Write);
			}
		}
		Storage::TracePendingDownload(id, "publication cleanup", int(cleaned));
	});
	crl::async([job, done = std::move(done)]() mutable {
		auto sink = Sink(job.file);
		const auto cleaned = sink.purge(job.stagingIdentity) == Sink::Result::Ok;
		crl::on_main([done = std::move(done), cleaned]() mutable { done(cleaned); });
	});
}

bool DownloadManager::persistentQuitPending() {
	if (_pendingQuitting) {
		return _pendingQuitWorkers > 0;
	}
	_pendingQuitting = true;
	_pendingViewTimer.cancel();
	_pendingBytesTimer.cancel();
	_pendingByteChanges.clear();
	_managedRetryTimer.cancel();
	_storageTimer.cancel();
	_bandwidthTimer.cancel();
	Test::DownloadDiagnosticsEvent("storage_shutdown");
	Test::DownloadDiagnosticsEvent("admission_shutdown");
	Test::DownloadDiagnosticsEvent("shutdown");
	auto active = std::vector<DocumentData*>();
	for (const auto &[session, data] : _sessions) {
		for (const auto &[id, runtime] : data.pendingRuntime) {
			if (runtime.stopInspection) {
				runtime.stopInspection->store(true);
			}
			if (runtime.stopPublication) {
				runtime.stopPublication->store(true);
			}
			if (runtime.active && runtime.active->hasPersistentDownload()) {
				active.push_back(runtime.active);
			}
		}
	}
	if (active.empty()) {
		return false;
	}
	Storage::TracePendingDownload({}, "shutdown suspending jobs", int(active.size()));
	_pendingQuitWorkers = int(active.size());
	_pendingQuitTimer.setCallback([=] {
		Test::DownloadDiagnosticsEvent("storage_shutdown_deadline", _pendingQuitWorkers);
		_pendingQuitWorkers = 0;
		Storage::TracePendingDownload({}, "shutdown checkpoint timeout");
		Core::App().quitPreventFinished();
	});
	_pendingQuitTimer.callOnce(crl::time(1250));
	for (const auto document : active) {
		document->suspendPendingForQuit(crl::guard(this, [=] {
			Test::DownloadDiagnosticsEvent("storage_shutdown_worker_done", _pendingQuitWorkers);
			if (_pendingQuitWorkers > 0 && !--_pendingQuitWorkers) {
				_pendingQuitTimer.cancel();
				crl::on_main(this, [] { Core::App().quitPreventFinished(); });
			}
		}));
	}
	return _pendingQuitWorkers > 0;
}

void DownloadManager::retirePending(not_null<Main::Session*> session) {
	const auto file = session->local().pendingDownloadFile(session->uniqueId());
	auto &data = sessionData(session);
	if (!data.pendingLock) {
		return;
	}
	const auto active = data.pendingRuntime;
	for (const auto &[id, runtime] : active) {
		if (runtime.stopInspection) {
			runtime.stopInspection->store(true);
		}
		if (runtime.stopPublication) {
			runtime.stopPublication->store(true);
		}
		if (runtime.active) {
			runtime.active->interruptPendingForLogout();
		}
	}
	auto registry = data.pendingReady
		? std::make_optional(data.pending)
		: file.read();
	if (!registry || registry->jobs.empty()) {
		return;
	}
	if (!data.pendingReady) {
		data.pending = *registry;
	}
	for (auto &job : registry->jobs) {
		job.state = State::Cancelling;
	}
	data.pendingReady = true;
	if (!savePending(session, registry->jobs, registry->queueFormat)) {
		Storage::TracePendingDownload({}, "logout retirement write failed");
		return;
	}
	for (const auto &[id, runtime] : active) {
		if (runtime.active) {
			runtime.active->cancel();
		}
	}
	Storage::TracePendingDownload({}, "logout retirement durable");
	std::erase_if(registry->jobs, [&](const Job &job) {
		const auto i = active.find(job.file.id);
		return i != end(active) && (i->second.active || i->second.stopInspection
			|| i->second.stopPublication);
	});
	crl::async([jobs = std::move(registry->jobs)] {
		for (const auto &job : jobs) {
			auto sink = Sink(job.file);
			const auto result = sink.purge(job.stagingIdentity);
			Storage::TracePendingDownload(job.file.id, "logout cleanup", int(result));
		}
	});
}

} // namespace Data
