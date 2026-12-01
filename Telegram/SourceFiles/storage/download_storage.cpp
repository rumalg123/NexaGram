/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "storage/download_storage.h"

#include <QtCore/QHash>

#include "storage/persistent_file_sink.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDataStream>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QScopeGuard>
#include <QtCore/QStorageInfo>

#include <array>
#include <cerrno>

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Storage {
namespace {

using namespace Qt::StringLiterals;

QByteArray Identity(quint64 device, quint64 index, [[maybe_unused]] quint64 creation = 0) {
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream << device << index;
#ifdef Q_OS_WIN
	stream << creation;
#endif
	return result;
}

#ifdef Q_OS_WIN
QString RootPath(const QString &directory) {
	const auto path = QDir::toNativeSeparators(directory).toStdWString();
	auto root = std::wstring(32768, L'\0');
	if (!GetVolumePathNameW(path.c_str(), root.data(), DWORD(root.size()))) {
		return {};
	}
	return QString::fromWCharArray(root.c_str());
}

QByteArray VolumeGuid(const QString &root) {
	auto guid = std::array<wchar_t, 256>();
	if (root.isEmpty() || !GetVolumeNameForVolumeMountPointW(
			reinterpret_cast<LPCWSTR>(root.utf16()), guid.data(), DWORD(guid.size()))) {
		return {};
	}
	return QString::fromWCharArray(guid.data()).toCaseFolded().toUtf8();
}

QByteArray FileIdentity(const BY_HANDLE_FILE_INFORMATION &info) {
	return Identity(info.dwVolumeSerialNumber,
		(quint64(info.nFileIndexHigh) << 32) | info.nFileIndexLow,
		(quint64(info.ftCreationTime.dwHighDateTime) << 32) | info.ftCreationTime.dwLowDateTime);
}

DownloadStorageIssue WindowsIssue(DWORD error) {
	switch (error) {
	case ERROR_ACCESS_DENIED:
	case ERROR_SHARING_VIOLATION: return DownloadStorageIssue::Permission;
	case ERROR_WRITE_PROTECT: return DownloadStorageIssue::ReadOnly;
	case ERROR_DISK_FULL:
	case ERROR_HANDLE_DISK_FULL: return DownloadStorageIssue::Space;
	case ERROR_DISK_QUOTA_EXCEEDED: return DownloadStorageIssue::Space;
	default: return DownloadStorageIssue::Unavailable;
	}
}

QString NetworkRoot(HANDLE directory) {
	auto path = std::wstring(32768, L'\0');
	const auto size = GetFinalPathNameByHandleW(directory, path.data(), DWORD(path.size()),
		FILE_NAME_OPENED | VOLUME_NAME_DOS);
	if (!size || size >= path.size()) {
		return {};
	}
	const auto final = QString::fromWCharArray(path.data(), size);
	const auto prefix = u"\\\\?\\UNC\\"_s;
	if (!final.startsWith(prefix, Qt::CaseInsensitive)) {
		return {};
	}
	const auto parts = final.mid(prefix.size()).split(u'\\');
	return (parts.size() < 2 || parts[0].isEmpty() || parts[1].isEmpty())
		? QString()
		: u"\\\\"_s + parts[0] + u"\\"_s + parts[1] + u"\\"_s;
}

qint64 AllocatedVerified(
		const QString &stage,
		const QByteArray &stageIdentity,
		qint64 acknowledged) {
	const auto path = QDir::toNativeSeparators(stage).toStdWString();
	const auto handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
		OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		return 0;
	}
	const auto close = qScopeGuard([&] { CloseHandle(handle); });
	auto info = BY_HANDLE_FILE_INFORMATION();
	auto size = FILE_STANDARD_INFO();
	if (!GetFileInformationByHandle(handle, &info)
		|| info.nNumberOfLinks != 1 || FileIdentity(info) != stageIdentity
		|| (info.dwFileAttributes & (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_COMPRESSED
			| FILE_ATTRIBUTE_ENCRYPTED | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
		|| !GetFileInformationByHandleEx(handle, FileStandardInfo, &size, sizeof(size))
		|| size.EndOfFile.QuadPart <= 0 || size.AllocationSize.QuadPart < size.EndOfFile.QuadPart) {
		return 0;
	}
	return std::min(acknowledged, qint64(size.EndOfFile.QuadPart));
}
#endif

DownloadStorageObservation ReadStorage(const QString &destination, bool capacity) {
	auto result = DownloadStorageObservation();
	if (!ValidPersistentDownloadPath(destination)) {
		result.issue = DownloadStorageIssue::Replaced;
		return result;
	}
	const auto directory = QFileInfo(destination).absolutePath();
#ifdef Q_OS_WIN
	const auto parentPath = QDir::toNativeSeparators(directory).toStdWString();
	const auto handle = CreateFileW(parentPath.c_str(), FILE_READ_ATTRIBUTES,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
		FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		result.issue = WindowsIssue(GetLastError());
		return result;
	}
	const auto close = qScopeGuard([&] { CloseHandle(handle); });
	auto info = BY_HANDLE_FILE_INFORMATION();
	if (!GetFileInformationByHandle(handle, &info)
		|| !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		|| (!info.nFileIndexLow && !info.nFileIndexHigh)) {
		return result;
	}
	if (!SafePersistentDownloadPath(destination)) {
		result.issue = DownloadStorageIssue::Replaced;
		return result;
	}
	auto root = RootPath(directory);
	auto volume = VolumeGuid(root);
	if (volume.isEmpty()) {
		root = NetworkRoot(handle);
		if (root.isEmpty()) {
			return result;
		}
		volume = root.toCaseFolded().toUtf8();
		result.remote = true;
	}
	result.volumePath = root;
	result.location = { volume, FileIdentity(info),
		Identity(info.dwVolumeSerialNumber, 0).left(8) };
	if (capacity) {
		auto flags = DWORD(0);
		if (!GetVolumeInformationW(reinterpret_cast<LPCWSTR>(root.utf16()),
				nullptr, 0, nullptr, nullptr, &flags, nullptr, 0)) {
			result.issue = WindowsIssue(GetLastError());
			return result;
		}
		if (flags & FILE_READ_ONLY_VOLUME) {
			result.issue = DownloadStorageIssue::ReadOnly;
			return result;
		}
		auto available = ULARGE_INTEGER();
		if (!GetDiskFreeSpaceExW(parentPath.c_str(), &available, nullptr, nullptr)) {
			result.issue = WindowsIssue(GetLastError());
			return result;
		}
		result.available = qint64(std::min(quint64(available.QuadPart),
			quint64(std::numeric_limits<qint64>::max())));
		auto sectors = DWORD(0), bytes = DWORD(0), free = DWORD(0), total = DWORD(0);
		if (GetDiskFreeSpaceW(reinterpret_cast<LPCWSTR>(root.utf16()), &sectors, &bytes, &free, &total)
			&& sectors && sectors <= 65536 && bytes && bytes <= 65536) {
			result.unit = qint64(sectors) * bytes;
		}
	}
#else
	const auto encoded = QFile::encodeName(directory);
	struct stat info = {};
	if (::stat(encoded.constData(), &info)) {
		if (errno == EACCES || errno == EPERM) {
			result.issue = DownloadStorageIssue::Permission;
		}
		return result;
	}
	if (!S_ISDIR(info.st_mode) || !info.st_ino) {
		return result;
	}
	if (!SafePersistentDownloadPath(destination)) {
		result.issue = DownloadStorageIssue::Replaced;
		return result;
	}
	const auto identity = Identity(info.st_dev, info.st_ino);
	result.location = { identity.left(8), identity, identity.left(8) };
	if (capacity) {
		auto storage = QStorageInfo(directory);
		storage.refresh();
		if (!storage.isValid() || !storage.isReady() || storage.bytesAvailable() < 0) {
			return result;
		} else if (storage.isReadOnly()) {
			result.issue = DownloadStorageIssue::ReadOnly;
			return result;
		} else if (::access(encoded.constData(), W_OK | X_OK) != 0) {
			result.issue = DownloadStorageIssue::Permission;
			return result;
		}
		result.remote = storage.fileSystemType() == "cifs" || storage.fileSystemType() == "smbfs"
			|| storage.fileSystemType().startsWith("nfs");
		result.volumePath = storage.rootPath();
		result.available = storage.bytesAvailable();
		if (storage.blockSize() > 0) {
			result.unit = storage.blockSize();
		}
	}
#endif
	result.issue = DownloadStorageIssue::None;
	return result;
}

} // namespace

bool IsDownloadVolumeMount(const QString &directory) {
#ifdef Q_OS_WIN
	auto path = QDir::toNativeSeparators(directory);
	if (!path.endsWith(u'\\')) {
		path += u'\\';
	}
	return !VolumeGuid(path).isEmpty();
#else
	Q_UNUSED(directory);
	return false;
#endif
}

DownloadVolumeLocation DownloadStorageLocation(const QString &destination) {
	return ReadStorage(destination, false).location;
}

QByteArray DownloadStorageDestinationProof(const DownloadVolumeLocation &location) {
	if (!location.valid()) {
		return {};
	}
	auto bytes = QByteArray();
	auto stream = QDataStream(&bytes, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	stream << location.volume << location.directory << location.device;
	return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

bool DownloadStorageMatchesDestination(
		const QByteArray &proof,
		const DownloadVolumeLocation &location) {
	return proof.isEmpty() || DownloadStorageDestinationProof(location) == proof;
}

DownloadStorageObservation ObserveDownloadStorage(
		const QString &destination,
		const QString &stage,
		const QString &checkpoint,
		const QByteArray &stageIdentity,
		qint64 acknowledged,
		bool allowDestination,
		bool allowMissingStage) {
	auto result = ReadStorage(destination, false);
	if (result.issue != DownloadStorageIssue::None) {
		return result;
	}
	if (stageIdentity.isEmpty()) {
		if (!PersistentDownloadPathMissing(stage)
			|| !PersistentDownloadCheckpointsMissing(checkpoint)) {
			result.issue = DownloadStorageIssue::Unregistered;
			return result;
		}
	} else {
		const auto missing = PersistentDownloadPathMissing(stage);
		if (result.location.device != stageIdentity.left(8)
			|| (!missing && PersistentDownloadAliasIdentity(stage) != stageIdentity)) {
			result.issue = DownloadStorageIssue::Replaced;
			return result;
		} else if (missing && !allowMissingStage) {
			result.issue = DownloadStorageIssue::Unavailable;
			return result;
		}
	}
	if (!allowDestination && !PersistentDownloadPathMissing(destination)) {
		result.issue = DownloadStorageIssue::Collision;
		return result;
	}
#ifdef Q_OS_WIN
	const auto credit = (acknowledged > 0 && !stageIdentity.isEmpty() && !result.remote)
		? AllocatedVerified(stage, stageIdentity, acknowledged) : 0;
#else
	const auto credit = qint64(0);
#endif
	auto capacity = ReadStorage(destination, true);
	if (capacity.issue == DownloadStorageIssue::None && capacity.location != result.location) {
		capacity.issue = DownloadStorageIssue::Replaced;
	}
	capacity.physicallyCovered = credit;
	return capacity;
}

std::vector<DownloadStorageProjection> ProjectDownloadStorage(
		const std::vector<DownloadStorageWork> &planned,
		const std::vector<DownloadStorageWork> &queued,
		qint64 reserve) {
	auto result = std::vector<DownloadStorageProjection>();
	auto ids = QHash<QByteArray, size_t>();
	auto directories = QHash<QString, DownloadStorageObservation>();
	const auto observe = [&](const QString &destination) {
		const auto directory = QFileInfo(destination).absolutePath();
		if (const auto found = directories.constFind(directory); found != directories.cend()) {
			return *found;
		}
		const auto observed = ReadStorage(destination, true);
		directories.insert(directory, observed);
		return observed;
	};
	auto units = std::vector<qint64>();
	for (const auto &work : planned) {
		const auto capacity = observe(work.destination);
		const auto path = QFileInfo(work.destination).absolutePath();
		const auto key = capacity.location.valid()
			? QByteArray("volume:") + capacity.location.volume
			: QByteArray("path:") + path.toUtf8();
		auto i = ids.constFind(key);
		if (i == ids.cend()) {
			i = ids.insert(key, result.size());
			result.push_back({
				.destination = capacity.volumePath.isEmpty() ? path : capacity.volumePath,
				.issue = capacity.issue,
				.available = capacity.available,
				.reserve = reserve,
			});
			units.push_back(capacity.unit);
		}
		auto &estimate = result[i.value()];
		if (capacity.issue != DownloadStorageIssue::None) {
			estimate.issue = capacity.issue;
			estimate.available = -1;
		} else if (estimate.available >= 0) {
			estimate.available = std::min(estimate.available, capacity.available);
		}
		estimate.added = AddStorageBytes(estimate.added,
			DownloadStorageClaim(work.size, 0, units[i.value()]));
	}
	for (const auto &work : queued) {
		const auto capacity = observe(work.destination);
		if (!capacity.location.valid()) {
			continue;
		}
		const auto i = ids.constFind(QByteArray("volume:") + capacity.location.volume);
		if (i == ids.cend()) {
			continue;
		}
		auto physical = qint64(0);
		if (work.verified > 0 && !work.stageIdentity.isEmpty()) {
			const auto observed = ObserveDownloadStorage(work.destination, work.stage,
				work.checkpoint, work.stageIdentity, work.verified, true);
			if (observed.location == capacity.location && observed.issue == DownloadStorageIssue::None) {
				physical = observed.physicallyCovered;
			}
		}
		auto &estimate = result[*i];
		estimate.outstanding = AddStorageBytes(estimate.outstanding,
			DownloadStorageClaim(work.size, physical, units[*i]));
	}
	for (auto &estimate : result) {
		if (estimate.available >= 0) {
			const auto demand = AddStorageBytes(estimate.outstanding, estimate.added);
			estimate.after = std::max(qint64(0), estimate.available - demand);
			estimate.fits = DownloadStorageFits(
				estimate.available, estimate.reserve, estimate.outstanding, estimate.added);
		}
	}
	return result;
}

} // namespace Storage
