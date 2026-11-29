/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#if defined _DEBUG || defined TDESKTOP_RELEASE_TEST_HARNESS

#include "test/test_runner.h"

#include "core/application.h"
#include "core/core_download_settings.h"
#include "data/data_document.h"
#include "data/data_download_manager.h"
#include "data/data_media_types.h"
#include "data/data_session.h"
#include "history/history_item.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "test/test_log.h"

#include <QtCore/QDir>

namespace Test {
namespace {

using Result = Storage::DownloadQueueResult;
using Mode = Storage::DownloadQueueMode;
using Preference = Storage::DownloadPreference;
using Disposition = Storage::DownloadQueueDisposition;
using Priority = Storage::DownloadQueuePriority;
using Manager = Data::DownloadManager;

Main::Session *FixtureSession() {
	auto &domain = Core::App().domain();
	if (!domain.started() || !domain.active().sessionExists()) {
		return nullptr;
	}
	auto &session = domain.active().session();
	return session.isTestMode() ? &session : nullptr;
}

std::optional<Data::EnqueueDownloadRequest> Request(
		Main::Session &session,
		const char *environment,
		const QString &destination) {
	const auto value = qEnvironmentVariable(environment).toLongLong();
	if (value <= 0 || value > 0x7FFFFFFF) {
		return std::nullopt;
	}
	const auto id = FullMsgId(peerFromUser(session.userId()), MsgId(value));
	const auto item = session.data().message(id);
	const auto media = item ? item->media() : nullptr;
	const auto document = media ? media->document() : nullptr;
	if (!document) {
		return std::nullopt;
	}
	return Data::EnqueueDownloadRequest{ id, document->id, destination };
}

void CheckResult(Result actual, Result expected, const QString &label) {
	Check(actual == expected, label, u"result=%1"_q.arg(int(actual)));
}

void CheckSeeded(const std::vector<Data::QueuedDownload> &queue) {
	Check(queue.size() == 3, u"three managed records"_q, QString::number(int(queue.size())));
	if (queue.size() != 3) {
		return;
	}
	const auto &held = queue[0];
	const auto &paused = queue[1];
	const auto &ready = queue[2];
	Check(held.queue.priority == Priority::High && held.queue.disposition == Disposition::Held
		&& held.queue.bytesPerSecond == 64 * 1024 && !held.eligible, u"high held with limit"_q);
	Check(paused.queue.priority == Priority::Normal && paused.queue.disposition == Disposition::Paused
		&& paused.queue.order < ready.queue.order && !paused.eligible, u"manual pause reordered in Normal"_q);
	Check(ready.queue.priority == Priority::Normal && ready.queue.disposition == Disposition::Ready
		&& ready.queue.bytesPerSecond == 0, u"ready Normal with unlimited rate"_q);
	for (const auto &entry : queue) {
		const auto sink = Storage::PersistentFileSink({
			entry.id.job, entry.destination, entry.size,
		});
		Check(entry.queue.deferred
			&& Storage::PersistentDownloadPathMissing(entry.destination)
			&& Storage::PersistentDownloadPathMissing(sink.stagingPath())
			&& Storage::PersistentDownloadPathMissing(sink.checkpointPath()),
			u"deferred job leaves destination and artifacts absent"_q);
	}
}

void Seed(Main::Session &session, const QDir &directory) {
	auto &manager = Core::App().downloadManager();
	auto &settings = Core::App().downloadSettings();
	const auto account = session.uniqueId();
	const auto a = Request(session, "TDESKTOP_M2_MSG_A", directory.filePath(u"m2-a.bin"_q));
	const auto b = Request(session, "TDESKTOP_M2_MSG_B", directory.filePath(u"m2-b.bin"_q));
	const auto c = Request(session, "TDESKTOP_M2_MSG_C", directory.filePath(u"m2-c.bin"_q));
	if (!a || !b || !c || !manager.queuedDownloads(account).empty()) {
		Fail(u"seed requires three loaded fixture documents and an empty queue"_q);
		return;
	}
	if (!settings.setPreference(Preference::AdvancedEnabled, false)
		|| !settings.setPreference(Preference::ManualQueue, false)) {
		Fail(u"save initial fixture settings"_q);
		return;
	}
	CheckResult(manager.enqueueDownload(account, *a).result, Result::Disabled, u"opt-in is required"_q);
	if (!settings.setPreference(Preference::AdvancedEnabled, true)) {
		Fail(u"opt in for queue fixture"_q);
		return;
	}
	auto collision = *a;
	collision.destination = directory.filePath(u"occupied.bin"_q);
	CheckResult(manager.enqueueDownload(account, collision).result, Result::Conflict,
		u"refuse an existing destination"_q);
	collision.destination = directory.filePath(u"occupied.bin/child.bin"_q);
	CheckResult(manager.enqueueDownload(account, collision).result, Result::Invalid,
		u"refuse a file as a destination directory"_q);
	const auto single = manager.enqueueDownload(account, *a);
	CheckResult(single.result, Result::Applied, u"single automatic enqueue"_q);
	if (single.ids.size() != 1 || !settings.setPreference(Preference::ManualQueue, true)) {
		Fail(u"prepare manual queue mode"_q);
		return;
	}
	CheckResult(manager.enqueueDownloads(account, { *b, *a }).result, Result::Conflict,
		u"one conflicting record rejects the entire batch"_q);
	Check(manager.queuedDownloads(account).size() == 1, u"failed bulk leaves one record"_q);
	const auto bulk = manager.enqueueDownloads(account, { *b, *c });
	CheckResult(bulk.result, Result::Applied, u"two jobs in one manual enqueue"_q);
	if (bulk.ids.size() != 2) {
		return;
	}
	const auto manual = manager.queuedDownloads(account);
	Check(manual.size() == 3 && manual[1].queue.disposition == Disposition::Held
		&& manual[2].queue.disposition == Disposition::Held, u"manual mode defaults new jobs to held"_q);
	CheckResult(manager.updateQueuedDownload(bulk.ids[0], { .disposition = Disposition::Ready }),
		Result::Applied, u"release manual hold"_q);
	CheckResult(manager.updateQueuedDownload(bulk.ids[0], {
		.priority = Priority::High,
		.disposition = Disposition::Held,
		.bytesPerSecond = 64 * 1024,
	}), Result::Applied, u"renew hold with priority and limit"_q);
	CheckResult(manager.updateQueuedDownload(bulk.ids[1], { .disposition = Disposition::Paused }),
		Result::Applied, u"pause deferred job"_q);
	CheckResult(manager.moveQueuedDownload(bulk.ids[1], Data::DownloadQueueMove::First),
		Result::Applied, u"move paused job to head of Normal"_q);
	CheckSeeded(manager.queuedDownloads(account));
}

void Adopt(Main::Session &session) {
	auto &manager = Core::App().downloadManager();
	const auto account = session.uniqueId();
	const auto file = session.local().pendingDownloadFile(account);
	const auto before = file.read();
	if (!before || before->queueFormat || before->jobs.size() != 1) {
		Fail(u"adoption requires one legacy staged job on an isolated profile"_q);
		return;
	}
	const auto &job = before->jobs.front();
	if (job.state != Storage::PendingDownloadState::Paused || job.stagingIdentity.isEmpty()) {
		Fail(u"adoption fixture is not an inspected paused partial"_q);
		return;
	}
	if (!Core::App().downloadSettings().setPreference(Preference::AdvancedEnabled, true)) {
		Fail(u"enable Advanced mode for adoption"_q);
		return;
	}
	const auto id = Storage::PendingDownloadId{ account, job.file.id };
	CheckResult(manager.updateQueuedDownload(id, { .disposition = Disposition::Paused }),
		Result::Applied, u"adopt legacy pause without starting a loader"_q);
	const auto after = file.read();
	Check(after && after->queueFormat && after->jobs.size() == 1,
		u"adoption makes one V4 record"_q);
	if (after && after->jobs.size() == 1) {
		const auto &saved = after->jobs.front();
		Check(saved.file.id == job.file.id && saved.file.checkpointKey == job.file.checkpointKey
			&& saved.file.destination == job.file.destination
			&& saved.stagingIdentity == job.stagingIdentity
			&& saved.backupPeer == job.backupPeer && saved.backupMessage == job.backupMessage
			&& saved.backupChannelAccess == job.backupChannelAccess && saved.queue
			&& !saved.queue->deferred && Storage::PendingDownloadManuallyPaused(saved)
			&& !manager.pendingView(id), u"adoption preserves identities and removes legacy resume action"_q);
	}
}

} // namespace

void SetupScenario(not_null<Runner*> runner) {
	const auto phase = qEnvironmentVariable("TDESKTOP_M2_PHASE");
	const auto destination = QDir::fromNativeSeparators(qEnvironmentVariable("TDESKTOP_M2_DEST"));
	const auto directory = QDir(destination);
	runner->waitEvent(u"launch_finished"_q);
	runner->waitForSessionReady();
	runner->add({
		.name = u"M2 registry and fixture readiness"_q,
		.until = [=] {
			const auto session = FixtureSession();
			if (!session || !QDir::isAbsolutePath(destination) || !directory.exists()) {
				return false;
			}
			auto &manager = Core::App().downloadManager();
			if (manager.pendingDestination(directory.filePath(u"m2-probe.bin"_q))
				!= Manager::PendingDestination::Available) {
				return false;
			}
			if (phase == u"seed"_q) {
				return Request(*session, "TDESKTOP_M2_MSG_A", {})
					&& Request(*session, "TDESKTOP_M2_MSG_B", {})
					&& Request(*session, "TDESKTOP_M2_MSG_C", {});
			} else if (phase == u"adopt"_q) {
				const auto views = manager.pendingViews(session->uniqueId());
				return views.size() == 1 && views.front().transfer.status
					!= Storage::DownloadStatus::Verifying;
			}
			return true;
		},
		.timeout = crl::time(120000),
	});
	runner->add({
		.name = u"M2 queue persistence"_q,
		.then = [=] {
			const auto session = FixtureSession();
			if (!session) {
				Fail(u"Test account disappeared"_q);
				return;
			}
			auto &manager = Core::App().downloadManager();
			auto &settings = Core::App().downloadSettings();
			const auto account = session->uniqueId();
			if (phase == u"seed"_q) {
				Seed(*session, directory);
			} else if (phase == u"adopt"_q) {
				Adopt(*session);
			} else if (phase == u"restore"_q || phase == u"disabled"_q || phase == u"blocked"_q) {
				const auto queue = manager.queuedDownloads(account);
				CheckSeeded(queue);
				if (queue.size() != 3) {
					return;
				}
				if (phase == u"restore"_q) {
					Check(settings.advancedQueueMode() == Mode::Manual,
						u"manual setting restored independently of record intent"_q);
					const auto startup = settings.activation().startupResume;
					Check(queue.back().startupHeld == !startup && queue.back().eligible == startup,
						u"ready job respects startup admission latch"_q);
				} else if (phase == u"disabled"_q) {
					Check(settings.setPreference(Preference::AdvancedEnabled, false)
						&& !settings.advancedQueueMode(), u"disable Advanced mode"_q);
					CheckSeeded(manager.queuedDownloads(account));
					CheckResult(manager.updateQueuedDownload(queue.back().id, { .disposition = Disposition::Ready }),
						Result::Disabled, u"disabled queue refuses changes and keeps jobs"_q);
				} else {
					if (!settings.setPreference(Preference::AdvancedEnabled, true)) {
						Fail(u"enable Advanced mode for the write-failure fixture"_q);
						return;
					}
					CheckResult(manager.updateQueuedDownload(queue.front().id, { .bytesPerSecond = 128 * 1024 }),
						Result::WriteFailed, u"external file lock rejects replacement"_q);
					CheckSeeded(manager.queuedDownloads(account));
				}
			} else if (phase == u"empty"_q) {
				Check(manager.queuedDownloads(account).empty(), u"second account has an independent queue"_q);
			} else if (phase == u"cleanup"_q) {
				const auto queue = manager.queuedDownloads(account);
				for (const auto &entry : queue) {
					CheckResult(manager.cancelQueuedDownload(entry.id), Result::Applied,
						u"cancel before staging"_q);
				}
			} else {
				Fail(u"unknown M2 fixture phase"_q);
			}
		},
	});
	if (phase == u"cleanup"_q) {
		runner->add({
			.name = u"M2 cancellation reconciliation"_q,
			.until = [] {
				const auto session = FixtureSession();
				return session && Core::App().downloadManager().queuedDownloads(session->uniqueId()).empty();
			},
			.then = [] { Pass(u"managed cancellation tombstones retired"_q); },
		});
	}
}

} // namespace Test

#endif
