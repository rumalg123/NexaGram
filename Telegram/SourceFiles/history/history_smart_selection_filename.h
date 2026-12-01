/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>
#include <QtCore/QStringMatcher>

#include <algorithm>
#include <chrono>
#include <optional>
#include <vector>

namespace HistoryView {

class SmartSelectionFilename {
public:
	explicit SmartSelectionFilename(QStringList words = {}) {
		_words.reserve(words.size());
		for (const auto &word : words) {
			if (!IsAscii(word)) {
				_asciiKeywords = false;
			}
			_words.emplace_back(word, Qt::CaseInsensitive);
		}
	}

	[[nodiscard]] bool matches(const QString &name) const {
		return !name.isEmpty() && !_words.empty()
			&& std::all_of(_words.begin(), _words.end(), [&](const auto &word) {
				return name.contains(word.pattern(), Qt::CaseInsensitive);
			});
	}

	[[nodiscard]] bool mayMatchRaw(QStringView name) const {
		if (name.isEmpty() || !_asciiKeywords) {
			return true;
		}
		return std::all_of(_words.begin(), _words.end(), [&](const auto &word) {
			return word.indexIn(name) >= 0;
		}) || !IsAscii(name);
	}

private:
	[[nodiscard]] static bool IsAscii(QStringView text) {
		return std::all_of(text.begin(), text.end(), [](QChar ch) {
			return ch.unicode() <= 0x7F;
		});
	}

	std::vector<QStringMatcher> _words;
	bool _asciiKeywords = true;

};

[[nodiscard]] inline QRegularExpression SmartSelectionFilenameRegex(const QString &query) {
	using namespace Qt::StringLiterals;
	return QRegularExpression(
		u"(*NO_JIT)(*LIMIT_MATCH=10000)(*LIMIT_DEPTH=256)"_s + query,
		QRegularExpression::CaseInsensitiveOption);
}

class SmartSelectionRegexBudget {
public:
	using Clock = std::chrono::steady_clock;

	void pause(Clock::time_point now = Clock::now()) {
		if (_started) {
			_elapsed += now - *_started;
			_started.reset();
		}
	}

	void resume(Clock::time_point now = Clock::now()) {
		if (_elapsed != Clock::duration::zero()) {
			_started = now;
		}
	}

	[[nodiscard]] bool spent(Clock::time_point now = Clock::now()) {
		if (!_started) {
			_started = now;
		}
		return _elapsed + (now - *_started) >= std::chrono::milliseconds(150);
	}

private:
	std::optional<Clock::time_point> _started;
	Clock::duration _elapsed{};
};

[[nodiscard]] inline bool SmartSelectionRegexSliceDone(int evaluated, qint64 elapsedMs) {
	return evaluated >= 8 || elapsedMs >= 5;
}

} // namespace HistoryView
