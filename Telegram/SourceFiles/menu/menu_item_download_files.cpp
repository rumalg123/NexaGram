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
#include "mainwindow.h"
#include "storage/storage_account.h"
#include "test/test_download_diagnostics.h"
#include "ui/boxes/confirm_box.h"
#include "ui/text/text_utilities.h"
#include "ui/toast/toast.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include "styles/style_chat_helpers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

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

void QueueSelectionInFolder(
		not_null<Window::SessionController*> controller,
		const Selection &ids,
		QString folder,
		Fn<void()> done) {
	if (!ManagedSelectionEnabled()) {
		controller->showToast(tr::lng_downloads_advanced_off_status(tr::now));
		return;
	}
	const auto session = &controller->session();
	const auto account = session->uniqueId();
	if (folder.isEmpty()) {
		folder = Core::App().settings().downloadPath();
		if (folder.isEmpty()) {
			folder = File::DefaultDownloadPath(session);
		}
	}
	if (folder.isEmpty() || !QDir().mkpath(folder)) {
		controller->showToast(tr::lng_downloads_queue_invalid(tr::now));
		return;
	}
	const auto directory = QDir(QDir::fromNativeSeparators(folder));
	using Destination = Data::DownloadManager::PendingDestination;
	using Result = Storage::DownloadQueueResult;
	auto &manager = Core::App().downloadManager();
	const auto remaining = std::max(0, Storage::kPendingDownloadLimit - manager.pendingInventory(account));
	auto requests = std::vector<Data::EnqueueDownloadRequest>();
	auto names = base::flat_set<QString>();
	auto documents = base::flat_set<uint64>();
	auto duplicate = 0;
	auto skipped = 0;
	auto overflow = 0;
	for (const auto id : ids) {
		const auto document = ManagedSource(*session, id);
		if (!document) {
			++skipped;
			continue;
		} else if (!documents.emplace(document->id).second || document->loading()
			|| manager.hasPendingDocument(account, document->id)) {
			++duplicate;
			continue;
		} else if (int(requests.size()) == remaining) {
			++overflow;
			continue;
		}
		const auto requested = DocumentFileNameForSave(document, false, QString(), directory);
		if (requested.isEmpty()) {
			++skipped;
			continue;
		}
		const auto info = QFileInfo(requested);
		const auto extension = info.suffix().isEmpty() ? QString() : u"."_q + info.suffix();
		const auto prefix = requested.chopped(extension.size());
		auto path = QDir::fromNativeSeparators(requested);
		for (auto number = 2;; ++number) {
			const auto available = manager.pendingDestination(path);
			if (available == Destination::Checking || available == Destination::Unavailable) {
				controller->showToast(Data::PendingDownloadDestinationError(path));
				return;
			}
			const auto key = QFileInfo(path).fileName().normalized(QString::NormalizationForm_C).toCaseFolded();
			if (available == Destination::Available && Storage::PersistentDownloadPathMissing(path)
				&& names.emplace(key).second) {
				break;
			}
			path = QDir::fromNativeSeparators(prefix + u" (%1)"_q.arg(number) + extension);
			if (number == 1024 || !Storage::SafePersistentDownloadPath(path)) {
				path.clear();
				break;
			}
		}
		if (path.isEmpty() || !Storage::SafePersistentDownloadPath(path)) {
			++skipped;
		} else {
			requests.push_back({ id, document->id, std::move(path) });
		}
	}
	const auto duplicates = tr::lng_downloads_queue_duplicate_count(tr::now, lt_result_count, QString::number(duplicate));
	const auto limit = overflow ? u"\n"_q + tr::lng_downloads_queue_overflow_count(tr::now,
		lt_result_count, QString::number(overflow)) : QString();
	if (requests.empty()) {
		controller->showToast(Info::Downloads::ActionSummary({ .skipped = skipped + overflow })
			+ u" · "_q + duplicates + limit);
		return;
	}
	const auto commit = crl::guard(controller.get(), [=, requests = std::move(requests)] {
		if (controller->window().sessionController() != controller.get()
			|| controller->session().uniqueId() != account) {
			return;
		}
		const auto outcome = Core::App().downloadManager().enqueueDownloads(account, requests);
		const auto applied = outcome.result == Result::Applied;
		Test::DownloadDcEvent(&controller->session(), 0, "managed_bulk_enqueue", int(outcome.result));
		const auto summary = Info::Downloads::ActionSummary({
			.accepted = int(outcome.ids.size()),
			.skipped = skipped + overflow,
			.failed = applied ? 0 : int(requests.size()),
		}) + u" · "_q + duplicates;
		controller->showToast(applied ? summary : Data::ManagedDownloadError(outcome.result) + u"\n"_q + summary);
		if (applied && done) {
			done();
		}
	});
	if (!skipped && !duplicate && !overflow) {
		commit();
		return;
	}
	const auto count = int(ids.size()) - skipped - overflow - duplicate;
	controller->show(Ui::MakeConfirmBox({
		.text = tr::lng_downloads_queue_review(tr::now) + u"\n"_q
			+ tr::lng_downloads_queue_eligible_count(tr::now, lt_result_count, QString::number(count))
			+ u"\n"_q + duplicates + u"\n"_q + tr::lng_downloads_bulk_skipped(tr::now,
				lt_result_count, QString::number(skipped)) + limit,
		.confirmed = commit,
		.confirmText = tr::lng_downloads_add_queue(),
	}));
}

void AddQueueSelectionAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		const Selection &ids,
		Fn<void()> done) {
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

[[nodiscard]] bool Collected(
		HistoryItem *item,
		Documents &documents,
		Photos &photos) {
	if (!item) {
		return false;
	} else if (item->forbidsSaving()) {
		return true;
	} else if (const auto media = item->media()) {
		if (const auto photo = media->photo()) {
			photos.emplace_back(photo, item->fullId());
			return true;
		} else if (const auto document = media->document()) {
			documents.emplace_back(document, item->fullId());
			return true;
		}
	}
	return false;
}

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		Documents &&documents,
		Photos &&photos,
		Fn<void()> callback) {
	const auto text = documents.empty()
		? tr::lng_context_save_images_selected(tr::now)
		: tr::lng_context_save_documents_selected(tr::now);
	const auto icon = documents.empty()
		? &st::menuIconSaveImage
		: &st::menuIconDownload;
	const auto shouldShowToast = documents.empty();

	const auto weak = base::make_weak(controller);
	const auto saveImages = [=](const QString &folderPath) {
		const auto controller = weak.get();
		if (!controller) {
			return;
		}
		const auto session = &controller->session();
		const auto downloadPath = folderPath.isEmpty()
			? Core::App().settings().downloadPath()
			: folderPath;
		const auto path = downloadPath.isEmpty()
			? File::DefaultDownloadPath(session)
			: (downloadPath == FileDialog::Tmp())
			? session->local().tempDirectory()
			: downloadPath;
		if (path.isEmpty()) {
			return;
		}
		QDir().mkpath(path);

		const auto showToast = !shouldShowToast
			? Fn<void(const QString &)>(nullptr)
			: [=](const QString &lastPath) {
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
				continue;
			}
			if (const auto view = photo->createMediaView()) {
				view->wanted(Data::PhotoSize::Large, fullId);
				views.push_back(view);
				const auto photoDate = photo->date();
				const auto item = session->data().message(fullId);
				dates.push_back(photoDate
					? photoDate
					: (item ? item->date() : TimeId(0)));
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
			for (auto i = 0; i < views.size(); i++) {
				lastPath = fullPath(i + 1);
				if (views[i]->saveToFile(lastPath) && dates[i] > 0) {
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
			if (showToast) {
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
	const auto saveDocuments = [=](const QString &folderPath, bool queueEligible) {
		const auto nameKey = [](const QString &path) {
			return QFileInfo(path).fileName().normalized(
				QString::NormalizationForm_C).toCaseFolded();
		};
		const auto directory = QDir(folderPath);
		auto usedNames = base::flat_set<QString>();
		if (!folderPath.isEmpty()) {
			for (const auto &[document, origin] : documents) {
				const auto path = document->loadingFilePath();
				if (!path.isEmpty() && QFileInfo(path).absoluteDir() == directory) {
					usedNames.emplace(nameKey(path));
				}
			}
		}
		auto savedDocuments = base::flat_set<not_null<DocumentData*>>();
		auto managed = Selection();
		for (const auto &[document, origin] : documents) {
			const auto current = document->owner().message(origin);
			if (!current || current->forbidsSaving() || !current->media() || current->media()->document() != document) {
				continue;
			}
			if (queueEligible && document->persistentSourceAllowed(origin)) {
				managed.push_back(origin);
				continue;
			}
			if (!savedDocuments.emplace(document).second) {
				continue;
			}
			if (!folderPath.isEmpty()) {
				const auto already = document->filepath(true);
				if (!already.isEmpty()
					&& QFileInfo(already).absoluteDir() == directory) {
					continue;
				}
				const auto loading = document->loadingFilePath();
				if (!loading.isEmpty()
					&& QFileInfo(loading).absoluteDir() == directory) {
					document->save(origin, loading);
					continue;
				}
				auto path = DocumentFileNameForSave(
					document,
					false,
					QString(),
					directory);
				if (path.isEmpty()) {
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
			} else {
				DocumentSaveClickHandler::SaveAndTrack(origin, document);
			}
		}
		return managed;
	};

	menu->addAction(text, [=] {
		const auto queueEligible = ManagedSelectionEnabled();
		const auto save = [=](const QString &folderPath) {
			const auto window = weak.get();
			if (!window || window->window().sessionController() != window) {
				return;
			}
			saveImages(folderPath);
			const auto managed = saveDocuments(folderPath, queueEligible || ManagedSelectionEnabled());
			if (managed.empty()) {
				callback();
			} else {
				QueueSelectionInFolder(window, managed, folderPath, callback);
			}
		};
		const auto controller = weak.get();
		if (!controller) {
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
				handleFolder);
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
	auto native = true;
	for (const auto &selectedItem : selectedItems) {
		const auto &id = selectedItem.msgId;
		ids.push_back(id);
		const auto item = window->session().data().message(id);
		native = Collected(item, docs, photos) && native;
	}
	const auto done = [weak = base::make_weak(list)] {
		if (const auto strong = weak.get()) {
			strong->cancelSelection();
		}
	};
	AddQueueSelectionAction(menu, window, ids, done);
	if (native && (!docs.empty() || !photos.empty())) {
		AddAction(menu, window, std::move(docs), std::move(photos), done);
	}
}

void AddDownloadFilesAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> window,
		const std::vector<not_null<HistoryItem*>> &items,
		not_null<HistoryInner*> list) {
	if (items.empty()) {
		return;
	}
	auto docs = Documents();
	auto photos = Photos();
	auto ids = Selection();
	auto native = true;
	for (const auto &item : items) {
		ids.push_back(item->fullId());
		native = Collected(item, docs, photos) && native;
	}
	const auto done = [weak = base::make_weak(list)] {
		if (const auto strong = weak.get()) {
			strong->clearSelected();
		}
	};
	AddQueueSelectionAction(menu, window, ids, done);
	if (native && (!docs.empty() || !photos.empty())) {
		AddAction(menu, window, std::move(docs), std::move(photos), done);
	}
}

} // namespace Menu
