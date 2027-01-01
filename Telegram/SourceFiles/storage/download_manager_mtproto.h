/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/download_bandwidth.h"
#include "storage/download_recovery.h"

#include "base/timer.h"
#include "base/flat_set.h"
#include "base/weak_ptr.h"
#include "data/data_file_origin.h"
#include "storage/download_scheduling.h"

class ApiWrap;

namespace MTP {
class Error;
} // namespace MTP

namespace Core::SecretChatsSelftests {
struct DownloadAccess;
} // namespace Core::SecretChatsSelftests

namespace Storage {

// Different part sizes are not supported for now :(
// Because we start downloading with some part size
// and then we get a CDN-redirect where we support only
// fixed part size download for hash checking.
constexpr auto kDownloadPartSize = 128 * 1024;

class DownloadMtprotoTask;

class DownloadManagerMtproto final : public base::has_weak_ptr {
public:
	using Task = DownloadMtprotoTask;

	explicit DownloadManagerMtproto(not_null<ApiWrap*> api);
	~DownloadManagerMtproto();

	[[nodiscard]] ApiWrap &api() const {
		return *_api;
	}

	void enqueue(not_null<Task*> task, int priority);
	void remove(not_null<Task*> task);

	void notifyTaskFinished() {
		_taskFinished.fire({});
	}
	[[nodiscard]] rpl::producer<> taskFinished() const {
		return _taskFinished.events();
	}

	int changeRequestedAmount(MTP::DcId dcId, int index, int delta);
	void requestSucceeded(
		MTP::DcId dcId,
		int index,
		int amountAtRequestStart,
		crl::time timeAtRequestStart,
		bool floodDelayed);
	void checkSendNextAfterSuccess(MTP::DcId dcId);
	void reconsiderManagedDownloads(bool enabled);
	[[nodiscard]] bool canReserveManaged(
		DocumentId document, MTP::DcId logical, MTP::DcId routed, int64 size) const;
	[[nodiscard]] bool reserveManaged(const PendingDownload &job, MTP::DcId logical, MTP::DcId routed);
	void releaseManaged(const QUuid &id);
	void setManagedPriority(const QUuid &id, DownloadQueuePriority priority);
	void setManagedBandwidth(const QUuid &id, qint64 rate);
	void bandwidthPolicyChanged();
	void restoreDownloadRetryDeadlines();
	void networkRestored();
	void wakeBandwidthRequests(const QUuid &id = {});
	[[nodiscard]] int managedBandwidthBlock(const QUuid &id) const;
	void visitBandwidthCandidates(Fn<void(MTP::DcId, const QUuid &, quint64, int, crl::time)> visit);
	bool dispatchBandwidth(MTP::DcId dc, const QUuid &id);
	[[nodiscard]] bool managedCanSend(const QUuid &id) const;
	[[nodiscard]] bool managedHasRequests(const QUuid &id) const;
	[[nodiscard]] bool managedRequestsWaiting(const QUuid &id) const;
	[[nodiscard]] bool freezeManagedDrain(const QUuid &id);
	[[nodiscard]] bool managedRefreshing(const QUuid &id) const;
	[[nodiscard]] MTP::DcId managedRoute(const QUuid &id) const;
	[[nodiscard]] crl::time managedRetryUntil(DocumentId document) const;
	[[nodiscard]] rpl::producer<> managedChanges() const { return _managedChanges.events(); }
	[[nodiscard]] int chooseSessionIndex(MTP::DcId dcId) const;

	void notifyNonPremiumDelay(DocumentId id) {
		_nonPremiumDelays.fire_copy(id);
	}
	[[nodiscard]] rpl::producer<DocumentId> nonPremiumDelays() const {
		return _nonPremiumDelays.events();
	}

private:
	class Queue final {
	public:
		void enqueue(not_null<Task*> task, int priority);
		void remove(not_null<Task*> task);
		void resetGeneration();
		[[nodiscard]] bool empty() const;
		[[nodiscard]] Task *nextTask(bool onlyHighestPriority) const;
		void removeSession(int index);
		[[nodiscard]] auto &tasks() const { return _tasks; }
		DownloadDispatchTicket cursor = { 0, 0 };
		bool nativeTurn = true;

	private:
		struct Enqueued {
			not_null<Task*> task;
			int priority = 0;
		};
		std::vector<Enqueued> _tasks;

	};
	struct DcSessionBalanceData {
		DcSessionBalanceData();

		int requested = 0;
		int successes = 0; // Since last timeout in this dc in any session.
		int maxWaitedAmount = 0;
	};
	struct DcBalanceData {
		DcBalanceData();

		std::vector<DcSessionBalanceData> sessions;
		crl::time lastSessionRemove = 0;
		int sessionRemoveIndex = 0;
		int sessionRemoveTimes = 0;
		int timeouts = 0; // Since all sessions had successes >= required.
		int totalRequested = 0;
	};
	struct KillSessionsWhen {
		crl::time when = 0;
		bool retry = false;
	};

	void checkSendNext();
	void checkSendNext(MTP::DcId dcId);
	bool trySendNextPart(MTP::DcId dcId, Queue &queue, const QUuid &turn = {});
	[[nodiscard]] int availableSession(MTP::DcId dc) const;
	struct Managed {
		DocumentId document = 0;
		MTP::DcId logical = 0;
		MTP::DcId routed = 0;
		int64 size = 0;
		DownloadQueuePriority priority = DownloadQueuePriority::Normal;
		quint64 sequence = 0;
		std::shared_ptr<DownloadBandwidth::Job> bandwidth;
		bool suspending = false;
	};
	[[nodiscard]] bool managedCapacity(
		const Managed &candidate, const QUuid &id, bool replay = false) const;
	[[nodiscard]] bool nativeCapacity(const Task &task, MTP::DcId route) const;
	void managedRouteChanged(const QUuid &id, MTP::DcId dc);
	void updateDocumentPayloadTasks(not_null<Task*> task, bool wasActive);
	void managedWorkChanged();
	void refreshManagedRoutes();
	void rememberManagedRetry(DocumentId document, crl::time deadline, bool mandatory = false);
	void preserveManagedRetry(DocumentId document, mtpRequestId request);
	void expireManagedRetryDeadlines();
	bool fileMigrated(mtpRequestId request, MTP::DcId dc);
	friend class DownloadMtprotoTask;

	void killSessionsSchedule(MTP::DcId dcId, bool retry = false);
	void killSessionsCancel(MTP::DcId dcId);
	void killSessions();
	[[nodiscard]] bool killSessions(MTP::DcId dcId, bool retry);

	void resetGeneration();
	void sessionTimedOut(MTP::DcId dcId, int index);
	void removeSession(MTP::DcId dcId);

	const not_null<ApiWrap*> _api;

	rpl::event_stream<> _taskFinished;
	rpl::event_stream<DocumentId> _nonPremiumDelays;

	base::flat_map<MTP::DcId, DcBalanceData> _balanceData;
	base::Timer _resetGenerationTimer;

	base::flat_map<MTP::DcId, KillSessionsWhen> _killSessionsWhen;
	base::Timer _killSessionsTimer;

	base::flat_map<MTP::DcId, Queue> _queues;
	base::flat_set<Task*> _documentPayloadTasks;
	base::flat_map<QUuid, Managed> _managed;
	base::flat_map<DocumentId, crl::time> _managedRetryDeadlines;
	base::Timer _managedRetryTimer;
	base::Timer _bandwidthTimer;
	crl::time _bandwidthWakeAt = 0;
	quint64 _managedSequence = 0;
	bool _sending = false;
	bool _managedWake = false;
	bool _manageDownloads = false;
	int _smallDownloadLimit = 5;
	int _largeDownloadLimit = 2;
	base::flat_set<MTP::DcId> _sendAgain;
	rpl::event_stream<> _managedChanges;
	rpl::lifetime _lifetime;

};

class DownloadMtprotoTask : public base::has_weak_ptr {
public:
	struct Location {
		std::variant<
			StorageFileLocation,
			WebFileLocation,
			GeoPointLocation,
			AudioAlbumThumbLocation> data;
	};

	DownloadMtprotoTask(
		not_null<DownloadManagerMtproto*> owner,
		const StorageFileLocation &location,
		Data::FileOrigin origin);
	DownloadMtprotoTask(
		not_null<DownloadManagerMtproto*> owner,
		MTP::DcId dcId,
		const Location &location);
	virtual ~DownloadMtprotoTask();

	[[nodiscard]] MTP::DcId dcId() const;
	[[nodiscard]] Data::FileOrigin fileOrigin() const;
	[[nodiscard]] uint64 objectId() const;
	[[nodiscard]] const Location &location() const;

	[[nodiscard]] virtual bool readyToRequest() const = 0;
	[[nodiscard]] bool loadPart(int sessionIndex, bool managed = false, bool nativeOnly = false);
	void removeSession(int sessionIndex);

	void refreshFileReferenceFrom(
		const Data::UpdatedFileReferences &updates,
		int requestId,
		const QByteArray &current);

protected:
	[[nodiscard]] virtual QUuid managedJob() const;
	[[nodiscard]] virtual int64 downloadSize() const;
	[[nodiscard]] DocumentId documentObjectId() const;
	[[nodiscard]] virtual bool readyForNative() const;
	[[nodiscard]] virtual bool readyForManaged() const;
	[[nodiscard]] virtual int64 takeNativeRequestOffset();
	[[nodiscard]] virtual int64 takeManagedRequestOffset();
	void promotePlaybackOffset(int64 offset);
	void setSharedSave(int64 offset, bool save, bool playback);
	[[nodiscard]] virtual bool canShareRequests() const;
	[[nodiscard]] virtual bool sharedSaveOffset(int64 offset) const;
	void updateFileReference(const QByteArray &reference);
	[[nodiscard]] bool haveSentRequests() const;
	[[nodiscard]] bool haveSentRequestForOffset(int64 offset) const;
	void cancelAllRequests();
	void cancelRequestForOffset(int64 offset);

	void addToQueue(int priority = 0);
	void removeFromQueue();

	[[nodiscard]] ApiWrap &api() const {
		return _owner->api();
	}

private:
	friend struct Core::SecretChatsSelftests::DownloadAccess;

	struct RequestData {
		int64 offset = 0;
		mutable int sessionIndex = 0;
		int requestedInSession = 0;
		crl::time sent = 0;
		bool floodDelayed = false;
		mutable QUuid managed;
		MTP::DcId route = 0;
		bool payload = true;
		mutable bool playback = false;
		bool refreshing = false;
		int referenceRetries = 0;
		int migrations = 0;
		int cdnReuploads = 0;
		bool playbackResponse = false;
		std::shared_ptr<DownloadBandwidth::Request> bandwidth;
		mutable QUuid bandwidthJob;

		[[nodiscard]] bool managedOnly() const {
			return !managed.isNull() && !playback;
		}

		inline bool operator<(const RequestData &other) const {
			return offset < other.offset;
		}
	};
	struct CdnFileHash {
		CdnFileHash(int limit, QByteArray hash) : limit(limit), hash(hash) {
		}
		int limit = 0;
		QByteArray hash;
	};
	enum class CheckCdnHashResult {
		NoHash,
		Invalid,
		Good,
	};
	enum class FinishRequestReason {
		Success,
		Redirect,
		Cancel,
	};

	// Called only if readyToRequest() == true.
	[[nodiscard]] virtual int64 takeNextRequestOffset() = 0;
	virtual bool feedPart(int64 offset, const QByteArray &bytes, bool playbackResponse) = 0;
	virtual bool setWebFileSizeHook(int64 size);
	virtual void cancelOnFail() = 0;
	virtual void cancelPartOnFail(int64 offset, bool saveOnly);

	void cancelRequest(mtpRequestId requestId);
	void failRequest(mtpRequestId requestId);
	void failFinishedRequest(const RequestData &requestData, bool hashes);
	bool makeRequest(RequestData requestData, bool retry = true);
	[[nodiscard]] MTP::DcId effectiveDc() const;
	[[nodiscard]] bool hasPayloadPartCapacity() const;
	[[nodiscard]] bool readyForNativeDispatch() const;
	[[nodiscard]] bool hasNativeRetry() const;
	[[nodiscard]] bool readyForManagedDispatch() const;
	[[nodiscard]] bool ownsManagedRequest(const QUuid &id) const;
	bool fileMigrated(mtpRequestId request, MTP::DcId dc);
	friend class DownloadManagerMtproto;
	void normalPartLoaded(
		const MTPupload_File &result,
		mtpRequestId requestId);
	void webPartLoaded(
		const MTPupload_WebFile &result,
		mtpRequestId requestId);
	void cdnPartLoaded(
		const MTPupload_CdnFile &result,
		mtpRequestId requestId);
	void reuploadDone(
		const MTPVector<MTPFileHash> &result,
		mtpRequestId requestId);
	void requestMoreCdnFileHashes();
	[[nodiscard]] Fn<void(crl::time, bool)> observeControlRetry(const RequestData &data);
	void getCdnFileHashesDone(
		const MTPVector<MTPFileHash> &result,
		mtpRequestId requestId);

	bool partLoaded(const RequestData &data, const QByteArray &bytes);

	bool partFailed(const MTP::Error &error, mtpRequestId requestId);
	bool normalPartFailed(
		QByteArray fileReference,
		const MTP::Error &error,
		mtpRequestId requestId);
	bool cdnPartFailed(const MTP::Error &error, mtpRequestId requestId);

	[[nodiscard]] mtpRequestId sendRequest(const RequestData &requestData);
	void placeSentRequest(
		mtpRequestId requestId,
		const RequestData &requestData);
	[[nodiscard]] RequestData finishSentRequest(
		mtpRequestId requestId,
		FinishRequestReason reason,
		qint64 received = 0);
	void switchToCDN(
		const RequestData &requestData,
		const MTPDupload_fileCdnRedirect &redirect);
	void addCdnHashes(const QVector<MTPFileHash> &hashes);
	void changeCDNParams(
		const RequestData &requestData,
		MTP::DcId dcId,
		const QByteArray &token,
		const QByteArray &encryptionKey,
		const QByteArray &encryptionIV,
		const QVector<MTPFileHash> &hashes);

	[[nodiscard]] CheckCdnHashResult checkCdnFileHash(
		int64 offset,
		bytes::const_span buffer);

	void subscribeToDelays();

	const not_null<DownloadManagerMtproto*> _owner;
	const MTP::DcId _dcId = 0;

	// _location can be changed with an updated file_reference.
	Location _location;
	const Data::FileOrigin _origin;

	base::flat_map<mtpRequestId, RequestData> _sentRequests;
	DownloadPayloadPresence _documentPayloadPresence;
	base::flat_map<int64, mtpRequestId> _requestByOffset;
	std::vector<RequestData> _managedRetries;
	MTP::DcId _migratedDc = 0;

	MTP::DcId _cdnDcId = 0;
	bool _cdnOriginOnly = false;
	QByteArray _cdnToken;
	QByteArray _cdnEncryptionKey;
	QByteArray _cdnEncryptionIV;
	base::flat_map<int64, CdnFileHash> _cdnFileHashes;
	base::flat_map<RequestData, QByteArray> _cdnUncheckedParts;
	mtpRequestId _cdnHashesRequestId = 0;

	rpl::lifetime _delaysLifetime;

};

} // namespace Storage
