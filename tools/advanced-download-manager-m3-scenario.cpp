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
#include "storage/download_manager_mtproto.h"
#include "test/test_log.h"
#include "test/test_l10n_seams.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>

namespace Test {
namespace {

using Result = Storage::DownloadQueueResult;
using Disposition = Storage::DownloadQueueDisposition;
using Priority = Storage::DownloadQueuePriority;
using Preference = Storage::DownloadPreference;

std::optional<double> SmallOverride;
std::optional<double> LargeOverride;

std::optional<double> LowerDcLimit(const QString &key) {
	if (key == u"small_queue_max_active_operations_count"_q) {
		return SmallOverride;
	} else if (key == u"large_queue_max_active_operations_count"_q) {
		return LargeOverride;
	}
	return std::nullopt;
}

std::vector<Main::Session*> Sessions() {
	auto result = std::vector<Main::Session*>();
	const auto &domain = Core::App().domain();
	if (domain.started()) {
		for (const auto &entry : domain.accounts()) {
			if (entry.account->sessionExists()) {
				auto &session = entry.account->session();
				if (!session.isTestMode()) {
					return {};
				}
				result.push_back(&session);
			}
		}
	}
	return result;
}

QString Alias(int account, int item) {
	return u"a%1-f%2"_q.arg(account + 1).arg(item + 1);
}

auto Requests(Main::Session &session, int account, const QDir &directory)
-> std::vector<Data::EnqueueDownloadRequest> {
	const auto key = QByteArray("TDESKTOP_M3_IDS_") + QByteArray::number(account + 1);
	const auto ids = qEnvironmentVariable(key.constData()).split(u',', Qt::SkipEmptyParts);
	auto result = std::vector<Data::EnqueueDownloadRequest>();
	for (const auto &id : ids) {
		const auto value = id.toLongLong();
		if (value <= 0 || value > 0x7FFFFFFF) {
			return {};
		}
		const auto full = FullMsgId(peerFromUser(session.userId()), MsgId(value));
		const auto item = session.data().message(full);
		const auto media = item ? item->media() : nullptr;
		const auto document = media ? media->document() : nullptr;
		if (!document) {
			return {};
		}
		result.push_back({ full, document->id,
			directory.filePath(Alias(account, int(result.size())) + u".bin"_q) });
	}
	return result;
}

std::vector<Data::QueuedDownload> Queue() {
	auto result = std::vector<Data::QueuedDownload>();
	for (const auto session : Sessions()) {
		auto jobs = Core::App().downloadManager().queuedDownloads(session->uniqueId());
		result.insert(end(result), begin(jobs), end(jobs));
	}
	return result;
}

bool Command(const QString &line) {
	const auto parts = line.simplified().split(u' ');
	const auto command = parts.value(0);
	const auto target = parts.value(1);
	auto &manager = Core::App().downloadManager();
	auto &settings = Core::App().downloadSettings();
	if (command == u"finish"_q) {
		return true;
	} else if (command == u"expect-active"_q) {
		auto ok = false;
		const auto expected = target.toInt(&ok);
		const auto queue = Queue();
		const auto active = std::count_if(begin(queue), end(queue), [](const auto &job) {
			return job.admission == Data::DownloadAdmissionState::Active;
		});
		Check(ok && expected == active, u"assert managed active count"_q,
			u"expected=%1 actual=%2"_q.arg(expected).arg(int(active)));
		return false;
	} else if (command == u"limit"_q) {
		Check(settings.setManagedDownloadLimit(target.toInt()), u"change active cap"_q);
		return false;
	} else if (command == u"advanced"_q) {
		Check((target == u"on"_q || target == u"off"_q)
			&& settings.setPreference(Preference::AdvancedEnabled, target == u"on"_q), u"change opt-in"_q);
		return false;
	} else if (command == u"dc-small"_q || command == u"dc-large"_q || command == u"dc-live"_q) {
		if (command == u"dc-live"_q) {
			SmallOverride.reset();
			LargeOverride.reset();
		} else if (target == u"1"_q || target == u"invalid"_q) {
			auto &value = (command == u"dc-small"_q) ? SmallOverride : LargeOverride;
			value = (target == u"1"_q) ? 1.0 : -1.0;
		} else {
			Fail(u"DC fixture accepts 1 or invalid"_q);
			return false;
		}
		SetAppConfigDoubleOverride(LowerDcLimit);
		for (const auto session : Sessions()) {
			session->downloader().reconsiderManagedDownloads(settings.advancedQueueMode().has_value());
		}
		return false;
	}
	auto matched = command == u"show"_q;
	for (const auto &job : Queue()) {
		const auto alias = QFileInfo(job.destination).completeBaseName();
		if (command == u"show"_q) {
			Note(u"%1 disposition=%2 priority=%3 admission=%4 startupHeld=%5"_q
				.arg(alias).arg(int(job.queue.disposition)).arg(int(job.queue.priority))
				.arg(int(job.admission)).arg(job.startupHeld));
			continue;
		}
		if (target != alias && target != u"all"_q) {
			continue;
		}
		matched = true;
		const auto result = [&] {
			if (command == u"cancel"_q) {
				return manager.cancelQueuedDownload(job.id);
			} else if (command == u"now"_q) {
				return manager.downloadQueuedNow(job.id);
			} else if (command == u"release"_q) {
				return manager.updateQueuedDownload(job.id, { .disposition = Disposition::Ready });
			} else if (command == u"hold"_q) {
				return manager.updateQueuedDownload(job.id, { .disposition = Disposition::Held });
			} else if (command == u"pause"_q) {
				return manager.updateQueuedDownload(job.id, { .disposition = Disposition::Paused });
			} else if (command == u"priority"_q) {
				const auto band = parts.value(2);
				if (band == u"high"_q || band == u"normal"_q || band == u"low"_q) {
					return manager.updateQueuedDownload(job.id, { .priority = (band == u"high"_q)
						? Priority::High : (band == u"low"_q) ? Priority::Low : Priority::Normal });
				}
			}
			return Result::Invalid;
		}();
		Check(result == Result::Applied, u"queue command %1 %2"_q.arg(command, alias),
			u"result=%1"_q.arg(int(result)));
	}
	Check(matched || (command == u"cancel"_q && target == u"all"_q), u"fixture command matched"_q);
	return false;
}

} // namespace

void SetupScenario(not_null<Runner*> runner) {
	const auto phase = qEnvironmentVariable("TDESKTOP_M3_PHASE");
	const auto seed = phase == u"seed"_q || phase == u"seed-auto"_q;
	const auto directory = QDir(QDir::fromNativeSeparators(qEnvironmentVariable("TDESKTOP_M3_DEST")));
	const auto mailbox = qEnvironmentVariable("TDESKTOP_M3_COMMAND");
	runner->waitEvent(u"launch_finished"_q);
	runner->waitForSessionReady();
	runner->add({
		.name = u"M3 isolated accounts and source readiness"_q,
		.until = [=] {
			const auto sessions = Sessions();
			if (sessions.empty() || !directory.isAbsolute() || !directory.exists() || mailbox.isEmpty()) {
				return false;
			}
			if (Core::App().downloadManager().pendingDestination(directory.filePath(u"m3-probe.bin"_q))
				!= Data::DownloadManager::PendingDestination::Available) {
				return false;
			}
			for (auto i = 0; seed && i != int(sessions.size()); ++i) {
				const auto key = QByteArray("TDESKTOP_M3_IDS_") + QByteArray::number(i + 1);
				if (!qEnvironmentVariableIsEmpty(key.constData()) && Requests(*sessions[i], i, directory).empty()) {
					return false;
				}
			}
			return true;
		},
		.then = [=] {
			if (!seed) {
				return;
			}
			auto &settings = Core::App().downloadSettings();
			const auto limit = qEnvironmentVariableIntValue("TDESKTOP_M3_LIMIT");
			if (!Queue().empty() || !settings.setManagedDownloadLimit(limit ? limit : 2)
				|| !settings.setPreference(Preference::ManualQueue, phase != u"seed-auto"_q)
				|| !settings.setPreference(Preference::AdvancedEnabled, true)) {
				Fail(u"seed requires empty queues and valid fixture settings"_q);
				return;
			}
			const auto sessions = Sessions();
			auto submitted = 0;
			for (auto i = 0; i != int(sessions.size()); ++i) {
				const auto requests = Requests(*sessions[i], i, directory);
				if (requests.empty()) {
					continue;
				}
				const auto outcome = Core::App().downloadManager().enqueueDownloads(sessions[i]->uniqueId(), requests);
				Check(outcome.result == Result::Applied && outcome.ids.size() == requests.size(),
					u"submitted validated account fixture"_q);
				submitted += int(outcome.ids.size());
			}
			Check(submitted >= 3, u"seeded at least three eligible source fixtures"_q);
		},
		.timeout = crl::time(120000),
	});
	runner->add({
		.name = u"M3 maintainer commands"_q,
		.until = [=] {
			auto file = QFile(mailbox);
			if (!file.open(QIODevice::ReadOnly)) {
				return false;
			}
			const auto command = QString::fromUtf8(file.read(512));
			file.close();
			return file.remove() && Command(command);
		},
		.timeout = crl::time(580000),
	});
}

} // namespace Test

#endif
