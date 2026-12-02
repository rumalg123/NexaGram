/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "media/streaming/media_streaming_loader_mtproto.h"

#include "apiwrap.h"
#include "main/main_session.h"
#include "storage/cache/storage_cache_types.h"
#include "storage/streamed_file_downloader.h"
#include "test/test_download_diagnostics.h"

namespace Media {
namespace Streaming {
namespace {

constexpr auto kCheckStatsInterval = crl::time(1000);
constexpr auto kInitialStatsWait = 5 * crl::time(1000);

} // namespace

LoaderMtproto::LoaderMtproto(
	not_null<Storage::DownloadManagerMtproto*> owner,
	const StorageFileLocation &location,
	int64 size,
	Data::FileOrigin origin)
: DownloadMtprotoTask(owner, location, origin)
, _size(size)
, _api(&api().instance())
, _statsTimer([=] { checkStats(); }) {
	Test::DownloadTaskBackend(this, "stream", size);
}

Storage::Cache::Key LoaderMtproto::baseCacheKey() const {
	return v::get<StorageFileLocation>(
		location().data
	).bigFileBaseCacheKey();
}

int64 LoaderMtproto::size() const {
	return _size;
}

uint64 LoaderMtproto::documentId() const {
	return objectId();
}

void LoaderMtproto::updateReference(const QByteArray &reference) {
	updateFileReference(reference);
}

void LoaderMtproto::load(int64 offset) {
	_downloadRequested.remove(offset);
	promotePlaybackOffset(offset);
	if (_downloader) {
		const auto weak = base::make_weak(this);
		auto bytes = _downloader->readLoadedPart(offset);
		if (!weak) {
			return;
		} else if (!bytes.isEmpty()) {
			cancelForOffset(offset);
			if (weak) {
				_parts.fire({ .offset = offset, .bytes = std::move(bytes), .fromCache = true });
			}
			return;
		}
	}
	if (haveSentRequestForOffset(offset)) {
		return;
	} else if (_requested.add(offset)) {
		addToQueueWithPriority();
	}
}

void LoaderMtproto::loadForDownload(int64 offset) {
	if (!haveSentRequestForOffset(offset) && _downloadRequested.add(offset)) {
		addToQueueWithPriority();
	}
}

void LoaderMtproto::setDownloadInterest(int64 offset, bool save, bool playback) {
	if (save && playback && !managedJob().isNull()) {
		_sharedSaveOffsets.insert(offset);
	} else {
		_sharedSaveOffsets.remove(offset);
	}
	setSharedSave(offset, save, playback);
	if (save && !playback && _requested.remove(offset)) {
		loadForDownload(offset);
	}
}

bool LoaderMtproto::canShareRequests() const {
	return true;
}

bool LoaderMtproto::sharedSaveOffset(int64 offset) const {
	return _sharedSaveOffsets.contains(offset);
}

void LoaderMtproto::addToQueueWithPriority() {
	addToQueue(_priority);
}

bool LoaderMtproto::havePendingWork() const {
	return readyToRequest() || haveSentRequests();
}

void LoaderMtproto::stop() {
	crl::on_main(this, [=] {
		cancelAllRequests();
		_requested.clear();
		_downloadRequested.clear();
		_sharedSaveOffsets.clear();
		_stats.clear();
		_statsTimer.cancel();
		_firstRequestStart = 0;
		_requestOrder = {};
		removeFromQueue();
	});
}

void LoaderMtproto::tryRemoveFromQueue() {
	crl::on_main(this, [=] {
		if (!havePendingWork()) {
			removeFromQueue();
		}
	});
}

void LoaderMtproto::cancel(int64 offset) {
	cancelForOffset(offset);
}

void LoaderMtproto::cancelForOffset(int64 offset) {
	_sharedSaveOffsets.remove(offset);
	std::erase_if(_stats, [&](const auto &sample) { return sample.offset == offset && !sample.end; });
	if (haveSentRequestForOffset(offset)) {
		cancelRequestForOffset(offset);
		if (readyToRequest()) {
			addToQueueWithPriority();
		} else {
			api().session().downloader().checkSendNextAfterSuccess(dcId());
		}
	} else {
		_requested.remove(offset);
		_downloadRequested.remove(offset);
	}
}

void LoaderMtproto::attachDownloader(
		not_null<Storage::StreamedFileDownloader*> downloader) {
	_downloader = downloader;
}

void LoaderMtproto::clearAttachedDownloader() {
	_downloader = nullptr;
	_sharedSaveOffsets.clear();
}

void LoaderMtproto::resetPriorities() {
	crl::on_main(this, [=] {
		_requested.resetPriorities();
	});
}

void LoaderMtproto::setPriority(int priority) {
	if (_priority == priority) {
		return;
	}
	_priority = priority;
	if (havePendingWork()) {
		addToQueueWithPriority();
	} else {
		removeFromQueue();
	}
}

bool LoaderMtproto::readyToRequest() const {
	return !_requested.empty() || !_downloadRequested.empty();
}

QUuid LoaderMtproto::managedJob() const {
	return _downloader ? _downloader->managedDownloadId() : QUuid();
}

int64 LoaderMtproto::downloadSize() const {
	return _size;
}

bool LoaderMtproto::readyForNative() const {
	return managedJob().isNull() ? readyToRequest() : !_requested.empty();
}

bool LoaderMtproto::readyForManaged() const {
	return !_downloadRequested.empty();
}

int64 LoaderMtproto::takeNativeRequestOffset() {
	return managedJob().isNull() ? takeNextRequestOffset() : takeOffset(false);
}

int64 LoaderMtproto::takeManagedRequestOffset() {
	return takeOffset(true);
}

int64 LoaderMtproto::takeNextRequestOffset() {
	const auto download = _requestOrder.takeDownload(
		!_requested.empty(),
		!_downloadRequested.empty());
	return takeOffset(download);
}

int64 LoaderMtproto::takeOffset(bool download) {
	const auto entry = download ? _downloadRequested.take() : _requested.take();
	Assert(entry.has_value());

	const auto offset = entry->value;
	const auto time = crl::now();
	if (!_firstRequestStart) {
		_firstRequestStart = time;
	}
	_stats.push_back({ .start = crl::now(), .offset = offset });

	return offset;
}

bool LoaderMtproto::feedPart(int64 offset, const QByteArray &bytes, bool playbackResponse) {
	_sharedSaveOffsets.remove(offset);
	const auto time = crl::now();
	for (auto &entry : _stats) {
		if (entry.offset == offset && entry.start < time) {
			entry.end = time;
			if (!_statsTimer.isActive()) {
				const auto checkAt = std::max(
					time + kCheckStatsInterval,
					_firstRequestStart + kInitialStatsWait);
				_statsTimer.callOnce(checkAt - time);
			}
			break;
		}
	}
	_parts.fire({ .offset = offset, .bytes = bytes, .playbackResponse = playbackResponse });
	return true;
}

void LoaderMtproto::cancelOnFail() {
	_parts.fire({ LoadedPart::kFailedOffset });
}

void LoaderMtproto::cancelPartOnFail(int64 offset, bool saveOnly) {
	_sharedSaveOffsets.remove(offset);
	std::erase_if(_stats, [&](const auto &sample) { return sample.offset == offset && !sample.end; });
	_parts.fire({ .offset = LoadedPart::kFailedOffset,
		.failedOffset = offset, .saveOnlyFailure = saveOnly });
}

rpl::producer<LoadedPart> LoaderMtproto::parts() const {
	return _parts.events();
}

rpl::producer<SpeedEstimate> LoaderMtproto::speedEstimate() const {
	return _speedEstimate.events();
}

void LoaderMtproto::checkStats() {
	const auto time = crl::now();
	const auto from = time - kInitialStatsWait;
	{ // Erase all stats entries that are too old.
		for (auto i = begin(_stats); i != end(_stats);) {
			if (i->start >= from) {
				break;
			} else if (i->end && i->end < from) {
				i = _stats.erase(i);
			} else {
				++i;
			}
		}
	}
	if (_stats.empty()) {
		return;
	}
	// Count duration for which at least one request was in progress.
	// This is the time we should consider for download speed.
	// We don't count time when no requests were in progress.
	auto durationCountedTill = _stats.front().start;
	auto duration = crl::time(0);
	auto received = int64(0);
	for (const auto &entry : _stats) {
		if (entry.start > durationCountedTill) {
			durationCountedTill = entry.start;
		}
		const auto till = entry.end ? entry.end : time;
		if (till > durationCountedTill) {
			duration += (till - durationCountedTill);
			durationCountedTill = till;
		}
		if (entry.end) {
			received += Storage::kDownloadPartSize;
		}
	}
	if (duration) {
		_speedEstimate.fire({
			.bytesPerSecond = int(std::clamp(
				int64(received * 1000 / duration),
				int64(0),
				int64(64 * 1024 * 1024))),
			.unreliable = (received < 3 * Storage::kDownloadPartSize),
		});
	}
}

} // namespace Streaming
} // namespace Media
