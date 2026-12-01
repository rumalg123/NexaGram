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
#include <utility>

namespace Storage {

inline constexpr auto kDownloadRetryPref = "downloads.advanced.retry_deadlines";
inline constexpr auto kDownloadRetryCount = 128;
inline constexpr auto kDownloadRetrySerialization = quint32(2);
inline constexpr auto kDownloadRetryMaximum = qint64(std::numeric_limits<int>::max()) * 1000 + 10;
inline constexpr auto kDownloadRetryTimerMaximum = qint64(std::numeric_limits<int>::max());
inline constexpr auto kDownloadRetryDrain = qint64(10000);
inline constexpr auto kMandatoryWaitReadGrace = qint64(5000);
inline constexpr auto kMandatoryWaitRetryLimit = qint64(60000);
using DownloadRetryDeadlines = std::map<quint64, qint64>;

enum class MandatoryWaitScope { Download = 0, SmartSelect = 1, BulkRemoval = 2, Count = 3 };

inline bool RememberDownloadWait(
		DownloadRetryDeadlines &deadlines,
		quint64 document,
		qint64 until,
		qint64 now) {
	const auto expired = std::erase_if(deadlines, [&](const auto &entry) { return entry.second <= now; });
	if (until <= now) {
		return expired != 0;
	}
	if (document && !deadlines.contains(document)
		&& deadlines.size() - deadlines.contains(0) >= kDownloadRetryCount) {
		document = 0;
	}
	auto &stored = deadlines[document];
	if (stored >= until) {
		return expired != 0;
	}
	stored = until;
	return true;
}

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
		const DownloadRetryDeadlines &values,
		qint64 now) {
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_0);
	const auto active = std::count_if(begin(values), end(values), [&](const auto &entry) {
		return entry.second > now;
	});
	stream << kDownloadRetrySerialization << quint32(active) << account;
	for (const auto &[document, until] : values) {
		if (until > now) {
			stream << document << (until - now);
		}
	}
	return result;
}

[[nodiscard]] inline std::optional<DownloadRetryDeadlines> DecodeDownloadRetryDeadlines(
		const QByteArray &value,
		quint64 account,
		qint64 wallNow) {
	if (value.isEmpty()) {
		return DownloadRetryDeadlines();
	} else if (value.size() < 16 || value.size() > 16 + 16 * (1 + kDownloadRetryCount)) {
		return std::nullopt;
	}
	auto stream = QDataStream(value);
	stream.setVersion(QDataStream::Qt_5_0);
	auto version = quint32(0);
	auto count = quint32(0);
	auto owner = quint64(0);
	stream >> version >> count >> owner;
	const auto legacy = (version == 1);
	if (owner && owner != account) {
		return DownloadRetryDeadlines();
	} else if ((!legacy && version != kDownloadRetrySerialization) || !owner
		|| count > kDownloadRetryCount + !legacy
		|| value.size() != 16 + 16 * qint64(count)) {
		return std::nullopt;
	}
	auto result = DownloadRetryDeadlines();
	auto lastDocument = quint64(0);
	for (auto i = quint32(0); i != count; ++i) {
		auto document = quint64(0);
		auto until = qint64(0);
		stream >> document >> until;
		if (((i != 0 || legacy) && document <= lastDocument) || until <= 0) {
			return std::nullopt;
		}
		lastDocument = document;
		if (legacy && until <= wallNow) {
			continue;
		}
		const auto remaining = legacy ? until - std::max(qint64(0), wallNow) : until;
		if (legacy && (wallNow <= 0 || remaining > kDownloadRetryMaximum)) {
			continue;
		} else if (remaining > kDownloadRetryMaximum) {
			return std::nullopt;
		}
		result.emplace(document, remaining);
	}
	if (result.size() > kDownloadRetryCount && !result.contains(0)) {
		return std::nullopt;
	}
	return result;
}

struct MandatoryWaitSnapshot {
	enum class Status { Ready, Unavailable, Invalid };
	Status status = Status::Ready;
	QByteArray bytes;
	bool migrate = false;
};

class MandatoryWaits {
public:
	[[nodiscard]] quint64 account() const { return _account; }

	void start(quint64 account, qint64 now) {
		*this = MandatoryWaits();
		_account = account;
		_readAt = now;
	}

	[[nodiscard]] qint64 until(quint64 subject, qint64 now, bool holdForStorage = true) const {
		const auto find = [&](quint64 key) {
			const auto i = _deadlines.find(key);
			return (i != end(_deadlines)) ? i->second : qint64(0);
		};
		const auto result = std::max({ find(subject), find(0), holdForStorage ? _readFence : 0 });
		return result > now ? result : 0;
	}

	[[nodiscard]] bool active() const {
		return !_deadlines.empty() || _readFence;
	}

	bool remember(quint64 subject, qint64 until, qint64 now) {
		if (!RememberDownloadWait(_deadlines, subject, until, now)) {
			return false;
		}
		if (!_writeAt) {
			_writeAt = now;
		}
		return true;
	}

	template <typename Read, typename Write>
	bool poll(qint64 now, qint64 wall, Read &&read, Write &&write) {
		auto changed = false;
		if (_readFence && _readFence <= now) {
			_readFence = 0;
			changed = true;
		}
		if (_readAt && *_readAt <= now) {
			using Status = MandatoryWaitSnapshot::Status;
			const auto snapshot = read();
			if (snapshot.status == Status::Unavailable) {
				if (!_readDelay) {
					_readFence = now + kMandatoryWaitReadGrace;
					changed = true;
				}
				_readAt = retry(now, _readDelay);
			} else {
				_readAt.reset();
				changed = std::exchange(_readFence, 0) != 0 || changed;
				if (snapshot.status == Status::Ready) {
					if (const auto restored = DecodeDownloadRetryDeadlines(snapshot.bytes, _account, wall)) {
						for (const auto &[subject, remaining] : *restored) {
							changed = RememberDownloadWait(_deadlines, subject, now + remaining, now) || changed;
						}
						if (snapshot.migrate && !_writeAt) {
							_writeAt = now;
						}
					}
				}
			}
		}
		if (std::erase_if(_deadlines, [&](const auto &entry) { return entry.second <= now; })) {
			changed = true;
			if (!_writeAt) {
				_writeAt = now;
			}
		}
		if (!_readAt && _writeAt && *_writeAt <= now) {
			if (write(EncodeDownloadRetryDeadlines(_account, _deadlines, now))) {
				_writeAt.reset();
				_writeDelay = 0;
			} else {
				_writeAt = retry(now, _writeDelay);
			}
		}
		return changed;
	}

	[[nodiscard]] std::optional<qint64> next() const {
		auto when = _readAt ? _readAt : _writeAt;
		const auto consider = [&](qint64 at) {
			if (at && (!when || at < *when)) {
				when = at;
			}
		};
		consider(_readFence);
		for (const auto &[subject, until] : _deadlines) {
			consider(until);
		}
		return when;
	}

private:
	static qint64 retry(qint64 now, qint64 &delay) {
		delay = delay ? std::min(delay * 2, kMandatoryWaitRetryLimit) : 1000;
		return now + delay;
	}

	quint64 _account = 0;
	DownloadRetryDeadlines _deadlines;
	std::optional<qint64> _readAt;
	std::optional<qint64> _writeAt;
	qint64 _readDelay = 0;
	qint64 _writeDelay = 0;
	qint64 _readFence = 0;

};

} // namespace Storage
