/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "data/data_file_click_handler.h"

#include "boxes/abstract_box.h"
#include "chat_helpers/compose/compose_show.h"
#include "core/application.h"
#include "core/click_handler_types.h"
#include "core/core_download_settings.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "data/data_document.h"
#include "data/data_document_resolver.h"
#include "data/data_download_manager.h"
#include "data/data_file_origin.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/toast/toast.h"
#include "test/test_download_diagnostics.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"

FileClickHandler::FileClickHandler(FullMsgId context)
: _context(context) {
}

void FileClickHandler::setMessageId(FullMsgId context) {
	_context = context;
}

FullMsgId FileClickHandler::context() const {
	return _context;
}

not_null<DocumentData*> DocumentClickHandler::document() const {
	return _document;
}

DocumentWrappedClickHandler::DocumentWrappedClickHandler(
	ClickHandlerPtr wrapped,
	not_null<DocumentData*> document,
	FullMsgId context)
: DocumentClickHandler(document, context)
, _wrapped(wrapped) {
}

void DocumentWrappedClickHandler::onClickImpl() const {
	_wrapped->onClick({ Qt::LeftButton });
}

DocumentClickHandler::DocumentClickHandler(
	not_null<DocumentData*> document,
	FullMsgId context)
: FileClickHandler(context)
, _document(document) {
	setProperty(
		kDocumentLinkMediaProperty,
		reinterpret_cast<qulonglong>(_document.get()));
}

QString DocumentClickHandler::tooltip() const {
	return property(kDocumentFilenameTooltipProperty).value<QString>();
}

DocumentOpenClickHandler::DocumentOpenClickHandler(
	not_null<DocumentData*> document,
	Fn<void(FullMsgId)> &&callback,
	FullMsgId context)
: DocumentClickHandler(document, context)
, _handler(std::move(callback)) {
	Expects(_handler != nullptr);
}

void DocumentOpenClickHandler::onClickImpl() const {
	_handler(context());
}

void DocumentSaveClickHandler::Save(
		Data::FileOrigin origin,
		not_null<DocumentData*> data,
		Mode mode,
		Fn<void()> started,
		Data::ManagedSave intent) {
	if (data->isNull() || !data->mediaAccessible()) {
		return;
	}

	const auto toCache = (mode == Mode::ToCacheOrFile && data->saveToCache());
	if (data->forbidsFileSave() && !(toCache && data->isVideoMessage())) {
		return;
	}
	if (toCache) {
		data->save(origin, QString());
		return;
	}
	const auto session = base::make_weak(&data->session());
	InvokeQueued(qApp, crl::guard(&data->session(), [=] {
		const auto special = intent != Data::ManagedSave::Normal && intent != Data::ManagedSave::Native;
		const auto source = std::get_if<FullMsgId>(&origin.data);
		const auto item = source ? data->owner().message(*source) : nullptr;
		if (!data->mediaAccessible()
			|| (source && !item)
			|| (item && item->forbidsSaving())) {
			return;
		}
		auto &manager = Core::App().downloadManager();
		const auto existing = manager.managedDownloadFor(data->session().uniqueId(), data->id);
		if (!data->isSecretFile()
			&& !existing.job.isNull()
			&& intent != Data::ManagedSave::Native) {
			if (intent == Data::ManagedSave::Now || intent == Data::ManagedSave::High) {
				const auto result = intent == Data::ManagedSave::Now
					? manager.downloadQueuedNow(existing)
					: manager.updateQueuedDownload(existing, { .priority = Storage::DownloadQueuePriority::High });
				if (result != Storage::DownloadQueueResult::Applied) {
					Ui::Toast::Show(Data::ManagedDownloadError(result));
				}
			} else {
				Ui::Toast::Show(tr::lng_downloads_queue_existing(tr::now));
			}
			return;
		}
		if (!data->isSecretFile()
			&& Core::App().downloadSettings().activation().enabled) {
			if (const auto item = std::get_if<FullMsgId>(&origin.data)) {
				if (!special && manager.resumePending(data, *item)) {
					return;
				}
			}
		}
		// If we call file dialog synchronously, it will stop
		// background thread timers from working which would
		// stop audio playback in voice chats / live streams.
		if (!special && mode != Mode::ToNewFile && data->saveFromDataSilent()) {
			if (started) {
				started();
			}
			return;
		}
		const auto filepath = data->filepath(true);
		const auto expectedManaged = filepath.isEmpty() && intent != Data::ManagedSave::Native
			&& Core::App().downloadSettings().advancedQueueMode()
			&& data->persistentSourceAllowed(origin)
			&& Core::App().settings().downloadPath() != FileDialog::Tmp();
		const auto fileinfo = QFileInfo(filepath);
		const auto filedir = filepath.isEmpty()
			? QDir()
			: fileinfo.dir();
		const auto filename = filepath.isEmpty()
			? QString()
			: fileinfo.fileName();
		const auto savename = DocumentFileNameForSave(
			data,
			(mode == Mode::ToNewFile || data->isSecretFile()),
			filename,
			filedir);
		if (session && !savename.isEmpty()) {
			const auto fresh = source ? session->data().message(*source) : nullptr;
			if (!data->mediaAccessible()
				|| (source && !fresh)
				|| (fresh && fresh->forbidsSaving())) {
				return;
			}
			if (expectedManaged && !Core::App().downloadSettings().advancedQueueMode()) {
				Ui::Toast::Show(tr::lng_downloads_advanced_off_status(tr::now));
				return;
			}
			if ((special || filepath.isEmpty()) && intent != Data::ManagedSave::Native
				&& Data::TryManagedDocumentSave(data, origin, savename, intent)) {
				return;
			}
			const auto replace = (mode == Mode::ToNewFile)
				|| Core::App().settings().askDownloadPath();
			data->save(
				origin,
				savename,
				LoadFromCloudOrLocal,
				false,
				intent == Data::ManagedSave::Native ? DocumentData::SaveIntent::Open
				: replace
					? DocumentData::SaveIntent::ExplicitWithOverwrite
					: DocumentData::SaveIntent::Explicit);
			if (started) {
				started();
			}
		}
	}));
}

void DocumentSaveClickHandler::TrackLoading(
		FullMsgId itemId,
		not_null<DocumentData*> document) {
	if (document->loading() && !document->loadingFilePath().isEmpty()) {
		if (const auto item = document->owner().message(itemId)) {
			Core::App().downloadManager().addLoading({
				.item = item,
				.document = document,
			});
		}
	}
}

void DocumentSaveClickHandler::SaveAndTrack(
		FullMsgId itemId,
		not_null<DocumentData*> document,
		Mode mode,
		Fn<void()> started,
		Data::ManagedSave intent) {
	Save(itemId ? itemId : Data::FileOrigin(), document, mode, [=] {
		TrackLoading(itemId, document);
		if (started) {
			started();
		}
	}, intent);
}

QString Data::ManagedDownloadError(Storage::DownloadQueueResult result) {
	using Result = Storage::DownloadQueueResult;
	switch (result) {
	case Result::Applied: return {};
	case Result::AlreadyQueued: return tr::lng_downloads_queue_existing(tr::now);
	case Result::Disabled: return tr::lng_downloads_advanced_off_status(tr::now);
	case Result::Unavailable: return tr::lng_downloads_registry_unavailable(tr::now);
	case Result::NotFound:
	case Result::Invalid: return tr::lng_downloads_queue_invalid(tr::now);
	case Result::Conflict: return tr::lng_downloads_queue_conflict(tr::now);
	case Result::WriteFailed: return tr::lng_downloads_queue_write_failed(tr::now);
	}
	return {};
}

bool Data::TryManagedDocumentSave(
		not_null<DocumentData*> document,
		FileOrigin origin,
		const QString &path,
		ManagedSave intent) {
	const auto capable = document->persistentSourceAllowed(origin)
		&& Core::App().settings().downloadPath() != FileDialog::Tmp();
	const auto enabled = Core::App().downloadSettings().advancedQueueMode().has_value();
	const auto route = Storage::SelectDownloadSaveRoute(enabled, capable, intent != ManagedSave::Native,
		intent != ManagedSave::Normal);
	if (route == Storage::DownloadSaveRoute::Native) {
		return false;
	} else if (route == Storage::DownloadSaveRoute::Refused) {
		Ui::Toast::Show(ManagedDownloadError(enabled
			? Storage::DownloadQueueResult::Invalid : Storage::DownloadQueueResult::Disabled));
		return true;
	}
	const auto result = Core::App().downloadManager().enqueueDownload(document->session().uniqueId(), {
		.source = std::get<FullMsgId>(origin.data),
		.document = document->id,
		.destination = QDir::fromNativeSeparators(path),
		.priority = intent == ManagedSave::High ? Storage::DownloadQueuePriority::High
			: Storage::DownloadQueuePriority::Normal,
		.now = intent == ManagedSave::Now || intent == ManagedSave::High,
	}).result;
	Test::DownloadFileEvent(&document->session(), document->id, "managed_save_action", int(intent), int(result));
	Ui::Toast::Show(result == Storage::DownloadQueueResult::Applied
		? tr::lng_downloads_queue_added(tr::now) : ManagedDownloadError(result));
	return true;
}

void DocumentSaveClickHandler::onClickImpl() const {
	SaveAndTrack(context(), document());
}

void Data::RequestPendingDownloadCancellation(
		const Storage::PendingDownloadId &id,
		const Ui::Show *show) {
	auto &manager = Core::App().downloadManager();
	const auto view = manager.pendingView(id);
	if (!view || !view->canCancel) {
		return;
	}
	const auto confirm = Core::App().downloadSettings().preferences().confirmCancellation;
	if (!Storage::ConfirmDownloadCancellation(true, false, confirm)) {
		manager.actOnPending(id, Storage::DownloadAction::Cancel);
		return;
	}
	static auto confirmation = base::weak_qptr<Ui::GenericBox>();
	if (confirmation) {
		return;
	}
	auto box = Ui::MakeConfirmBox({
		.text = tr::lng_downloads_cancel_individual(tr::now),
		.confirmed = [id](Fn<void()> close) {
			close();
			Core::App().downloadManager().actOnPending(id, Storage::DownloadAction::Cancel);
		},
		.confirmText = tr::lng_context_cancel_download(tr::now),
		.confirmStyle = &st::attentionBoxButton,
	});
	confirmation = show
		? show->show(std::move(box))
		: Ui::show(std::move(box), Ui::LayerOption::KeepOther);
}

QString Data::PendingDownloadDestinationError(const QString &path) {
	using Destination = DownloadManager::PendingDestination;
	switch (Core::App().downloadManager().pendingDestination(path)) {
	case Destination::Available: return {};
	case Destination::Unavailable: return tr::lng_downloads_registry_unavailable(tr::now);
	case Destination::Checking: return tr::lng_downloads_destination_checking(tr::now);
	case Destination::Reserved: return tr::lng_downloads_destination_reserved(tr::now);
	}
	return {};
}

void DocumentCancelClickHandler::Cancel(
		not_null<DocumentData*> data,
		const Ui::Show *show) {
	const auto id = data->persistentDownloadId();
	if (id.isNull()) {
		data->cancel();
	} else {
		Data::RequestPendingDownloadCancellation({ data->session().uniqueId(), id }, show);
	}
}

DocumentCancelClickHandler::DocumentCancelClickHandler(
	not_null<DocumentData*> document,
	Fn<void(FullMsgId)> &&callback,
	FullMsgId context)
: DocumentClickHandler(document, context)
, _handler(std::move(callback)) {
}

void DocumentCancelClickHandler::onClickImpl() const {
	const auto data = document();
	if (data->isNull()) {
		return;
	} else if (data->uploading() && _handler) {
		_handler(context());
	} else {
		Cancel(data);
	}
}

void DocumentOpenWithClickHandler::Open(
		Data::FileOrigin origin,
		not_null<DocumentData*> data) {
	if (data->isNull()) {
		return;
	}

	data->saveFromDataSilent();
	const auto path = data->filepath(true);
	if (!path.isEmpty()) {
		const auto session = &data->session();
		const auto itemId = v::is<FullMsgId>(origin.data)
			? v::get<FullMsgId>(origin.data)
			: FullMsgId();
		File::OpenWith(path, crl::guard(session, [=] {
			const auto resolve = ChatHelpers::ResolveWindowDefault();
			if (const auto controller = resolve(session)) {
				Data::LaunchWithWarning(
					controller->uiShow(),
					path,
					session->data().message(itemId));
			}
		}));
	} else {
		DocumentSaveClickHandler::Save(
			origin,
			data,
			DocumentSaveClickHandler::Mode::ToFile,
			nullptr,
			Data::ManagedSave::Native);
	}
}

void DocumentOpenWithClickHandler::onClickImpl() const {
	Open(context(), document());
}

PhotoClickHandler::PhotoClickHandler(
	not_null<PhotoData*> photo,
	FullMsgId context,
	PeerData *peer)
: FileClickHandler(context)
, _photo(photo)
, _peer(peer) {
	setProperty(
		kPhotoLinkMediaProperty,
		reinterpret_cast<qulonglong>(_photo.get()));
}

not_null<PhotoData*> PhotoClickHandler::photo() const {
	return _photo;
}

PeerData *PhotoClickHandler::peer() const {
	return _peer;
}

PhotoOpenClickHandler::PhotoOpenClickHandler(
	not_null<PhotoData*> photo,
	Fn<void(FullMsgId)> &&callback,
	FullMsgId context)
: PhotoClickHandler(photo, context)
, _handler(std::move(callback)) {
	Expects(_handler != nullptr);
}

void PhotoOpenClickHandler::onClickImpl() const {
	_handler(context());
}

void PhotoSaveClickHandler::onClickImpl() const {
	const auto data = photo();
	if (data->isNull()) {
		return;
	} else {
		data->clearFailed(Data::PhotoSize::Large);
		data->load(context());
	}
}

PhotoCancelClickHandler::PhotoCancelClickHandler(
	not_null<PhotoData*> photo,
	Fn<void(FullMsgId)> &&callback,
	FullMsgId context)
: PhotoClickHandler(photo, context)
, _handler(std::move(callback)) {
}

void PhotoCancelClickHandler::onClickImpl() const {
	const auto data = photo();
	if (data->isNull()) {
		return;
	} else if (data->uploading() && _handler) {
		_handler(context());
	} else {
		data->cancel();
	}
}
