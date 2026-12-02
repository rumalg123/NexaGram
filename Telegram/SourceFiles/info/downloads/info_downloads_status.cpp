/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "info/downloads/info_downloads_status.h"

#include "info/downloads/info_downloads_actions.h"
#include "lang/lang_keys.h"
#include "ui/text/format_values.h"

#include <QtCore/QStringList>

namespace Info::Downloads {

PendingRowText PendingPresentation(
		const Data::PendingDownloadView &view,
		bool compact) {
	using Status = Storage::DownloadStatus;
	const auto middle = tr::lng_downloads_metadata_separator(tr::now);
	const auto &progress = view.transfer;
	auto result = PendingRowText();
	result.status = StatusText(progress.status);
	if (view.confirmStorage && progress.status == Status::StartupHeld) {
		result.status = tr::lng_downloads_storage_confirm(tr::now);
	}
	if (progress.status == Status::WaitingRetry) {
		const auto remaining = view.retryUntil - crl::now();
		if (remaining > 0) {
			result.status = tr::lng_downloads_retry_countdown(tr::now,
				lt_duration, Ui::FormatDurationText((remaining + 999) / 1000));
		}
	}
	const auto issue = PendingIssueText(progress, view.storageIssue, compact);
	if (!issue.isEmpty()) {
		result.status = (progress.status == Status::WaitingStorage)
			? issue
			: (progress.status == Status::WaitingRetry)
			? result.status + middle + issue
			: issue + middle + result.status;
	}
	if (view.total > 0) {
		auto bytes = Storage::DownloadByteTotals();
		bytes.add(progress.written, view.total);
		const auto percent = std::min(bytes.percent(),
			(progress.status == Status::Completed) ? 100 : 99);
		result.transfer = Ui::FormatDownloadText(bytes.written, bytes.total)
			+ middle + tr::lng_downloads_progress_percent(tr::now,
				lt_result_count, Lang::FormatCountDecimal(percent));
	} else {
		result.transfer = Ui::FormatSizeText(progress.written);
	}
	if (issue.isEmpty() && progress.bytesPerSecond > 0) {
		result.transfer += middle + (view.queue
			? BandwidthLimitText(progress.bytesPerSecond)
			: TransferRateText(progress.bytesPerSecond));
		const auto seconds = (progress.status == Status::Downloading)
			? Storage::DownloadEta(progress.written, view.total, progress.bytesPerSecond)
			: std::nullopt;
		if (seconds) {
			result.transfer += middle + tr::lng_downloads_transfer_eta(
				tr::now, lt_duration, Ui::FormatDurationText(*seconds));
		}
	}
	result.context = Storage::JoinDownloadContext(view.accountName, view.sourceName, middle);
	if (view.queue) {
		using Priority = Storage::DownloadQueuePriority;
		const auto priority = view.queue->priority;
		result.queue = (priority == Priority::High)
			? tr::lng_downloads_priority_high(tr::now)
			: (priority == Priority::Low)
			? tr::lng_downloads_priority_low(tr::now)
			: tr::lng_downloads_priority_normal(tr::now);
		if (view.canReorder && view.queue->disposition == Storage::DownloadQueueDisposition::Ready) {
			result.queue += middle + tr::lng_downloads_queue_position(tr::now,
				lt_position, Lang::FormatCountDecimal(view.queue->order));
		}
		if (view.queue->bytesPerSecond) {
			result.queue += middle + tr::lng_downloads_bandwidth_row_limit(tr::now,
				lt_rate, BandwidthLimitText(view.queue->bytesPerSecond));
		}
	}
	return result;
}

QString PendingDetails(const Data::PendingDownloadView &view) {
	const auto text = PendingPresentation(view, false);
	auto lines = QStringList{ view.filename, text.status, text.transfer };
	if (!text.queue.isEmpty()) {
		lines.push_back(text.queue);
	}
	if (!view.accountName.isEmpty()) {
		lines.push_back(tr::lng_downloads_details_account(tr::now, lt_user, view.accountName));
	}
	if (!view.sourceName.isEmpty()) {
		lines.push_back(tr::lng_downloads_details_source(tr::now, lt_user, view.sourceName));
	}
	using Issue = Storage::DownloadStorageIssue;
	if (view.storageIssue == Issue::Space) {
		lines.push_back(tr::lng_downloads_details_free_space(tr::now));
	} else if (view.storageIssue == Issue::Unavailable) {
		lines.push_back(tr::lng_downloads_details_reconnect(tr::now));
	} else if (view.storageIssue == Issue::Permission || view.storageIssue == Issue::ReadOnly
		|| view.storageIssue == Issue::Write || view.transfer.issue == Storage::DownloadIssue::Storage) {
		lines.push_back(tr::lng_downloads_details_check_destination(tr::now));
	}
	lines.push_back(tr::lng_downloads_committed_progress(
		tr::now, lt_size, Ui::FormatSizeText(view.transfer.committed)));
	if (!view.destination.isEmpty()) {
		lines.push_back(view.destination);
	}
	return lines.join(u'\n');
}

QString StatusText(Storage::DownloadStatus status) {
	using Status = Storage::DownloadStatus;
	switch (status) {
	case Status::Preparing: return tr::lng_downloads_status_preparing(tr::now);
	case Status::Downloading: return tr::lng_downloads_status_downloading(tr::now);
	case Status::BandwidthLimited: return tr::lng_downloads_bandwidth_waiting(tr::now);
	case Status::WaitingStorage: return tr::lng_downloads_storage_waiting(tr::now);
	case Status::Pausing: return tr::lng_downloads_status_pausing(tr::now);
	case Status::Paused: return tr::lng_downloads_status_paused(tr::now);
	case Status::Interrupted: return tr::lng_downloads_status_interrupted(tr::now);
	case Status::Resolving: return tr::lng_downloads_status_resolving(tr::now);
	case Status::Verifying: return tr::lng_downloads_status_verifying(tr::now);
	case Status::Resuming: return tr::lng_downloads_status_resuming(tr::now);
	case Status::Waiting: return tr::lng_downloads_status_network(tr::now);
	case Status::Failed: return tr::lng_downloads_status_failed(tr::now);
	case Status::Unavailable: return tr::lng_downloads_status_unavailable(tr::now);
	case Status::Finalizing: return tr::lng_downloads_status_finalizing(tr::now);
	case Status::Cancelling: return tr::lng_downloads_status_cancelling(tr::now);
	case Status::Completed: return tr::lng_downloads_status_completed(tr::now);
	case Status::Queued: return tr::lng_downloads_queue_status(tr::now);
	case Status::Held: return tr::lng_downloads_held_status(tr::now);
	case Status::StartupHeld: return tr::lng_downloads_startup_status(tr::now);
	case Status::Draining: return tr::lng_downloads_drain_status(tr::now);
	case Status::WaitingNetwork: return tr::lng_downloads_status_network(tr::now);
	case Status::WaitingRetry: return tr::lng_downloads_retry_status(tr::now);
	case Status::RefreshingReference: return tr::lng_downloads_refreshing_reference(tr::now);
	case Status::WaitingSource: return tr::lng_downloads_source_status(tr::now);
	case Status::WaitingCapacity: return tr::lng_downloads_capacity_status(tr::now);
	case Status::WaitingSlot: return tr::lng_downloads_slot_status(tr::now);
	case Status::AdvancedDisabled: return tr::lng_downloads_advanced_off_status(tr::now);
	}
	return {};
}

QString IssueText(Storage::DownloadIssue issue) {
	using Issue = Storage::DownloadIssue;
	switch (issue) {
	case Issue::None: return {};
	case Issue::SourceLookup: return tr::lng_downloads_issue_source(tr::now);
	case Issue::MissingFile: return tr::lng_downloads_issue_missing(tr::now);
	case Issue::ChangedFile: return tr::lng_downloads_issue_changed(tr::now);
	case Issue::Checkpoint: return tr::lng_downloads_issue_checkpoint(tr::now);
	case Issue::Storage: return tr::lng_downloads_issue_storage(tr::now);
	case Issue::Destination: return tr::lng_downloads_issue_destination(tr::now);
	case Issue::Transfer: return tr::lng_downloads_issue_transfer(tr::now);
	}
	return {};
}

QString StorageIssueText(Storage::DownloadStorageIssue issue) {
	using Issue = Storage::DownloadStorageIssue;
	switch (issue) {
	case Issue::None: return {};
	case Issue::Checking: return tr::lng_downloads_storage_checking(tr::now);
	case Issue::Space: return tr::lng_downloads_storage_space(tr::now);
	case Issue::Unavailable: return tr::lng_downloads_storage_unavailable(tr::now);
	case Issue::ReadOnly: return tr::lng_downloads_storage_readonly(tr::now);
	case Issue::Permission: return tr::lng_downloads_storage_permission(tr::now);
	case Issue::Replaced: return tr::lng_downloads_storage_changed(tr::now);
	case Issue::Write: return tr::lng_downloads_storage_write(tr::now);
	case Issue::Checkpoint: return tr::lng_downloads_issue_checkpoint(tr::now);
	case Issue::Collision: return tr::lng_downloads_storage_collision(tr::now);
	case Issue::Profile: return tr::lng_downloads_storage_profile(tr::now);
	case Issue::Unregistered: return tr::lng_downloads_storage_unregistered(tr::now);
	}
	return {};
}

QString PendingIssueText(
		const Storage::DownloadTransferView &transfer,
		Storage::DownloadStorageIssue storageIssue,
		bool compact) {
	const auto waitingStorage = (transfer.status == Storage::DownloadStatus::WaitingStorage);
	const auto checkpoint = waitingStorage
		? (storageIssue == Storage::DownloadStorageIssue::Checkpoint)
		: (transfer.issue == Storage::DownloadIssue::Checkpoint);
	if (compact && checkpoint) {
		return tr::lng_downloads_issue_checkpoint_short(tr::now);
	}
	return waitingStorage ? StorageIssueText(storageIssue) : IssueText(transfer.issue);
}

QString TransferRateText(qint64 bytesPerSecond) {
	auto size = Ui::FormatSizeText(bytesPerSecond);
	size.replace(QChar(' '), QChar::Nbsp);
	return tr::lng_downloads_transfer_rate(tr::now, lt_size, size);
}

QString FilterText(Storage::DownloadFilter filter) {
	using Filter = Storage::DownloadFilter;
	switch (filter) {
	case Filter::All: return tr::lng_downloads_filter_all(tr::now);
	case Filter::Active: return tr::lng_downloads_filter_active(tr::now);
	case Filter::Paused: return StatusText(Storage::DownloadStatus::Paused);
	case Filter::Interrupted: return StatusText(Storage::DownloadStatus::Interrupted);
	case Filter::Failed: return StatusText(Storage::DownloadStatus::Failed);
	case Filter::Completed: return StatusText(Storage::DownloadStatus::Completed);
	case Filter::Queued: return StatusText(Storage::DownloadStatus::Queued);
	case Filter::Held: return StatusText(Storage::DownloadStatus::Held);
	case Filter::Blocked: return tr::lng_downloads_filter_blocked(tr::now);
	}
	return {};
}

QString ActionText(Storage::DownloadAction action, Storage::DownloadStatus status) {
	using Status = Storage::DownloadStatus;
	using Action = Storage::DownloadAction;
	switch (action) {
	case Action::Pause: return tr::lng_downloads_pause(tr::now);
	case Action::Resume:
		if (status == Status::Held) {
			return tr::lng_downloads_release(tr::now);
		}
		return (status == Status::Failed || status == Status::Waiting)
		? tr::lng_downloads_retry(tr::now)
		: tr::lng_downloads_resume(tr::now);
	case Action::Cancel: return tr::lng_context_cancel_download(tr::now);
	}
	return {};
}

} // namespace Info::Downloads
