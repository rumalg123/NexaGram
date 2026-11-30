/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/timer.h"
#include "data/data_file_origin.h"
#include "media/streaming/media_streaming_loader.h"
#include "media/streaming/media_streaming_download_attachment.h"
#include "mtproto/sender.h"
#include "storage/download_manager_mtproto.h"

namespace Media {
namespace Streaming {

class LoaderMtproto : public Loader, public Storage::DownloadMtprotoTask {
public:
	LoaderMtproto(
		not_null<Storage::DownloadManagerMtproto*> owner,
		const StorageFileLocation &location,
		int64 size,
		Data::FileOrigin origin);

	[[nodiscard]] Storage::Cache::Key baseCacheKey() const override;
	[[nodiscard]] int64 size() const override;
	[[nodiscard]] uint64 documentId() const override;
	void updateReference(const QByteArray &reference) override;

	void load(int64 offset) override;
	void loadForDownload(int64 offset) override;
	void setDownloadInterest(int64 offset, bool save, bool playback) override;
	void cancel(int64 offset) override;
	void resetPriorities() override;
	void setPriority(int priority) override;
	void stop() override;

	void tryRemoveFromQueue() override;

	// Parts will be sent from the main thread.
	[[nodiscard]] rpl::producer<LoadedPart> parts() const override;
	[[nodiscard]] rpl::producer<SpeedEstimate> speedEstimate() const override;

	void attachDownloader(
		not_null<Storage::StreamedFileDownloader*> downloader) override;
	void clearAttachedDownloader() override;

private:
	struct StatsEntry {
		crl::time start = 0;
		crl::time end = 0;
		int64 offset = 0;
	};

	bool readyToRequest() const override;
	QUuid managedJob() const override;
	int64 downloadSize() const override;
	bool readyForNative() const override;
	bool readyForManaged() const override;
	int64 takeNativeRequestOffset() override;
	int64 takeManagedRequestOffset() override;
	int64 takeNextRequestOffset() override;
	int64 takeOffset(bool download);
	bool feedPart(int64 offset, const QByteArray &bytes, bool playbackResponse) override;
	bool canShareRequests() const override;
	bool sharedSaveOffset(int64 offset) const override;
	void cancelPartOnFail(int64 offset, bool saveOnly) override;
	void cancelOnFail() override;

	void cancelForOffset(int64 offset);
	void addToQueueWithPriority();
	[[nodiscard]] bool havePendingWork() const;

	void checkStats();

	const int64 _size = 0;
	int _priority = 0;

	MTP::Sender _api;

	PriorityQueue _requested;
	PriorityQueue _downloadRequested;
	SharedRequestOrder _requestOrder;
	rpl::event_stream<LoadedPart> _parts;
	base::flat_set<int64> _sharedSaveOffsets;
	rpl::event_stream<SpeedEstimate> _speedEstimate;

	std::vector<StatsEntry> _stats;
	crl::time _firstRequestStart = 0;
	base::Timer _statsTimer;

	Storage::StreamedFileDownloader *_downloader = nullptr;

};

} // namespace Streaming
} // namespace Media
