/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QStringList>

#include <optional>

namespace Core::Updates {
struct Manifest;
} // namespace Core::Updates

namespace Platform {

enum class UpdateInstallMode {
	Writable,
	Protected,
	Refused,
};

[[nodiscard]] UpdateInstallMode GetUpdateInstallMode(
	const QString &executablePath,
	QString &error);
[[nodiscard]] QString ReadyUpdatePackagePath(const QString &workingDirectory);
[[nodiscard]] bool ReadyUpdatePackagePresent(const QString &workingDirectory);
[[nodiscard]] std::optional<QByteArray> ReadUpdatePackage(
	const QString &path,
	QString &error,
	quint64 limit = 0);
[[nodiscard]] bool ValidateProtectedUpdate(
	const QByteArray &bytes,
	bool beta,
	QString &error,
	const Core::Updates::Manifest *held = nullptr);
[[nodiscard]] QString UpdateInstallLogPath(const QString &executableDirectory);

[[nodiscard]] int RunUpdateInstaller(
	const QString &package,
	bool beta,
	const QByteArray &proof);

} // namespace Platform
