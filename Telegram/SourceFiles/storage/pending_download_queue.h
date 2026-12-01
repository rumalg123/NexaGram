/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/pending_downloads.h"

#include <functional>

namespace Storage {

struct PendingDownloadCodec {
	std::function<QByteArray(const QByteArray &)> seal;
	std::function<QByteArray(const QByteArray &)> open;
	std::function<QByteArray(const QByteArray &)> index;
};

[[nodiscard]] std::optional<PendingDownloadRegistry> LoadPendingDownloadQueue(
	const QString &path,
	quint64 account,
	const PendingDownloadCodec &codec);
[[nodiscard]] bool StorePendingDownloadQueue(
	const QString &path,
	quint64 account,
	const PendingDownloadCodec &codec,
	const PendingDownloadRegistry &previous,
	PendingDownloadRegistry &next);

} // namespace Storage
