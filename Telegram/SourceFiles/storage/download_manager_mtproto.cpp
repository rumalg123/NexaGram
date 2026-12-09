/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "storage/download_manager_mtproto.h"

#include <QtCore/QSet>

#include "apiwrap.h"
#include "base/call_delayed.h"
#include "base/openssl_help.h"
#include "core/application.h"
#include "data/data_download_manager.h"
#include "data/data_document.h"
#include "data/data_session.h"
#include "main/main_app_config.h"
#include "main/main_session.h"
#include "mtproto/facade.h"
#include "mtproto/mtproto_auth_key.h"
#include "mtproto/mtproto_response.h"
#include "storage/storage_account.h"
#include "test/test_download_diagnostics.h"

namespace Storage {
namespace {

static_assert(kBandwidthChunk == kDownloadPartSize);

constexpr auto kKillSessionTimeout = 15 * crl::time(1000);
constexpr auto kStartWaitedInSession = 4 * kDownloadPartSize;
constexpr auto kMaxWaitedInSession = 16 * kDownloadPartSize;
constexpr auto kStartSessionsCount = 1;
constexpr auto kMaxSessionsCount = 8;
constexpr auto kMaxTaskDataParts = 2 * kMaxSessionsCount
	* (kMaxWaitedInSession / kDownloadPartSize);
constexpr auto kMaxTrackedSessionRemoves = 64;
constexpr auto kRetryAddSessionTimeout = 8 * crl::time(1000);
constexpr auto kRetryAddSessionSuccesses = 3;
constexpr auto kMaxTrackedSuccesses = kRetryAddSessionSuccesses
	* kMaxTrackedSessionRemoves;
constexpr auto kRemoveSessionAfterTimeouts = 4;
constexpr auto kResetDownloadPrioritiesTimeout = crl::time(200);
constexpr auto kBadRequestDurationThreshold = 8 * crl::time(1000);

// Each (session remove by timeouts) we wait for time:
// kRetryAddSessionTimeout * max(removesCount, kMaxTrackedSessionRemoves)
// and for successes in all remaining sessions:
// kRetryAddSessionSuccesses * max(removesCount, kMaxTrackedSessionRemoves)

} // namespace

void DownloadManagerMtproto::Queue::enqueue(
		not_null<Task*> task,
		int priority) {
	const auto position = ranges::find_if(_tasks, [&](const Enqueued &task) {
		return task.priority <= priority;
	}) - begin(_tasks);
	const auto now = ranges::find(_tasks, task, &Enqueued::task);
	const auto i = [&] {
		if (now != end(_tasks)) {
			(now->priority = priority);
			return now;
		}
		_tasks.push_back({ task, priority });
		return end(_tasks) - 1;
	}();
	const auto j = begin(_tasks) + position;
	if (j < i) {
		std::rotate(j, i, i + 1);
	} else if (j > i + 1) {
		std::rotate(i, i + 1, j);
	}
}

void DownloadManagerMtproto::Queue::remove(not_null<Task*> task) {
	_tasks.erase(ranges::remove(_tasks, task, &Enqueued::task), end(_tasks));
}

void DownloadManagerMtproto::Queue::resetGeneration() {
	const auto from = ranges::find(_tasks, 0, &Enqueued::priority);
	for (auto &task : ranges::make_subrange(from, end(_tasks))) {
		if (task.priority) {
			Assert(task.priority == -1);
			break;
		}
		task.priority = -1;
		Test::DownloadTaskDemoted(task.task.get());
	}
}

bool DownloadManagerMtproto::Queue::empty() const {
	return _tasks.empty();
}

auto DownloadManagerMtproto::Queue::nextTask(bool onlyHighestPriority) const
-> Task* {
	if (_tasks.empty()) {
		return nullptr;
	}
	const auto highestPriority = _tasks.front().priority;
	const auto notHighestPriority = [&](const Enqueued &enqueued) {
		return (enqueued.priority != highestPriority);
	};
	const auto till = (onlyHighestPriority && highestPriority > 0)
		? ranges::find_if(_tasks, notHighestPriority)
		: end(_tasks);
	const auto readyToRequest = [&](const Enqueued &enqueued) {
		return enqueued.task->readyForNativeDispatch();
	};
	const auto first = ranges::find_if(
		ranges::make_subrange(begin(_tasks), till),
		readyToRequest);
	const auto selected = (first != till) ? first->task.get() : nullptr;
	Test::ObserveDownloadCandidates(_tasks, selected, onlyHighestPriority);
	return selected;
}

void DownloadManagerMtproto::Queue::removeSession(int index) {
	for (const auto &enqueued : _tasks) {
		enqueued.task->removeSession(index);
	}
}

DownloadManagerMtproto::DcSessionBalanceData::DcSessionBalanceData()
: maxWaitedAmount(kStartWaitedInSession) {
}

DownloadManagerMtproto::DcBalanceData::DcBalanceData()
: sessions(kStartSessionsCount) {
}

DownloadManagerMtproto::DownloadManagerMtproto(not_null<ApiWrap*> api)
: _api(api)
, _resetGenerationTimer([=] { resetGeneration(); })
, _killSessionsTimer([=] { killSessions(); })
, _managedRetryTimer([=] { expireManagedRetryDeadlines(); })
, _bandwidthTimer([=] {
	_bandwidthWakeAt = 0;
	checkSendNext();
}) {
	_api->instance().setFileDownloadMigrationHandler([weak = base::make_weak(this)](
			mtpRequestId request, MTP::DcId dc) {
		return weak && weak->fileMigrated(request, dc);
	});
	_api->instance().restartsByTimeout(
	) | rpl::filter([](MTP::ShiftedDcId shiftedDcId) {
		return MTP::isDownloadDcId(shiftedDcId);
	}) | rpl::on_next([=](MTP::ShiftedDcId shiftedDcId) {
		sessionTimedOut(
			MTP::BareDcId(shiftedDcId),
			MTP::GetDcIdShift(shiftedDcId) - MTP::kBaseDownloadDcShift);
	}, _lifetime);
}

DownloadManagerMtproto::~DownloadManagerMtproto() {
	killSessions();
}

void DownloadManagerMtproto::enqueue(not_null<Task*> task, int priority) {
	const auto dcId = task->dcId();
	auto &queue = _queues[dcId];
	queue.enqueue(task, priority);
	auto &presence = task->_documentPayloadPresence;
	const auto wasActive = presence.active();
	presence.queued = true;
	updateDocumentPayloadTasks(task, wasActive);
	Test::DownloadTaskQueued(task.get(), priority);
	if (!_resetGenerationTimer.isActive()) {
		_resetGenerationTimer.callOnce(kResetDownloadPrioritiesTimeout);
	}
	checkSendNext(dcId);
}

void DownloadManagerMtproto::remove(not_null<Task*> task) {
	const auto dcId = task->dcId();
	auto &queue = _queues[dcId];
	queue.remove(task);
	auto &presence = task->_documentPayloadPresence;
	const auto wasActive = presence.active();
	presence.queued = false;
	updateDocumentPayloadTasks(task, wasActive);
	Test::DownloadTaskRemoved(task.get());
	checkSendNext(dcId);
}

void DownloadManagerMtproto::updateDocumentPayloadTasks(
		not_null<Task*> task,
		bool wasActive) {
	const auto active = task->_documentPayloadPresence.active();
	if (active && !wasActive) {
		_documentPayloadTasks.insert(task.get());
	} else if (wasActive && !active) {
		_documentPayloadTasks.remove(task.get());
	}
}

void DownloadManagerMtproto::resetGeneration() {
	_resetGenerationTimer.cancel();
	for (auto &[dcId, queue] : _queues) {
		queue.resetGeneration();
	}
}

void DownloadManagerMtproto::checkSendNext() {
	for (const auto &[dcId, queue] : _queues) {
		if (!queue.empty()) {
			_sendAgain.insert(dcId);
		}
	}
	if (!_sendAgain.empty()) {
		checkSendNext(*_sendAgain.begin());
	}
}

void DownloadManagerMtproto::checkSendNext(MTP::DcId dcId) {
	_sendAgain.insert(dcId);
	if (_sending) {
		return;
	}
	_sending = true;
	while (!_sendAgain.empty()) {
		refreshManagedRoutes();
		const auto dc = *_sendAgain.begin();
		_sendAgain.remove(dc);
		while (trySendNextPart(dc, _queues[dc])) {
		}
	}
	_sending = false;
}

void DownloadManagerMtproto::checkSendNextAfterSuccess(MTP::DcId dcId) {
	checkSendNext(dcId);
}

int DownloadManagerMtproto::availableSession(MTP::DcId dcId) const {
	const auto balance = _balanceData.find(dcId);
	if (balance == end(_balanceData)) {
		return -1;
	}
	const auto &sessions = balance->second.sessions;
	const auto project = [](const DcSessionBalanceData &data) {
		return (data.requested < data.maxWaitedAmount)
			? data.requested : kMaxWaitedInSession;
	};
	const auto best = ranges::min_element(sessions, ranges::less(), project);
	return (best->requested + kDownloadPartSize <= best->maxWaitedAmount)
		? int(best - begin(sessions)) : -1;
}

bool DownloadManagerMtproto::trySendNextPart(
		MTP::DcId dcId,
		Queue &queue,
		const QUuid &turn) {
	const auto &balanceData = _balanceData[dcId];
	const auto bestIndex = availableSession(dcId);
	Test::ObserveDownloadWindows(
		&api().session(), dcId, balanceData.sessions, bestIndex, balanceData.totalRequested);
	if (bestIndex < 0) {
		return false;
	}
	const auto onlyHighestPriority = (balanceData.totalRequested > 0);
	if (!_managed.empty()) {
		auto selected = static_cast<Task*>(nullptr);
		auto ticket = DownloadDispatchTicket();
		auto native = static_cast<Task*>(nullptr);
		auto &manager = Core::App().downloadManager();
		const auto global = manager.bandwidth().globalRate();
		const auto now = crl::now();
		auto globalReady = false;
		const auto &tasks = queue.tasks();
		for (const auto &entry : tasks) {
			const auto task = entry.task.get();
			if (!native && task->readyForNativeDispatch()) {
				native = task;
			}
			const auto managed = _managed.find(task->managedJob());
			if (managed == end(_managed) || !task->readyForManagedDispatch()
				|| !managedCapacity(managed->second, managed->first)) {
				continue;
			}
			const auto wait = manager.bandwidth().wait(*managed->second.bandwidth, now);
			if (global && turn.isNull()) {
				if (wait >= 0) {
					manager.wakeBandwidth(wait);
					globalReady = globalReady || !wait;
				}
				continue;
			} else if (!turn.isNull() && turn != managed->first) {
				continue;
			} else if (wait) {
				if (wait > 0 && (!_bandwidthWakeAt || now + wait < _bandwidthWakeAt)) {
					_bandwidthWakeAt = now + wait;
					_bandwidthTimer.callOnce(wait);
				}
				continue;
			}
			const auto next = NextDownloadDispatchTicket(queue.cursor,
				managed->second.sequence, ManagedDownloadWeight(managed->second.priority));
			if (!selected || EarlierDownloadDispatch(queue.cursor, next, ticket)) {
				selected = task;
				ticket = next;
			}
		}
		const auto useNative = turn.isNull() && native
			&& (queue.nativeTurn || (!selected && !globalReady));
		const auto task = useNative ? native : selected;
		Test::ObserveDownloadCandidates(tasks, task, onlyHighestPriority);
		if (!task) {
			return false;
		}
		const auto weak = base::make_weak(task);
		if (!task->loadPart(bestIndex, !useNative, useNative)) {
			return false;
		}
		auto &current = _queues[dcId];
		current.nativeTurn = !useNative;
		if (!useNative) {
			current.cursor = ticket;
			if (weak) {
				Test::DownloadTaskEvent(weak.get(), "managed_dispatch", ticket.first, int(bestIndex));
			}
		}
		return true;
	}
	const auto preferred = queue.nextTask(onlyHighestPriority);
	if (const auto task = preferred ? preferred
		: (_manageDownloads && onlyHighestPriority) ? queue.nextTask(false) : nullptr) {
		return task->loadPart(bestIndex, false, true);
	}
	return false;
}

void DownloadManagerMtproto::visitBandwidthCandidates(
		Fn<void(MTP::DcId, const QUuid &, quint64, int, crl::time)> visit) {
	const auto now = crl::now();
	auto &bandwidth = Core::App().downloadManager().bandwidth();
	for (const auto &[dc, queue] : _queues) {
		if (queue.empty() || availableSession(dc) < 0) {
			continue;
		}
		for (const auto &entry : queue.tasks()) {
			const auto task = entry.task.get();
			const auto id = task->managedJob();
			const auto i = _managed.find(id);
			if (i != end(_managed) && task->readyForManagedDispatch()
				&& managedCapacity(i->second, id)) {
				visit(dc, id, i->second.bandwidth->sequence,
					ManagedDownloadWeight(i->second.priority),
					bandwidth.wait(*i->second.bandwidth, now));
			}
		}
	}
}

bool DownloadManagerMtproto::dispatchBandwidth(MTP::DcId dc, const QUuid &id) {
	if (_sending) {
		return false;
	}
	_sending = true;
	const auto sent = trySendNextPart(dc, _queues[dc], id);
	_sending = false;
	if (sent || !_sendAgain.empty()) {
		checkSendNext(dc);
	}
	return sent;
}

void DownloadManagerMtproto::reconsiderManagedDownloads(bool enabled) {
	const auto changed = std::exchange(_manageDownloads, enabled) != enabled;
	const auto &config = api().session().appConfig();
	_smallDownloadLimit = DownloadDcLimit(config.get(u"small_queue_max_active_operations_count"_q, 0.0),
		_smallDownloadLimit);
	_largeDownloadLimit = DownloadDcLimit(config.get(u"large_queue_max_active_operations_count"_q, 0.0),
		_largeDownloadLimit);
	if (enabled || !_managed.empty()) {
		Test::DownloadDcEvent(&api().session(), 0, "admission_small_limit", _smallDownloadLimit);
		Test::DownloadDcEvent(&api().session(), 0, "admission_large_limit", _largeDownloadLimit);
		checkSendNext();
		managedWorkChanged();
	} else if (changed) {
		checkSendNext();
	}
}

bool DownloadManagerMtproto::nativeCapacity(const Task &task, MTP::DcId route) const {
	const auto document = task.documentObjectId();
	if ((!_manageDownloads && _managed.empty()) || !document) {
		return true;
	}
	const auto logical = task.dcId();
	const auto size = task.downloadSize();
	if (std::any_of(begin(task._sentRequests), end(task._sentRequests), [&](const auto &entry) {
		return entry.second.payload && DownloadUsesDc(logical, entry.second.route, route);
	})) {
		return true;
	}
	auto occupancy = DownloadFileOccupancy(document, size, logical, route);
	for (const auto &[id, job] : _managed) {
		occupancy.reserve(job.document, job.size, job.logical, job.routed);
	}
	for (const auto other : _documentPayloadTasks) {
		const auto loaded = other->documentObjectId();
		const auto loadedSize = other->downloadSize();
		for (const auto &[request, data] : other->_sentRequests) {
			if (data.payload) {
				occupancy.add(loaded, loadedSize, other->dcId(), data.route);
			}
		}
	}
	return occupancy.fits(SmallDownload(size) ? _smallDownloadLimit : _largeDownloadLimit);
}

bool DownloadManagerMtproto::managedCapacity(
		const Managed &candidate,
		const QUuid &id,
		bool replay) const {
	if (candidate.suspending || !candidate.logical || managedRetryUntil(candidate.document)) {
		return false;
	}
	auto occupancy = DownloadFileOccupancy(candidate.document, candidate.size,
		candidate.logical, candidate.routed);
	for (const auto &[key, job] : _managed) {
		if (key != id && job.document != candidate.document
			&& occupancy.competes(job.document, job.size, job.logical, job.routed)
			&& (job.sequence < candidate.sequence || (!replay && managedHasRequests(key)))) {
			occupancy.add(job.document, job.size, job.logical, job.routed);
		}
	}
	for (const auto task : _documentPayloadTasks) {
		const auto document = task->documentObjectId();
		const auto size = task->downloadSize();
		if (document != candidate.document && SmallDownload(size) != SmallDownload(candidate.size)) {
			continue;
		}
		const auto logical = task->dcId();
		for (const auto &[request, data] : task->_sentRequests) {
			if (!data.payload || !occupancy.competes(document, size, logical, data.route)) {
				continue;
			}
			if (!data.managedOnly()) {
				occupancy.add(document, size, logical, data.route);
			} else if (document != candidate.document) {
				const auto managed = _managed.find(data.managed);
				if ((managed != end(_managed) && managed->second.sequence < candidate.sequence)
					|| (!replay && (!data.bandwidth || !data.bandwidth->canDrain()))) {
					occupancy.add(document, size, logical, data.route);
				}
			}
		}
	}
	return occupancy.fits(SmallDownload(candidate.size) ? _smallDownloadLimit : _largeDownloadLimit);
}

bool DownloadManagerMtproto::canReserveManaged(
		DocumentId document, MTP::DcId logical, MTP::DcId routed, int64 size) const {
	return std::none_of(begin(_managed), end(_managed), [&](const auto &entry) {
		return entry.second.document == document;
	}) && managedCapacity({
		.document = document, .logical = logical, .routed = routed,
		.size = size, .sequence = _managedSequence + 1,
	}, {});
}

bool DownloadManagerMtproto::reserveManaged(
		const PendingDownload &job, MTP::DcId logical, MTP::DcId routed) {
	if (_managed.contains(job.file.id) || !canReserveManaged(job.document, logical, routed, job.file.size)) {
		return false;
	}
	_managed.emplace(job.file.id, Managed{
		.document = job.document, .logical = logical, .routed = routed,
		.size = job.file.size, .priority = job.queue->priority, .sequence = ++_managedSequence,
		.bandwidth = Core::App().downloadManager().bandwidth().createJob(
			job.queue->bytesPerSecond, crl::now()),
	});
	Test::DownloadJobEvent(&api().session(), job.file.id, "permit_acquire", logical, routed);
	Test::DownloadJobEvent(&api().session(), job.file.id, "bandwidth_job_rate", job.queue->bytesPerSecond);
	refreshManagedRoutes();
	return true;
}

void DownloadManagerMtproto::releaseManaged(const QUuid &id) {
	if (const auto i = _managed.find(id); i != end(_managed)) {
		Core::App().downloadManager().bandwidth().revoke(*i->second.bandwidth);
		_managed.erase(i);
		Test::DownloadJobEvent(&api().session(), id, "permit_release");
		if (!_manageDownloads && _managed.empty()) {
			crl::on_main(this, [=] { checkSendNext(); });
		} else {
			managedWorkChanged();
		}
	}
}

void DownloadManagerMtproto::setManagedPriority(const QUuid &id, DownloadQueuePriority priority) {
	if (const auto i = _managed.find(id); i != end(_managed)) {
		i->second.priority = priority;
		checkSendNext(i->second.logical);
	}
}

void DownloadManagerMtproto::wakeBandwidthRequests(const QUuid &id) {
	auto sessions = base::flat_set<MTP::ShiftedDcId>();
	for (const auto &[dc, queue] : _queues) {
		for (const auto &entry : queue.tasks()) {
			for (const auto &[request, data] : entry.task->_sentRequests) {
				if (data.bandwidth && (id.isNull() || data.bandwidthJob == id)
					&& data.bandwidth->blockReason()) {
					sessions.insert(MTP::downloadDcId(data.route, data.sessionIndex));
				}
			}
		}
	}
	for (const auto session : sessions) {
		api().instance().wakeExistingSession(session);
	}
}

void DownloadManagerMtproto::bandwidthPolicyChanged() {
	wakeBandwidthRequests();
	managedWorkChanged();
}

void DownloadManagerMtproto::restoreDownloadRetryDeadlines() {
	auto &session = api().session();
	auto &local = session.local();
	local.startMandatoryWaits(MandatoryWaitScope::Download, session.uniqueId());
	local.downloadWaitChanges() | rpl::on_next([=] {
		refreshManagedRoutes();
		if (!_manageDownloads && _managed.empty()) {
			checkSendNext();
		} else {
			managedWorkChanged();
		}
	}, _lifetime);
	refreshManagedRoutes();
}

void DownloadManagerMtproto::networkRestored() {
	Test::DownloadDcEvent(&api().session(), 0, "managed_network_restored", int(_managed.size()));
	wakeBandwidthRequests();
	managedWorkChanged();
}

void DownloadManagerMtproto::setManagedBandwidth(const QUuid &id, qint64 rate) {
	if (const auto i = _managed.find(id); i != end(_managed)) {
		Core::App().downloadManager().bandwidth().setRate(
			*i->second.bandwidth, rate, crl::now());
		wakeBandwidthRequests(id);
		managedWorkChanged();
	}
}

int DownloadManagerMtproto::managedBandwidthBlock(const QUuid &id) const {
	const auto i = _managed.find(id);
	if (i == end(_managed) || !managedCapacity(i->second, id)) {
		return 0;
	}
	const auto queue = _queues.find(i->second.logical);
	if (queue == end(_queues)) {
		return 0;
	}
	auto reason = 0;
	for (const auto &entry : queue->second.tasks()) {
		const auto task = entry.task.get();
		if (task->managedJob() != id) {
			continue;
		}
		for (const auto &[request, data] : task->_sentRequests) {
			if (data.managed == id && data.bandwidth) {
				reason |= data.bandwidth->blockReason();
			}
		}
		if (task->readyForManagedDispatch() && availableSession(i->second.logical) >= 0) {
			reason |= Core::App().downloadManager().bandwidth().observeBlock(
				*i->second.bandwidth, crl::now());
		}
	}
	return reason;
}

bool DownloadManagerMtproto::managedCanSend(const QUuid &id) const {
	const auto i = _managed.find(id);
	return i != end(_managed) && managedCapacity(i->second, id);
}

bool DownloadManagerMtproto::managedHasRequests(const QUuid &id) const {
	const auto i = _managed.find(id);
	const auto queue = (i != end(_managed)) ? _queues.find(i->second.logical) : end(_queues);
	return queue != end(_queues) && std::any_of(begin(queue->second.tasks()), end(queue->second.tasks()),
		[&](const auto &entry) { return entry.task->ownsManagedRequest(id); });
}

MTP::DcId DownloadManagerMtproto::managedRoute(const QUuid &id) const {
	const auto i = _managed.find(id);
	return (i != end(_managed)) ? i->second.routed : 0;
}

bool DownloadManagerMtproto::managedRequestsWaiting(const QUuid &id) const {
	const auto permit = _managed.find(id);
	if (permit == end(_managed)) {
		return false;
	}
	const auto queue = _queues.find(permit->second.logical);
	if (queue == end(_queues)) {
		return false;
	}
	auto waiting = false;
	const auto now = crl::now();
	for (const auto &entry : queue->second.tasks()) {
		for (const auto &[request, data] : entry.task->_sentRequests) {
			if (data.managed == id) {
				if (api().instance().fileDownloadRetryDeadline(request) <= now) {
					return false;
				}
				waiting = true;
			}
		}
	}
	return waiting;
}

bool DownloadManagerMtproto::freezeManagedDrain(const QUuid &id) {
	const auto permit = _managed.find(id);
	if (permit == end(_managed)) {
		return true;
	}
	const auto queue = _queues.find(permit->second.logical);
	if (queue == end(_queues)) {
		return true;
	}
	permit->second.suspending = true;
	refreshManagedRoutes();
	for (const auto &entry : queue->second.tasks()) {
		for (const auto &[request, data] : entry.task->_sentRequests) {
			if (data.managed == id && !data.playback
				&& !(data.bandwidth ? data.bandwidth->canDrain()
					: api().instance().fileDownloadRetryDeadline(request) > crl::now())) {
				permit->second.suspending = false;
				refreshManagedRoutes();
				return false;
			}
		}
	}
	return true;
}

bool DownloadManagerMtproto::managedRefreshing(const QUuid &id) const {
	const auto permit = _managed.find(id);
	const auto queue = (permit == end(_managed)) ? end(_queues) : _queues.find(permit->second.logical);
	return queue != end(_queues) && ranges::any_of(queue->second.tasks(), [&](const auto &entry) {
		return ranges::any_of(entry.task->_sentRequests, [&](const auto &request) {
			return request.second.managed == id && request.second.refreshing;
		});
	});
}

crl::time DownloadManagerMtproto::managedRetryUntil(DocumentId document) const {
	if (!document) {
		return 0;
	}
	const auto i = _managedRetryDeadlines.find(document);
	const auto &session = api().session();
	const auto until = std::max(i != end(_managedRetryDeadlines) ? i->second : crl::time(0),
		session.local().mandatoryWaitUntil(MandatoryWaitScope::Download, session.uniqueId(), document,
			_manageDownloads || !_managed.empty()));
	return until > crl::now() ? until : 0;
}

void DownloadManagerMtproto::preserveManagedRetry(DocumentId document, mtpRequestId request) {
	const auto deadline = api().instance().fileDownloadRetryDeadline(request);
	if (deadline > crl::now()) {
		Test::DownloadRpcEvent(request, "permit_retry_deadline");
		rememberManagedRetry(document, deadline);
	}
}

void DownloadManagerMtproto::rememberManagedRetry(
		DocumentId document,
		crl::time deadline,
		bool mandatory) {
	const auto now = crl::now();
	if (document && deadline > now) {
		if (mandatory) {
			auto &session = api().session();
			session.local().rememberMandatoryWait(
				MandatoryWaitScope::Download, session.uniqueId(), document, deadline);
		} else {
			auto &until = _managedRetryDeadlines[document];
			until = std::max(until, deadline);
		}
		Test::DownloadFileEvent(&api().session(), document, "managed_retry_deadline", deadline - now, mandatory);
		refreshManagedRoutes();
		expireManagedRetryDeadlines();
	}
}

void DownloadManagerMtproto::expireManagedRetryDeadlines() {
	const auto now = crl::now();
	auto next = crl::time(0);
	auto expired = false;
	for (auto i = begin(_managedRetryDeadlines); i != end(_managedRetryDeadlines);) {
		if (i->second <= now) {
			expired = true;
			Test::DownloadFileEvent(&api().session(), i->first, "managed_retry_expired");
			i = _managedRetryDeadlines.erase(i);
		} else {
			next = next ? std::min(next, i->second) : i->second;
			++i;
		}
	}
	_managedRetryTimer.cancel();
	if (next) {
		_managedRetryTimer.callOnce(std::min(next - now, crl::time(kDownloadRetryTimerMaximum)));
	}
	if (expired && !_manageDownloads && _managed.empty()) {
		checkSendNext();
	}
	managedWorkChanged();
}

void DownloadManagerMtproto::refreshManagedRoutes() {
	const auto &session = api().session();
	const auto haveWaits = !_managedRetryDeadlines.empty()
		|| session.local().hasMandatoryWaits(MandatoryWaitScope::Download, session.uniqueId());
	if (_managed.empty() && !haveWaits) {
		return;
	}
	auto wake = base::flat_set<MTP::ShiftedDcId>();
	auto routes = base::flat_map<std::pair<QUuid, MTP::DcId>, std::pair<bool, bool>>();
	for (const auto &[logical, queue] : _queues) {
		for (const auto &entry : queue.tasks()) {
			for (const auto &[id, data] : entry.task->_sentRequests) {
				if (!data.bandwidth) {
					continue;
				}
				if (haveWaits) {
					const auto until = managedRetryUntil(entry.task->documentObjectId());
					if (until) {
						data.bandwidth->deferUntil(until);
					}
				}
				if (!data.managedOnly()) {
					continue;
				}
				const auto [route, added] = routes.emplace(
					std::pair(data.managed, data.route), std::pair(false, false));
				if (added) {
					if (const auto permit = _managed.find(data.managed)
						; permit != end(_managed) && !permit->second.suspending) {
						auto candidate = permit->second;
						candidate.routed = data.route;
						route->second = { managedCapacity(candidate, data.managed),
							managedCapacity(candidate, data.managed, true) };
					}
				}
				const auto [fresh, replay] = route->second;
				if (data.bandwidth->setRouteAllowed(fresh, replay)) {
					Test::DownloadRpcEvent(id, "managed_replay_route", int(fresh) | (int(replay) << 1), data.route);
					if (fresh || replay) {
						wake.insert(MTP::downloadDcId(data.route, data.sessionIndex));
					}
				}
			}
		}
	}
	for (const auto shifted : wake) {
		api().instance().wakeExistingSession(shifted);
	}
}

void DownloadManagerMtproto::managedRouteChanged(const QUuid &id, MTP::DcId dc) {
	if (const auto i = _managed.find(id); i != end(_managed) && i->second.routed != dc) {
		i->second.routed = dc;
		Test::DownloadJobEvent(&api().session(), id, "permit_route", i->second.logical, dc);
		refreshManagedRoutes();
		managedWorkChanged();
	}
}

void DownloadManagerMtproto::managedWorkChanged() {
	if ((!_manageDownloads && _managed.empty()) || std::exchange(_managedWake, true)) {
		return;
	}
	crl::on_main(this, [=] {
		_managedWake = false;
		checkSendNext();
		_managedChanges.fire({});
	});
}

bool DownloadManagerMtproto::fileMigrated(mtpRequestId request, MTP::DcId dc) {
	for (const auto &[logical, queue] : _queues) {
		for (const auto &entry : queue.tasks()) {
			if (entry.task->_sentRequests.contains(request)) {
				return entry.task->fileMigrated(request, dc);
			}
		}
	}
	return false;
}

int DownloadManagerMtproto::changeRequestedAmount(
		MTP::DcId dcId,
		int index,
		int delta) {
	const auto i = _balanceData.find(dcId);
	Assert(i != _balanceData.end());
	Assert(index < i->second.sessions.size());
	const auto result = (i->second.sessions[index].requested += delta);
	i->second.totalRequested += delta;
	const auto findNonEmptySession = [](const DcBalanceData &data) {
		using namespace rpl::mappers;
		return ranges::find_if(
			data.sessions,
			_1 > 0,
			&DcSessionBalanceData::requested);
	};
	if (delta > 0) {
		killSessionsCancel(dcId);
	} else if (findNonEmptySession(i->second) == end(i->second.sessions)) {
		killSessionsSchedule(dcId);
	}
	return result;
}

void DownloadManagerMtproto::requestSucceeded(
		MTP::DcId dcId,
		int index,
		int amountAtRequestStart,
		crl::time timeAtRequestStart,
		bool floodDelayed) {
	using namespace rpl::mappers;

	const auto i = _balanceData.find(dcId);
	Assert(i != end(_balanceData));
	auto &dc = i->second;
	Assert(index < dc.sessions.size());
	auto &data = dc.sessions[index];
	const auto overloaded = (timeAtRequestStart <= dc.lastSessionRemove)
		|| (amountAtRequestStart > data.maxWaitedAmount);
	const auto parts = amountAtRequestStart / kDownloadPartSize;
	const auto duration = (crl::now() - timeAtRequestStart);
	DEBUG_LOG(("Download (%1,%2) request done, duration: %3, parts: %4%5%6")
		.arg(dcId)
		.arg(index)
		.arg(duration)
		.arg(parts)
		.arg(overloaded ? " (overloaded)" : "")
		.arg(floodDelayed ? " (flood-delayed)" : ""));
	if (overloaded || floodDelayed) {
		return;
	}

	if (duration >= kBadRequestDurationThreshold) {
		DEBUG_LOG(("Duration too large, signaling time out."));
		crl::on_main(this, [=] {
			sessionTimedOut(dcId, index);
		});
		return;
	}
	if (amountAtRequestStart == data.maxWaitedAmount
		&& data.maxWaitedAmount < kMaxWaitedInSession) {
		data.maxWaitedAmount = std::min(
			data.maxWaitedAmount + kDownloadPartSize,
			kMaxWaitedInSession);
		DEBUG_LOG(("Download (%1,%2) increased max waited amount %3."
			).arg(dcId
			).arg(index
			).arg(data.maxWaitedAmount));
	}
	data.successes = std::min(data.successes + 1, kMaxTrackedSuccesses);
	const auto notEnough = ranges::any_of(
		dc.sessions,
		_1 < (dc.sessionRemoveTimes + 1) * kRetryAddSessionSuccesses,
		&DcSessionBalanceData::successes);
	if (notEnough) {
		return;
	}
	for (auto &session : dc.sessions) {
		session.successes = 0;
	}
	if (dc.timeouts > 0) {
		--dc.timeouts;
		return;
	} else if (dc.sessions.size() == kMaxSessionsCount) {
		return;
	}
	const auto now = crl::now();
	const auto delay = (dc.sessionRemoveTimes + 1) * kRetryAddSessionTimeout;
	if (dc.lastSessionRemove && now < dc.lastSessionRemove + delay) {
		return;
	}
	dc.sessions.emplace_back();
	DEBUG_LOG(("Download (%1,%2) adding, now sessions: %3"
		).arg(dcId
		).arg(dc.sessions.size() - 1
		).arg(dc.sessions.size()));
}

int DownloadManagerMtproto::chooseSessionIndex(MTP::DcId dcId) const {
	const auto i = _balanceData.find(dcId);
	Assert(i != end(_balanceData));
	const auto &sessions = i->second.sessions;
	const auto j = ranges::min_element(
		sessions,
		ranges::less(),
		&DcSessionBalanceData::requested);
	return (j - begin(sessions));
}

void DownloadManagerMtproto::sessionTimedOut(MTP::DcId dcId, int index) {
	const auto i = _balanceData.find(dcId);
	if (i == end(_balanceData)) {
		return;
	}
	auto &dc = i->second;
	if (index >= dc.sessions.size()) {
		return;
	}
	DEBUG_LOG(("Download (%1,%2) session timed-out.").arg(dcId).arg(index));
	Test::DownloadDcEvent(&api().session(), dcId, "session_timeout", index);
	for (auto &session : dc.sessions) {
		session.successes = 0;
	}
	if (dc.sessions.size() == kStartSessionsCount
		|| ++dc.timeouts < kRemoveSessionAfterTimeouts) {
		return;
	}
	dc.timeouts = 0;
	removeSession(dcId);
}

void DownloadManagerMtproto::removeSession(MTP::DcId dcId) {
	auto &dc = _balanceData[dcId];
	Assert(dc.sessions.size() > kStartSessionsCount);
	const auto index = int(dc.sessions.size() - 1);
	DEBUG_LOG(("Download (%1,%2) removing, now sessions: %3"
		).arg(dcId
		).arg(index
		).arg(index));
	auto &queue = _queues[dcId];
	if (dc.sessionRemoveIndex == index) {
		dc.sessionRemoveTimes = std::min(
			dc.sessionRemoveTimes + 1,
			kMaxTrackedSessionRemoves);
	} else {
		dc.sessionRemoveIndex = index;
		dc.sessionRemoveTimes = 1;
	}
	auto &session = dc.sessions.back();

	// Make sure we don't send anything to that session while redirecting.
	session.requested += kMaxWaitedInSession * kMaxSessionsCount;
	queue.removeSession(index);
	Assert(session.requested == kMaxWaitedInSession * kMaxSessionsCount);

	dc.sessions.pop_back();
	// A part migrated here from another datacenter keeps the session alive.
	if (!api().instance().killSessionIfIdle(MTP::downloadDcId(dcId, index))
		&& !dc.totalRequested) {
		killSessionsSchedule(dcId, true);
	}

	dc.lastSessionRemove = crl::now();
}

void DownloadManagerMtproto::killSessionsSchedule(MTP::DcId dcId, bool retry) {
	if (!_killSessionsWhen.contains(dcId)) {
		_killSessionsWhen.emplace(dcId, KillSessionsWhen{
			.when = crl::now() + kKillSessionTimeout,
			.retry = retry,
		});
	}
	if (!_killSessionsTimer.isActive()) {
		_killSessionsTimer.callOnce(kKillSessionTimeout + 5);
	}
}

void DownloadManagerMtproto::killSessionsCancel(MTP::DcId dcId) {
	_killSessionsWhen.erase(dcId);
	if (_killSessionsWhen.empty()) {
		_killSessionsTimer.cancel();
	}
}

void DownloadManagerMtproto::killSessions() {
	const auto now = crl::now();
	auto left = kKillSessionTimeout;
	for (auto i = begin(_killSessionsWhen); i != end(_killSessionsWhen); ) {
		auto &entry = i->second;
		if (entry.when <= now) {
			if (killSessions(i->first, entry.retry)) {
				i = _killSessionsWhen.erase(i);
				continue;
			}
			entry.when = now + kKillSessionTimeout;
			entry.retry = true;
		}
		if (entry.when - now < left) {
			left = entry.when - now;
		}
		++i;
	}
	if (!_killSessionsWhen.empty()) {
		_killSessionsTimer.callOnce(left);
	}
}

bool DownloadManagerMtproto::killSessions(MTP::DcId dcId, bool retry) {
	const auto i = _balanceData.find(dcId);
	if (i == end(_balanceData)) {
		return true;
	}
	auto &dc = i->second;
	Assert(dc.totalRequested == 0);
	if (!retry) {
		auto sessions = base::take(dc.sessions);
		dc = DcBalanceData();
		for (auto &session : sessions) {
			Assert(session.requested == 0);
			session = DcSessionBalanceData();
		}
		dc.sessions = base::take(sessions);
	}
	auto &instance = api().instance();
	auto allRetired = true;
	for (auto j = 0; j != kMaxSessionsCount; ++j) {
		if (!instance.killSessionIfIdle(MTP::downloadDcId(dcId, j))) {
			allRetired = false;
		}
	}
	return allRetired;
}

DownloadMtprotoTask::DownloadMtprotoTask(
	not_null<DownloadManagerMtproto*> owner,
	const StorageFileLocation &location,
	Data::FileOrigin origin)
: _owner(owner)
, _dcId(location.dcId())
, _location({ location })
, _origin(origin) {
	Test::RegisterDownloadTask(this, &api().session());
}

DownloadMtprotoTask::DownloadMtprotoTask(
	not_null<DownloadManagerMtproto*> owner,
	MTP::DcId dcId,
	const Location &location)
: _owner(owner)
, _dcId(dcId)
, _location(location) {
	Test::RegisterDownloadTask(this, &api().session());
}

DownloadMtprotoTask::~DownloadMtprotoTask() {
	cancelAllRequests();
	_owner->remove(this);
	Test::DownloadTaskDestroyed(this);
}

MTP::DcId DownloadMtprotoTask::dcId() const {
	return _dcId;
}

Data::FileOrigin DownloadMtprotoTask::fileOrigin() const {
	return _origin;
}

uint64 DownloadMtprotoTask::objectId() const {
	if (const auto v = std::get_if<StorageFileLocation>(&_location.data)) {
		return v->objectId();
	}
	return 0;
}

const DownloadMtprotoTask::Location &DownloadMtprotoTask::location() const {
	return _location;
}

void DownloadMtprotoTask::updateFileReference(const QByteArray &reference) {
	if (const auto location = std::get_if<StorageFileLocation>(&_location.data)) {
		location->refreshFileReference(reference);
	}
}

void DownloadMtprotoTask::refreshFileReferenceFrom(
		const Data::UpdatedFileReferences &updates,
		int requestId,
		const QByteArray &current) {
	if (!_sentRequests.contains(requestId)) {
		Test::DownloadTaskEvent(this, "reference_stale");
		return;
	}
	const auto &pending = _sentRequests[requestId];
	if (!pending.managed.isNull() && !Core::App().downloadManager().managedSourceCurrent(
			&api().session(), pending.managed, objectId(), downloadSize())) {
		Test::DownloadRpcEvent(requestId, "reference_source_rejected");
		if (pending.managedOnly()) {
			failRequest(requestId);
			return;
		}
		const auto offset = pending.offset;
		const auto weak = base::make_weak(this);
		cancelPartOnFail(offset, true);
		if (!weak || !_sentRequests.contains(requestId)) {
			return;
		}
		setSharedSave(offset, false, true);
	}
	if (const auto v = std::get_if<StorageFileLocation>(&_location.data)) {
		v->refreshFileReference(updates);
		if (v->fileReference() == current) {
			Test::DownloadRpcEvent(requestId, "reference_unchanged");
			failRequest(requestId);
			return;
		}
	} else {
		failRequest(requestId);
		return;
	}
	Test::DownloadRpcEvent(requestId, "reference_refreshed");
	auto retry = finishSentRequest(requestId, FinishRequestReason::Redirect);
	++retry.referenceRetries;
	makeRequest(retry);
}

QUuid DownloadMtprotoTask::managedJob() const {
	return {};
}

int64 DownloadMtprotoTask::downloadSize() const {
	return 0;
}

DocumentId DownloadMtprotoTask::documentObjectId() const {
	const auto file = std::get_if<StorageFileLocation>(&_location.data);
	return (file && file->type() == StorageFileLocation::Type::Document
		&& !file->isDocumentThumbnail()) ? file->objectId() : 0;
}

bool DownloadMtprotoTask::readyForNative() const {
	return managedJob().isNull() && readyToRequest();
}

bool DownloadMtprotoTask::readyForManaged() const {
	return readyToRequest();
}

int64 DownloadMtprotoTask::takeNativeRequestOffset() {
	return takeNextRequestOffset();
}

int64 DownloadMtprotoTask::takeManagedRequestOffset() {
	return takeNextRequestOffset();
}

bool DownloadMtprotoTask::hasPayloadPartCapacity() const {
	const auto parts = int(_sentRequests.size())
		- (_cdnHashesRequestId ? 1 : 0)
		+ int(_cdnUncheckedParts.size());
	return parts < kMaxTaskDataParts;
}

bool DownloadMtprotoTask::readyForNativeDispatch() const {
	return hasPayloadPartCapacity()
		&& !_owner->managedRetryUntil(documentObjectId())
		&& (readyForNative() || hasNativeRetry()) && _owner->nativeCapacity(*this, effectiveDc());
}

bool DownloadMtprotoTask::hasNativeRetry() const {
	return !_managedRetries.empty() && !_owner->managedRetryUntil(documentObjectId())
		&& std::any_of(begin(_managedRetries), end(_managedRetries), [](const auto &data) {
			return !data.managedOnly();
		});
}

bool DownloadMtprotoTask::readyForManagedDispatch() const {
	return hasPayloadPartCapacity() && (readyForManaged()
		|| std::any_of(begin(_managedRetries), end(_managedRetries), [&](const auto &data) {
			return data.managedOnly() && data.managed == managedJob();
		}));
}

bool DownloadMtprotoTask::ownsManagedRequest(const QUuid &id) const {
	return std::any_of(begin(_sentRequests), end(_sentRequests), [&](const auto &entry) {
		return entry.second.managed == id;
	});
}

void DownloadMtprotoTask::promotePlaybackOffset(int64 offset) {
	if (const auto i = _requestByOffset.find(offset); i != end(_requestByOffset)) {
		auto &data = _sentRequests[i->second];
		if (data.managedOnly()) {
			Test::DownloadJobEvent(&api().session(), data.managed, "permit_shared_playback");
			data.playback = true;
			if (data.bandwidth) {
				data.bandwidth->promotePlayback();
				_owner->wakeBandwidthRequests(data.managed);
				Core::App().downloadManager().wakeBandwidthSlots();
			}
			_owner->managedWorkChanged();
		}
	}
	for (auto &data : _managedRetries) {
		if (data.offset == offset && data.managedOnly()) {
			data.playback = true;
			_owner->managedWorkChanged();
		}
	}
}

void DownloadMtprotoTask::setSharedSave(int64 offset, bool save, bool playback) {
	const auto id = save ? managedJob() : QUuid();
	const auto permit = _owner->_managed.find(id);
	const auto update = [&](const RequestData &data) {
		data.managed = id;
		data.playback = playback;
		if (!id.isNull() && data.bandwidthJob.isNull()) {
			data.bandwidthJob = id;
		}
		if (data.bandwidth && permit != end(_owner->_managed) && !playback) {
			data.bandwidth->setRouteAllowed(false, false);
			data.bandwidth->setSaveOwner(permit->second.bandwidth);
		} else if (data.bandwidth && playback) {
			if (permit != end(_owner->_managed)) {
				data.bandwidth->setSaveOwner(permit->second.bandwidth, true);
			} else {
				data.bandwidth->setSaveOwner(nullptr, true);
			}
		}
	};
	if (const auto i = _requestByOffset.find(offset); i != end(_requestByOffset)) {
		const auto &data = _sentRequests[i->second];
		const auto firstManagedOwner = !id.isNull() && data.bandwidth && data.bandwidthJob.isNull();
		update(data);
		if (firstManagedOwner) {
			Test::DownloadJobEvent(&api().session(), id, "bandwidth_reserve", 0);
			Test::DownloadRpcEvent(i->second, "managed_ownership_begin");
		}
		if (!id.isNull()) {
			_owner->preserveManagedRetry(objectId(), i->second);
		}
		Test::DownloadRpcEvent(i->second, playback ? "managed_playback_join" : "managed_playback_leave",
			!id.isNull());
		if (playback) {
			_owner->wakeBandwidthRequests();
			Core::App().downloadManager().wakeBandwidthSlots();
		}
	}
	for (auto &data : _managedRetries) {
		if (data.offset == offset) {
			update(data);
		}
	}
	if (const auto i = _cdnUncheckedParts.find({ offset, 0 }); i != end(_cdnUncheckedParts)) {
		update(i->first);
	}
	_owner->managedWorkChanged();
}

bool DownloadMtprotoTask::canShareRequests() const {
	return false;
}

bool DownloadMtprotoTask::sharedSaveOffset(int64 offset) const {
	return false;
}

MTP::DcId DownloadMtprotoTask::effectiveDc() const {
	return _cdnDcId ? _cdnDcId : (_migratedDc ? _migratedDc : dcId());
}

bool DownloadMtprotoTask::fileMigrated(mtpRequestId request, MTP::DcId dc) {
	const auto i = _sentRequests.find(request);
	const auto constrainNative = (_owner->_manageDownloads || !_owner->_managed.empty())
		&& documentObjectId();
	if (!i->second.payload || (!i->second.managedOnly() && !constrainNative)) {
		i->second.route = dc;
		_owner->managedWorkChanged();
		return false;
	}
	if (dc == i->second.route || i->second.migrations >= 4) {
		const auto owner = base::make_weak(_owner.get());
		failRequest(request);
		if (owner) {
			owner->api().request(request).cancel();
		}
		return true;
	}
	if (_cdnDcId) {
		_cdnDcId = dc;
	} else {
		_migratedDc = dc;
	}
	Test::DownloadRpcEvent(request, "file_migrate", 0, dc);
	auto data = finishSentRequest(request, FinishRequestReason::Redirect);
	api().request(request).cancel();
	++data.migrations;
	if (!data.managed.isNull()) {
		_owner->managedRouteChanged(data.managed, dc);
	}
	_managedRetries.push_back(data);
	_owner->managedWorkChanged();
	return true;
}

bool DownloadMtprotoTask::loadPart(int sessionIndex, bool managed, bool nativeOnly) {
	const auto retry = std::find_if(begin(_managedRetries), end(_managedRetries), [&](const auto &data) {
		return managed ? (data.managedOnly() && managedJob() == data.managed)
			: (!data.managedOnly() && !_owner->managedRetryUntil(documentObjectId()));
	});
	if (retry != end(_managedRetries)) {
		auto data = *retry;
		_managedRetries.erase(retry);
		data.sessionIndex = sessionIndex;
		return makeRequest(data, false);
	}
	const auto offset = managed ? takeManagedRequestOffset()
		: nativeOnly ? takeNativeRequestOffset() : takeNextRequestOffset();
	return makeRequest({ .offset = offset, .sessionIndex = sessionIndex,
		.managed = (managed || sharedSaveOffset(offset)) ? managedJob() : QUuid(),
		.playback = !managed && canShareRequests() }, false);
}

void DownloadMtprotoTask::removeSession(int sessionIndex) {
	struct Redirect {
		mtpRequestId requestId = 0;
		RequestData data;
	};
	auto redirect = std::vector<Redirect>();
	for (const auto &[requestId, requestData] : _sentRequests) {
		if (requestData.sessionIndex == sessionIndex) {
			redirect.reserve(_sentRequests.size());
			redirect.push_back({ requestId, requestData });
		}
	}
	for (auto &[requestData, bytes] : _cdnUncheckedParts) {
		if (requestData.sessionIndex == sessionIndex) {
			const auto newIndex = _owner->chooseSessionIndex(dcId());
			Assert(newIndex < sessionIndex);
			requestData.sessionIndex = newIndex;
		}
	}
	for (auto &[requestId, data] : redirect) {
		const auto needMakeRequest = (requestId != _cdnHashesRequestId);
		cancelRequest(requestId);
		if (needMakeRequest) {
			const auto newIndex = _owner->chooseSessionIndex(dcId());
			Assert(newIndex < sessionIndex);
			data.sessionIndex = newIndex;
			makeRequest(data);
		}
	}
}

mtpRequestId DownloadMtprotoTask::sendRequest(
		const RequestData &requestData) {
	const auto offset = requestData.offset;
	const auto limit = Storage::kDownloadPartSize;
	const auto trackWait = !requestData.managed.isNull()
		|| _owner->_manageDownloads || !_owner->_managed.empty();
	const auto gate = requestData.bandwidth
		? Fn<crl::time()>([bandwidth = requestData.bandwidth] {
			return bandwidth->transmit(crl::now());
		})
		: Fn<crl::time()>();
	const auto parked = requestData.bandwidth
		? Fn<void(crl::time, bool)>([bandwidth = requestData.bandwidth,
			owner = base::make_weak(_owner.get()), job = requestData.bandwidthJob,
			document = documentObjectId(), trackWait](crl::time deadline, bool mandatory) {
			if (deadline) {
				bandwidth->deferUntil(deadline);
				if (owner && (trackWait || bandwidth->hasSaveOwner())) {
					owner->rememberManagedRetry(document, deadline, mandatory);
				}
			} else {
				bandwidth->park();
				if (bandwidth->hasSaveOwner()) {
					Core::App().downloadManager().wakeBandwidthSlots();
					if (owner) {
						Test::DownloadJobEvent(&owner->api().session(), job, "bandwidth_park");
						owner->managedWorkChanged();
					}
				}
			}
		})
		: Fn<void(crl::time, bool)>();
	const auto shiftedDcId = MTP::downloadDcId(
		effectiveDc(),
		requestData.sessionIndex);
	if (_cdnDcId) {
		return api().request(MTPupload_GetCdnFile(
			MTP_bytes(_cdnToken),
			MTP_long(offset),
			MTP_int(limit)
		)).done([=](const MTPupload_CdnFile &result, mtpRequestId id) {
			cdnPartLoaded(result, id);
		}).fail([=](const MTP::Error &error, mtpRequestId id) {
			cdnPartFailed(error, id);
		}).toDC(shiftedDcId).send(gate, parked);
	}
	return v::match(_location.data, [&](const WebFileLocation &location) {
		return api().request(MTPupload_GetWebFile(
			MTP_inputWebFileLocation(
				MTP_bytes(location.url()),
				MTP_long(location.accessHash())),
			MTP_int(offset),
			MTP_int(limit)
		)).done([=](const MTPupload_WebFile &result, mtpRequestId id) {
			webPartLoaded(result, id);
		}).fail([=](const MTP::Error &error, mtpRequestId id) {
			partFailed(error, id);
		}).toDC(shiftedDcId).send(gate, parked);
	}, [&](const GeoPointLocation &location) {
		return api().request(MTPupload_GetWebFile(
			MTP_inputWebFileGeoPointLocation(
				MTP_inputGeoPoint(
					MTP_flags(0),
					MTP_double(location.lat),
					MTP_double(location.lon),
					MTP_int(0)), // accuracy_radius
				MTP_long(location.access),
				MTP_int(location.width),
				MTP_int(location.height),
				MTP_int(location.zoom),
				MTP_int(location.scale)),
			MTP_int(offset),
			MTP_int(limit)
		)).done([=](const MTPupload_WebFile &result, mtpRequestId id) {
			webPartLoaded(result, id);
		}).fail([=](const MTP::Error &error, mtpRequestId id) {
			partFailed(error, id);
		}).toDC(shiftedDcId).send(gate, parked);
	}, [&](const AudioAlbumThumbLocation &location) {
		using Flag = MTPDinputWebFileAudioAlbumThumbLocation::Flag;
		const auto owner = &api().session().data();
		return api().request(MTPupload_GetWebFile(
			MTP_inputWebFileAudioAlbumThumbLocation(
				MTP_flags(Flag::f_document | Flag::f_small),
				owner->document(location.documentId)->mtpInput(),
				MTPstring(),
				MTPstring()),
			MTP_int(offset),
			MTP_int(limit)
		)).done([=](const MTPupload_WebFile &result, mtpRequestId id) {
			webPartLoaded(result, id);
		}).fail([=](const MTP::Error &error, mtpRequestId id) {
			partFailed(error, id);
		}).toDC(shiftedDcId).send(gate, parked);
	}, [&](const StorageFileLocation &location) {
		const auto reference = location.fileReference();
		return api().request(MTPupload_GetFile(
			MTP_flags(_cdnOriginOnly ? MTPupload_GetFile::Flag(0)
				: MTPupload_GetFile::Flag::f_cdn_supported),
			location.tl(api().session().userId()),
			MTP_long(offset),
			MTP_int(limit)
		)).done([=](const MTPupload_File &result, mtpRequestId id) {
			normalPartLoaded(result, id);
		}).fail([=](const MTP::Error &error, mtpRequestId id) {
			normalPartFailed(reference, error, id);
		}).toDC(shiftedDcId).send(gate, parked);
	});
}

bool DownloadMtprotoTask::setWebFileSizeHook(int64 size) {
	return true;
}

bool DownloadMtprotoTask::makeRequest(RequestData requestData, bool retry) {
	requestData.route = effectiveDc();
	requestData.payload = true;
	requestData.refreshing = false;
	requestData.playbackResponse = false;
	requestData.bandwidth.reset();
	requestData.bandwidthJob = {};
	if (_owner->managedRetryUntil(documentObjectId())
		|| (!requestData.managedOnly() && !_owner->nativeCapacity(*this, requestData.route))) {
		_managedRetries.push_back(requestData);
		_owner->managedWorkChanged();
		return false;
	}
	if (requestData.managedOnly()) {
		_owner->managedRouteChanged(requestData.managed, requestData.route);
		if (retry || !_owner->managedCanSend(requestData.managed)) {
			_managedRetries.push_back(requestData);
			_owner->managedWorkChanged();
			return false;
		}
		auto &manager = Core::App().downloadManager();
		const auto i = _owner->_managed.find(requestData.managed);
		requestData.bandwidth = manager.bandwidth().reserve(
			i->second.bandwidth, crl::now(), Test::DownloadDiagnosticsActive());
		if (!requestData.bandwidth) {
			_managedRetries.push_back(requestData);
			_owner->managedWorkChanged();
			return false;
		}
		requestData.bandwidthJob = requestData.managed;
	} else if (canShareRequests() || (documentObjectId()
		&& (_owner->_manageDownloads || !_owner->_managed.empty()))) {
		auto &bandwidth = Core::App().downloadManager().bandwidth();
		requestData.playback = true;
		requestData.bandwidth = bandwidth.playback(crl::now(), Test::DownloadDiagnosticsActive());
		if (const auto permit = _owner->_managed.find(requestData.managed); permit != end(_owner->_managed)) {
			requestData.bandwidthJob = requestData.managed;
			requestData.bandwidth->setSaveOwner(permit->second.bandwidth, true);
		}
	}
	const auto request = sendRequest(requestData);
	placeSentRequest(request, requestData);
	Test::DownloadRequestSent(this, request, requestData.offset,
		requestData.route, requestData.sessionIndex,
		_cdnDcId ? Test::DownloadRpcKind::CdnPart : Test::DownloadRpcKind::Part);
	if (!requestData.bandwidthJob.isNull() && Test::DownloadDiagnosticsActive()) {
		Test::DownloadJobEvent(&api().session(), requestData.bandwidthJob,
			"bandwidth_reserve", requestData.managedOnly() ? kDownloadPartSize : 0,
			Core::App().downloadManager().bandwidth().outstanding());
		Test::DownloadRpcEvent(request, "managed_ownership_begin");
	}
	return true;
}

void DownloadMtprotoTask::requestMoreCdnFileHashes() {
	if (_cdnHashesRequestId || _cdnUncheckedParts.empty()) {
		return;
	}

	auto requestData = _cdnUncheckedParts.cbegin()->first;
	requestData.route = _migratedDc ? _migratedDc : dcId();
	requestData.payload = false;
	const auto shiftedDcId = MTP::downloadDcId(
		requestData.route,
		requestData.sessionIndex);
	_cdnHashesRequestId = api().request(MTPupload_GetCdnFileHashes(
		MTP_bytes(_cdnToken),
		MTP_long(requestData.offset)
	)).done([=](const MTPVector<MTPFileHash> &result, mtpRequestId id) {
		getCdnFileHashesDone(result, id);
	}).fail([=](const MTP::Error &error, mtpRequestId id) {
		cdnPartFailed(error, id);
	}).toDC(shiftedDcId).send({}, observeControlRetry(requestData));
	placeSentRequest(_cdnHashesRequestId, requestData);
	Test::DownloadRequestSent(this, _cdnHashesRequestId, requestData.offset,
		requestData.route, requestData.sessionIndex, Test::DownloadRpcKind::CdnHashes);
}

Fn<void(crl::time, bool)> DownloadMtprotoTask::observeControlRetry(const RequestData &data) {
	return data.managed.isNull() ? Fn<void(crl::time, bool)>()
		: Fn<void(crl::time, bool)>([owner = base::make_weak(_owner.get()),
			document = objectId()](crl::time deadline, bool mandatory) {
			if (owner && deadline) {
				owner->rememberManagedRetry(document, deadline, mandatory);
			}
		});
}

void DownloadMtprotoTask::normalPartLoaded(
		const MTPupload_File &result,
		mtpRequestId requestId) {
	if (!_sentRequests.contains(requestId)) {
		return;
	}
	Test::DownloadRequestReply(requestId, (result.type() == mtpc_upload_file)
		? result.c_upload_file().vbytes().v.size() : -1);
	const auto requestData = finishSentRequest(
		requestId,
		FinishRequestReason::Success, (result.type() == mtpc_upload_file)
			? result.c_upload_file().vbytes().v.size() : 0);
	const auto owner = _owner;
	const auto dcId = this->dcId();
	result.match([&](const MTPDupload_fileCdnRedirect &data) {
		switchToCDN(requestData, data);
	}, [&](const MTPDupload_file &data) {
		partLoaded(requestData, data.vbytes().v);
	});

	// 'this' may be deleted at this point.
	owner->checkSendNextAfterSuccess(dcId);
}

void DownloadMtprotoTask::webPartLoaded(
		const MTPupload_WebFile &result,
		mtpRequestId requestId) {
	if (!_sentRequests.contains(requestId)) {
		return;
	}
	Test::DownloadRequestReply(requestId, result.c_upload_webFile().vbytes().v.size());
	const auto requestData = finishSentRequest(
		requestId,
		FinishRequestReason::Success, result.c_upload_webFile().vbytes().v.size());
	const auto owner = _owner;
	const auto dcId = this->dcId();
	result.match([&](const MTPDupload_webFile &data) {
		if (setWebFileSizeHook(data.vsize().v)) {
			partLoaded(requestData, data.vbytes().v);
		}
	});

	// 'this' may be deleted at this point.
	owner->checkSendNextAfterSuccess(dcId);
}

void DownloadMtprotoTask::cdnPartLoaded(const MTPupload_CdnFile &result, mtpRequestId requestId) {
	if (!_sentRequests.contains(requestId)) {
		return;
	}
	result.match([&](const MTPDupload_cdnFileReuploadNeeded &data) {
		Test::DownloadRpcEvent(requestId, "cdn_reupload_needed");
		auto requestData = finishSentRequest(
			requestId,
			FinishRequestReason::Redirect);
		if (!requestData.managed.isNull() && ++requestData.cdnReuploads > 3) {
			_cdnOriginOnly = true;
			Test::DownloadTaskEvent(this, "cdn_reupload_exhausted", requestData.offset);
			changeCDNParams(requestData, 0, {}, {}, {}, {});
			return;
		}
		requestData.route = _migratedDc ? _migratedDc : dcId();
		requestData.payload = false;
		const auto shiftedDcId = MTP::downloadDcId(
			requestData.route,
			requestData.sessionIndex);
		const auto requestId = api().request(MTPupload_ReuploadCdnFile(
			MTP_bytes(_cdnToken),
			data.vrequest_token()
		)).done([=](const MTPVector<MTPFileHash> &result, mtpRequestId id) {
			reuploadDone(result, id);
		}).fail([=](const MTP::Error &error, mtpRequestId id) {
			cdnPartFailed(error, id);
		}).toDC(shiftedDcId).send({}, observeControlRetry(requestData));
		placeSentRequest(requestId, requestData);
		Test::DownloadRequestSent(this, requestId, requestData.offset,
			requestData.route, requestData.sessionIndex, Test::DownloadRpcKind::CdnReupload);
	}, [&](const MTPDupload_cdnFile &data) {
		Test::DownloadRequestReply(requestId, data.vbytes().v.size());
		const auto requestData = finishSentRequest(
			requestId,
			FinishRequestReason::Success, data.vbytes().v.size());
		const auto owner = _owner;
		const auto dcId = this->dcId();
		const auto guard = gsl::finally([=] {
			// 'this' may be deleted at this point.
			owner->checkSendNextAfterSuccess(dcId);
		});

		auto key = bytes::make_span(_cdnEncryptionKey);
		auto iv = bytes::make_span(_cdnEncryptionIV);
		Expects(key.size() == MTP::CTRState::KeySize);
		Expects(iv.size() == MTP::CTRState::IvecSize);

		auto state = MTP::CTRState();
		auto ivec = bytes::make_span(state.ivec);
		std::copy(iv.begin(), iv.end(), ivec.begin());

		auto counterOffset = static_cast<uint32>(requestData.offset >> 4);
		state.ivec[15] = static_cast<uchar>(counterOffset & 0xFF);
		state.ivec[14] = static_cast<uchar>((counterOffset >> 8) & 0xFF);
		state.ivec[13] = static_cast<uchar>((counterOffset >> 16) & 0xFF);
		state.ivec[12] = static_cast<uchar>((counterOffset >> 24) & 0xFF);

		auto decryptInPlace = data.vbytes().v;
		auto buffer = bytes::make_detached_span(decryptInPlace);
		MTP::aesCtrEncrypt(buffer, key.data(), &state);

		switch (checkCdnFileHash(requestData.offset, buffer)) {
		case CheckCdnHashResult::NoHash: {
			_cdnUncheckedParts.emplace(requestData, decryptInPlace);
			if (!requestData.bandwidthJob.isNull()) {
				Test::DownloadJobEvent(&api().session(), requestData.bandwidthJob,
					"bandwidth_cdn_unchecked", decryptInPlace.size(), _cdnUncheckedParts.size());
			}
			requestMoreCdnFileHashes();
		} return;

		case CheckCdnHashResult::Invalid: {
			Test::DownloadTaskEvent(this, "cdn_hash_invalid", requestData.offset);
			LOG(("API Error: Wrong cdnFileHash for offset %1."
				).arg(requestData.offset));
			cancelPartOnFail(requestData.offset, requestData.managedOnly());
		} return;

		case CheckCdnHashResult::Good: {
			partLoaded(requestData, decryptInPlace);
		} return;
		}
		Unexpected("Result of checkCdnFileHash()");
	});
}

DownloadMtprotoTask::CheckCdnHashResult DownloadMtprotoTask::checkCdnFileHash(
		int64 offset,
		bytes::const_span buffer) {
	const auto cdnFileHashIt = _cdnFileHashes.find(offset);
	if (cdnFileHashIt == _cdnFileHashes.cend()) {
		return CheckCdnHashResult::NoHash;
	}
	const auto realHash = openssl::Sha256(buffer);
	const auto receivedHash = bytes::make_span(cdnFileHashIt->second.hash);
	if (!DownloadCdnHashMatches(cdnFileHashIt->second.limit,
			buffer.size(), !bytes::compare(realHash, receivedHash))) {
		return CheckCdnHashResult::Invalid;
	}
	return CheckCdnHashResult::Good;
}

void DownloadMtprotoTask::reuploadDone(
		const MTPVector<MTPFileHash> &result,
		mtpRequestId requestId) {
	if (!_sentRequests.contains(requestId)) {
		return;
	}
	const auto requestData = finishSentRequest(
		requestId,
		FinishRequestReason::Redirect);
	addCdnHashes(result.v);
	makeRequest(requestData);
}

void DownloadMtprotoTask::getCdnFileHashesDone(
		const MTPVector<MTPFileHash> &result,
		mtpRequestId requestId) {
	if (_cdnHashesRequestId != requestId) {
		return;
	}

	const auto requestData = finishSentRequest(
		requestId,
		FinishRequestReason::Redirect);
	const auto hashesBefore = _cdnFileHashes.size();
	const auto owner = base::make_weak(_owner.get());
	const auto dcId = this->dcId();
	const auto guard = gsl::finally([=] {
		if (owner) {
			owner->checkSendNextAfterSuccess(dcId);
		}
	});
	addCdnHashes(result.v);
	auto someMoreChecked = false;
	for (auto i = _cdnUncheckedParts.begin(); i != _cdnUncheckedParts.cend();) {
		const auto uncheckedData = i->first;
		const auto uncheckedBytes = bytes::make_span(i->second);

		switch (checkCdnFileHash(uncheckedData.offset, uncheckedBytes)) {
		case CheckCdnHashResult::NoHash: {
			++i;
		} break;

		case CheckCdnHashResult::Invalid: {
			Test::DownloadTaskEvent(this, "cdn_hash_invalid", uncheckedData.offset);
			LOG(("API Error: Wrong cdnFileHash for offset %1."
				).arg(uncheckedData.offset));
			someMoreChecked = true;
			const auto weak = base::make_weak(this);
			_cdnUncheckedParts.erase(i);
			cancelPartOnFail(uncheckedData.offset, uncheckedData.managedOnly());
			if (!weak) {
				return;
			}
			i = _cdnUncheckedParts.upper_bound(uncheckedData);
		} break;

		case CheckCdnHashResult::Good: {
			someMoreChecked = true;
			const auto goodBytes = std::move(i->second);
			const auto weak = base::make_weak(this);
			_cdnUncheckedParts.erase(i);
			if (!uncheckedData.bandwidthJob.isNull()) {
				Test::DownloadJobEvent(&api().session(), uncheckedData.bandwidthJob,
					"bandwidth_cdn_checked", goodBytes.size(), _cdnUncheckedParts.size());
			}
			if (!partLoaded(uncheckedData, goodBytes) || !weak) {
				return;
			}
			i = _cdnUncheckedParts.upper_bound(uncheckedData);
		} break;

		default: Unexpected("Result of checkCdnFileHash()");
		}
	}
	if (!someMoreChecked && _cdnFileHashes.size() == hashesBefore) {
		LOG(("API Error: "
			"Could not find cdnFileHash for offset %1 "
			"after getCdnFileHashes request."
			).arg(requestData.offset));
		failFinishedRequest(requestData, true);
		return;
	}
	requestMoreCdnFileHashes();
}

void DownloadMtprotoTask::placeSentRequest(
		mtpRequestId requestId,
		const RequestData &requestData) {
	if (_sentRequests.empty()) {
		subscribeToDelays();
	}

	const auto amount = _owner->changeRequestedAmount(
		dcId(),
		requestData.sessionIndex,
		Storage::kDownloadPartSize);
	const auto &[i, ok1] = _sentRequests.emplace(requestId, requestData);
	const auto &[j, ok2] = _requestByOffset.emplace(
		requestData.offset,
		requestId);

	i->second.requestedInSession = amount;
	i->second.sent = crl::now();
	i->second.floodDelayed = false;

	Ensures(ok1 && ok2);
	if (requestData.payload && documentObjectId()) {
		const auto wasActive = _documentPayloadPresence.active();
		++_documentPayloadPresence.requests;
		_owner->updateDocumentPayloadTasks(this, wasActive);
	}
	if (_sentRequests.size() == 1) {
		_owner->managedWorkChanged();
	}
}

void DownloadMtprotoTask::subscribeToDelays() {
	if (_delaysLifetime) {
		return;
	}
	_owner->api().instance().nonPremiumDelayedRequests(
	) | rpl::on_next([=](mtpRequestId id) {
		if (_sentRequests.contains(id)) {
			if (const auto documentId = objectId()) {
				const auto type = v::get<StorageFileLocation>(
					_location.data).type();
				if (type == StorageFileLocation::Type::Document) {
					_owner->notifyNonPremiumDelay(documentId);
				}
			}
		}
	}, _delaysLifetime);
	_owner->api().instance().floodDelayedRequests(
	) | rpl::on_next([=](mtpRequestId id) {
		const auto i = _sentRequests.find(id);
		if (i != end(_sentRequests)) {
			i->second.floodDelayed = true;
		}
	}, _delaysLifetime);
}

auto DownloadMtprotoTask::finishSentRequest(
	mtpRequestId requestId,
	FinishRequestReason reason,
	qint64 received)
-> RequestData {
	auto it = _sentRequests.find(requestId);
	Assert(it != _sentRequests.cend());

	if (_cdnHashesRequestId == requestId) {
		_cdnHashesRequestId = 0;
	}
	auto result = it->second;
	if (const auto reservation = std::move(result.bandwidth)) {
		auto &manager = Core::App().downloadManager();
		const auto settlement = reservation->settle();
		result.sent = settlement.lastTransmit.value_or(result.sent);
		result.playbackResponse = settlement.playbackResponse;
		if (!result.bandwidthJob.isNull() && Test::DownloadDiagnosticsActive()) {
			Test::DownloadBandwidthAttempts(&api().session(), result.bandwidthJob, requestId,
				reservation->transmittedAt(), kDownloadPartSize);
			Test::DownloadJobEvent(&api().session(), result.bandwidthJob,
				"bandwidth_settle", settlement.attempts, manager.bandwidth().outstanding());
			if (settlement.ambiguousResponse && received > 0) {
				Test::DownloadRpcEvent(requestId, "managed_response_ambiguous", int(received));
			}
		}
		if (settlement.managedResponse && received > 0) {
			manager.recordManagedPayload(&api().session(), received);
			Test::DownloadJobEvent(&api().session(), result.bandwidthJob,
				"bandwidth_received", received);
		}
		if (!result.bandwidthJob.isNull()) {
			manager.wakeBandwidthSlots();
			_owner->managedWorkChanged();
		}
	}
	_owner->changeRequestedAmount(
		dcId(),
		result.sessionIndex,
		-Storage::kDownloadPartSize);
	_sentRequests.erase(it);
	if (result.payload && documentObjectId()) {
		Assert(_documentPayloadPresence.requests > 0);
		const auto wasActive = _documentPayloadPresence.active();
		--_documentPayloadPresence.requests;
		_owner->updateDocumentPayloadTasks(this, wasActive);
	}
	const auto ok = _requestByOffset.remove(result.offset);
	Test::DownloadRequestFinished(requestId,
		(reason == FinishRequestReason::Success)
			? Test::DownloadRpcEnd::Success
			: (reason == FinishRequestReason::Redirect)
			? Test::DownloadRpcEnd::Redirect
			: Test::DownloadRpcEnd::Cancel);

	if (_sentRequests.empty()) {
		_delaysLifetime.destroy();
		_owner->managedWorkChanged();
	} else if (result.payload && documentObjectId()
		&& (_owner->_manageDownloads || !_owner->_managed.empty())
		&& std::none_of(begin(_sentRequests), end(_sentRequests), [&](const auto &entry) {
			return entry.second.payload && DownloadUsesDc(dcId(), entry.second.route, result.route);
		})) {
		_owner->managedWorkChanged();
	}

	if (reason == FinishRequestReason::Success) {
		_owner->requestSucceeded(
			dcId(),
			result.sessionIndex,
			result.requestedInSession,
			result.sent,
			result.floodDelayed);
	}

	Ensures(ok);
	return result;
}

bool DownloadMtprotoTask::haveSentRequests() const {
	return !_sentRequests.empty() || !_cdnUncheckedParts.empty() || !_managedRetries.empty();
}

bool DownloadMtprotoTask::haveSentRequestForOffset(int64 offset) const {
	return _requestByOffset.contains(offset)
		|| _cdnUncheckedParts.contains({ offset, 0 })
		|| std::any_of(begin(_managedRetries), end(_managedRetries), [&](const auto &data) {
			return data.offset == offset;
		});
}

void DownloadMtprotoTask::cancelAllRequests() {
	while (!_sentRequests.empty()) {
		cancelRequest(_sentRequests.begin()->first);
	}
	_cdnUncheckedParts.clear();
	_managedRetries.clear();
}

void DownloadMtprotoTask::cancelRequestForOffset(int64 offset) {
	const auto i = _requestByOffset.find(offset);
	if (i != end(_requestByOffset)) {
		cancelRequest(i->second);
	}
	_cdnUncheckedParts.remove({ offset, 0 });
	std::erase_if(_managedRetries, [&](const auto &data) { return data.offset == offset; });
}

void DownloadMtprotoTask::cancelRequest(mtpRequestId requestId) {
	const auto hashes = (_cdnHashesRequestId == requestId);
	if (!_sentRequests[requestId].managed.isNull()) {
		_owner->preserveManagedRetry(objectId(), requestId);
	}
	[[maybe_unused]] const auto data = finishSentRequest(
		requestId,
		FinishRequestReason::Cancel);
	api().request(requestId).cancel();
	if (hashes && !_cdnUncheckedParts.empty()) {
		crl::on_main(this, [=] {
			requestMoreCdnFileHashes();
		});
	}
}

void DownloadMtprotoTask::failRequest(mtpRequestId requestId) {
	if (!_sentRequests.contains(requestId)) {
		return;
	}
	const auto hashes = (_cdnHashesRequestId == requestId);
	Test::DownloadRequestFinished(requestId, Test::DownloadRpcEnd::Failure);
	const auto requestData = finishSentRequest(
		requestId,
		FinishRequestReason::Cancel);
	const auto owner = _owner;
	const auto dcId = this->dcId();
	failFinishedRequest(requestData, hashes);

	// 'this' may be deleted at this point.
	owner->checkSendNextAfterSuccess(dcId);
}

void DownloadMtprotoTask::failFinishedRequest(
		const RequestData &requestData,
		bool hashes) {
	if (!hashes) {
		_cdnUncheckedParts.remove(requestData);
		cancelPartOnFail(requestData.offset, requestData.managedOnly());
		return;
	}
	const auto unchecked = std::exchange(_cdnUncheckedParts, {});
	const auto weak = base::make_weak(this);
	for (const auto &entry : unchecked) {
		cancelPartOnFail(entry.first.offset, entry.first.managedOnly());
		if (!weak) {
			return;
		}
	}
}

void DownloadMtprotoTask::cancelPartOnFail(int64 offset, bool saveOnly) {
	cancelOnFail();
}

void DownloadMtprotoTask::addToQueue(int priority) {
	_owner->enqueue(this, priority);
}

void DownloadMtprotoTask::removeFromQueue() {
	_owner->remove(this);
}

bool DownloadMtprotoTask::partLoaded(
		const RequestData &data,
		const QByteArray &bytes) {
	if (bytes.size() > Storage::kDownloadPartSize) {
		cancelPartOnFail(data.offset, data.managedOnly());
		return false;
	}
	Test::DownloadPartDelivered(this, bytes.size());
	return feedPart(data.offset, bytes, data.playbackResponse);
}

bool DownloadMtprotoTask::normalPartFailed(
		QByteArray fileReference,
		const MTP::Error &error,
		mtpRequestId requestId) {
	if (!_sentRequests.contains(requestId)) {
		return true;
	}
	if (MTP::IsDefaultHandledError(error)) {
		return false;
	}
	if (error.code() == 400
		&& error.type().startsWith(u"FILE_REFERENCE_"_q)) {
		auto &request = _sentRequests[requestId];
		if (!request.managed.isNull() && request.referenceRetries >= 3) {
			Test::DownloadRpcEvent(requestId, "reference_retry_exhausted");
			failRequest(requestId);
			return true;
		}
		request.refreshing = true;
		_owner->managedWorkChanged();
		Test::DownloadRpcEvent(requestId, "reference_refresh");
		if (!request.managed.isNull()) {
			base::call_delayed(15 * crl::time(1000), this, [=] {
				const auto current = _sentRequests.find(requestId);
				if (current != end(_sentRequests)
					&& current->second.refreshing && current->second.managedOnly()) {
					Test::DownloadRpcEvent(requestId, "reference_timeout");
					failRequest(requestId);
				}
			});
		}
		api().refreshFileReference(
			_origin,
			this,
			requestId,
			fileReference);
		return true;
	}
	return partFailed(error, requestId);
}

bool DownloadMtprotoTask::partFailed(
		const MTP::Error &error,
		mtpRequestId requestId) {
	if (MTP::IsDefaultHandledError(error)) {
		return false;
	}
	failRequest(requestId);
	return true;
}

bool DownloadMtprotoTask::cdnPartFailed(
		const MTP::Error &error,
		mtpRequestId requestId) {
	if (!_sentRequests.contains(requestId)) {
		return true;
	}
	if (MTP::IsDefaultHandledError(error)) {
		return false;
	}

	if (error.type() == u"FILE_TOKEN_INVALID"_q
		|| error.type() == u"REQUEST_TOKEN_INVALID"_q) {
		Test::DownloadRpcEvent(requestId, "cdn_token_retry");
		const auto managed = !_sentRequests[requestId].managed.isNull();
		_cdnOriginOnly = _cdnOriginOnly || managed;
		const auto requestData = finishSentRequest(
			requestId,
			FinishRequestReason::Redirect);
		changeCDNParams(
			requestData,
			0,
			QByteArray(),
			QByteArray(),
			QByteArray(),
			QVector<MTPFileHash>());
		return true;
	}
	return partFailed(error, requestId);
}

void DownloadMtprotoTask::switchToCDN(
		const RequestData &requestData,
		const MTPDupload_fileCdnRedirect &redirect) {
	if (_cdnOriginOnly && !requestData.managed.isNull()) {
		cancelPartOnFail(requestData.offset, requestData.managedOnly());
		return;
	}
	Test::DownloadTaskEvent(this, "cdn_redirect", redirect.vdc_id().v, requestData.offset);
	changeCDNParams(
		requestData,
		redirect.vdc_id().v,
		redirect.vfile_token().v,
		redirect.vencryption_key().v,
		redirect.vencryption_iv().v,
		redirect.vfile_hashes().v);
}

void DownloadMtprotoTask::addCdnHashes(
		const QVector<MTPFileHash> &hashes) {
	for (const auto &hash : hashes) {
		hash.match([&](const MTPDfileHash &data) {
			_cdnFileHashes.emplace(
				data.voffset().v,
				CdnFileHash{ data.vlimit().v, data.vhash().v });
		});
	}
}

void DownloadMtprotoTask::changeCDNParams(
		const RequestData &requestData,
		MTP::DcId dcId,
		const QByteArray &token,
		const QByteArray &encryptionKey,
		const QByteArray &encryptionIV,
		const QVector<MTPFileHash> &hashes) {
	if (dcId != 0
		&& (encryptionKey.size() != MTP::CTRState::KeySize
			|| encryptionIV.size() != MTP::CTRState::IvecSize)) {
		LOG(("Message Error: Wrong key (%1) / iv (%2) size in CDN params"
			).arg(encryptionKey.size()
			).arg(encryptionIV.size()));
		cancelOnFail();
		return;
	}

	const auto resendAllRequests = (_cdnDcId != dcId
		|| _cdnToken != token
		|| _cdnEncryptionKey != encryptionKey
		|| _cdnEncryptionIV != encryptionIV);
	_cdnDcId = dcId;
	_cdnToken = token;
	_cdnEncryptionKey = encryptionKey;
	_cdnEncryptionIV = encryptionIV;
	if (resendAllRequests) {
		auto resendRequests = std::vector<RequestData>();
		resendRequests.reserve(_sentRequests.size() + _cdnUncheckedParts.size());
		for (const auto &entry : _cdnUncheckedParts) {
			resendRequests.push_back(entry.first);
		}
		_cdnUncheckedParts.clear();
		_cdnFileHashes.clear();
		while (!_sentRequests.empty()) {
			const auto requestId = _sentRequests.begin()->first;
			const auto hashes = requestId == _cdnHashesRequestId;
			if (!_sentRequests.begin()->second.managed.isNull()) {
				_owner->preserveManagedRetry(objectId(), requestId);
			}
			const auto data = finishSentRequest(
				requestId,
				FinishRequestReason::Redirect);
			api().request(requestId).cancel();
			if (!hashes) {
				resendRequests.push_back(data);
			}
		}
		addCdnHashes(hashes);
		for (const auto &other : resendRequests) {
			if (other.offset != requestData.offset) {
				makeRequest(other);
			}
		}
	} else {
		addCdnHashes(hashes);
	}
	makeRequest(requestData);
}

} // namespace Storage
