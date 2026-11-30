/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"

#include <algorithm>
#include <span>

class QUuid;

namespace Main {
class Session;
} // namespace Main

namespace Media::Streaming {
class Loader;
} // namespace Media::Streaming

namespace Storage {
class DownloadMtprotoTask;
} // namespace Storage

namespace rpl {
class lifetime;
} // namespace rpl

namespace Test {

// Main-thread observations. Event names must be fixed literals.
// See test/docs/helpers/test_download_diagnostics.md.
using DownloadTask = Storage::DownloadMtprotoTask;

enum class DownloadRpcKind { Part, CdnPart, CdnHashes, CdnReupload };
enum class DownloadRpcEnd { Success, Redirect, Cancel, Failure };
enum class DownloadStreamOwner { Playback, Save, Shared };

void TrackDownloadDiagnostics(
	Main::Session *session,
	rpl::lifetime &lifetime);
void FinishDownloadDiagnostics();
void DownloadDiagnosticsEvent(const char *event, int64 value = 0);
[[nodiscard]] bool DownloadDiagnosticsActive();
void DownloadBandwidthAttempts(Main::Session *session, const QUuid &id, int request,
	std::span<const qint64> attempts, qint64 bytes);

void RegisterDownloadTask(const DownloadTask *task, Main::Session *session);
void DownloadTaskBackend(const DownloadTask *task, const char *backend,
	int64 size, bool automatic = false);
void DownloadTaskQueued(const DownloadTask *task, int priority);
void DownloadTaskDemoted(const DownloadTask *task);
void DownloadTaskRemoved(const DownloadTask *task);
void DownloadTaskDestroyed(const DownloadTask *task);
void DownloadTaskEvent(const DownloadTask *task, const char *event,
	int64 value = 0, int64 aux = 0);
void DownloadDcEvent(Main::Session *session, int dc, const char *event,
	int value);

[[nodiscard]] bool DownloadWindowSample(
	Main::Session *session, int dc, int selectedSession, int bytes);
void DownloadSessionWindow(
	Main::Session *session, int dc, int index, int requested, int budget);
[[nodiscard]] bool DownloadCandidateSample(
	const DownloadTask *first, const DownloadTask *selected,
	bool priorityRestricted, int candidates, int observed);
void DownloadCandidate(
	const DownloadTask *task, int priority, int position, const char *reason,
	bool ready);

template <typename Sessions>
void ObserveDownloadWindows(Main::Session *session, int dc,
		const Sessions &sessions, int selectedSession, int bytes) {
	if (!DownloadWindowSample(session, dc, selectedSession, bytes)) {
		return;
	}
	auto index = 0;
	for (const auto &entry : sessions) {
		DownloadSessionWindow(
			session, dc, index++, entry.requested, entry.maxWaitedAmount);
	}
}

template <typename Tasks>
void ObserveDownloadCandidates(const Tasks &tasks, const DownloadTask *selected,
		bool onlyHighestPriority) {
	if (tasks.empty()) {
		return;
	}
	const auto count = int(tasks.size());
	const auto observed = std::min(count, 32);
	const auto highest = tasks.front().priority;
	const auto restricted = onlyHighestPriority && (highest > 0);
	if (!DownloadCandidateSample(
			tasks.front().task.get(), selected, restricted, count, observed)) {
		return;
	}
	for (auto i = 0; i != observed; ++i) {
		const auto &entry = tasks[i];
		const auto task = entry.task.get();
		const auto ready = task == selected || task->readyToRequest();
		const auto reason = (task == selected)
			? "selected"
			: !ready
			? "not_ready"
			: (restricted && entry.priority != highest)
			? "priority"
			: "later";
		DownloadCandidate(task, entry.priority, i, reason, ready);
	}
}

void DownloadRequestSent(const DownloadTask *task, int request, int64 offset,
	int route, int index, DownloadRpcKind kind);
void DownloadRequestReply(int request, int64 bytes);
void DownloadRequestFinished(int request, DownloadRpcEnd end);
void DownloadRpcEvent(int request, const char *event, int value = 0,
	int route = 0);
void DownloadPartDelivered(const DownloadTask *task, int64 bytes);

void DownloadFileEvent(Main::Session *session, uint64 document,
	const char *event, int64 value = 0, int64 aux = 0);
void DownloadRowProgress(
	Main::Session *session, uint64 document, int64 ready, int64 total,
	bool hidden);
void RegisterDownloadJob(
	Main::Session *session, const QUuid &id, uint64 document, int state,
	const char *event);
void DownloadJobEvent(Main::Session *session, const QUuid &id,
	const char *event, int64 value = 0, int64 aux = 0);
void DownloadSinkLimit(Main::Session *session, const QUuid &id, int limit);
void DownloadSinkProgress(
	Main::Session *session, const QUuid &id, int outstanding, int writeDelta,
	int64 written, int64 committed);
void DownloadSinkReset(Main::Session *session, const QUuid &id);
void DownloadStreamPart(
	const Media::Streaming::Loader *loader, DownloadStreamOwner owner);

} // namespace Test
