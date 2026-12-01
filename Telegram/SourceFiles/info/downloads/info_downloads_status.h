/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/download_presentation.h"
#include "storage/download_storage.h"

namespace Data {
struct PendingDownloadView;
} // namespace Data

namespace Info::Downloads {

struct PendingRowText {
	QString status;
	QString transfer;
	QString context;
	QString queue;
};

[[nodiscard]] PendingRowText PendingPresentation(
	const Data::PendingDownloadView &view,
	bool compact);
[[nodiscard]] QString PendingDetails(const Data::PendingDownloadView &view);

[[nodiscard]] QString StatusText(Storage::DownloadStatus status);
[[nodiscard]] QString IssueText(Storage::DownloadIssue issue);
[[nodiscard]] QString StorageIssueText(Storage::DownloadStorageIssue issue);
[[nodiscard]] QString PendingIssueText(
	const Storage::DownloadTransferView &transfer,
	Storage::DownloadStorageIssue storageIssue,
	bool compact = false);
[[nodiscard]] QString TransferRateText(qint64 bytesPerSecond);
[[nodiscard]] QString FilterText(Storage::DownloadFilter filter);
[[nodiscard]] QString ActionText(
	Storage::DownloadAction action,
	Storage::DownloadStatus status);

} // namespace Info::Downloads
