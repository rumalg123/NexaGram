/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/download_policy.h"

namespace Core {

class Settings;

class DownloadSettings final {
public:
	explicit DownloadSettings(not_null<Settings*> settings);

	void initialize();
	void preferencesReset();
	[[nodiscard]] bool setPreference(Storage::DownloadPreference preference, bool value);

	[[nodiscard]] Storage::DownloadPreferences preferences() const;
	[[nodiscard]] Storage::DownloadActivation activation() const;
	[[nodiscard]] std::optional<Storage::DownloadQueueMode> advancedQueueMode() const;
	[[nodiscard]] int managedDownloadLimit() const;
	[[nodiscard]] bool setManagedDownloadLimit(int value);
	[[nodiscard]] qint64 managedBandwidthLimit() const;
	[[nodiscard]] bool setManagedBandwidthLimit(qint64 value);
	[[nodiscard]] bool diskProtectionEnabled() const;
	[[nodiscard]] bool setDiskProtectionEnabled(bool value);
	[[nodiscard]] qint64 minimumDownloadReserve() const;
	[[nodiscard]] bool setMinimumDownloadReserve(qint64 value);
	[[nodiscard]] bool restartRequired() const;
	[[nodiscard]] rpl::producer<> changes() const;

private:
	const not_null<Settings*> _settings;
	Storage::DownloadActivation _activation;
	rpl::event_stream<> _changes;

};

} // namespace Core
