/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "menu/menu_item_download_files.h"

#include "base/flat_set.h"
#include "base/unixtime.h"
#include "core/application.h"
#include "core/core_download_settings.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_download_manager.h"
#include "data/data_file_click_handler.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
// HistoryView::SelectedItem.
#include "history/view/history_view_list_widget.h"
#include "history/history_inner_widget.h"
#include "history/history_item.h"
#include "info/downloads/info_downloads_actions.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "test/test_download_diagnostics.h"
#include "ui/boxes/confirm_box.h"
#include "ui/text/text_utilities.h"
#include "ui/text/format_values.h"
#include "ui/toast/toast.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include "styles/style_chat_helpers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtCore/QStringList>
#include <QtCore/QHash>

#include <limits>

namespace Menu {
namespace {

using Documents = std::vector<std::pair<not_null<DocumentData*>, FullMsgId>>;
using Photos = std::vector<std::pair<not_null<PhotoData*>, FullMsgId>>;
using Selection = std::vector<FullMsgId>;

bool ManagedSelectionEnabled() {
	return Core::App().downloadSettings().advancedQueueMode().has_value()
		&& Core::App().settings().downloadPath() != FileDialog::Tmp();
}

DocumentData *ManagedSource(Main::Session &session, FullMsgId id) {
	const auto item = session.data().message(id);
	const auto media = item && !item->forbidsSaving() ? item->media() : nullptr;
	const auto document = media ? media->document() : nullptr;
	return document && document->persistentSourceAllowed(id) ? document : nullptr;
}

using Outcome = Storage::DownloadAdmissionOutcome;
using Outcomes = base::flat_map<FullMsgId, Outcome>;
using ReviewedDocuments = base::flat_map<FullMsgId, uint64>;
using ResolvedSelection = Fn<void(const Selection&)>;
using OrdinaryDownloads = Fn<Outcomes(const QString&, const Outcomes&)>;

struct QueueSelectionPlan {
	Outcomes outcomes;
	std::vector<Data::EnqueueDownloadRequest> requests;
	std::vector<Storage::DownloadStorageWork> planned;
	qint64 knownBytes = 0;
	qint64 plannedBytes = 0;
	int unknownSizes = 0;
};

QString AdmissionSummary(
		const Outcomes &outcomes,
		int planned = 0) {
	const auto counts = Storage::CountDownloadAdmissions(outcomes);
	auto lines = QStringList{
		tr::lng_downloads_selection_total(
			tr::now, lt_result_count, Lang::FormatCountDecimal(outcomes.size() + planned)),
	};
	if (planned) {
		lines.push_back(tr::lng_downloads_queue_eligible_count(
			tr::now, lt_result_count, Lang::FormatCountDecimal(planned)));
	}
	const auto add = [&](Outcome outcome, auto label) {
		if (const auto count = counts[int(outcome)]) {
			lines.push_back(label(tr::now, lt_result_count, Lang::FormatCountDecimal(count)));
		}
	};
	add(Outcome::Queued, tr::lng_downloads_bulk_accepted);
	add(Outcome::AlreadyQueued, tr::lng_downloads_selection_already_queued);
	add(Outcome::AlreadyDownloaded, tr::lng_downloads_selection_already_downloaded);
	add(Outcome::NativePlanned, tr::lng_downloads_selection_native_planned);
	add(Outcome::NativeStarted, tr::lng_downloads_selection_native_started);
	add(Outcome::Unavailable, tr::lng_downloads_selection_unavailable);
	add(Outcome::Ineligible, tr::lng_downloads_selection_ineligible);
	add(Outcome::DestinationUnavailable, tr::lng_downloads_selection_destination);
	add(Outcome::WriteFailed, tr::lng_downloads_selection_write_failed);
	add(Outcome::Conflict, tr::lng_downloads_selection_conflict);
	return lines.join(u'\n');
}

QueueSelectionPlan PlanQueueSelection(
		not_null<Main::Session*> session,
		const Selection &ids,
		const QString &folder,
		const Outcomes &ordinary,
		const ReviewedDocuments *reviewed = nullptr) {
	using Destination = Data::DownloadManager::PendingDestination;
	auto result = QueueSelectionPlan{ .outcomes = ordinary };
	auto &manager = Core::App().downloadManager();
	const auto account = session->uniqueId();
	const auto directory = QDir(QDir::fromNativeSeparators(folder));
	const auto enabled = ManagedSelectionEnabled();
	const auto ready = enabled && !folder.isEmpty() && QDir().mkpath(folder);
	auto names = base::flat_set<QString>();
	auto nextSuffix = QHash<QString, int>();
	auto documents = base::flat_set<uint64>();
	for (const auto &id : ids) {
		const auto item = session->data().message(id);
		const auto media = item ? item->media() : nullptr;
		const auto original = media ? media->document() : nullptr;
		if (original && original->size > 0) {
			result.knownBytes = Storage::AddStorageBytes(result.knownBytes, original->size);
		} else {
			++result.unknownSizes;
		}
		if (result.outcomes.contains(id)) {
			continue;
		}
		const auto document = ManagedSource(*session, id);
		if (!document) {
			result.outcomes.emplace(id, session->data().message(id)
				? Outcome::Ineligible : Outcome::Unavailable);
			continue;
		} else if (reviewed) {
			const auto original = reviewed->find(id);
			if (original == reviewed->end() || original->second != document->id) {
				result.outcomes.emplace(id, Outcome::Unavailable);
				continue;
			}
		}
		if (manager.hasPendingDocument(account, document->id)) {
			result.outcomes.emplace(id, Outcome::AlreadyQueued);
			continue;
		} else if (document->loading() || documents.contains(document->id)) {
			result.outcomes.emplace(id, Outcome::Conflict);
			continue;
		} else if (!enabled) {
			result.outcomes.emplace(id, Outcome::Ineligible);
			continue;
		} else if (!ready) {
			result.outcomes.emplace(id, Outcome::DestinationUnavailable);
			continue;
		}
		const auto already = document->filepath(true);
		if (!already.isEmpty() && QFileInfo(already).absoluteDir() == directory) {
			result.outcomes.emplace(id, Outcome::AlreadyDownloaded);
			continue;
		}
		const auto requested = DocumentFileNameForSave(document, false, QString(), directory);
		if (requested.isEmpty() || !Storage::SafePersistentDownloadPath(requested)) {
			result.outcomes.emplace(id, Outcome::DestinationUnavailable);
			continue;
		}
		const auto info = QFileInfo(requested);
		const auto extension = info.suffix().isEmpty() ? QString() : u"."_q + info.suffix();
		const auto prefix = requested.chopped(extension.size());
		auto path = QDir::fromNativeSeparators(requested);
		const auto stem = path.normalized(QString::NormalizationForm_C).toCaseFolded();
		auto number = nextSuffix.value(stem, 2);
		if (number > 2) {
			path = prefix + u" (%1)"_q.arg(number - 1) + extension;
		}
		for (;;) {
			const auto available = manager.pendingDestination(path);
			if (available == Destination::Checking || available == Destination::Unavailable) {
				result.outcomes.emplace(id, Outcome::DestinationUnavailable);
				break;
			}
			const auto key = QFileInfo(path).fileName().normalized(QString::NormalizationForm_C).toCaseFolded();
			if (available == Destination::Available && Storage::PersistentDownloadPathMissing(path)
				&& names.emplace(key).second) {
				result.planned.push_back({ .destination = path, .size = document->size });
				result.plannedBytes = Storage::AddStorageBytes(result.plannedBytes, document->size);
				result.requests.push_back({ id, document->id, std::move(path) });
				documents.emplace(document->id);
				nextSuffix.insert(stem, number);
				break;
			}
			if (number == std::numeric_limits<int>::max()) {
				result.outcomes.emplace(id, Outcome::Conflict);
				break;
			}
			path = QDir::fromNativeSeparators(prefix + u" (%1)"_q.arg(number++) + extension);
			if (!Storage::SafePersistentDownloadPath(path)) {
				result.outcomes.emplace(id, Outcome::Conflict);
				break;
			}
		}
	}
	return result;
}

void QueueSelectionInFolder(
		not_null<Window::SessionController*> controller,
		const Selection &ids,
		QString folder,
		ResolvedSelection done,
		Outcomes ordinary = {},
		OrdinaryDownloads startOrdinary = nullptr) {
	const auto session = &controller->session();
	const auto account = session->uniqueId();
	if (folder.isEmpty()) {
		folder = Core::App().settings().downloadPath();
		if (folder.isEmpty()) {
			folder = File::DefaultDownloadPath(session);
		}
	}
	const auto weak = base::make_weak(controller);
	const auto report = crl::guard(controller.get(), [=](const Outcomes &outcomes) {
		if (done) {
			auto resolved = Selection();
			for (const auto &[id, outcome] : outcomes) {
				if (Storage::ResolvedDownloadAdmission(outcome)) {
					resolved.push_back(id);
				}
			}
			done(resolved);
		}
		if (const auto window = weak.get()) {
			window->showToast(AdmissionSummary(outcomes));
		}
	});
	const auto preview = PlanQueueSelection(session, ids, folder, ordinary);
	const auto resolveOrdinary = [=](Outcomes outcomes) {
		if (startOrdinary) {
			const auto results = startOrdinary(folder, outcomes);
			for (auto &[id, outcome] : outcomes) {
				if (outcome == Outcome::NativePlanned) {
					const auto result = results.find(id);
					outcome = (result != results.end()) ? result->second : Outcome::Unavailable;
				}
			}
		}
		return outcomes;
	};
	if (preview.requests.empty()) {
		report(resolveOrdinary(preview.outcomes));
		return;
	}
	auto reviewed = ReviewedDocuments();
	for (const auto &request : preview.requests) {
		reviewed.emplace(request.source, request.document);
	}
	const auto earlierOutcomes = preview.outcomes;
	const auto gate = std::make_shared<Storage::DownloadConfirmation>();
	const auto commit = crl::guard(controller.get(), [=](Fn<void()> close) {
		if (!gate->begin()
			|| controller->window().sessionController() != controller.get()
			|| controller->session().uniqueId() != account) {
			return;
		}
		auto plan = PlanQueueSelection(
			session,
			ids,
			folder,
			resolveOrdinary(earlierOutcomes),
			&reviewed);
		auto &manager = Core::App().downloadManager();
		using Result = Storage::DownloadQueueResult;
		const auto batch = plan.requests.empty()
			? Result::Invalid
			: manager.enqueueDownloads(account, plan.requests).result;
		for (auto &request : plan.requests) {
			const auto id = request.source;
			const auto document = request.document;
			const auto result = (batch == Result::Applied || batch == Result::WriteFailed)
				? batch
				: manager.enqueueDownload(account, std::move(request)).result;
			Test::DownloadDcEvent(session, 0, "managed_bulk_enqueue", int(result));
			const auto outcome = [&] {
				switch (result) {
				case Result::Applied: return Outcome::Queued;
				case Result::AlreadyQueued: return Outcome::AlreadyQueued;
				case Result::WriteFailed: return Outcome::WriteFailed;
				case Result::Unavailable: return Outcome::DestinationUnavailable;
				case Result::Conflict:
					return manager.hasPendingDocument(account, document)
						? Outcome::AlreadyQueued : Outcome::Conflict;
				case Result::NotFound: return Outcome::Unavailable;
				case Result::Invalid:
				case Result::Disabled: return Outcome::Ineligible;
				}
				return Outcome::Conflict;
			}();
			plan.outcomes.emplace(id, outcome);
		}
		if (close) {
			close();
		}
		report(plan.outcomes);
	});
	const auto mixed = !ordinary.empty();
	auto summary = (mixed ? tr::lng_downloads_mixed_review(tr::now)
		: tr::lng_downloads_queue_review(tr::now)) + u"\n"_q
		+ AdmissionSummary(preview.outcomes, int(preview.requests.size()))
		+ u"\n"_q + tr::lng_downloads_review_known_size(tr::now,
			lt_size, Ui::FormatSizeText(preview.knownBytes))
		+ u"\n"_q + tr::lng_downloads_review_added_size(tr::now,
			lt_size, Ui::FormatSizeText(preview.plannedBytes));
	if (preview.unknownSizes) {
		summary += u"\n"_q + tr::lng_downloads_review_unknown_sizes(tr::now,
			lt_result_count, Lang::FormatCountDecimal(preview.unknownSizes));
	}
	const auto &settings = Core::App().downloadSettings();
	const auto reserve = settings.diskProtectionEnabled() ? settings.minimumDownloadReserve() : 0;
	auto outstanding = Core::App().downloadManager().pendingStorageWork();
	crl::async([=, planned = preview.planned, outstanding = std::move(outstanding)] {
		auto volumes = Storage::ProjectDownloadStorage(planned, outstanding, reserve);
		crl::on_main([=, volumes = std::move(volumes)] {
			const auto window = weak.get();
			if (!window || window->window().sessionController() != window
				|| window->session().uniqueId() != account) {
				return;
			}
			auto text = summary;
			for (const auto &volume : volumes) {
				text += u"\n\n"_q + tr::lng_downloads_review_volume(tr::now,
					lt_path, QDir::toNativeSeparators(volume.destination));
				if (volume.available < 0) {
					text += u"\n"_q + tr::lng_downloads_review_storage_unknown(tr::now);
					continue;
				}
				text += u"\n"_q + tr::lng_downloads_review_free(tr::now,
					lt_size, Ui::FormatSizeText(volume.available));
				text += u"\n"_q + tr::lng_downloads_review_queued(tr::now,
					lt_size, Ui::FormatSizeText(volume.outstanding));
				text += u"\n"_q + tr::lng_downloads_review_reserve(tr::now,
					lt_size, Ui::FormatSizeText(volume.reserve));
				text += u"\n"_q + tr::lng_downloads_review_after(tr::now,
					lt_size, Ui::FormatSizeText(volume.after));
				if (!volume.fits) {
					text += u"\n"_q + tr::lng_downloads_review_wait_for_space(tr::now);
				}
			}
			window->show(Ui::MakeConfirmBox({
				.text = std::move(text),
				.confirmed = Fn<void(Fn<void()>)>(commit),
				.confirmText = mixed ? tr::lng_context_save_documents_selected()
					: tr::lng_downloads_add_queue(),
				.labelBreakEverywhere = true,
			}));
		});
	});
}

void AddQueueSelectionAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		const Selection &ids,
		ResolvedSelection done) {
	if (!ManagedSelectionEnabled() || !ranges::any_of(ids, [&](FullMsgId id) {
		return ManagedSource(controller->session(), id) != nullptr;
	})) {
		return;
	}
	const auto account = controller->session().uniqueId();
	const auto weak = base::make_weak(controller.get());
	menu->addAction(tr::lng_downloads_add_queue(tr::now), [=] {
		if (const auto window = weak.get()) {
			FileDialog::GetFolder(window->window().widget().get(), tr::lng_download_path_choose(tr::now),
				Core::App().settings().downloadPath(), [=](const QString &folder) {
					const auto window = weak.get();
					if (window && !folder.isEmpty() && window->window().sessionController() == window
						&& window->session().uniqueId() == account) {
						QueueSelectionInFolder(window, ids, folder, done);
					}
				});
		}
	}, &st::menuIconDownload);
}

template <typename List>
[[nodiscard]] bool OriginsAvailable(const List &list) {
	for (const auto &[media, itemId] : list) {
		const auto item = media->owner().message(itemId);
		if (!item
			|| !item->computeUnavailableReason().isEmpty()
			|| !item->allowsMediaDownloadControls()) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool Collected(
		HistoryItem *item,
		Documents &documents,
		Photos &photos) {
	if (!item || !item->computeUnavailableReason().isEmpty()) {
		return false;
	} else if (!item->allowsMediaDownloadControls()) {
		return true;
	} else if (const auto media = item->media()) {
		if (const auto photo = media->photo()) {
			photos.emplace_back(photo, item->fullId());
			return true;
		} else if (const auto document = media->document()) {
			if (!document->isNull() && !document->forbidsFileSave()) {
				documents.emplace_back(document, item->fullId());
			}
			return true;
		}
	}
	return false;
}

[[nodiscard]] QString ResolveFolderPath(
		not_null<Main::Session*> session,
		const QString &folderPath) {
	const auto downloadPath = folderPath.isEmpty()
		? Core::App().settings().downloadPath()
		: folderPath;
	return downloadPath.isEmpty()
		? File::DefaultDownloadPath(session)
		: (downloadPath == FileDialog::Tmp())
		? session->local().tempDirectory()
		: downloadPath;
}

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		Documents &&documents,
		Photos &&photos,
		Selection ids,
		Fn<void()> callback,
		ResolvedSelection resolved) {
	const auto text = documents.empty()
		? tr::lng_context_save_images_selected(tr::now)
		: tr::lng_context_save_documents_selected(tr::now);
	const auto icon = documents.empty()
		? &st::menuIconSaveImage
		: &st::menuIconDownload;
	const auto shouldShowToast = documents.empty();

	const auto weak = base::make_weak(controller);
	const auto saveImages = [=](const QString &folderPath, Outcomes &outcomes) {
		const auto controller = weak.get();
		if (!controller) {
			return;
		}
		const auto session = &controller->session();
		const auto path = ResolveFolderPath(session, folderPath);
		if (path.isEmpty() || !QDir().mkpath(path)) {
			for (const auto &[photo, id] : photos) {
				outcomes.emplace(id, Outcome::DestinationUnavailable);
			}
			return;
		}
		const auto showToast = !shouldShowToast
			? Fn<void(const QString &)>(nullptr)
			: [=](const QString &lastPath) {
				const auto controller = weak.get();
				if (!controller) {
					return;
				}
				const auto filter = [lastPath](const auto ...) {
					File::ShowInFolder(lastPath);
					return false;
				};
				controller->showToast({
					.text = (photos.size() > 1
							? tr::lng_mediaview_saved_images_to
							: tr::lng_mediaview_saved_to)(
						tr::now,
						lt_downloads,
						tr::link(
							tr::lng_mediaview_downloads(tr::now),
							"internal:show_saved_message"),
						tr::marked),
					.filter = filter,
					.iconLottie = u"toast/save_to_gallery"_q,
					.iconLottieSize = st::toastLottieIconSize,
					.st = &st::defaultToast,
				});
			};

		auto views = std::vector<std::shared_ptr<Data::PhotoMedia>>();
		auto dates = std::vector<TimeId>();
		for (const auto &[photo, fullId] : photos) {
			const auto current = session->data().message(fullId);
			if (!current || current->forbidsSaving() || !current->media() || current->media()->photo() != photo) {
				outcomes.emplace(fullId, current ? Outcome::Ineligible : Outcome::Unavailable);
				continue;
			}
			if (const auto view = photo->createMediaView()) {
				view->wanted(Data::PhotoSize::Large, fullId);
				outcomes.emplace(fullId, Outcome::NativeStarted);
				views.push_back(view);
				const auto photoDate = photo->date();
				const auto item = session->data().message(fullId);
				dates.push_back(photoDate
					? photoDate
					: (item ? item->date() : TimeId(0)));
			} else {
				outcomes.emplace(fullId, Outcome::Unavailable);
			}
		}

		const auto finalCheck = [=] {
			for (const auto &[photo, _] : photos) {
				if (photo->loading()) {
					return false;
				}
			}
			return true;
		};

		const auto saveToFiles = [=] {
			const auto fullPath = [&](int i) {
				return filedialogDefaultName(
					u"photo_"_q + QString::number(i),
					u".jpg"_q,
					path);
			};
			auto lastPath = QString();
			auto allSaved = true;
			for (auto i = 0; i < views.size(); i++) {
				lastPath = fullPath(i + 1);
				if (!views[i]->saveToFile(lastPath)) {
					allSaved = false;
				} else if (dates[i] > 0) {
					auto f = QFile(lastPath);
					if (f.open(QIODevice::ReadWrite)) {
						const auto when = base::unixtime::parse(dates[i]);
						f.setFileTime(
							when,
							QFileDevice::FileModificationTime);
						f.setFileTime(
							when,
							QFileDevice::FileAccessTime);
					}
				}
			}
			if (showToast && allSaved) {
				showToast(lastPath);
			}
		};

		if (finalCheck()) {
			saveToFiles();
		} else {
			auto lifetime = std::make_shared<rpl::lifetime>();
			session->downloaderTaskFinished(
			) | rpl::on_next([=]() mutable {
				if (finalCheck()) {
					saveToFiles();
					base::take(lifetime)->destroy();
				}
			}, *lifetime);
		}
	};
	const auto saveDocuments = [=](
			const QString &folderPath,
			const Outcomes *planned,
			Outcomes &outcomes) {
		const auto controller = weak.get();
		if (!controller) {
			return;
		}
		const auto targetPath = ResolveFolderPath(&controller->session(), folderPath);
		if (targetPath.isEmpty()) {
			return;
		}

		const auto nameKey = [](const QString &path) {
			return QFileInfo(path).fileName().normalized(
				QString::NormalizationForm_C).toCaseFolded();
		};
		const auto directory = QDir(targetPath);
		auto usedNames = base::flat_set<QString>();
		for (const auto &[document, origin] : documents) {
			const auto path = document->loadingFilePath();
			if (!path.isEmpty()
				&& QFileInfo(path).absoluteDir() == directory) {
				usedNames.emplace(nameKey(path));
			}
		}
		auto savedDocuments = base::flat_set<not_null<DocumentData*>>();
		for (const auto &[document, origin] : documents) {
			if (planned) {
				const auto i = planned->find(origin);
				if (i == planned->end() || i->second != Outcome::NativePlanned) {
					continue;
				}
			}
			const auto current = document->owner().message(origin);
			if (!current
				|| !current->allowsMediaDownloadControls()
				|| !current->media()
				|| current->media()->document() != document
				|| document->isNull()
				|| document->forbidsFileSave()) {
				outcomes.emplace(origin, current ? Outcome::Ineligible : Outcome::Unavailable);
				continue;
			}
			if (planned && document->persistentSourceAllowed(origin)) {
				outcomes.emplace(origin, Outcome::Ineligible);
				continue;
			}
			if (!savedDocuments.emplace(document).second) {
				outcomes.emplace(origin, Outcome::Conflict);
				continue;
			}
			const auto already = document->filepath(true);
			if (!already.isEmpty()
				&& (folderPath.isEmpty()
					|| QFileInfo(already).absoluteDir() == directory)) {
				outcomes.emplace(origin, Outcome::AlreadyDownloaded);
				continue;
			}
			const auto loading = document->loadingFilePath();
			if (!loading.isEmpty()) {
				document->save(origin, loading);
				DocumentSaveClickHandler::TrackLoading(origin, document);
				outcomes.emplace(origin, Outcome::NativeStarted);
				continue;
			}
			if (folderPath.isEmpty() && document->persistentSourceAllowed(origin)) {
				DocumentSaveClickHandler::SaveAndTrack(origin, document);
				outcomes.emplace(origin, Outcome::NativeStarted);
				continue;
			}
			auto path = DocumentFileNameForSave(
				document,
				false,
				QString(),
				directory);
			if (path.isEmpty()) {
				outcomes.emplace(origin, Outcome::DestinationUnavailable);
				continue;
			}
			if (usedNames.contains(nameKey(path))) {
				const auto info = QFileInfo(path);
				const auto suffix = info.suffix();
				const auto extension = suffix.isEmpty()
					? QString()
					: ('.' + suffix);
				const auto prefix = path.chopped(extension.size());
				for (auto i = 2;; ++i) {
					path = prefix + u" (%1)"_q.arg(i) + extension;
					if (!usedNames.contains(nameKey(path))
						&& !QFileInfo::exists(path)) {
						break;
					}
				}
			}
			usedNames.emplace(nameKey(path));
			document->save(origin, path);
			DocumentSaveClickHandler::TrackLoading(origin, document);
			outcomes.emplace(origin, Outcome::NativeStarted);
		}
	};

	menu->addAction(text, [=] {
		const auto queueEligible = ManagedSelectionEnabled();
		const auto save = [=](const QString &folderPath) {
			const auto window = weak.get();
			if (!window
				|| window->window().sessionController() != window
				|| !OriginsAvailable(documents)
				|| !OriginsAvailable(photos)) {
				return;
			}
			const auto manage = queueEligible || ManagedSelectionEnabled();
			if (!manage) {
				auto outcomes = Outcomes();
				saveImages(folderPath, outcomes);
				saveDocuments(folderPath, nullptr, outcomes);
				if (callback) {
					callback();
				}
				return;
			}
			auto ordinary = Outcomes();
			for (const auto &photo : photos) {
				ordinary.emplace(photo.second, Outcome::NativePlanned);
			}
			for (const auto &document : documents) {
				if (!ManagedSource(window->session(), document.second)) {
					ordinary.emplace(document.second, Outcome::NativePlanned);
				}
			}
			QueueSelectionInFolder(
				window,
				ids,
				folderPath,
				resolved,
				std::move(ordinary),
				[=](const QString &folder, const Outcomes &planned) {
					auto outcomes = Outcomes();
					saveImages(folder, outcomes);
					saveDocuments(folder, &planned, outcomes);
					return outcomes;
				});
		};
		const auto controller = weak.get();
		if (!controller
			|| !OriginsAvailable(documents)
			|| !OriginsAvailable(photos)) {
			return;
		}
		if (Core::App().settings().askDownloadPath()) {
			const auto initialPath = [] {
				const auto path = Core::App().settings().downloadPath();
				if (!path.isEmpty() && path != FileDialog::Tmp()) {
					return path.left(path.size()
						- (path.endsWith('/') ? 1 : 0));
				}
				return QString();
			}();
			const auto handleFolder = [=](const QString &result) {
				if (!result.isEmpty()) {
					const auto folderPath = result.endsWith('/')
						? result
						: (result + '/');
					save(folderPath);
				}
			};
			FileDialog::GetFolder(
				controller->window().widget().get(),
				tr::lng_download_path_choose(tr::now),
				initialPath,
				crl::guard(&controller->session(), handleFolder));
		} else {
			save(QString());
		}
	}, icon);
}

} // namespace

void AddDownloadFilesAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> window,
		const std::vector<HistoryView::SelectedItem> &selectedItems,
		not_null<HistoryView::ListWidget*> list) {
	if (selectedItems.empty()) {
		return;
	}
	auto docs = Documents();
	auto photos = Photos();
	auto ids = Selection();
	auto seen = base::flat_set<FullMsgId>();
	auto native = true;
	for (const auto &selectedItem : selectedItems) {
		const auto &id = selectedItem.msgId;
		if (!seen.emplace(id).second) {
			continue;
		}
		ids.push_back(id);
		const auto item = window->session().data().message(id);
		native = Collected(item, docs, photos) && native;
	}
	const auto done = [weak = base::make_weak(list)] {
		if (const auto strong = weak.get()) {
			strong->cancelSelection();
		}
	};
	const auto resolved = [weak = base::make_weak(list)](const Selection &ids) {
		if (const auto strong = weak.get()) {
			strong->clearDownloadSelection(ids);
		}
	};
	AddQueueSelectionAction(menu, window, ids, resolved);
	if (native && (!docs.empty() || !photos.empty())) {
		AddAction(menu, window, std::move(docs), std::move(photos), std::move(ids), done, resolved);
	}
}

namespace {

void AddDownloadFilesActionForItems(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> window,
		const std::vector<not_null<HistoryItem*>> &items,
		Fn<void()> clearSelection,
		ResolvedSelection resolved) {
	if (items.empty()) {
		return;
	}
	auto docs = Documents();
	auto photos = Photos();
	auto ids = Selection();
	auto seen = base::flat_set<FullMsgId>();
	auto native = true;
	for (const auto &item : items) {
		if (!seen.emplace(item->fullId()).second) {
			continue;
		}
		ids.push_back(item->fullId());
		native = Collected(item, docs, photos) && native;
	}
	AddQueueSelectionAction(menu, window, ids, resolved);
	if (native && (!docs.empty() || !photos.empty())) {
		AddAction(
			menu,
			window,
			std::move(docs),
			std::move(photos),
			std::move(ids),
			std::move(clearSelection),
			std::move(resolved));
	}
}

} // namespace

void AddDownloadFilesAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> window,
		const std::vector<not_null<HistoryItem*>> &items,
		Fn<void()> clearSelection) {
	const auto resolved = [clearSelection, count = items.size()](const Selection &ids) {
		if (clearSelection && ids.size() == count) {
			clearSelection();
		}
	};
	AddDownloadFilesActionForItems(
		menu, window, items, std::move(clearSelection), resolved);
}

void AddDownloadFilesAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> window,
		const std::vector<not_null<HistoryItem*>> &items,
		not_null<HistoryInner*> list) {
	const auto done = [weak = base::make_weak(list)] {
		if (const auto strong = weak.get()) {
			strong->clearSelected();
		}
	};
	const auto resolved = [weak = base::make_weak(list)](const Selection &ids) {
		if (const auto strong = weak.get()) {
			strong->clearDownloadSelection(ids);
		}
	};
	AddDownloadFilesActionForItems(menu, window, items, done, resolved);
}

} // namespace Menu
