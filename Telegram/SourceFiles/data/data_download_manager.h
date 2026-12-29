/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/timer.h"
#include "base/weak_ptr.h"
#include "storage/download_bandwidth.h"
#include "storage/download_recovery.h"
#include "storage/download_storage.h"
#include "storage/pending_downloads.h"

#include <QtCore/QHash>
#include <QtCore/QSet>

#include <atomic>

namespace Ui {
struct DownloadBarProgress;
struct DownloadBarContent;
} // namespace Ui

namespace Main {
class Session;
} // namespace Main

namespace Data {

// Used in serialization!
enum class DownloadType {
	Document,
	Photo,
};

// unixtime * 1000.
using DownloadDate = int64;

[[nodiscard]] inline TimeId DateFromDownloadDate(DownloadDate date) {
	return date / 1000;
}

struct DownloadId {
	uint64 objectId = 0;
	DownloadType type = DownloadType::Document;
};

struct DownloadProgress {
	int64 ready = 0;
	int64 total = 0;
};
inline constexpr bool operator==(
		const DownloadProgress &a,
		const DownloadProgress &b) {
	return (a.ready == b.ready) && (a.total == b.total);
}

struct DownloadObject {
	not_null<HistoryItem*> item;
	DocumentData *document = nullptr;
	PhotoData *photo = nullptr;
};

struct DownloadedId {
	DownloadId download;
	DownloadDate started = 0;
	QString path;
	int64 size = 0;
	FullMsgId itemId;
	uint64 peerAccessHash = 0;

	std::unique_ptr<DownloadObject> object;
};

struct DownloadingId {
	DownloadObject object;
	DownloadDate started = 0;
	QString path;
	Storage::PendingDownloadId pending;
	Fn<void()> externalCancel;
	int64 ready = 0;
	int64 total = 0;
	bool hiddenByView = false;
	bool done = false;
};

struct PendingDownloadView {
	Storage::PendingDownloadId id;
	QString filename;
	QString accountName;
	QString sourceName;
	QString destination;
	int64 total = 0;
	Storage::DownloadTransferView transfer;
	crl::time retryUntil = 0;
	Storage::DownloadStorageIssue storageIssue = Storage::DownloadStorageIssue::None;
	bool canPause = false;
	bool canResume = false;
	bool canCancel = false;
	std::optional<Storage::PendingDownloadQueue> queue;
	bool managedPermit = false;
	bool startupHeld = false;
	bool confirmStorage = false;
	bool queueEditable = false;
	bool canReorder = false;

	[[nodiscard]] Storage::BulkDownloadResume bulkResume() const {
		return Storage::ClassifyBulkDownloadResume(
			canResume, queue ? std::make_optional(queue->disposition) : std::nullopt, confirmStorage);
	}

	[[nodiscard]] bool allows(Storage::DownloadAction action) const {
		switch (action) {
		case Storage::DownloadAction::Pause: return canPause;
		case Storage::DownloadAction::Resume: return canResume;
		case Storage::DownloadAction::Cancel: return canCancel;
		}
		return false;
	}
};

struct PendingDownloadSummary {
	Storage::DownloadBatchProgress batch;
	Storage::DownloadByteTotals transferringBytes;
	int transferring = 0;
	int waiting = 0;
	int waitingForDc = 0;
	int slots = 0;
	int waitingWithSlot = 0;
	int held = 0;
	int paused = 0;
	int pauseActions = 0;
	int resumeActions = 0;
	int appSlots = 0;
	bool managed = false;
};

using ManagedQueueAction = Storage::ManagedQueueAction;
[[nodiscard]] bool AllowsManagedQueueAction(
	const PendingDownloadView &view, ManagedQueueAction action, bool enabled);

struct DownloadActionResult {
	int accepted = 0;
	int skipped = 0;
	int failed = 0;
};

struct EnqueueDownloadRequest {
	FullMsgId source;
	uint64 document = 0;
	QString destination;
	Storage::DownloadQueuePriority priority = Storage::DownloadQueuePriority::Normal;
	bool now = false;
};

struct EnqueueDownloadResult {
	Storage::DownloadQueueResult result = Storage::DownloadQueueResult::Invalid;
	std::vector<Storage::PendingDownloadId> ids;
};

enum class DownloadAdmissionState { Queued, Preparing, Active, Blocked, Draining };

struct QueuedDownload {
	Storage::PendingDownloadId id;
	Storage::PendingDownloadState state;
	Storage::PendingDownloadQueue queue;
	FullMsgId source;
	uint64 document = 0;
	QString destination;
	int64 size = 0;
	bool eligible = false;
	bool startupHeld = false;
	DownloadAdmissionState admission = DownloadAdmissionState::Queued;
};

struct DownloadQueueUpdate {
	std::optional<Storage::DownloadQueuePriority> priority;
	std::optional<Storage::DownloadQueueDisposition> disposition;
	std::optional<int64> bytesPerSecond;
};

enum class DownloadQueueMove { Up, Down, First, Last };

class DownloadManager final : public base::has_weak_ptr {
public:
	DownloadManager();
	~DownloadManager();

	[[nodiscard]] bool empty() const;

	void trackSession(not_null<Main::Session*> session);
	[[nodiscard]] std::optional<Storage::PendingDownload> reservePending(
		not_null<DocumentData*> document,
		FullMsgId origin,
		const QString &destination,
		bool replace);
	[[nodiscard]] bool resumePending(not_null<DocumentData*> document, FullMsgId origin);
	[[nodiscard]] EnqueueDownloadResult enqueueDownload(
		uint64 account, EnqueueDownloadRequest request);
	[[nodiscard]] EnqueueDownloadResult enqueueDownloads(
		uint64 account, const std::vector<EnqueueDownloadRequest> &requests);
	[[nodiscard]] std::vector<QueuedDownload> queuedDownloads(uint64 account) const;
	[[nodiscard]] Storage::PendingDownloadId managedDownloadFor(uint64 account, uint64 document) const;
	[[nodiscard]] bool hasManagedDownloadInChat(not_null<Main::Session*> session, uint64 document) const;
	[[nodiscard]] bool hasPendingDocument(uint64 account, uint64 document) const;
	[[nodiscard]] PendingDownloadSummary pendingSummary(uint64 account = 0) const;
	[[nodiscard]] Storage::DownloadBatchProgress downloadBarBatch(
		const Storage::DownloadIndicatorRows &rows) const;
	[[nodiscard]] Main::Session *pendingDownloadBarSession(
		not_null<Main::Session*> current) const;
	[[nodiscard]] std::vector<Storage::DownloadStorageWork> pendingStorageWork() const;
	[[nodiscard]] int managedPermitCount(uint64 account = 0) const;
	[[nodiscard]] bool managedSourceCurrent(not_null<Main::Session*> session,
		const QUuid &id, uint64 documentId, int64 size) const;
	[[nodiscard]] bool watchManagedSource(not_null<Main::Session*> session, const QUuid &id,
		Fn<void()> revoked, rpl::lifetime &lifetime);
	[[nodiscard]] Storage::DownloadBandwidth &bandwidth() { return _bandwidth; }
	void wakeBandwidth(crl::time delay = 0);
	void wakeBandwidthSlots();
	void recordManagedPayload(not_null<Main::Session*> session, qint64 bytes);
	[[nodiscard]] qint64 managedNetworkSpeed(uint64 account = 0) const;
	[[nodiscard]] DownloadActionResult setManagedBandwidth(
		uint64 account, const std::vector<Storage::PendingDownloadId> &ids, qint64 rate);
	[[nodiscard]] DownloadActionResult editManagedQueue(
		uint64 account, const std::vector<Storage::PendingDownloadId> &ids, ManagedQueueAction action);
	[[nodiscard]] Storage::DownloadQueueResult moveQueuedDownloadTo(
		const Storage::PendingDownloadId &from, const Storage::PendingDownloadId &to);
	[[nodiscard]] Storage::DownloadQueueResult updateQueuedDownload(
		const Storage::PendingDownloadId &id, const DownloadQueueUpdate &update);
	[[nodiscard]] Storage::DownloadQueueResult reorderQueuedDownloads(
		uint64 account, Storage::DownloadQueuePriority priority,
		const std::vector<QUuid> &order);
	[[nodiscard]] Storage::DownloadQueueResult moveQueuedDownload(
		const Storage::PendingDownloadId &id, DownloadQueueMove move);
	[[nodiscard]] Storage::DownloadQueueResult cancelQueuedDownload(
		const Storage::PendingDownloadId &id);
	[[nodiscard]] Storage::DownloadQueueResult downloadQueuedNow(const Storage::PendingDownloadId &id);
	[[nodiscard]] bool identifyPending(
		not_null<Main::Session*> session, const QUuid &id, QByteArray identity);
	[[nodiscard]] bool updatePending(
		not_null<Main::Session*> session, const QUuid &id, Storage::PendingDownloadState state);
	void completePending(not_null<Main::Session*> session, const QUuid &id);
	void pendingCancelled(
		not_null<Main::Session*> session, const QUuid &id,
		Storage::PersistentFileSink::Result result);
	[[nodiscard]] Storage::PendingDownloadId pendingIdForRow(
		not_null<const HistoryItem*> item) const;
	[[nodiscard]] std::optional<PendingDownloadView> pendingView(
		const Storage::PendingDownloadId &id) const;
	[[nodiscard]] std::vector<PendingDownloadView> pendingViews(uint64 account) const;
	[[nodiscard]] HistoryItem *pendingSourceItem(const Storage::PendingDownloadId &id) const;
	[[nodiscard]] rpl::producer<> pendingViewsChanged() const;
	[[nodiscard]] rpl::producer<> pendingProgressChanged() const;
	[[nodiscard]] rpl::producer<uint64> pendingCleanupDeferred() const;
	[[nodiscard]] bool pendingBatchActive(uint64 account) const;
	[[nodiscard]] bool hasActivePendingDownloads() const;
	[[nodiscard]] bool hasPendingDownloads() const;
	void requestPendingRows(uint64 account);
	enum class PendingDestination { Available, Checking, Reserved, Unavailable };
	[[nodiscard]] PendingDestination pendingDestination(const QString &path) const;
	void loadPending(not_null<Main::Session*> session, bool restoredFromStorage);
	void pendingLoaderUpdated(bool transition, Storage::PendingDownloadId id = {});
	void actOnPending(const Storage::PendingDownloadId &id, Storage::DownloadAction action);
	void actOnPendingBatch(
		uint64 account,
		std::vector<Storage::PendingDownloadId> ids,
		Storage::DownloadAction action,
		Fn<void(DownloadActionResult)> done,
		bool destinationsConfirmed = false);
	[[nodiscard]] bool pendingRow(not_null<const HistoryItem*> item) const;
	void cancelPendingRow(not_null<const HistoryItem*> item);
	[[nodiscard]] bool persistentQuitPending();
	[[nodiscard]] std::shared_ptr<const Storage::DownloadStorageLease> managedStorageLease(
		const Storage::PendingDownloadId &id) const;
	[[nodiscard]] bool managedStorageBlocked(const Storage::PendingDownloadId &id) const;
	void pendingStorageFault(not_null<Main::Session*> session, const QUuid &id,
		Storage::DownloadStorageIssue issue);
	void retirePending(not_null<Main::Session*> session);
	void itemVisibilitiesUpdated(not_null<Main::Session*> session);

	[[nodiscard]] DownloadDate computeNextStartDate();

	void addLoading(DownloadObject object);
	void addLoaded(
		DownloadObject object,
		const QString &path,
		DownloadDate started);

	struct ExternalLoadingState {
		int64 ready = 0;
		int64 total = 0;
		bool done = false;
	};
	[[nodiscard]] not_null<HistoryItem*> generateExternalItem(
		not_null<DocumentData*> document);
	void addLoadingExternal(
		DownloadObject object,
		const QString &path,
		int64 total,
		Fn<void()> cancel,
		Storage::PendingDownloadId pending = {},
		DownloadDate started = 0,
		bool notify = true);
	void updateLoadingExternal(
		not_null<const HistoryItem*> item,
		int64 ready,
		int64 total);
	[[nodiscard]] auto loadingExternalState(
		not_null<const HistoryItem*> item)
	-> std::optional<ExternalLoadingState>;
	void cancelLoadingExternal(not_null<const HistoryItem*> item);
	void finishLoadingExternal(
		not_null<const HistoryItem*> item,
		const QString &path);
	void removeLoadingExternal(not_null<const HistoryItem*> item);

	void clearIfFinished();
	void deleteFiles(const std::vector<GlobalMsgId> &ids);
	void deleteAll(uint64 account = 0);
	[[nodiscard]] bool loadedHasNonCloudFile(uint64 account = 0) const;

	[[nodiscard]] auto loadingList() const
		-> ranges::any_view<const DownloadingId*, ranges::category::input>;
	[[nodiscard]] rpl::producer<> loadingListChanges() const;
	[[nodiscard]] auto loadingProgressValue() const
		-> rpl::producer<DownloadProgress>;

	[[nodiscard]] bool loadingInProgress(
		Main::Session *onlyInSession = nullptr) const;
	void loadingStopWithConfirmation(
		Fn<void()> callback,
		Main::Session *onlyInSession = nullptr);

	[[nodiscard]] auto loadedList()
		-> ranges::any_view<const DownloadedId*, ranges::category::input>;
	[[nodiscard]] auto loadedAdded() const
		-> rpl::producer<not_null<const DownloadedId*>>;
	[[nodiscard]] auto loadedRemoved() const
		-> rpl::producer<not_null<const HistoryItem*>>;
	[[nodiscard]] rpl::producer<> loadedResolveDone() const;

private:
	struct DeleteFilesDescriptor;
	struct PendingBatch;
	struct PendingRuntime {
		bool queueStartupHeld = false;
		HistoryItem *row = nullptr;
		DocumentData *active = nullptr;
		std::shared_ptr<std::atomic<bool>> stopPublication;
		std::shared_ptr<std::atomic<bool>> stopInspection;
		bool inspected = false;
		bool recoveredStageComplete = false;
		bool inspectionFailed = false;
		bool resolve = false;
		bool start = false;
		bool resolving = false;
		bool startupResume = false;
		bool releasingSource = false;
		bool sourceChanged = false;
		bool rowDirty = false;
		bool displayingRate = false;
		int64 inspectedBytes = 0;
		int64 summaryWritten = 0;
		Storage::DownloadIssue issue = Storage::DownloadIssue::None;
		bool managedPermit = false;
		bool managedDraining = false;
		bool managedBlocked = false;
		bool managedNeedsSource = false;
		bool managedCapacityWaiting = false;
		int managedRoute = 0;
		crl::time managedEligibleSince = 0;
		crl::time managedRetryAt = 0;
		quint64 managedNow = 0;
		bool observingManagedRetry = false;
		std::optional<Storage::DownloadStatus> lastManagedStatus;
		std::optional<Storage::DownloadStatus> summaryStatus;
		bool summaryCanPause = false;
		bool summaryCanResume = false;
		Storage::DownloadStorageObservation storage;
		Storage::DownloadVolumeLocation storageAnchor;
		std::shared_ptr<const Storage::DownloadStorageLease> storageLease;
		Storage::DownloadStorageIssue storageIssue = Storage::DownloadStorageIssue::None;
		crl::time storageObserved = 0;
		crl::time storageRetryAt = 0;
		quint64 storageProbe = 0;
		bool storageWanted = false;
		bool storageReinspect = false;
		bool storageNeedsFresh = false;
	};
	struct SessionData {
		Storage::DownloadBandwidthMeter managedNetwork;
		Storage::PendingDownloadRegistry pending;
		QHash<QUuid, size_t> pendingIndexes;
		QHash<uint64, size_t> pendingDocuments;
		QHash<QString, QUuid> pendingDestinations;
		QHash<const HistoryItem*, QUuid> pendingRowIds;
		void indexPending();
		PendingDownloadSummary pendingSummary;
		base::flat_map<QUuid, PendingRuntime> pendingRuntime;
		std::shared_ptr<QLockFile> pendingLock;
		bool pendingStorageUnavailable = false;
		bool pendingReady = false;
		bool pendingReadStarted = false;
		bool pendingReading = false;
		bool pendingRowsRequested = false;
		std::vector<DownloadedId> downloaded;
		std::vector<DownloadingId> downloading;
		int resolveNeeded = 0;
		int resolveSentRequests = 0;
		int resolveSentTotal = 0;
		rpl::lifetime lifetime;
	};

	[[nodiscard]] Main::Session *pendingSession(uint64 account) const;
	[[nodiscard]] PendingDownloadView makePendingView(
		not_null<Main::Session*> session,
		const Storage::PendingDownload &job,
		const PendingRuntime &runtime) const;
	enum class PendingActionOutcome { Accepted, Skipped, Failed };
	PendingActionOutcome applyPendingAction(
		const Storage::PendingDownloadId &id,
		Storage::DownloadAction action,
		std::optional<bool> bulkDestinationsConfirmed = std::nullopt);
	void continuePendingBatch(uint64 account);
	void flushPendingViews();
	void flushPendingBytes();
	void scheduleBandwidth();
	void scanPending();
	void resolvePending();
	void wakeManagedDownloads();
	void scheduleManagedDownloads();
	void releaseManagedPermit(not_null<Main::Session*> session, const QUuid &id);
	void releaseManagedStorage(not_null<Main::Session*> session, const QUuid &id,
		PendingRuntime &runtime);
	void scheduleStorageChecks();
	void checkManagedStorage();
	[[nodiscard]] bool reserveManagedStorage(not_null<Main::Session*> session,
		const Storage::PendingDownload &job, PendingRuntime &runtime, bool publication = false);
	void updateStorageIssue(not_null<Main::Session*> session, const QUuid &id,
		PendingRuntime &runtime, Storage::DownloadStorageIssue issue);
	[[nodiscard]] DownloadAdmissionState managedAdmission(
		not_null<Main::Session*> session, const Storage::PendingDownload &job,
		const PendingRuntime &runtime) const;
	void publishRecoveredPending(
		not_null<Main::Session*> session,
		const Storage::PendingDownload &job);
	void requestPending(not_null<Main::Session*> session, const QUuid &id);
	void rememberPendingSource(not_null<HistoryItem*> item);
	[[nodiscard]] bool switchPendingSource(
		not_null<Main::Session*> session,
		const QUuid &id,
		FullMsgId source,
		quint64 channelAccess,
		bool resume);
	void cancelPending(not_null<Main::Session*> session, const QUuid &id);
	void erasePending(not_null<Main::Session*> session, const QUuid &id);
	void pendingSourceRemoved(SessionData &data, std::vector<DownloadingId>::iterator i);
	void showPendingPage(base::weak_ptr<Main::Session> owner,
		std::shared_ptr<std::vector<QUuid>> ids, size_t index);
	bool showPendingRow(not_null<Main::Session*> session,
		const Storage::PendingDownload &job, bool notify = true);
	void hidePendingRow(not_null<Main::Session*> session, const QUuid &id);
	[[nodiscard]] bool savePending(
		not_null<Main::Session*> session, Storage::PendingDownloadList changed,
		bool queueFormat = false,
		std::optional<Storage::DownloadBatchLedger> batch = {});
	[[nodiscard]] bool pendingDestinationActive(
		const QString &clean, const Storage::PendingDownloadId &except = {}) const;
	[[nodiscard]] bool pendingRegistryWritable(Main::Session *session) const;
	[[nodiscard]] const Storage::PendingDownload *findPending(
		not_null<Main::Session*> session, const QUuid &id) const;
	[[nodiscard]] bool hasCompletedPending(
		not_null<Main::Session*> session, const Storage::PendingDownload &job) const;
	[[nodiscard]] QUuid pendingRowId(not_null<const HistoryItem*> item) const;
	void check(not_null<const HistoryItem*> item);
	void check(not_null<DocumentData*> document);
	void check(
		SessionData &data,
		std::vector<DownloadingId>::iterator i);
	[[nodiscard]] auto lookupExternal(not_null<const HistoryItem*> item)
		-> std::pair<SessionData*, std::vector<DownloadingId>::iterator>;
	void changed(not_null<const HistoryItem*> item);
	void removed(not_null<const HistoryItem*> item);
	void detach(SessionData &data, DownloadedId &id);
	void untrack(not_null<Main::Session*> session);
	void remove(
		SessionData &data,
		std::vector<DownloadingId>::iterator i);
	void cancel(
		SessionData &data,
		std::vector<DownloadingId>::iterator i);
	void clearLoading();

	[[nodiscard]] SessionData &sessionData(not_null<Main::Session*> session);
	[[nodiscard]] const SessionData &sessionData(
		not_null<Main::Session*> session) const;
	[[nodiscard]] SessionData &sessionData(
		not_null<const HistoryItem*> item);
	[[nodiscard]] SessionData &sessionData(not_null<DocumentData*> document);

	void resolve(not_null<Main::Session*> session, SessionData &data);
	void resolveRequestsFinished(
		not_null<Main::Session*> session,
		SessionData &data);
	void checkFullResolveDone();

	[[nodiscard]] not_null<HistoryItem*> regenerateItem(
		const DownloadObject &previous);
	[[nodiscard]] not_null<HistoryItem*> generateFakeItem(
		not_null<DocumentData*> document);
	[[nodiscard]] not_null<HistoryItem*> generateItem(
		HistoryItem *previousItem,
		DocumentData *document,
		PhotoData *photo);
	void generateEntry(not_null<Main::Session*> session, DownloadedId &id);

	[[nodiscard]] HistoryItem *lookupLoadingItem(
		Main::Session *onlyInSession) const;
	void loadingStop(Main::Session *onlyInSession);

	void finishFilesDelete(DeleteFilesDescriptor &&descriptor);
	void writePostponed(not_null<Main::Session*> session);
	[[nodiscard]] Fn<std::optional<QByteArray>()> serializator(
		not_null<Main::Session*> session) const;
	[[nodiscard]] std::vector<DownloadedId> deserialize(
		not_null<Main::Session*> session) const;

	base::flat_map<not_null<Main::Session*>, SessionData> _sessions;
	PendingDownloadSummary _pendingSummary;
	base::flat_set<std::pair<uint64, QUuid>> _pendingByteChanges;
	base::flat_set<not_null<const HistoryItem*>> _loading;
	base::flat_set<not_null<DocumentData*>> _loadingDocuments;
	base::flat_set<not_null<const HistoryItem*>> _loadingDone;
	base::flat_set<not_null<const HistoryItem*>> _loaded;
	base::flat_set<not_null<HistoryItem*>> _generated;
	base::flat_set<not_null<DocumentData*>> _generatedDocuments;

	TimeId _lastStartedBase = 0;
	int _lastStartedAdded = 0;

	rpl::event_stream<> _loadingListChanges;
	rpl::variable<DownloadProgress> _loadingProgress;

	rpl::event_stream<not_null<const DownloadedId*>> _loadedAdded;
	rpl::event_stream<not_null<const HistoryItem*>> _loadedRemoved;
	rpl::variable<bool> _loadedResolveDone;

	base::Timer _clearLoadingTimer;
	base::Timer _pendingQuitTimer;
	base::Timer _pendingViewTimer;
	base::Timer _pendingBytesTimer;
	base::Timer _managedRetryTimer;
	base::Timer _bandwidthTimer;
	base::Timer _storageTimer;
	Storage::DownloadStorageReservations _storageReservations;
	base::flat_map<QByteArray, uint64> _storageAliases;
	base::flat_map<QByteArray, std::pair<qint64, crl::time>> _storageCapacity;
	base::flat_map<QByteArray, bool> _storageProbes;
	std::optional<std::pair<bool, qint64>> _observedStoragePolicy;
	quint64 _storageProbeSequence = 0;
	crl::time _bandwidthWakeAt = 0;
	bool _bandwidthSlotWake = false;
	Storage::DownloadBandwidth _bandwidth;
	Storage::DownloadDispatchTicket _bandwidthCursor;
	Storage::DownloadBandwidthMeter _managedNetwork;
	base::flat_map<uint64, std::shared_ptr<PendingBatch>> _pendingBatches;
	rpl::event_stream<> _pendingViewsChanged;
	rpl::event_stream<> _pendingProgressChanged;
	rpl::event_stream<uint64> _pendingCleanupDeferred;
	bool _pendingViewsDirty = false;
	Storage::DownloadRecoveryLanes _pendingScanVolumes;
	bool _pendingResolveBusy = false;
	bool _pendingQuitting = false;
	int _pendingQuitWorkers = 0;
	bool _managedWakePending = false;
	bool _managedScheduling = false;
	bool _managedScheduleAgain = false;
	int _managedSourceLookups = 0;
	int _managedLimitObserved = 0;
	uint64 _lastManagedAccount = 0;
	quint64 _managedNowSequence = 0;

};

[[nodiscard]] auto MakeDownloadBarProgress()
-> rpl::producer<Ui::DownloadBarProgress>;

[[nodiscard]] rpl::producer<Ui::DownloadBarContent> MakeDownloadBarContent();

} // namespace Data
