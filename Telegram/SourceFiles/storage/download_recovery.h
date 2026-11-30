/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QDataStream>
#include <QtCore/QIODevice>

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <optional>

namespace Storage {

inline constexpr auto kDownloadRetryPref = "downloads.advanced.retry_deadlines";
inline constexpr auto kDownloadRetryCount = 128;
inline constexpr auto kDownloadRetrySerialization = quint32(1);
inline constexpr auto kDownloadRetryMaximum = qint64(std::numeric_limits<int>::max()) * 1000 + 10;
inline constexpr auto kDownloadRetryTimerMaximum = qint64(std::numeric_limits<int>::max());
inline constexpr auto kDownloadRetryDrain = qint64(10000);
using DownloadRetryDeadlines = std::map<quint64, qint64>;

class DownloadRecoveryLanes {
public:
	[[nodiscard]] bool full() const {
		return std::none_of(begin(_volumes), end(_volumes), [](const auto &entry) { return !entry; });
	}

	[[nodiscard]] bool acquire(const QByteArray &volume) {
		if (std::find(begin(_volumes), end(_volumes), volume) != end(_volumes)) {
			return false;
		}
		const auto free = std::find(begin(_volumes), end(_volumes), std::nullopt);
		if (free == end(_volumes)) {
			return false;
		}
		*free = volume;
		return true;
	}

	void release(const QByteArray &volume) {
		const auto active = std::find(begin(_volumes), end(_volumes), volume);
		if (active != end(_volumes)) {
			active->reset();
		}
	}

private:
	std::array<std::optional<QByteArray>, 3> _volumes;

};

[[nodiscard]] constexpr bool DownloadCdnHashMatches(
		qint64 rangeLength, qint64 receivedLength, bool digestMatches) {
	return rangeLength > 0 && rangeLength == receivedLength && digestMatches;
}

[[nodiscard]] inline QByteArray EncodeDownloadRetryDeadlines(
		quint64 account,
		const DownloadRetryDeadlines &values) {
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_0);
	stream << kDownloadRetrySerialization << quint32(values.size()) << account;
	for (const auto &[document, until] : values) {
		stream << document << until;
	}
	return result;
}

[[nodiscard]] inline DownloadRetryDeadlines DecodeDownloadRetryDeadlines(
		const QByteArray &value,
		quint64 account,
		qint64 wallNow) {
	if (value.size() < 16 || value.size() > 16 + 16 * kDownloadRetryCount || wallNow <= 0) {
		return {};
	}
	auto stream = QDataStream(value);
	stream.setVersion(QDataStream::Qt_5_0);
	auto version = quint32(0);
	auto count = quint32(0);
	auto owner = quint64(0);
	stream >> version >> count >> owner;
	if (version != kDownloadRetrySerialization || count > kDownloadRetryCount
		|| !owner || owner != account || value.size() != 16 + 16 * qint64(count)) {
		return {};
	}
	auto result = DownloadRetryDeadlines();
	auto lastDocument = quint64(0);
	for (auto i = quint32(0); i != count; ++i) {
		auto document = quint64(0);
		auto until = qint64(0);
		stream >> document >> until;
		if (document <= lastDocument || until <= 0) {
			return {};
		}
		lastDocument = document;
		if (until > wallNow && until - wallNow <= kDownloadRetryMaximum) {
			result.emplace(document, until);
		}
	}
	return result;
}

} // namespace Storage
