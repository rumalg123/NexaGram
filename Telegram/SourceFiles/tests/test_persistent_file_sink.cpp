/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "storage/persistent_file_sink.h"
#include "storage/download_bandwidth.h"
#include "storage/download_recovery.h"
#include "storage/pending_downloads.h"
#include "storage/pending_download_queue.h"
#include "storage/download_presentation.h"
#include "storage/download_policy.h"
#include "storage/download_scheduling.h"
#include "storage/download_storage.h"
#include "media/streaming/media_streaming_download_attachment.h"
#include "history/history_smart_selection_filename.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDataStream>
#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>
#include <QtCore/QMap>
#include <QtCore/QMessageAuthenticationCode>
#include <QtCore/QProcess>
#include <QtCore/QSaveFile>
#include <QtCore/QTemporaryDir>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlQuery>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <numeric>
#include <random>

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#include <winioctl.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using namespace Qt::StringLiterals;
using Sink = Storage::PersistentFileSink;
using Result = Sink::Result;
constexpr auto kPart = Storage::kPersistentDownloadPartSize;
int ChecksPassed = 0;
int FixturesSkipped = 0;
#ifdef Q_OS_WIN
constexpr auto kOwnedCleanup = Result::Ok;
#else
constexpr auto kOwnedCleanup = Result::RemoveFailed;
#endif

void Check(bool condition, const char *what) {
	if (!condition) {
		std::fprintf(stderr, "Persistent file sink test failed: %s\n", what);
		std::exit(EXIT_FAILURE);
	}
	++ChecksPassed;
}

int ReportChecks() {
	std::printf("persistent-file-sink: %d checks passed, 0 failed, %d fixtures skipped\n",
		ChecksPassed, FixturesSkipped);
	return EXIT_SUCCESS;
}

int ReportPerformanceSample(
		const char *workload,
		int size,
		int population,
		int operations,
		auto run) {
	constexpr auto kIterations = 31;
	auto samples = std::array<qint64, kIterations>();
	auto result = 0;
	for (auto i = -3; i != kIterations; ++i) {
		auto timer = QElapsedTimer();
		timer.start();
		result += run();
		if (i >= 0) {
			samples[i] = timer.nsecsElapsed();
		}
	}
	std::sort(begin(samples), end(samples));
	std::printf("%s size=%d population=%d operations=%d p50_ns=%lld p95_ns=%lld checksum=%d\n",
		workload, size, population, operations,
		static_cast<long long>(samples[15]), static_cast<long long>(samples[29]), result);
	return result;
}

void BenchmarkS3() {
	const auto keyword = HistoryView::SmartSelectionFilename({ u"report"_s });
	for (const auto size : { 100, 1000, 10000, 100000 }) {
		for (const auto stride : { 1, 2, 100, 0 }) {
			auto names = std::vector<QString>();
			names.reserve(size);
			for (auto i = 0; i != size; ++i) {
				names.push_back(stride && !(i % stride)
					? u"Quarterly REPORT archive.tar.gz"_s
					: u"A long archive filename without the search term.tar.gz"_s);
			}
			const auto before = ReportPerformanceSample("filename-model-first", size, stride, size, [&] {
				auto matches = 0;
				for (const auto &raw : names) {
					const auto modelName = QString(raw);
					matches += modelName.contains(u"report"_s, Qt::CaseInsensitive);
				}
				return matches;
			});
			const auto matches = stride ? (size + stride - 1) / stride : 0;
			const auto after = ReportPerformanceSample("filename-raw-first", size, stride, matches, [&] {
				auto result = 0;
				for (const auto &raw : names) {
					if (keyword.mayMatchRaw(raw)) {
						const auto modelName = QString(raw);
						result += keyword.matches(modelName);
					}
				}
				return result;
			});
			Check(before == after, "filename benchmark selections agree");
		}
	}
	for (const auto size : { 8, 64, 256 }) {
		for (const auto active : { 1, 8 }) {
			auto tasks = std::vector<int>(size);
			std::iota(begin(tasks), begin(tasks) + active, 1);
			const auto before = ReportPerformanceSample("occupancy-all-queued", size, active, size * 200, [&] {
				auto result = 0;
				for (auto check = 0; check != 200; ++check) {
					for (const auto document : tasks) {
						if (document) {
							result += document;
						}
					}
				}
				return result;
			});
			const auto indexed = std::vector<int>(begin(tasks), begin(tasks) + active);
			const auto after = ReportPerformanceSample("occupancy-active-payload", size, active, active * 200, [&] {
				auto result = 0;
				for (auto check = 0; check != 200; ++check) {
					for (const auto document : indexed) {
						result += document;
					}
				}
				return result;
			});
			Check(before == after, "occupancy benchmark task visits agree");
		}
	}
}

void TestS3SmartSelection() {
	using namespace HistoryView;
	using namespace std::chrono_literals;
	const auto words = QStringList{ u"report"_s, u"tar.gz"_s };
	const auto filter = SmartSelectionFilename(words);
	for (const auto &name : {
		u"Quarterly REPORT archive.TAR.GZ"_s,
		u"Quarterly RePoRt archive.zip"_s,
		u"A very long archive without a match for the filter.tar.gz"_s,
		u"backup-report-\u202Egpj.tar.gz"_s,
		u"\u0627\u0633\u0645 \U0001f4c1.tar.gz"_s,
		QString(),
	}) {
		const auto expected = !name.isEmpty()
			&& std::all_of(words.cbegin(), words.cend(), [&](const QString &word) {
				return name.contains(word, Qt::CaseInsensitive);
			});
		Check(filter.matches(name) == expected, "optimization preserves filename keyword semantics");
		Check(!expected || filter.mayMatchRaw(name), "raw filter cannot reject a matching filename");
	}
	Check(!filter.mayMatchRaw(u"Quarterly RePoRt archive.zip"), "skip exact ASCII nonmatch");
	Check(filter.mayMatchRaw(u"only\u202E.tar.gz"), "defer sanitized filename to the model");
	Check(filter.mayMatchRaw(QStringView()), "defer missing metadata to the model");
	const auto unicode = SmartSelectionFilename({ u"\u00e9"_s });
	Check(unicode.matches(u"\u00c9dition.zip"_s), "Unicode folding uses the existing matcher");
	Check(unicode.mayMatchRaw(u"unknown.zip"), "Unicode keywords use the model path");
	const auto regex = SmartSelectionFilenameRegex(u"report.*\\.zip$"_s);
	Check(regex.isValid() && regex.match(u"REPORT.ZIP"_s).hasMatch(), "existing regex behavior");
	Check(!SmartSelectionFilenameRegex(u"("_s).isValid(), "invalid regex is rejected");
	const auto costly = SmartSelectionFilenameRegex(u"(*NO_AUTO_POSSESS)(*NO_START_OPT)^(a+)+$"_s);
	Check(costly.isValid() && !costly.match(QString(200, u'a') + u'!').hasMatch(),
		"guarded expensive regex cannot produce a false match");
	const auto time = SmartSelectionRegexBudget::Clock::time_point();
	auto budget = SmartSelectionRegexBudget();
	Check(!budget.spent(time), "regex budget starts with the first match");
	budget.pause(time + 100ms);
	budget.resume(time + 40s);
	Check(!budget.spent(time + 40s + 49ms), "GUI yield does not consume regex budget");
	Check(budget.spent(time + 40s + 50ms), "regex budget bounds total active time across slices");
	Check(!SmartSelectionRegexSliceDone(7, 4), "regex slice can continue under both thresholds");
	Check(SmartSelectionRegexSliceDone(8, 0), "regex slice yields on candidate count");
	Check(SmartSelectionRegexSliceDone(1, 5), "regex slice yields on elapsed time");
}

void TestS3PayloadPresence() {
	auto presence = Storage::DownloadPayloadPresence();
	Check(!presence.active(), "new task does not compete");
	presence.queued = true;
	Check(!presence.active(), "queued or CDN control-only task does not compete");
	++presence.requests;
	Check(presence.active(), "first native or managed payload activates the task");
	++presence.requests;
	--presence.requests;
	Check(presence.active(), "settling one chunk keeps the same competing task");
	presence.queued = false;
	Check(!presence.active(), "removing the task withdraws it from the queue scan");
	presence.queued = true;
	Check(presence.active(), "requeue restores existing payload ownership");
	--presence.requests;
	Check(!presence.active(), "last payload settlement removes the task");
	++presence.requests;
	Check(presence.active(), "redirected attempt activates the same task again");
	--presence.requests;
	presence.queued = false;
	Check(!presence.active(), "cancellation and teardown leave no active task");
}

Sink::Job Job(const QTemporaryDir &dir, QString name, qint64 size) {
	return { QUuid::createUuid(), dir.filePath(name), size };
}

QByteArray Read(const QString &path) {
	auto file = QFile(path);
	Check(file.open(QIODevice::ReadOnly), "open for read");
	return file.readAll();
}

void Put(const QString &path, QByteArrayView bytes) {
	auto file = QFile(path);
	Check(file.open(QIODevice::WriteOnly), "open for write");
	Check(file.write(bytes.data(), bytes.size()) == bytes.size(), "write fixture");
}

QByteArray Sha256(QByteArrayView bytes) {
	return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

class FaultFile final : public QFile {
public:
	enum class Fault {
		None,
		Seek,
		ShortWrite,
		DiskFull,
		WrongBytes,
	};
	Fault fault = Fault::None;

	bool makeSparse() {
#ifdef Q_OS_WIN
		const auto native = reinterpret_cast<HANDLE>(_get_osfhandle(handle()));
		auto count = DWORD();
		return DeviceIoControl(native, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &count, nullptr);
#else
		return true;
#endif
	}

	bool seek(qint64 offset) override {
		return (fault != Fault::Seek) && QFile::seek(offset);
	}

protected:
	qint64 writeData(const char *data, qint64 length) override {
		switch (fault) {
		case Fault::WrongBytes: {
			auto changed = QByteArray(data, length);
			changed[0] = char(changed.at(0) ^ 1);
			return QFile::writeData(changed.constData(), changed.size());
		}
		case Fault::ShortWrite:
			return QFile::writeData(data, length / 2);
		case Fault::DiskFull:
			setErrorString(u"Injected disk full"_s);
			return -1;
		default: return QFile::writeData(data, length);
		}
	}
};

void TestRoundTrip(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"round-trip.bin"_s, 3 * kPart + 23);
	const auto first = QByteArray(kPart, 'a');
	const auto second = QByteArray(kPart, 'b');
	const auto third = QByteArray(kPart, 'c');
	const auto tail = QByteArray(23, 'd');
	{
		auto sink = Sink(job);
		Check(sink.open(false) == Result::Ok, "create staging");
		Check(!QFileInfo::exists(job.destination), "final path absent");
		Check(sink.write(2 * kPart, third) == Result::Ok, "out of order");
		Check(sink.write(2 * kPart, third) == Result::Ok, "duplicate");
		Check(sink.write(2 * kPart, first) == Result::InvalidPart, "conflicting duplicate");
		Check(sink.writtenSize() == kPart, "duplicate does not advance");
		Check(!sink.committed().count(true), "write is not a commit");
		Check(sink.write(0, first) == Result::Ok, "write first");
		Check(sink.write(3 * kPart, tail) == Result::Ok, "short final chunk");
		Check(sink.publish() == Result::Incomplete, "hole blocks publication");
		Check(sink.suspend() == Result::Ok, "force checkpoint on suspend");
		Check(sink.committed().count(true) == 3, "three committed chunks");
	}
	auto sink = Sink(job);
	Check(sink.open(true) == Result::Ok, "resume new object");
	auto missing = Storage::PersistentDownloadRequests();
	missing.reset(sink.committed());
	Check(!missing.empty() && missing.take() == kPart && missing.empty(),
		"request only the missing out-of-order offset");
	Check(sink.write(kPart, second) == Result::Ok, "write only missing chunk");
	Check(sink.publish() == Result::Ok, "publish complete file");
	Check(Sha256(Read(job.destination)) == Sha256(first + second + third + tail),
		"published bytes match expected SHA-256");
	Check(!QFileInfo::exists(sink.stagingPath()), "staging removed");
	Check(QFileInfo::exists(sink.checkpointPath()) == (kOwnedCleanup != Result::Ok),
		"published checkpoint follows platform cleanup policy");
}

void TestFaults(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"faults.bin"_s, 2 * kPart);
	auto fixture = std::make_unique<FaultFile>();
	const auto device = fixture.get();
	auto sink = Sink(job, std::move(fixture));
	const auto data = QByteArray(kPart, 'x');
	Check(sink.open(false) == Result::Ok, "create fault fixture");
	device->fault = FaultFile::Fault::Seek;
	Check(sink.write(0, data) == Result::SeekFailed, "failed seek");
	device->fault = FaultFile::Fault::ShortWrite;
	Check(sink.write(0, data) == Result::WriteFailed, "short write");
	device->fault = FaultFile::Fault::DiskFull;
	Check(sink.write(kPart, data) == Result::WriteFailed, "disk full");
	Check(sink.writtenSize() == 0 && !sink.committed().count(true), "failed writes are missing");
	device->fault = FaultFile::Fault::None;
	Check(sink.write(0, data) == Result::Ok, "retransmit short write");
	Check(sink.checkpoint() == Result::Ok, "commit first part");
	const auto oldCheckpoint = Read(sink.checkpointPath());
#ifdef Q_OS_WIN
	const auto name = QDir::toNativeSeparators(sink.checkpointPath()).toStdWString();
	const auto locked = CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(locked != INVALID_HANDLE_VALUE, "lock checkpoint replacement");
#endif
	Check(sink.write(kPart, data) == Result::Ok, "write second part");
#ifdef Q_OS_WIN
	Check(sink.checkpoint() == Result::CheckpointFailed, "replace checkpoint fails");
	Check(CloseHandle(locked), "unlock checkpoint");
	Check(sink.committed().count(true) == 1, "failed checkpoint stays uncommitted");
	Check(Read(sink.checkpointPath()) == oldCheckpoint, "old checkpoint survives");
#endif
	Check(sink.checkpoint() == Result::Ok, "retry checkpoint");
	Check(sink.cancel() == kOwnedCleanup, "cancel follows platform cleanup policy");
	Check(!QFileInfo::exists(job.destination), "cancel did not publish");
	const auto retained = (kOwnedCleanup != Result::Ok);
	Check(QFileInfo::exists(sink.stagingPath()) == retained
		&& QFileInfo::exists(sink.checkpointPath()) == retained, "check artifact retention");
}

void TestRecovery(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"corruption.bin"_s, 3 * kPart);
	auto sink = Sink(job);
	const auto data = QByteArray(kPart, 'f');
	Check(sink.open(false) == Result::Ok, "create integrity fixture");
	for (auto index = 0; index != 3; ++index) {
		Check(sink.write(qint64(index) * kPart, data) == Result::Ok, "write fixture part");
	}
	Check(sink.suspend() == Result::Ok, "checkpoint fixture");
	{
		auto file = QFile(sink.stagingPath());
		Check(file.open(QIODevice::ReadWrite), "reopen fixture");
		Check(file.seek(kPart) && file.write("z", 1) == 1, "corrupt part");
		Check(file.resize(2 * kPart + 16), "truncate part");
	}
	Check(sink.open(true) == Result::Ok, "recover surviving ranges");
	auto missing = Storage::PersistentDownloadRequests();
	missing.reset(sink.committed());
	Check(missing.take() == kPart && missing.take() == 2 * kPart && missing.empty(),
		"request only corrupt and truncated offsets");
	Check(sink.write(kPart, data) == Result::Ok, "repair corrupt part");
	Check(sink.write(2 * kPart, data) == Result::Ok, "repair truncated part");
	Check(sink.publish() == Result::Ok, "publish repaired bytes");
	Check(Sha256(Read(job.destination)) == Sha256(data + data + data), "repaired SHA-256");
}

void TestReplaced(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"replaced.bin"_s, kPart);
	auto sink = Sink(job);
	Check(sink.open(false) == Result::Ok && sink.suspend() == Result::Ok,
		"checkpoint empty staging");
	const auto moved = dir.filePath(u"other.bin"_s);
	Check(QFile::rename(sink.stagingPath(), moved), "move owned staging");
	Check(sink.open(true) == Result::Missing, "missing is not recreated");
	Check(!QFileInfo::exists(sink.stagingPath()), "staging still missing");
	Put(sink.stagingPath(), "foreign");
	Check(sink.open(true) == Result::Replaced, "reject replaced staging");
	Check(sink.cancel() == Result::Replaced, "leave foreign file untouched");
	Check(Read(sink.stagingPath()) == "foreign", "foreign contents unchanged");
}

void TestDestination(const QTemporaryDir &dir) {
	auto job = Job(dir, u"occupied.bin"_s, 1);
	auto sink = Sink(job);
	const auto original = QByteArray("original");
	Put(job.destination, original);
	Check(sink.open(false) == Result::Ok && sink.write(0, "x") == Result::Ok,
		"prepare finalization");
	Check(sink.publish() == Result::PublishFailed, "no automatic overwrite");
	Check(Read(job.destination) == original, "occupied destination stays intact");
	Check(sink.cancel() == kOwnedCleanup, "handle staging after collision");
	job.id = QUuid::createUuid();
	job.replace = true;
	auto replace = Sink(job);
	Check(replace.open(false) == Result::Ok && replace.write(0, "x") == Result::Ok,
		"prepare approved replacement");
	Check(Read(job.destination) == original, "keep prior file until complete");
	Check(replace.publish() == Result::PublishFailed && Read(job.destination) == original,
		"historical overwrite intent cannot replace an occupied path");
	Check(QFile::rename(job.destination, dir.filePath(u"saved-original.bin"_s)),
		"user moves the prior destination");
	Check(replace.publish() == Result::Ok && Read(job.destination) == "x"
		&& replace.matchesPublished(replace.identity()),
		"retry publishes committed bytes at the freed name");
}

void TestDestinationReplaced(const QTemporaryDir &dir) {
	auto job = Job(dir, u"destination-replaced.bin"_s, 1);
	job.replace = true;
	Put(job.destination, "initial output");
	auto sink = Sink(job);
	Check(sink.open(false) == Result::Ok && sink.write(0, "x") == Result::Ok
		&& sink.suspend() == Result::Ok, "checkpoint approved overwrite");
	Check(QFile::rename(job.destination, dir.filePath(u"other-output.bin"_s)),
		"move approved destination");
	Put(job.destination, "foreign output");
	auto resumed = Sink(job);
	Check(resumed.open(true) == Result::Ok, "restore overwrite identity");
	Check(resumed.publish() == Result::PublishFailed, "reject changed destination");
	Check(Read(job.destination) == "foreign output", "leave changed destination intact");
	Check(resumed.cancel() == kOwnedCleanup, "handle staging after rejected overwrite");
}

constexpr auto kAbruptExitCode = 37;

#ifdef Q_OS_WIN
QString CollisionCheckpointPath;

bool OccupyCheckpointDuringFlush(QFileDevice &file) {
	if (!CollisionCheckpointPath.isEmpty()) {
		auto sentinel = QFile(CollisionCheckpointPath);
		Check(sentinel.open(QIODevice::WriteOnly | QIODevice::NewOnly)
			&& sentinel.write("unrelated", 9) == 9 && sentinel.flush(),
			"create a foreign entry in the checkpoint publication gap");
	}
	return Storage::FlushPersistentDownloadFile(file);
}

bool ExitDuringCheckpointFlush(QFileDevice &) {
	std::_Exit(kAbruptExitCode);
}

void ExitAtCheckpointReplacement(const QUuid &id, const QString &path) {
	auto sink = Sink({ id, path, 2 * kPart, false, QByteArray(32, 'k') }, std::make_unique<QFile>(),
		Storage::FlushPersistentDownloadFile, ExitDuringCheckpointFlush);
	Check(sink.open(true) == Result::Ok && sink.committedSize() == kPart,
		"child loads authenticated checkpoint before abrupt exit");
	Check(sink.write(kPart, QByteArray(kPart, 'b')) == Result::Ok,
		"child writes second part before abrupt exit");
	Check(sink.checkpoint() == Result::Ok, "checkpoint flush should have exited");
}

void TestCheckpointReplacement(const QTemporaryDir &dir) {
	const auto data = QByteArray(kPart, 'x');
	auto job = Job(dir, u"checkpoint-collision.bin"_s, 2 * kPart);
	job.checkpointKey = QByteArray(32, 'k');
	auto identity = QByteArray();
	auto checkpoint = QString();
	auto backup = QString();
	auto oldRecord = QByteArray();
	{
		auto sink = Sink(job, std::make_unique<QFile>(),
			Storage::FlushPersistentDownloadFile, OccupyCheckpointDuringFlush);
		checkpoint = sink.checkpointPath();
		backup = Storage::PreviousDownloadCheckpointPath(checkpoint);
		CollisionCheckpointPath = checkpoint;
		Check(sink.open(false) == Result::CheckpointFailed && Read(checkpoint) == "unrelated"
			&& !QFileInfo::exists(sink.stagingPath()), "first checkpoint never overwrites a newcomer");
		CollisionCheckpointPath.clear();
		Check(QFile::remove(checkpoint), "clear the first test collision");
		Check(sink.open(false) == Result::Ok, "publish first checkpoint after collision");
		Check(sink.write(0, data) == Result::Ok, "write the first test part");
		Check(sink.checkpoint() == Result::Ok, "publish the first authenticated part");
		identity = sink.identity();
		oldRecord = Read(checkpoint);
		Put(backup, "unrelated backup");
		Check(sink.write(kPart, data) == Result::Ok && sink.checkpoint() == Result::CheckpointFailed
			&& Read(checkpoint) == oldRecord && Read(backup) == "unrelated backup",
			"foreign backup blocks checkpoint retirement and survives");
		Check(QFile::remove(backup), "clear the test-owned backup collision");
		CollisionCheckpointPath = checkpoint;
		Check(sink.checkpoint() == Result::CheckpointFailed
			&& sink.committedSize() == kPart && Read(checkpoint) == "unrelated"
			&& Read(backup) == oldRecord, "replacement and rollback leave the newcomer and old proof intact");
		CollisionCheckpointPath.clear();
	}
	Check(Sink(job).open(true, identity) == Result::InvalidCheckpoint && Read(backup) == oldRecord,
		"foreign primary blocks automatic recovery without consuming the backup");
	Check(QFile::remove(checkpoint) && QFile::rename(backup, checkpoint),
		"remove test-owned foreign entry and restore the old primary for the crash fixture");
	auto child = QProcess();
	child.start(QCoreApplication::applicationFilePath(), {
		u"--checkpoint-replacement-exit"_s, job.id.toString(), job.destination,
	});
	Check(child.waitForFinished() && child.exitCode() == kAbruptExitCode
		&& !QFileInfo::exists(checkpoint) && Read(backup) == oldRecord,
		"process exit during checkpoint publication preserves old proof");
	auto recovered = Sink(job);
	Check(recovered.open(true, identity) == Result::Ok && recovered.committedSize() == kPart
		&& recovered.write(kPart, data) == Result::Ok && recovered.publish() == Result::Ok
		&& Read(job.destination) == data + data && Storage::PersistentDownloadCheckpointsMissing(checkpoint),
		"recover authenticated bytes, request the missing part and publish the correct final data");
}
#endif

void WriteAndExit(const QString &id, const QString &path) {
	auto sink = Sink({ QUuid(id), path, 2 * kPart });
	const auto data = QByteArray(kPart, 'k');
	Check(sink.open(false) == Result::Ok && sink.write(0, data) == Result::Ok
		&& sink.checkpoint() == Result::Ok, "persist one chunk in subprocess");
	Check(sink.write(kPart, data) == Result::Ok, "write without checkpoint");
	std::_Exit(kAbruptExitCode);
}

void TestAbruptExit(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"interrupted.bin"_s, 2 * kPart);
	auto child = QProcess();
	child.start(QCoreApplication::applicationFilePath(), {
		u"--write-and-exit"_s,
		job.id.toString(),
		job.destination,
	});
	Check(child.waitForFinished() && child.exitCode() == kAbruptExitCode,
		"subprocess exited without unwinding");
	auto sink = Sink(job);
	Check(sink.open(true) == Result::Ok, "recover after process exit");
	auto missing = Storage::PersistentDownloadRequests();
	missing.reset(sink.committed());
	Check(sink.writtenSize() == kPart && missing.take() == kPart && missing.empty(),
		"only persisted checkpoint survives process exit");
	Check(sink.cancel() == kOwnedCleanup, "handle interrupted job cleanup");
}

void ExitAtPublication(const QUuid &id, const QString &path, bool published) {
	auto sink = Sink({ id, path, 3, false, QByteArray(32, 'q') });
	Check(sink.open(false) == Result::Ok && sink.write(0, "end") == Result::Ok
		&& sink.preparePublish() == Result::Ok, "child reaches durable publication boundary");
	if (published) {
		Check(sink.publish(true) == Result::Ok, "child commits destination");
	}
	std::_Exit(kAbruptExitCode);
}

void TestPublicationExit(const QTemporaryDir &dir) {
	for (const auto after : { false, true }) {
		auto job = Job(dir, after ? u"after.bin"_s : u"before.bin"_s, 3);
		job.checkpointKey = QByteArray(32, 'q');
		auto child = QProcess();
		child.start(QCoreApplication::applicationFilePath(), { u"--publication-exit"_s,
			job.id.toString(), job.destination, after ? u"after"_s : u"before"_s });
		Check(child.waitForFinished() && child.exitCode() == kAbruptExitCode,
			"publication child terminated without destructors");
		auto recovered = Sink(job);
		const auto identity = Storage::PersistentDownloadAliasIdentity(
			after ? job.destination : recovered.stagingPath());
		Check(!identity.isEmpty(), "recover fixture identity");
		if (!after) {
			Check(recovered.inspectPublished(identity) == Result::Missing
				&& recovered.open(true, identity) == Result::Ok && recovered.committedSize() == 3
				&& recovered.publish(true) == Result::Ok, "finish interrupted rename");
		}
		auto final = Sink(job);
		Check(final.inspectPublished(identity) == Result::Ok
			&& final.purge(identity) == kOwnedCleanup && Read(job.destination) == "end",
			"reconcile published file across process exit");
	}
}

void TestInvalidCheckpoint(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"invalid-checkpoint.bin"_s, 1);
	auto sink = Sink(job);
	Check(sink.open(false) == Result::Ok && sink.write(0, "k") == Result::Ok
		&& sink.suspend() == Result::Ok, "prepare invalid checkpoint fixture");
	Put(sink.checkpointPath(), "incomplete checkpoint");
	auto reopened = Sink(job);
	Check(reopened.open(true) == Result::InvalidCheckpoint, "malformed checkpoint refused");
	Check(Read(sink.stagingPath()) == "k", "refused checkpoint leaves bytes intact");
	Check(sink.open(true) == Result::InvalidCheckpoint, "malformed checkpoint remains visible");
}

void TestFinalReadback(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"readback.bin"_s, kPart + 3);
	auto fixture = std::make_unique<FaultFile>();
	const auto device = fixture.get();
	auto sink = Sink(job, std::move(fixture));
	Check(sink.open(false) == Result::Ok, "open verification fixture");
	const auto good = QByteArray(kPart, 'a');
	Check(sink.write(0, good) == Result::Ok, "valid prefix");
	device->fault = FaultFile::Fault::WrongBytes;
	Check(sink.write(kPart, "end") == Result::Ok, "storage reported full write");
	Check(sink.publish() == Result::Incomplete && !QFileInfo::exists(job.destination),
		"successful write with wrong bytes cannot publish");
	Check(sink.suspend() == Result::Ok, "suspend faulty writer");
	const auto stop = std::atomic<bool>(true);
	auto recovered = Sink(job);
	Check(recovered.open(true, sink.identity(), false, false, &stop) == Result::TransferFailed,
		"retirement interrupts verification without touching durable state");
	Check(recovered.open(true, sink.identity()) == Result::Ok
		&& recovered.committedSize() == kPart && !recovered.committed().testBit(1),
		"retry retains only the correct chunk");
	Check(recovered.write(kPart, "end") == Result::Ok
		&& recovered.publish(true, &stop) != Result::Ok && !QFileInfo::exists(job.destination),
		"stopped publication preserves staging");
	Check(recovered.publish() == Result::Ok && Sha256(Read(job.destination)) == Sha256(good + "end"),
		"readback recovery matches original content");
}

void TestAuthenticatedCheckpoint(const QTemporaryDir &dir) {
	auto job = Job(dir, u"authenticated.bin"_s, kPart + 3);
	job.checkpointKey = QByteArray(32, 'a');
	auto sink = Sink(job);
	Check(sink.open(false) == Result::Ok && sink.write(0, QByteArray(kPart, 'h')) == Result::Ok
		&& sink.suspend() == Result::Ok, "write authenticated checkpoint");
	const auto record = Read(sink.checkpointPath());
	Check(!record.contains(job.checkpointKey) && record.at(7) == char(2),
		"v2 sidecar carries no authentication key");
	auto wrong = job;
	wrong.checkpointKey = QByteArray(32, 'b');
	Check(Sink(wrong).open(true, sink.identity()) == Result::InvalidCheckpoint,
		"another registry key cannot resume this job");
	wrong.checkpointKey.clear();
	Check(Sink(wrong).open(true, sink.identity()) == Result::InvalidCheckpoint,
		"legacy policy cannot read authenticated records");
	auto metadata = Sink(job);
	Check(metadata.inspectForResume(sink.identity()) == Result::Ok && metadata.committedSize() == 0,
		"startup metadata inspection grants no verified chunks");
	auto body = record.chopped(32);
	body[7] = char(1);
	Put(sink.checkpointPath(), body + Sha256(body));
	Check(Sink(job).open(true, sink.identity()) == Result::InvalidCheckpoint,
		"registry-owned policy rejects downgrade to a public checksum");
	Put(sink.checkpointPath(), record);
	auto valid = Sink(job);
	Check(valid.open(true, sink.identity()) == Result::Ok && valid.committedSize() == kPart,
		"original authenticated record restores the verified prefix");
	Check(valid.write(kPart, "end") == Result::Ok && valid.publish() == Result::Ok,
		"authenticated publication succeeds");
}

void TestOwnership(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"ownership.bin"_s, 2);
	auto sink = Sink(job);
	Check(sink.open(false) == Result::Ok, "create owned fixture");
	auto other = Sink(job);
	Check(other.open(true, sink.identity()) != Result::Ok, "one staging writer at a time");
#ifdef Q_OS_WIN
	auto writer = QFile(sink.stagingPath());
	Check(!writer.open(QIODevice::ReadWrite | QIODevice::ExistingOnly),
		"active Windows handle excludes another writer");
#endif
	Check(sink.write(0, "ok") == Result::Ok, "write verified data");
	Check(QFile::rename(sink.checkpointPath(), dir.filePath(u"saved-checkpoint"_s)),
		"move checkpoint before replacement");
	Put(sink.checkpointPath(), "foreign checkpoint");
	Check(sink.checkpoint() == Result::CheckpointFailed && sink.committedSize() == 0,
		"ambiguous checkpoint cannot be overwritten");
	Check(sink.cancel() == Result::RemoveFailed && Read(sink.checkpointPath()) == "foreign checkpoint",
		"terminal cleanup leaves foreign sidecar intact");

	const auto linkJob = Job(dir, u"linked.bin"_s, 1);
	auto linked = Sink(linkJob);
	Check(linked.open(false) == Result::Ok && linked.write(0, "x") == Result::Ok
		&& linked.suspend() == Result::Ok, "create paused link fixture");
	const auto alias = dir.filePath(u"other-name.bin"_s);
#ifdef Q_OS_WIN
	Check(CreateHardLinkW(QDir::toNativeSeparators(alias).toStdWString().c_str(),
		QDir::toNativeSeparators(linked.stagingPath()).toStdWString().c_str(), nullptr),
		"create NTFS hard-link fixture");
#else
	Check(::link(QFile::encodeName(linked.stagingPath()).constData(),
		QFile::encodeName(alias).constData()) == 0, "create hard-link fixture");
#endif
	Check(Storage::PersistentDownloadAliasIdentity(alias) == linked.identity(),
		"destination guard recognizes an alternate name");
	Check(linked.open(true, linked.identity()) == Result::Replaced
		&& linked.purge(linked.identity()) == Result::Replaced && Read(alias) == "x",
		"refuse multiply linked stage for recovery and deletion");
	Check(QFile::remove(alias) && linked.purge(linked.identity()) == kOwnedCleanup,
		"cleanup succeeds once the alias is removed");
}

void TestLinkedDirectory(const QTemporaryDir &dir) {
	const auto target = dir.filePath(u"link-target"_s);
	const auto link = dir.filePath(u"linked-directory"_s);
	Check(QDir().mkdir(target), "create link target directory");
#ifdef Q_OS_WIN
	const auto directoryLink = QDir::toNativeSeparators(link).toStdWString();
	const auto actualDirectory = QDir::toNativeSeparators(target).toStdWString();
	if (!CreateSymbolicLinkW(directoryLink.c_str(), actualDirectory.c_str(),
			SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
		const auto error = GetLastError();
		if (error == ERROR_PRIVILEGE_NOT_HELD || error == ERROR_INVALID_PARAMETER) {
			++FixturesSkipped;
			std::fprintf(stderr, "Skipping directory symlink fixture, Windows error %lu\n", error);
			return;
		}
		Check(false, "create directory symlink on test volume");
	}
#else
	Check(::symlink(QFile::encodeName(target).constData(), QFile::encodeName(link).constData()) == 0,
		"create directory symlink on test volume");
#endif
	const auto job = Job(dir, u"linked-directory/denied.bin"_s, 1);
	auto sink = Sink(job);
	Check(!Storage::SafePersistentDownloadPath(job.destination) && sink.open(false) == Result::Replaced,
		"linked ancestor prevents stage creation");
	Check(QDir(target).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot),
		"linked target remains untouched");
#ifdef Q_OS_WIN
	Check(RemoveDirectoryW(directoryLink.c_str()), "remove fixture link");
#else
	Check(::unlink(QFile::encodeName(link).constData()) == 0, "remove fixture link");
#endif
}

void TestShuffledTransfer(const QTemporaryDir &dir) {
	constexpr auto count = 73;
	const auto job = Job(dir, u"shuffled.bin"_s, (count - 1) * qint64(kPart) + 11);
	auto order = std::array<int, count>();
	std::iota(order.begin(), order.end(), 0);
	auto generator = std::mt19937(373);
	std::shuffle(order.begin(), order.end(), generator);
	auto sink = Sink(job);
	Check(sink.open(false) == Result::Ok, "shuffled stage");
	auto expected = QCryptographicHash(QCryptographicHash::Sha256);
	for (auto i = 0; i < count; ++i) {
		expected.addData(QByteArray(i + 1 == count ? 11 : kPart, char(i)));
	}
	for (const auto i : order) {
		const auto part = QByteArray(i + 1 == count ? 11 : kPart, char(i));
		Check(sink.write(qint64(i) * kPart, part) == Result::Ok
			&& sink.write(qint64(i) * kPart, part) == Result::Ok, "out-of-order duplicate");
	}
	Check(sink.publish() == Result::Ok && Sha256(Read(job.destination)) == expected.result(),
		"shuffled output matches sequential SHA-256");
}

void TestLargeOffset(const QTemporaryDir &dir) {
	const auto offset = qint64(1) << 31;
	const auto job = Job(dir, u"large.bin"_s, offset + 7);
	auto fixture = std::make_unique<FaultFile>();
	const auto device = fixture.get();
	auto sink = Sink(job, std::move(fixture));
	Check(sink.open(false) == Result::Ok, "create 64-bit fixture");
	if (!device->makeSparse()) {
		qFatal("Sparse file support is required for the 64-bit offset test");
	}
	Check(sink.write(offset, "lastend") == Result::Ok, "write beyond signed boundary");
	Check(sink.suspend() == Result::Ok && sink.open(true) == Result::Ok,
		"durable 64-bit offset");
	Check(sink.writtenSize() == 7 && sink.committed().testBit(offset / kPart)
		&& sink.committed().count(true) == 1, "no false coverage across large hole");
	Check(sink.cancel() == kOwnedCleanup, "handle large staging cleanup");
}

void TestRequestGeneration() {
	auto requests = Storage::PersistentDownloadRequests();
	auto committed = QBitArray(3);
	requests.reset(committed);
	const auto old = requests.generation();
	Check(requests.take() == 0 && requests.take() == kPart
		&& requests.outstanding() == 2, "two in-flight writes");
	Check(requests.written(old), "complete first write");
	committed.setBit(0);
	requests.invalidate();
	Check(!requests.written(old), "ignore suspended acknowledgement");
	requests.reset(committed);
	const auto current = requests.generation();
	Check(requests.take() == kPart && requests.outstanding() == 1,
		"resume dropped in-flight chunk");
	Check(!requests.written(old) && requests.outstanding() == 1,
		"late write cannot consume resumed request");
	Check(requests.written(current) && requests.take() == 2 * kPart,
		"continue after current acknowledgement");
	requests.invalidate();
	Check(!requests.written(current) && !requests.outstanding(),
		"ignore late write after cancellation");
}

void TestBatching(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"batch.bin"_s, 65 * qint64(kPart));
	auto sink = Sink(job);
	const auto data = QByteArray(kPart, 'z');
	Check(sink.open(false) == Result::Ok, "create batch fixture");
	for (auto index = 0; index != 63; ++index) {
		Check(sink.write(qint64(index) * kPart, data) == Result::Ok, "fill below threshold");
	}
	Check(!sink.committed().count(true), "under threshold stays uncommitted");
	Check(sink.write(63 * qint64(kPart), data) == Result::Ok, "cross threshold");
	Check(sink.committed().count(true) == 64, "threshold checkpoint saved 8 MiB");
	Check(sink.cancel() == kOwnedCleanup, "handle batch fixture cleanup");
}

void TestRegistry(const QTemporaryDir &dir) {
	using State = Storage::PendingDownloadState;
	const auto owner = quint64(100123);
	const auto testOwner = owner | 0x0100'0000'0000'0000ULL;
	const auto job = Storage::PendingDownload{
		.file = Job(dir, u"registry.bin"_s, (qint64(1) << 31) + 7),
		.stagingIdentity = QByteArray(24, 'i'),
		.peer = 200,
		.message = 42,
		.channelAccess = 77,
		.document = 300,
		.displayName = u"test document"_s,
		.started = 1000,
		.updated = 2000,
		.state = State::Paused,
	};
	auto keyed = job;
	keyed.file.id = QUuid::createUuid();
	keyed.file.checkpointKey = QByteArray(32, 'k');
	const auto mixed = Storage::SerializePendingDownloads(owner, { job, keyed });
	const auto loaded = Storage::ParsePendingDownloads(owner, mixed);
	Check(loaded && !loaded->queueFormat && loaded->jobs.size() == 2
		&& loaded->jobs.front().file.checkpointKey.isEmpty()
		&& loaded->jobs.back().file.checkpointKey == keyed.file.checkpointKey
		&& Storage::SerializePendingDownloads(owner, loaded->jobs) == mixed,
		"legacy and authenticated jobs share an encrypted registry payload");
	Check(!Storage::ParsePendingDownloads(owner + 1, mixed)
		&& !Storage::ParsePendingDownloads(owner, mixed.chopped(1)), "keyed registry bounds and account");
	const auto data = Storage::SerializePendingDownloads(owner, { job });
	for (auto i = qsizetype(0); i < data.size(); ++i) {
		Check(!Storage::ParsePendingDownloads(owner, data.first(i)), "reject every incomplete registry");
	}
	auto duplicate = data;
	duplicate[19] = char(2);
	duplicate.append(data.sliced(20));
	Check(!Storage::ParsePendingDownloads(owner, duplicate), "reject duplicate identity on input");
	const auto read = Storage::ParsePendingDownloads(owner, data);
	Check(read && !read->queueFormat && read->jobs.size() == 1, "load one registry entry");
	Check(Storage::SerializePendingDownloads(owner, read->jobs) == data,
		"registry complete round trip");
	Check(!Storage::ParsePendingDownloads(owner + 1, data), "reject different account");
	Check(!Storage::ParsePendingDownloads(testOwner, data), "reject different network");
	Check(!Storage::ParsePendingDownloads(owner, data.chopped(1)), "reject truncated registry");
	Check(!Storage::ParsePendingDownloads(owner, data + 'x'), "reject trailing data");
	auto unsupported = data;
	unsupported[7] = char(99);
	Check(!Storage::ParsePendingDownloads(owner, unsupported), "reject unsupported registry version");
	auto corrupt = data;
	corrupt[0] = char(0);
	Check(!Storage::ParsePendingDownloads(owner, corrupt), "reject corrupted registry header");
	auto oversized = data;
	auto stream = QDataStream(&oversized, QIODevice::ReadWrite);
	Check(stream.device()->seek(36), "seek to version 1 destination length");
	stream << quint32(0x40000000);
	Check(!Storage::ParsePendingDownloads(owner, oversized), "reject oversized field before allocation");
	Check(Storage::SerializePendingDownloads(owner, { job, job }).isEmpty(), "reject duplicate job ID");
	Check(!Storage::PendingDownloadTransition(State::Initializing, State::Finalizing)
		&& Storage::PendingDownloadTransition(State::Initializing, State::Downloading)
		&& Storage::PendingDownloadTransition(State::Downloading, State::Paused)
		&& Storage::PendingDownloadTransition(State::Downloading, State::Interrupted)
		&& Storage::PendingDownloadTransition(State::Paused, State::Downloading)
		&& Storage::PendingDownloadTransition(State::Interrupted, State::Retryable)
		&& Storage::PendingDownloadTransition(State::Retryable, State::Unavailable)
		&& !Storage::PendingDownloadTransition(State::Unavailable, State::Downloading)
		&& Storage::PendingDownloadTransition(State::Unavailable, State::Cancelling)
		&& !Storage::PendingDownloadTransition(State::Cancelling, State::Downloading),
		"allow recovery edges and reject terminal resurrection");

	const auto path = dir.filePath(u"registry/atomic.bin"_s);
	auto lock = Storage::LockPendingDownloadRegistry(path);
	Check(bool(lock) && !Storage::LockPendingDownloadRegistry(path), "one registry owner");
	lock.reset();
	Check(bool(Storage::LockPendingDownloadRegistry(path)), "registry reusable after owner exits");
	Check(!Storage::ValidPersistentDownloadPath(u"relative.bin"_s)
		&& !Storage::ValidPersistentDownloadPath(dir.path() + u"/../other.bin"_s),
		"reject relative and unnormalized paths");
#ifdef Q_OS_WIN
	for (const auto path : { u"C:/sample.bin:stream", u"C:/COM1.txt", u"C:/name. ",
			u"//?/C:/sample.bin", u"//./device", u"C:/NUL/archive.bin" }) {
		Check(!Storage::ValidPersistentDownloadPath(QString::fromUtf16(path)), "reject ambiguous name");
	}
#endif
	const auto oldPayload = QByteArray("first opaque test payload");
	const auto newPayload = QByteArray("new opaque test payload");
	Check(Storage::ReplacePendingDownloadRegistry(path, oldPayload), "create checked registry");
	Check(!Storage::ReplacePendingDownloadRegistry(path, QByteArray()), "reject invalid replacement");
#ifdef Q_OS_WIN
	const auto name = QDir::toNativeSeparators(path).toStdWString();
	const auto locked = CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(locked != INVALID_HANDLE_VALUE, "lock previous registry");
	Check(!Storage::ReplacePendingDownloadRegistry(path, newPayload), "atomic replacement fails");
	Check(CloseHandle(locked), "unlock previous registry");
#endif
	Check(Read(path) == oldPayload, "previous registry still valid");
	Check(Storage::ReplacePendingDownloadRegistry(path, newPayload)
		&& Read(path) == newPayload, "replacement succeeds after retry");
}

Storage::PendingDownload QueueFixture(const QTemporaryDir &dir, int index) {
	return {
		.file = Job(dir, u"queue-%1.bin"_s.arg(index), 2 * kPart),
		.peer = 444,
		.message = index,
		.document = quint64(index),
		.displayName = u"queue fixture"_s,
		.started = index,
		.updated = index,
	};
}

void TestQueueRegistry(const QTemporaryDir &dir) {
	using State = Storage::PendingDownloadState;
	using Disposition = Storage::DownloadQueueDisposition;
	using Priority = Storage::DownloadQueuePriority;
	const auto owner = quint64(9182);
	auto legacy = Storage::PendingDownloadList();
	for (auto value = int(State::Initializing); value <= int(State::Cancelling); ++value) {
		auto job = QueueFixture(dir, value);
		job.state = State(value);
		if (job.state != State::Initializing) {
			job.stagingIdentity = QByteArray(24, 'i');
		}
		legacy.push_back(std::move(job));
	}
	legacy[1].started = legacy[2].started;
	legacy[1].file.id = QUuid(u"{00000000-0000-0000-0000-000000000002}"_s);
	legacy[2].file.id = QUuid(u"{00000000-0000-0000-0000-000000000001}"_s);
	std::reverse(begin(legacy), end(legacy));
	for (auto version = 1; version <= 3; ++version) {
		if (version >= 2) {
			legacy.front().file.checkpointKey = QByteArray(32, 'k');
		}
		if (version >= 3) {
			legacy.front().backupPeer = 321;
			legacy.front().backupMessage = 123;
			legacy.front().backupChannelAccess = 789;
		}
		const auto payload = Storage::SerializePendingDownloads(owner, legacy);
		const auto parsed = Storage::ParsePendingDownloads(owner, payload);
		Check(payload.size() > 7 && payload.at(7) == version && parsed
			&& !parsed->queueFormat && parsed->jobs.size() == legacy.size(),
			"read legacy versions with mixed lifecycle states");
		Check(Storage::SerializePendingDownloads(owner, parsed->jobs) == payload,
			"legacy records need no rewrite or implicit queue metadata");
		const auto ordered = Storage::OrderedPendingDownloads(parsed->jobs);
		Check(ordered[0]->state == State::Initializing && ordered[1]->state == State::Paused
			&& ordered[2]->state == State::Downloading
			&& Storage::PendingDownloadManuallyPaused(*ordered[1])
			&& !Storage::PendingDownloadQueueEligible(*ordered[2]), "legacy start and UUID order");
	}

	auto first = QueueFixture(dir, 101);
	first.file.checkpointKey = QByteArray(32, 'a');
	first.backupPeer = 102;
	first.backupMessage = 103;
	first.backupChannelAccess = 104;
	first.queue = Storage::PendingDownloadQueue{
		.order = 3,
		.priority = Priority::High,
		.disposition = Disposition::Held,
		.bytesPerSecond = Storage::kMinDownloadQueueRate,
		.deferred = true,
	};
	auto second = QueueFixture(dir, 102);
	second.state = State::Paused;
	second.stagingIdentity = QByteArray(24, 's');
	second.queue = Storage::PendingDownloadQueue{
		.order = 1,
		.priority = Priority::Low,
		.disposition = Disposition::Paused,
	};
	auto jobs = legacy;
	jobs.push_back(first);
	jobs.push_back(second);
	const auto payload = Storage::SerializePendingDownloads(owner, jobs);
	const auto parsed = Storage::ParsePendingDownloads(owner, payload);
	Check(parsed && parsed->queueFormat && payload.at(7) == 4 && parsed->jobs.size() == jobs.size()
		&& Storage::SerializePendingDownloads(owner, parsed->jobs, parsed->queueFormat) == payload,
		"V4 round trip with legacy records and sparse ranks");
	const auto &held = parsed->jobs[legacy.size()];
	const auto &paused = parsed->jobs.back();
	Check(held.file.id == first.file.id && held.file.checkpointKey == first.file.checkpointKey
		&& held.backupPeer == first.backupPeer && held.backupMessage == first.backupMessage
		&& held.backupChannelAccess == first.backupChannelAccess
		&& held.file.destination == first.file.destination && held.document == first.document
		&& held.queue->priority == Priority::High && held.queue->order == 3
		&& held.queue->bytesPerSecond == Storage::kMinDownloadQueueRate
		&& held.queue->disposition == Disposition::Held && held.queue->deferred
		&& !Storage::PendingDownloadNeedsInspection(held)
		&& !Storage::PendingDownloadQueueEligible(held), "restore deferred hold with key and backup");
	Check(paused.stagingIdentity == second.stagingIdentity && paused.queue->priority == Priority::Low
		&& paused.queue->bytesPerSecond == 0 && Storage::PendingDownloadManuallyPaused(paused)
		&& !Storage::PendingDownloadQueueEligible(paused)
		&& Storage::PendingDownloadNeedsInspection(paused), "restore manual pause and unlimited rate");
	Check(!Storage::ParsePendingDownloads(owner + 1, payload)
		&& !Storage::ParsePendingDownloads(owner, payload + 'x')
		&& !Storage::ParsePendingDownloads(owner, QByteArray(Storage::kPendingDownloadRegistrySize + 1, 'x')),
		"V4 owner and registry byte limits");

	constexpr auto kEntryBytes = 16 + 4 + 1 + 1 + 1 + 8;
	const auto entry = payload.size() - 2 * kEntryBytes;
	const auto corrupted = [&](qsizetype offset, auto value, const char *message) {
		auto invalid = payload;
		auto stream = QDataStream(&invalid, QIODevice::ReadWrite);
		stream.setVersion(QDataStream::Qt_5_1);
		Check(stream.device()->seek(offset), "seek V4 test field");
		stream << value;
		Check(!Storage::ParsePendingDownloads(owner, invalid), message);
	};
	corrupted(4, quint32(5), "future version rejected");
	corrupted(4, quint32(3), "legacy layout rejects V4 appendix");
	corrupted(16, quint32(65), "reject oversized inventory");
	corrupted(entry - 4, quint32(65), "reject oversized queue metadata count");
	corrupted(entry, QUuid::createUuid(), "metadata must refer to a registry job");
	corrupted(entry + kEntryBytes, first.file.id, "reject duplicate queue entry UUID");
	corrupted(entry + 16, quint32(0), "reject rank zero");
	corrupted(entry + 16, quint32(65), "reject rank outside inventory");
	corrupted(entry + kEntryBytes + 16, quint32(3), "reject duplicate rank across bands");
	corrupted(entry + 20, quint8(4), "reject unknown priority");
	corrupted(entry + 21, quint8(0), "reject unknown disposition");
	corrupted(entry + 22, quint8(2), "reject unknown flags");
	corrupted(entry + 23, qint64(-1), "reject negative limit");
	corrupted(entry + 23, Storage::kMinDownloadQueueRate - 1, "reject too-small limit");
	corrupted(entry + 23, Storage::kMaxDownloadQueueRate + 1, "reject too-large limit");
	corrupted(entry + 23, std::numeric_limits<quint64>::max(), "reject overflowed limit");
	corrupted(entry + kEntryBytes + 21, quint8(Disposition::Ready), "paused lifecycle requires pause intent");
	corrupted(entry + kEntryBytes + 22, quint8(1), "deferred job cannot own stages");
	for (auto size = entry - 4; size < payload.size(); ++size) {
		Check(!Storage::ParsePendingDownloads(owner, payload.first(size)), "reject every truncated V4 appendix");
	}
}

void TestQueueOperations(const QTemporaryDir &dir) {
	using State = Storage::PendingDownloadState;
	using Disposition = Storage::DownloadQueueDisposition;
	using Priority = Storage::DownloadQueuePriority;
	using QueueResult = Storage::DownloadQueueResult;
	const auto owner = quint64(333);
	const auto make = [&](int index) {
		auto job = QueueFixture(dir, index);
		job.queue = Storage::PendingDownloadQueue{ .deferred = true };
		return job;
	};
	auto jobs = Storage::PendingDownloadList();
	const auto first = make(111);
	const auto second = make(112);
	const auto third = make(113);
	Check(Storage::AppendPendingDownloadQueue(jobs, { first }) == QueueResult::Applied
		&& Storage::AppendPendingDownloadQueue(jobs, { second, third }) == QueueResult::Applied
		&& jobs.size() == 3 && jobs[0].queue->order == 1 && jobs[2].queue->order == 3
		&& Storage::PendingDownloadQueueEligible(jobs[0]), "single and bulk queue append");
	const auto before = Storage::SerializePendingDownloads(owner, jobs);
	auto collision = make(114);
	collision.file.destination = first.file.destination;
	Check(Storage::AppendPendingDownloadQueue(jobs, { make(115), collision }) == QueueResult::Conflict
		&& Storage::AppendPendingDownloadQueue(jobs, { second }) == QueueResult::Conflict
		&& Storage::SerializePendingDownloads(owner, jobs) == before,
		"duplicate or destination collision rolls back entire bulk mutation");
	auto duplicate = make(116);
	duplicate.document = first.document;
	Check(Storage::AppendPendingDownloadQueue(jobs, { duplicate }) == QueueResult::Conflict,
		"reject duplicate document from another source");
	duplicate.document = 117;
	duplicate.message = first.message;
	Check(Storage::AppendPendingDownloadQueue(jobs, { duplicate }) == QueueResult::Conflict,
		"reject duplicate source across quality variants");
	Check(!Storage::ReorderPendingDownloadQueue(jobs, Priority::Normal,
		{ second.file.id, second.file.id, first.file.id })
		&& Storage::SerializePendingDownloads(owner, jobs) == before,
		"ambiguous reorder leaves snapshot intact");
	Check(Storage::ReorderPendingDownloadQueue(jobs, Priority::Normal,
		{ third.file.id, second.file.id, first.file.id }), "reorder a full priority band");
	jobs[1].queue->priority = Priority::High;
	auto ordered = Storage::OrderedPendingDownloads(jobs);
	Check(ordered[0]->file.id == second.file.id && ordered[1]->file.id == third.file.id
		&& ordered[2]->file.id == first.file.id, "priority order keeps relative order within a band");
	auto &held = jobs[0];
	Check(Storage::SetPendingDownloadDisposition(held, Disposition::Held)
		&& !Storage::PendingDownloadQueueEligible(held)
		&& Storage::SetPendingDownloadDisposition(held, Disposition::Ready)
		&& Storage::PendingDownloadQueueEligible(held)
		&& Storage::SetPendingDownloadDisposition(held, Disposition::Paused)
		&& Storage::PendingDownloadManuallyPaused(held)
		&& !Storage::PendingDownloadQueueEligible(held), "hold, release and explicit pause are distinct");
	held.state = State::Cancelling;
	Check(!Storage::PendingDownloadQueueEligible(held) && Storage::PendingDownloadNeedsInspection(held)
		&& !Storage::SetPendingDownloadDisposition(held, Disposition::Ready),
		"cancelled deferred job must reconcile without becoming runnable");
	auto cancelled = Sink(held.file);
	Check(cancelled.purge({}) == Result::Ok && !QFileInfo::exists(cancelled.stagingPath()),
		"cancel deferred job with no artifacts");
	Put(cancelled.stagingPath(), QByteArray("foreign"));
	Check(cancelled.purge({}) == Result::Replaced && Read(cancelled.stagingPath()) == "foreign",
		"refuse to delete unknown artifact for deferred job");
	auto full = Storage::PendingDownloadList();
	for (auto i = 1; i <= Storage::kLegacyPendingDownloadLimit; ++i) {
		full.push_back(make(200 + i));
	}
	Check(Storage::AppendPendingDownloadQueue(jobs, std::move(full)) == QueueResult::Applied
		&& jobs.size() > Storage::kLegacyPendingDownloadLimit,
		"bulk operations can grow beyond the legacy registry count");
}

void TestManagedAdmissionPolicy() {
	using Priority = Storage::DownloadQueuePriority;
	using Entry = Storage::DownloadAdmissionOrder;
	Check(Storage::ManagedFileSlotAvailable(0, 1, 0)
		&& !Storage::ManagedFileSlotAvailable(1, 1, 0)
		&& Storage::ManagedFileSlotAvailable(1, 2, 1)
		&& !Storage::ManagedFileSlotAvailable(2, 2, 0)
		&& Storage::ManagedFileSlotAvailable(4, 8, 1)
		&& !Storage::ManagedFileSlotAvailable(4, 2, 0)
		&& !Storage::ManagedFileSlotAvailable(1, 8, 2),
		"global admission cap and independent preparation limit");
	Check(Storage::SmallDownload(1) && Storage::SmallDownload(20'971'519)
		&& !Storage::SmallDownload(20'971'520) && !Storage::SmallDownload(0)
		&& !Storage::SmallDownload(-1), "conservative size classes");
	Check(Storage::DownloadDcLimit(0, 5) == 5 && Storage::DownloadDcLimit(9, 5) == 9
		&& Storage::DownloadDcLimit(1, 2) == 1 && Storage::DownloadDcLimit(1.5, 2) == 2
		&& Storage::DownloadDcLimit(65, 2) == 65
		&& Storage::DownloadDcLimit(double(std::numeric_limits<int>::max()) + 1, 2) == 2
		&& Storage::DownloadDcLimit(std::numeric_limits<double>::quiet_NaN(), 3) == 3,
		"validated DC refresh retains last good value");
	Check(Storage::DownloadUsesDc(2, 4, 2) && Storage::DownloadUsesDc(2, 4, 4)
		&& !Storage::DownloadUsesDc(2, 4, 5) && !Storage::DownloadUsesDc(2, 0, 4),
		"migration and CDN charge origin and serving DC");
	const auto low = Entry{ 1, 100, 0, Priority::Low, 1 };
	const auto high = Entry{ 1, 200, 0, Priority::High, 2 };
	const auto nextAccount = Entry{ 2, 200, 0, Priority::Normal, 1 };
	const auto immediate = Entry{ 2, 10000, 1, Priority::High, 2 };
	Check(Storage::EarlierDownloadAdmission(high, low, 30099, 0)
		&& Storage::EarlierDownloadAdmission(low, high, 30100, 0)
		&& Storage::EarlierDownloadAdmission(low, immediate, 30100, 0),
		"eligible wait ages before continuing arrivals or Download Now");
	Check(Storage::EarlierDownloadAdmission(immediate, high, 10000, 0)
		&& Storage::EarlierDownloadAdmission(nextAccount, high, 1000, 1)
		&& Storage::EarlierDownloadAdmission(high, nextAccount, 1000, 2),
		"next compatible opening and account rotation");
}

void TestManagedDownloadPresentation() {
	using Route = Storage::DownloadSaveRoute;
	using Status = Storage::DownloadStatus;
	using Filter = Storage::DownloadFilter;
	Check(Storage::SelectDownloadSaveRoute(true, true, true, false) == Route::Queue
		&& Storage::SelectDownloadSaveRoute(false, true, true, false) == Route::Native
		&& Storage::SelectDownloadSaveRoute(true, false, true, false) == Route::Native
		&& Storage::SelectDownloadSaveRoute(true, false, true, true) == Route::Refused
		&& Storage::SelectDownloadSaveRoute(false, true, true, true) == Route::Refused
		&& Storage::SelectDownloadSaveRoute(true, true, false, false) == Route::Native,
		"explicit queue routing preserves native cache and unsupported saves");
	Check(Storage::MatchesDownloadFilter(Status::Queued, Filter::Queued)
		&& !Storage::MatchesDownloadFilter(Status::Held, Filter::Queued)
		&& Storage::MatchesDownloadFilter(Status::Held, Filter::Held)
		&& Storage::MatchesDownloadFilter(Status::Paused, Filter::Paused)
		&& Storage::MatchesDownloadFilter(Status::Draining, Filter::Active)
		&& Storage::MatchesDownloadFilter(Status::WaitingCapacity, Filter::Blocked)
		&& Storage::MatchesDownloadFilter(Status::WaitingSource, Filter::Blocked)
		&& Storage::MatchesDownloadFilter(Status::WaitingRetry, Filter::Blocked)
		&& Storage::MatchesDownloadFilter(Status::BandwidthLimited, Filter::Blocked)
		&& Storage::MatchesDownloadFilter(Status::BandwidthLimited, Filter::Active)
		&& Storage::MatchesDownloadFilter(Status::StartupHeld, Filter::Blocked)
		&& Storage::MatchesDownloadFilter(Status::AdvancedDisabled, Filter::Blocked)
		&& !Storage::MatchesDownloadFilter(Status::StartupHeld, Filter::Active),
		"filter matches queue intent and scheduler status independently of position");
	const auto a = QUuid::createUuid();
	const auto b = QUuid::createUuid();
	const auto c = QUuid::createUuid();
	const auto outside = QUuid::createUuid();
	auto order = std::vector{ a, b, c };
	Check(Storage::MoveDownloadToTargetRank(order, a, c)
		&& order == std::vector{ b, c, a }
		&& Storage::MoveDownloadToTargetRank(order, a, b)
		&& order == std::vector{ a, b, c }, "drag uses persistent identities in both directions");
	Check(!Storage::MoveDownloadToTargetRank(order, a, outside)
		&& !Storage::MoveDownloadToTargetRank(order, a, a)
		&& order == std::vector{ a, b, c }, "stale and cross-band drops preserve order");

	using Action = Storage::ManagedQueueAction;
	using Disposition = Storage::DownloadQueueDisposition;
	auto queue = Storage::PendingDownloadQueue{ .disposition = Disposition::Held, .deferred = true };
	auto state = Storage::ManagedQueueControlState{
		.status = Status::Held, .enabled = true, .editable = true, .canResume = true, .canCancel = true,
	};
	const auto offers = [&](Action action) { return Storage::AllowsManagedQueueControl(queue, action, state); };
	Check(offers(Action::Release) && offers(Action::Now) && offers(Action::Cancel)
		&& !offers(Action::Pause) && !offers(Action::Resume) && !offers(Action::Normal),
		"held deferred jobs expose release even without an active transfer");
	queue.disposition = Disposition::Paused;
	state.status = Status::Paused;
	Check(offers(Action::Resume) && !offers(Action::Hold) && !offers(Action::Release),
		"pause intent cannot be converted to Hold by a mixed selection");
	state.status = Status::Failed;
	Check(offers(Action::Retry), "retryable jobs expose Retry");
	queue.disposition = Disposition::Ready;
	state.status = Status::Downloading;
	state.permit = state.canPause = true;
	state.canResume = false;
	Check(offers(Action::Pause) && offers(Action::High) && !offers(Action::Now) && !offers(Action::Hold),
		"active jobs can change priority and release safely through Pause");
	state.enabled = false;
	Check(offers(Action::Pause) && offers(Action::Cancel) && !offers(Action::High),
		"opt-out leaves safe management controls on active work");
}

void TestManagedDispatchPolicy() {
	using Ticket = Storage::DownloadDispatchTicket;
	using Priority = Storage::DownloadQueuePriority;
	auto cursor = Ticket();
	auto weight = std::array{ 2, 2, 2 };
	auto ready = std::array{ true, true, true };
	const auto dispatch = [&](bool accepted = true) {
		auto ticket = Ticket();
		for (auto i = 0; i != int(ready.size()); ++i) {
			if (!ready[i]) {
				continue;
			}
			const auto next = Storage::NextDownloadDispatchTicket(cursor, i + 1, weight[i]);
			if (!ticket.second || Storage::EarlierDownloadDispatch(cursor, next, ticket)) {
				ticket = next;
			}
		}
		if (accepted && ticket.second) {
			cursor = ticket;
		}
		return int(ticket.second);
	};
	Check(dispatch() == 1 && dispatch() == 2 && dispatch() == 3 && dispatch() == 1,
		"three ready files rotate on equal priority");
	ready[1] = false;
	Check(dispatch(false) == 3 && dispatch() == 3 && dispatch() == 1,
		"unready and removed tasks yield and rejected dispatch spends no turn");
	ready[1] = true;
	Check(dispatch() == 2, "enqueue preserves rotation cursor");
	cursor = {};
	weight = { Storage::ManagedDownloadWeight(Priority::High),
		Storage::ManagedDownloadWeight(Priority::Normal), Storage::ManagedDownloadWeight(Priority::Low) };
	for (const auto id : { 1, 2, 3, 1, 2, 1, 1, 1, 2, 3 }) {
		Check(dispatch() == id, "weighted rounds grant four, two and one opportunities");
	}
	weight[2] = Storage::ManagedDownloadWeight(Priority::High);
	Check(dispatch() == 1 && dispatch() == 2 && dispatch() == 3,
		"runtime priority changes without restarting cursor");
	ready[2] = false;
	weight = { 2, 2, 2 };
	Check(dispatch() == 1 && dispatch() == 2 && dispatch() == 1,
		"two ready tasks continue sharing dispatch opportunities");
}

void ExitAtQueuePublication(
		const QString &registry, const QString &fixture, bool published) {
	const auto payload = Read(fixture);
	if (published) {
		Check(Storage::ReplacePendingDownloadRegistry(registry, payload), "publish queue fixture");
		std::_Exit(kAbruptExitCode);
	}
	auto temporary = QSaveFile(registry);
	temporary.setDirectWriteFallback(false);
	Check(temporary.open(QIODevice::WriteOnly)
		&& temporary.write(payload) == payload.size()
		&& Storage::FlushPersistentDownloadFile(temporary), "flush before queue publication");
	std::_Exit(kAbruptExitCode);
}

Storage::PendingDownloadCodec QueueFixtureCodec(QByteArray key = "s9-disposable-profile") {
	const auto mac = [=](const QByteArray &value) {
		return QMessageAuthenticationCode::hash(value, key, QCryptographicHash::Sha256);
	};
	return {
		.seal = [=](const QByteArray &value) { return mac(value) + value; },
		.open = [=](const QByteArray &value) {
			const auto payload = value.mid(32);
			return (value.size() > 32 && value.first(32) == mac(payload))
				? payload : QByteArray();
		},
		.index = mac,
	};
}

Storage::PendingDownload QueueFixtureJob(const QString &directory, int number) {
	return {
		.file = {
			.id = QUuid::createUuid(),
			.destination = QDir(directory).filePath(u"part-%1.test"_s.arg(number)),
			.size = kPart * 4,
			.checkpointKey = QByteArray(32, 'k'),
		},
		.peer = 42,
		.message = number,
		.document = quint64(number),
		.displayName = u"fixture %1"_s.arg(number),
		.started = number,
		.updated = number,
		.queue = Storage::PendingDownloadQueue{
			.order = quint32(number),
			.deferred = true,
		},
	};
}

void TestS9QueueStore() {
	using Registry = Storage::PendingDownloadRegistry;
	using Disposition = Storage::DownloadQueueDisposition;
	constexpr auto account = quint64(42);
	auto temporary = QTemporaryDir();
	Check(temporary.isValid(), "isolated S9 queue directory");
	const auto codec = QueueFixtureCodec();
	const auto fresh = temporary.filePath(u"fresh.bin"_s);
	const auto absent = Storage::LoadPendingDownloadQueue(fresh, account, codec);
	Check(absent && absent->jobs.empty(), "new account has zero jobs");
	const auto path = temporary.filePath(u"queue.bin"_s);
	auto legacy = Registry{ .queueFormat = true };
	for (auto i = 1; i <= 64; ++i) {
		legacy.jobs.push_back(QueueFixtureJob(temporary.path(), i));
	}
	legacy.jobs.front().queue->disposition = Disposition::Held;
	legacy.jobs.back().queue->disposition = Disposition::Paused;
	const auto original = codec.seal(Storage::SerializePendingDownloads(account, legacy.jobs, true));
	Put(path, original);
	const auto loaded = Storage::LoadPendingDownloadQueue(path, account, codec);
	Check(loaded && loaded->jobs == legacy.jobs && loaded->store.isNull(),
		"V4 loads held and paused jobs with checkpoints and order");
	auto target = legacy;
	target.jobs.push_back(QueueFixtureJob(temporary.path(), 65));
	auto badMarker = codec;
	badMarker.seal = [seal = codec.seal](const QByteArray &value) {
		return (value.size() == 32) ? QByteArray() : seal(value);
	};
	Check(!Storage::StorePendingDownloadQueue(path, account, badMarker, legacy, target)
		&& Read(path) == original, "interrupted activation leaves legacy store authoritative");
	auto committed = Storage::LoadPendingDownloadQueue(path, account, codec);
	Check(committed && committed->jobs.size() == 64 && committed->store.isNull(),
		"inactive transactional copy is never imported after failed activation");
	Check(Storage::StorePendingDownloadQueue(path, account, codec, legacy, target),
		"repeated activation succeeds using the original legacy inventory");
	committed = Storage::LoadPendingDownloadQueue(path, account, codec);
	Check(committed && committed->jobs.size() == 65 && !committed->store.isNull()
		&& Read(path + u".legacy"_s) == original
		&& !Storage::ParsePendingDownloads(account, codec.open(Read(path))),
		"V4 backup retained and older versions reject activation marker");
	Check(!Storage::LoadPendingDownloadQueue(path, account + 1, codec)
		&& !Storage::LoadPendingDownloadQueue(path, account, QueueFixtureCodec("another profile")),
		"account and key isolation");
	const auto stale = *committed;
	auto duplicate = stale;
	auto other = QueueFixtureJob(temporary.path(), 66);
	other.document = stale.jobs.front().document;
	duplicate.jobs.push_back(other);
	Check(!Storage::StorePendingDownloadQueue(path, account, codec, stale, duplicate),
		"transaction rejects a duplicate document across records");
	auto now = Storage::LoadPendingDownloadQueue(path, account, codec);
	Check(now && now->transaction == stale.transaction && now->jobs == stale.jobs,
		"failed transaction leaves all unrelated jobs and old metadata intact");
	auto changed = stale;
	changed.batch.finish(changed.jobs.front().file.size);
	const auto retired = changed.jobs.front().file.id;
	changed.jobs.erase(changed.jobs.begin());
	Check(Storage::StorePendingDownloadQueue(path, account, codec, stale, changed),
		"successful retirement commits batch ledger and record removal together");
	Check(!Storage::StorePendingDownloadQueue(path, account, codec, stale, duplicate),
		"stale writer revision rejected");
	now = Storage::LoadPendingDownloadQueue(path, account, codec);
	Check(now && now->batch == changed.batch && now->jobs.size() == 64
		&& std::none_of(now->jobs.begin(), now->jobs.end(),
			[&](const auto &job) { return job.file.id == retired; }),
		"restart cannot resurrect retired job or lose contribution");
	auto broken = Read(path);
	broken[0] = char(broken[0] ^ 1);
	Put(path, broken);
	Check(!Storage::LoadPendingDownloadQueue(path, account, codec),
		"broken activation fails closed and is never replaced by stale backup");
	auto candidate = *now;
	candidate.jobs.push_back(other);
	Check(!Storage::StorePendingDownloadQueue(path, account, codec, *now, candidate)
		&& Read(path) == broken, "cannot acknowledge writes to an inactive generation");

	for (const auto count : { 0, 1, 63, 64, 65, 100, 150, 500, 1000, 10000 }) {
		const auto file = temporary.filePath(u"count-%1.bin"_s.arg(count));
		auto inventory = Registry{ .queueFormat = true };
		inventory.jobs.reserve(count);
		for (auto i = 1; i <= count; ++i) {
			inventory.jobs.push_back(QueueFixtureJob(temporary.path(), i));
		}
		auto timer = QElapsedTimer();
		timer.start();
		Check(Storage::StorePendingDownloadQueue(file, account, codec, {}, inventory),
			"persist representative queue size");
		const auto writeMs = timer.elapsed();
		timer.restart();
		const auto recovered = Storage::LoadPendingDownloadQueue(file, account, codec);
		const auto readMs = timer.elapsed();
		Check(recovered && recovered->jobs.size() == inventory.jobs.size(),
			"load every record across page boundaries");
		const auto ordered = Storage::OrderedPendingDownloads(recovered->jobs);
		Check(std::is_sorted(ordered.begin(), ordered.end(), [](auto a, auto b) {
			return a->queue->order < b->queue->order;
		}), "numeric queue order preserved after restart");
		timer.restart();
		auto increment = *recovered;
		increment.jobs.push_back(QueueFixtureJob(temporary.path(), count + 1));
		auto seals = 0;
		auto trace = codec;
		trace.seal = [&, seal = codec.seal](const QByteArray &value) {
			++seals;
			return seal(value);
		};
		Check(Storage::StorePendingDownloadQueue(file, account, trace, *recovered, increment)
			&& seals == 2, "incremental admission encrypts only the new record and metadata");
		const auto incrementMs = timer.elapsed();
		std::printf("s9-queue jobs=%d first_commit_ms=%lld reload_ms=%lld one_add_ms=%lld\n",
			count, writeMs, readMs, incrementMs);
	}

	const auto corrupt = temporary.filePath(u"record-corrupt.bin"_s);
	auto registry = Registry{ .jobs = { QueueFixtureJob(temporary.path(), 1) } };
	Check(Storage::StorePendingDownloadQueue(corrupt, account, codec, {}, registry),
		"create disposable record corruption fixture");
	const auto dbName = u"s9-corruption-fixture"_s;
	{
		auto db = QSqlDatabase::addDatabase(u"QSQLITE"_s, dbName);
		db.setDatabaseName(corrupt + u"."_s + registry.store.toString(QUuid::WithoutBraces)
			+ u".sqlite"_s);
		Check(db.open(), "open isolated fixture database");
		auto query = QSqlQuery(db);
		Check(query.exec(u"UPDATE jobs SET value=zeroblob(20000)"_s), "inject oversized record");
	}
	QSqlDatabase::removeDatabase(dbName);
	Check(!Storage::LoadPendingDownloadQueue(corrupt, account, codec),
		"oversized record fails validation before allocation or decode");
}

void ExitFromS9QueueTransaction(const QString &path, const QString &phase) {
	constexpr auto account = quint64(42);
	auto codec = QueueFixtureCodec();
	const auto current = Storage::LoadPendingDownloadQueue(path, account, codec);
	Check(current.has_value(), "child opens S9 registry");
	auto next = *current;
	const auto directory = QFileInfo(path).absolutePath();
	next.jobs.push_back(QueueFixtureJob(directory, 901));
	next.jobs.push_back(QueueFixtureJob(directory, 902));
	if (phase == u"before-commit"_s || phase == u"before-activation"_s) {
		codec.seal = [=, count = 0](const QByteArray &value) mutable {
			const auto exit = phase == u"before-commit"_s ? (++count == 2) : (value.size() == 32);
			if (exit) {
				std::_Exit(kAbruptExitCode);
			}
			return QueueFixtureCodec().seal(value);
		};
	}
	Check(Storage::StorePendingDownloadQueue(path, account, codec, *current, next),
		"child commits two queue records before exiting");
	std::_Exit(kAbruptExitCode);
}

void TestS9QueueRestartWorkflow() {
	using Registry = Storage::PendingDownloadRegistry;
	using QueueResult = Storage::DownloadQueueResult;
	using State = Storage::PendingDownloadState;
	using Disposition = Storage::DownloadQueueDisposition;
	using Priority = Storage::DownloadQueuePriority;
	using Outcome = Storage::DownloadAdmissionOutcome;
	using Status = Storage::DownloadStatus;
	constexpr auto owner = quint64(42);
	auto directory = QTemporaryDir();
	Check(directory.isValid(), "isolated S9 workflow directory");
	const auto path = directory.filePath(u"workflow.bin"_s);
	const auto codec = QueueFixtureCodec();
	auto state = Registry{ .queueFormat = true };
	auto timer = QElapsedTimer();
	timer.start();
	for (auto i = 1; i <= 150; ++i) {
		auto next = state;
		const auto job = QueueFixtureJob(directory.path(), i);
		Check(Storage::AppendPendingDownloadQueue(next.jobs, { job }) == QueueResult::Applied
			&& Storage::StorePendingDownloadQueue(path, owner, codec, state, next),
			"single-file durable admission");
		state = std::move(next);
	}
	std::printf("s9-workflow individual_admission_jobs=150 elapsed_ms=%lld\n", timer.elapsed());
	auto outcomes = std::vector<std::pair<int, Outcome>>();
	auto added = Storage::PendingDownloadList();
	for (auto i = 0; i != 100; ++i) {
		using enum Outcome;
		const auto outcome = (i == 0) ? AlreadyQueued : (i == 1) ? Unavailable
			: (i == 2) ? Ineligible : Queued;
		outcomes.emplace_back(i, outcome);
		if (outcome == Queued) {
			added.push_back(QueueFixtureJob(directory.path(), 200 + i));
		}
	}
	const auto counted = Storage::CountDownloadAdmissions(outcomes);
	auto bulk = state;
	Check(counted[int(Outcome::Queued)] == 97 && counted[int(Outcome::AlreadyQueued)] == 1
		&& counted[int(Outcome::Unavailable)] == 1 && counted[int(Outcome::Ineligible)] == 1
		&& outcomes.size() == 100, "bulk result reconciles with entire original selection");
	Check(Storage::AppendPendingDownloadQueue(bulk.jobs, std::move(added)) == QueueResult::Applied
		&& Storage::StorePendingDownloadQueue(path, owner, codec, state, bulk)
		&& bulk.jobs.size() == 247, "mixed inventory admits only 97 new managed jobs");

	const auto exitChild = [&](const QString &registry, const QString &phase) {
		auto child = QProcess();
		child.start(QCoreApplication::applicationFilePath(), {
			u"--s9-queue-child"_s, registry, phase,
		});
		Check(child.waitForFinished() && child.exitStatus() == QProcess::NormalExit
			&& child.exitCode() == kAbruptExitCode, "subprocess exits at requested durability boundary");
	};
	auto legacy = Registry{ .jobs = { QueueFixtureJob(directory.path(), 701) }, .queueFormat = true };
	legacy.jobs.front().queue->order = 1;
	const auto migrating = directory.filePath(u"migration.bin"_s);
	Put(migrating, codec.seal(Storage::SerializePendingDownloads(owner, legacy.jobs, true)));
	exitChild(migrating, u"before-activation"_s);
	auto recovered = Storage::LoadPendingDownloadQueue(migrating, owner, codec);
	Check(recovered && recovered->jobs == legacy.jobs && recovered->store.isNull(),
		"process exit between database commit and registry activation preserves legacy");

	exitChild(path, u"before-commit"_s);
	recovered = Storage::LoadPendingDownloadQueue(path, owner, codec);
	Check(recovered && recovered->transaction == bulk.transaction && recovered->jobs.size() == 247,
		"uncommitted record insertion rolls back after process exit");
	exitChild(path, u"after-commit"_s);
	recovered = Storage::LoadPendingDownloadQueue(path, owner, codec);
	Check(recovered && recovered->transaction != bulk.transaction && recovered->jobs.size() == 249,
		"process exit after commit preserves admissions unseen by UI");
	state = std::move(*recovered);

	auto changes = state;
	auto ordered = Storage::OrderedPendingDownloads(changes.jobs);
	const auto ids = [&] {
		auto result = std::vector<QUuid>();
		for (const auto job : ordered) {
			result.push_back(job->file.id);
		}
		return result;
	}();
	auto moved = ids;
	Check(Storage::MoveDownloadToTargetRank(moved, ids.front(), ids[8])
		&& Storage::ReorderPendingDownloadQueue(changes.jobs, Priority::Normal, moved),
		"large supported queue uses authoritative ordering helper");
	auto &partial = changes.jobs.front();
	const auto partialId = partial.file.id;
	partial.queue->deferred = false;
	partial.state = State::Downloading;
	{
		auto sink = Sink(partial.file);
		const auto bytes = QByteArray(kPart, 'p');
		Check(sink.open(false) == Result::Ok && sink.write(0, bytes) == Result::Ok
			&& sink.checkpoint() == Result::Ok && sink.write(kPart, bytes) == Result::Ok,
			"partial data contains one verified chunk and one uncheckpointed chunk");
		partial.stagingIdentity = sink.identity();
	}
	partial.queue->bytesPerSecond = Storage::kMinDownloadQueueRate;
	Check(Storage::SetPendingDownloadDisposition(changes.jobs[1], Disposition::Paused)
		&& Storage::SetPendingDownloadDisposition(changes.jobs[2], Disposition::Held),
		"pause and manual hold durable intent are distinct");
	const auto pausedId = changes.jobs[1].file.id;
	const auto heldId = changes.jobs[2].file.id;
	Check(Storage::StorePendingDownloadQueue(path, owner, codec, state, changes),
		"persist active, paused, held and reordered jobs");
	recovered = Storage::LoadPendingDownloadQueue(path, owner, codec);
	Check(recovered && Storage::OrderedPendingDownloads(recovered->jobs).front()->file.id == moved.front(),
		"reordered rank remains stable after restart");
	const auto find = [](const Registry &registry, const QUuid &id) -> const Storage::PendingDownload& {
		const auto i = std::find_if(registry.jobs.begin(), registry.jobs.end(),
			[&](const auto &job) { return job.file.id == id; });
		Check(i != registry.jobs.end(), "committed stable identity recovered");
		return *i;
	};
	Check(Storage::PendingDownloadManuallyPaused(find(*recovered, pausedId))
		&& !Storage::PendingDownloadQueueEligible(find(*recovered, heldId))
		&& find(*recovered, partialId).queue->bytesPerSecond == Storage::kMinDownloadQueueRate,
		"restart retains paused, held and per-file rate settings");
	const auto original = find(*recovered, partialId);
	auto restored = Sink(original.file);
	Check(restored.open(true, original.stagingIdentity) == Result::Ok
		&& restored.committedSize() == kPart, "restart uses only verified checkpoint data");
	auto pending = Storage::DownloadBatchProgress(recovered->batch);
	pending.add(restored.writtenSize(), original.file.size, Status::Paused);
	Check(pending.bytes.written == kPart && pending.percent() == 25,
		"verified recovered bytes contribute immediately to batch accounting");

	auto budget = Storage::DownloadBandwidthBucket(2 * Storage::kMinDownloadQueueRate);
	auto fileRate = Storage::DownloadBandwidthBucket(original.queue->bytesPerSecond);
	Check(fileRate.wait(Storage::kBandwidthChunk, 1) > budget.wait(Storage::kBandwidthChunk, 1),
		"per-file bandwidth can be stricter than app bandwidth");
	Check(Storage::DownloadDcLimit(2, 8) == 2 && !Storage::ManagedFileSlotAvailable(8, 8, 0),
		"recovered inventory does not increase DC or app-wide admission ceilings");

	auto cancelling = *recovered;
	cancelling.jobs.front().state = State::Cancelling;
	const auto cancelled = cancelling.jobs.front().file.id;
	Check(Storage::StorePendingDownloadQueue(path, owner, codec, *recovered, cancelling),
		"cancellation tombstone is durable before cleanup");
	recovered = Storage::LoadPendingDownloadQueue(path, owner, codec);
	Check(recovered && find(*recovered, cancelled).state == State::Cancelling,
		"startup never makes a cancelled job runnable");
	auto finished = *recovered;
	auto failed = codec;
	failed.seal = [seal = codec.seal](const QByteArray &value) {
		return (value.size() < 100) ? QByteArray() : seal(value);
	};
	auto incomplete = finished;
	incomplete.batch.finish(incomplete.jobs[1].file.size);
	incomplete.jobs.erase(incomplete.jobs.begin() + 1);
	Check(!Storage::StorePendingDownloadQueue(path, owner, failed, *recovered, incomplete),
		"failed completion ledger rolls back removal");
	const auto afterFailure = Storage::LoadPendingDownloadQueue(path, owner, codec);
	Check(afterFailure && afterFailure->jobs.size() == recovered->jobs.size()
		&& afterFailure->batch == recovered->batch, "failed completion cannot lose or double-count a job");
	for (const auto &job : finished.jobs) {
		if (job.state == State::Cancelling) {
			++finished.batch.cancelled;
		} else {
			finished.batch.finish(job.file.size);
		}
	}
	finished.jobs.clear();
	Check(Storage::StorePendingDownloadQueue(path, owner, codec, *recovered, finished),
		"synthetic batch terminal counts committed atomically");
	recovered = Storage::LoadPendingDownloadQueue(path, owner, codec);
	Check(recovered && recovered->jobs.empty(), "terminal inventory reloads");
	const auto complete = Storage::DownloadBatchProgress(recovered->batch);
	Check(complete.completed == 248
		&& complete.cancelled == 1 && complete.percent() == 100 && !complete.successful(),
		"mixed batch totals survive restart and are not shown as all successful");

	const auto solo = QueueFixtureJob(directory.path(), 1100);
	auto reset = Registry{ .jobs = { solo }, .queueFormat = true };
	Check(Storage::StorePendingDownloadQueue(path, owner, codec, *recovered, reset),
		"next batch begins after previous work settles");
	auto actual = Sink(solo.file);
	Check(actual.open(false) == Result::Ok, "open disposable final publication fixture");
	for (auto offset = qint64(0); offset < solo.file.size; offset += kPart) {
		Check(actual.write(offset, QByteArray(kPart, 'z')) == Result::Ok,
			"complete a real verified part");
	}
	Check(actual.publish() == Result::Ok && QFileInfo(solo.file.destination).size() == solo.file.size,
		"complete a real final-file publication");
	auto success = reset;
	success.batch.finish(solo.file.size);
	success.jobs.clear();
	Check(Storage::StorePendingDownloadQueue(path, owner, codec, reset, success),
		"persist a successful final retirement");
	const auto afterSuccess = Storage::LoadPendingDownloadQueue(path, owner, codec);
	Check(afterSuccess && afterSuccess->jobs.empty(), "successful batch recovers with no pending rows");
	const auto done = Storage::DownloadBatchProgress(afterSuccess->batch);
	Check(done.successful() && done.percent() == 100 && done.cancelled == 0,
		"new successful batch survives restart at 100 percent");
}

void TestBulkResumeAfterStartup() {
	using State = Storage::PendingDownloadState;
	using Disposition = Storage::DownloadQueueDisposition;
	using Policy = Storage::BulkDownloadResume;
	constexpr auto account = quint64(42);
	auto folder = QTemporaryDir();
	Check(folder.isValid(), "isolated restart fixture");
	auto initial = Storage::PendingDownloadRegistry{ .queueFormat = true };
	for (auto i = 1; i <= 104; ++i) {
		initial.jobs.push_back(QueueFixtureJob(folder.path(), i));
	}
	auto &partial = initial.jobs.front();
	partial.queue->priority = Storage::DownloadQueuePriority::High;
	partial.queue->deferred = false;
	partial.state = State::Downloading;
	{
		auto sink = Sink(partial.file);
		Check(sink.open(false) == Result::Ok
			&& sink.write(0, QByteArray(kPart, 'r')) == Result::Ok
			&& sink.checkpoint() == Result::Ok, "create an authenticated partial");
		partial.stagingIdentity = sink.identity();
	}
	const auto path = folder.filePath(u"resume.bin"_s);
	const auto codec = QueueFixtureCodec();
	Check(Storage::StorePendingDownloadQueue(path, account, codec, {}, initial),
		"commit 104 jobs before restart");
	const auto recovered = Storage::LoadPendingDownloadQueue(path, account, codec);
	Check(recovered && recovered->jobs.size() == 104, "restore all 104 jobs");
	const auto ordered = Storage::OrderedPendingDownloads(recovered->jobs);
	Check(ordered.front()->file.id == partial.file.id && ordered.front()->queue->order == 1,
		"preserve priority, rank and identity");
	const auto &staged = *ordered.front();
	const auto &unstarted = *ordered[1];
	auto sink = Sink(staged.file);
	Check(sink.open(true, staged.stagingIdentity) == Result::Ok && sink.committedSize() == kPart,
		"recover existing partial bytes");
	Check(Storage::ManagedDownloadStartupHeld(staged, false, true)
		&& !Storage::ManagedDownloadStartupHeld(staged, true, true)
		&& Storage::ManagedDownloadStartupHeld(staged, true, false)
		&& Storage::ManagedDownloadStartupHeld(unstarted, true, true),
		"startup opt-in only clears the gate for registered partials");

	const auto classify = [&](const Storage::PendingDownload &job, bool canResume) {
		return Storage::ClassifyBulkDownloadResume(canResume, job.queue->disposition,
			Storage::ManagedDownloadStartupHeld(job, false, true) && job.stagingIdentity.isEmpty());
	};
	auto ready = 0;
	auto needsDestination = 0;
	auto permits = 0;
	for (const auto job : ordered) {
		const auto policy = classify(*job, Storage::PendingDownloadQueueEligible(*job));
		ready += Storage::AllowsBulkDownloadResume(policy, false);
		needsDestination += policy == Policy::ConfirmDestination;
		permits += Storage::AllowsBulkDownloadResume(policy, true)
			&& Storage::ManagedFileSlotAvailable(permits, 8, 0);
	}
	Check(ready == 1 && needsDestination == 103, "registered partial can start before confirmation");
	Check(permits == 8, "authorized queue still shares eight permits");
	Check(Storage::AllowsBulkDownloadResume(classify(unstarted, true), true)
		&& !Storage::AllowsBulkDownloadResume(classify(unstarted, true), false),
		"unstarted job requires destination confirmation");
	auto paused = staged;
	Check(Storage::SetPendingDownloadDisposition(paused, Disposition::Paused)
		&& Storage::AllowsBulkDownloadResume(classify(paused, true), false)
		&& Storage::SetPendingDownloadDisposition(paused, Disposition::Ready)
		&& Storage::PendingDownloadQueueEligible(paused),
		"pause and explicit resume reuse the saved disposition");
	auto held = unstarted;
	Check(Storage::SetPendingDownloadDisposition(held, Disposition::Held)
		&& !Storage::AllowsBulkDownloadResume(classify(held, true), true),
		"bulk resume does not release Manual-mode holds");
	Check(classify(staged, false) == Policy::Skip && classify(unstarted, false) == Policy::Skip,
		"ineligible jobs reject repeated actions");
	Check(Storage::ScopedDownloadIds(account, {
		{ account, staged.file.id }, { account, staged.file.id }, { account + 1, unstarted.file.id },
	}).size() == 1, "deduplicate the requested jobs and scope them by account");
}

void TestRestoredDownloadDestination() {
	constexpr auto account = quint64(45);
	auto folder = QTemporaryDir();
	Check(folder.isValid(), "isolated destination proof directory");
	auto parent = QDir(folder.path());
	Check(parent.mkdir(u"destination"_s), "create approved destination");
	const auto path = parent.filePath(u"destination"_s);
	auto approved = QueueFixtureJob(path, 1);
	const auto legacy = QueueFixtureJob(path, 2);
	const auto original = Storage::DownloadStorageLocation(approved.file.destination);
	approved.destinationProof = Storage::DownloadStorageDestinationProof(original);
	Check(original.valid() && approved.destinationProof.size() == 32,
		"record identity of the original volume and directory");

	const auto registryPath = folder.filePath(u"destination-proof.bin"_s);
	const auto codec = QueueFixtureCodec();
	auto initial = Storage::PendingDownloadRegistry{
		.jobs = { approved, legacy },
		.queueFormat = true,
	};
	Check(Storage::StorePendingDownloadQueue(registryPath, account, codec, {}, initial),
		"commit approved and legacy destination records together");
	const auto recovered = Storage::LoadPendingDownloadQueue(registryPath, account, codec);
	Check(recovered && recovered->jobs.size() == 2, "restore both record versions");
	const auto jobs = Storage::OrderedPendingDownloads(recovered->jobs);
	Check(jobs.front()->destinationProof == approved.destinationProof
		&& jobs.back()->destinationProof.isEmpty(), "only the approved destination carries proof");
	Check(!Storage::ManagedDownloadStartupHeld(*jobs.front(), true, true)
		&& Storage::ManagedDownloadStartupHeld(*jobs.front(), false, true)
		&& Storage::ManagedDownloadStartupHeld(*jobs.back(), true, true),
		"opted-in startup admits approved unstarted jobs and keeps older jobs gated");
	auto held = *jobs.front();
	held.queue->disposition = Storage::DownloadQueueDisposition::Held;
	Check(!Storage::PendingDownloadQueueEligible(held), "destination proof leaves Manual holds intact");

	const auto fresh = Storage::ObserveDownloadStorage(approved.file.destination,
		Sink(approved.file).stagingPath(), Sink::CheckpointPath(approved.file), {}, 0, false);
	Check(fresh.issue == Storage::DownloadStorageIssue::None
		&& Storage::DownloadStorageMatchesDestination(approved.destinationProof, fresh.location),
		"same directory passes the fresh storage observation");
	Check(parent.rename(u"destination"_s, u"old-destination"_s)
		&& parent.mkdir(u"destination"_s), "recreate a different folder at the same path");
	const auto replacement = Storage::DownloadStorageLocation(approved.file.destination);
	Check(replacement.valid()
		&& !Storage::DownloadStorageMatchesDestination(approved.destinationProof, replacement)
		&& !Storage::DownloadStorageMatchesDestination(approved.destinationProof, {}),
		"replacement folder and unavailable location do not match the saved proof");

	auto damaged = Storage::SerializePendingDownloadRecord(account, approved);
	damaged.chop(1);
	Check(!Storage::ParsePendingDownloadRecord(account, damaged),
		"reject a truncated destination proof");
	approved.destinationProof.chop(1);
	Check(Storage::SerializePendingDownloadRecord(account, approved).isEmpty(),
		"reject an incorrectly sized destination proof before writing");
}

void TestS9DownloadStorageProjection() {
	using Work = Storage::DownloadStorageWork;
	using Issue = Storage::DownloadStorageIssue;
	constexpr auto size = 50 * Storage::kStorageMiB;
	auto temporary = QTemporaryDir();
	Check(temporary.isValid() && QDir(temporary.path()).mkdir(u"second"_s),
		"create storage projection directories");
	const auto a = temporary.filePath(u"job-a"_s);
	const auto b = temporary.filePath(u"second/job-b"_s);
	const auto existing = temporary.filePath(u"job-existing"_s);
	const auto missing = temporary.filePath(u"missing/job-c"_s);
	const auto result = Storage::ProjectDownloadStorage(
		{ Work{ .destination = a, .size = size }, Work{ .destination = b, .size = size },
			Work{ .destination = missing, .size = size } },
		{ Work{ .destination = existing, .size = size } }, Storage::kDefaultDownloadReserve);
	Check(result.size() == 2 && result[0].issue == Issue::None && result[0].available >= 0
		&& result[0].added >= 2 * size && result[0].outstanding >= size,
		"same volume grouped and previous queued demand counted once");
	Check(result[0].after == std::max(qint64(0),
		result[0].available - result[0].added - result[0].outstanding),
		"available after workload accounts for queued and new allocations");
	Check(result[1].available == -1 && result[1].after == -1 && !result[1].fits,
		"unavailable destination has no fictional free space");
	const auto protectedSpace = Storage::ProjectDownloadStorage(
		{ Work{ .destination = a, .size = size } }, {}, std::numeric_limits<qint64>::max());
	Check(protectedSpace.size() == 1 && !protectedSpace.front().fits,
		"storage preview identifies workload that cannot preserve the reserve");
	auto state = Storage::ManagedQueueControlState{
		.status = Storage::DownloadStatus::Failed,
		.enabled = true,
		.editable = true,
		.canResume = true,
		.mandatoryWait = true,
	};
	const auto queue = Storage::PendingDownloadQueue();
	using Action = Storage::ManagedQueueAction;
	Check(!Storage::AllowsManagedQueueControl(queue, Action::Now, state)
		&& !Storage::AllowsManagedQueueControl(queue, Action::Retry, state),
		"retry cooldown disables reorder-by-now and immediate retry");
	state.mandatoryWait = false;
	Check(Storage::AllowsManagedQueueControl(queue, Action::Now, state)
		&& Storage::AllowsManagedQueueControl(queue, Action::Retry, state),
		"retry expiry restores eligible actions");
	auto held = 0;
	for (auto i = 0; i != 150; ++i) {
		held += Storage::ManagedFileSlotAvailable(held, 8, 0) ? 1 : 0;
	}
	Check(held == 8, "150 pending jobs share a maximum of eight managed slots");
}

void TestS9DownloadPresentation() {
	using Status = Storage::DownloadStatus;
	using State = Storage::PendingDownloadState;
	auto attachment = Storage::PendingDownload();
	Check(!Storage::ShowsManagedDownloadInChat(attachment),
		"ordinary and legacy downloads keep their original chat presentation");
	attachment.queue.emplace();
	Check(Storage::ShowsManagedDownloadInChat(attachment),
		"a persisted managed job can be shown before its transfer starts");
	attachment.queue->disposition = Storage::DownloadQueueDisposition::Held;
	Check(Storage::ShowsManagedDownloadInChat(attachment),
		"a held file is still in the queue");
	attachment.state = State::Paused;
	Check(Storage::ShowsManagedDownloadInChat(attachment),
		"a paused job retains its queue membership");
	attachment.state = State::Cancelling;
	Check(!Storage::ShowsManagedDownloadInChat(attachment),
		"a cancelled download's cleanup record stays out of chat");

	auto ledger = Storage::DownloadBatchLedger();
	auto progress = Storage::DownloadBatchProgress(ledger);
	progress.add(100, 100, Status::Finalizing);
	progress.add(0, 100, Status::Paused);
	Check(progress.percent() == 50 && !progress.successful(), "finalization belongs to pending work");
	ledger.finish(100);
	progress = Storage::DownloadBatchProgress(ledger);
	progress.add(0, 100, Status::Paused);
	Check(progress.percent() == 50 && progress.pending == 1, "retirement retains completed contribution");
	progress.add(50, 100, Status::Interrupted);
	Check(progress.bytes.written == 150 && progress.bytes.total == 300,
		"new and resumed jobs update the same batch denominator");
	progress.add(25, 100, Status::Failed);
	Check(progress.failed == 1 && !progress.successful(), "unresolved failures cannot complete the batch");
	progress.add(80, 100, Status::Cancelling);
	Check(progress.bytes.written == 175 && progress.bytes.total == 400,
		"cancellation removes the job contribution while cleanup remains pending");
	ledger.finish(100);
	progress = Storage::DownloadBatchProgress(ledger);
	Check(progress.successful() && progress.percent() == 100, "success reaches 100 after the last retirement");
	++ledger.cancelled;
	Check(!Storage::DownloadBatchProgress(ledger).successful()
		&& !Storage::DownloadBatchProgress({ .cancelled = 1 }).successful(),
		"mixed and all-cancelled batches are not reported as successful");
	const auto separator = u" · "_s;
	Check(Storage::JoinDownloadContext(u"R G"_s, u"R G"_s, separator) == u"R G"_s
		&& Storage::JoinDownloadContext({}, u"群"_s, separator) == u"群"_s
		&& Storage::JoinDownloadContext(u"حساب"_s, u"群"_s, separator) == u"حساب · 群"_s
		&& Storage::JoinDownloadContext({}, {}, separator).isEmpty(),
		"metadata separator preserves distinct Unicode labels without duplicates");

	const auto first = Storage::PendingDownloadId{ 1, QUuid::createUuid() };
	const auto second = Storage::PendingDownloadId{ 2, QUuid::createUuid() };
	auto firstActive = Storage::DownloadBatchProgress();
	firstActive.add(40, 80, Status::Downloading);
	auto secondActive = Storage::DownloadBatchProgress();
	secondActive.add(10, 60, Status::Paused);
	auto runningRows = Storage::DownloadIndicatorRows();
	runningRows.add(first, 40, 80, false);
	runningRows.add(second, 10, 60, false);
	runningRows.add({}, 5, 20, false);
	auto running = Storage::DownloadBatchProgress();
	runningRows.addAccountBatch(running, first.account, firstActive, true);
	runningRows.addAccountBatch(running, second.account, secondActive, true);
	const auto before = runningRows.progress(running, {}, true);
	Check(before.written == 55 && before.total == 160 && runningRows.count == 1,
		"sidebar counts resumable files from both accounts and adds ordinary transfers once");

	auto retired = Storage::DownloadBatchLedger();
	retired.finish(80);
	const auto firstCompleted = Storage::DownloadBatchProgress(retired);
	auto sameBatch = firstCompleted;
	sameBatch.add(10, 60, Status::Downloading);
	auto retainedRows = Storage::DownloadIndicatorRows();
	retainedRows.add(first, 80, 80, true);
	retainedRows.add(second, 10, 60, false);
	retainedRows.add({}, 5, 20, false);
	auto afterRetirement = Storage::DownloadBatchProgress();
	retainedRows.addAccountBatch(afterRetirement, first.account, sameBatch, true);
	const auto after = retainedRows.progress(afterRetirement, {}, true);
	Check(after.written == 95 && after.total == before.total
		&& retainedRows.count == runningRows.count && retainedRows.completed == 0,
		"a retained completed resumable row cannot inflate the sidebar denominator or ordinary count");
	const auto activeOnly = retainedRows.progress(afterRetirement, { 10, 60 }, false);
	Check(activeOnly.written == 15 && activeOnly.total == 80,
		"with idle pending downloads hidden, sidebar counts only active resumable bytes plus ordinary downloads");

	auto crossAccount = Storage::DownloadBatchProgress();
	retainedRows.addAccountBatch(crossAccount, first.account, firstCompleted, true);
	retainedRows.addAccountBatch(crossAccount, second.account, secondActive, true);
	const auto scoped = retainedRows.progress(crossAccount, {}, true);
	Check(crossAccount.remainingFiles() == 1 && crossAccount.completed == 0
		&& scoped.written == 15 && scoped.total == 80,
		"a settled batch in another account does not inflate a paused job's sidebar totals");

	auto secondLedger = Storage::DownloadBatchLedger();
	secondLedger.finish(60);
	const auto secondCompleted = Storage::DownloadBatchProgress(secondLedger);
	auto settled = Storage::DownloadBatchProgress();
	retainedRows.addAccountBatch(settled, first.account, firstCompleted, false);
	retainedRows.addAccountBatch(settled, second.account, secondCompleted, false);
	Check(retainedRows.showsBatch(settled, true) && settled.completed == 1
		&& settled.bytes.total == 80,
		"only the account with a visible completion supplies a finished batch");
	auto cleared = Storage::DownloadBatchProgress();
	runningRows.addAccountBatch(cleared, first.account, firstCompleted, false);
	Check(!runningRows.showsBatch(cleared, true),
		"completed resumable totals disappear after their last visible completion is cleared");
}

void TestS9DownloadAdmission() {
	using Outcome = Storage::DownloadAdmissionOutcome;
	auto confirmation = Storage::DownloadConfirmation();
	auto writes = 0;
	const auto submit = [&](auto &&submitAgain) -> void {
		if (confirmation.begin()) {
			++writes;
			submitAgain(submitAgain);
		}
	};
	submit(submit);
	submit(submit);
	Check(writes == 1, "confirmation accepts only one dispatch including reentrant dispatch");
	Check(Storage::DownloadConfirmation().begin(), "a fresh review can retry admission");
	Check(Storage::ResolvedDownloadAdmission(Outcome::Queued)
		&& Storage::ResolvedDownloadAdmission(Outcome::AlreadyQueued)
		&& Storage::ResolvedDownloadAdmission(Outcome::AlreadyDownloaded)
		&& Storage::ResolvedDownloadAdmission(Outcome::NativeStarted),
		"reconciled job identities can leave the selection");
	Check(!Storage::ResolvedDownloadAdmission(Outcome::Unavailable)
		&& !Storage::ResolvedDownloadAdmission(Outcome::Ineligible)
		&& !Storage::ResolvedDownloadAdmission(Outcome::NativePlanned)
		&& !Storage::ResolvedDownloadAdmission(Outcome::DestinationUnavailable)
		&& !Storage::ResolvedDownloadAdmission(Outcome::WriteFailed)
		&& !Storage::ResolvedDownloadAdmission(Outcome::Conflict),
		"unsaved and unresolved job identities stay selected");
	auto outcomes = std::vector<std::pair<int, Outcome>>();
	for (auto i = 0; i != 100; ++i) {
		outcomes.emplace_back(i, (i < 95) ? Outcome::Queued : Outcome::Unavailable);
	}
	outcomes[0].second = Outcome::AlreadyQueued;
	outcomes[1].second = Outcome::NativeStarted;
	outcomes[2].second = Outcome::Unavailable;
	outcomes[3].second = Outcome::WriteFailed;
	const auto counts = Storage::CountDownloadAdmissions(outcomes);
	Check(std::accumulate(counts.begin(), counts.end(), 0) == 100
		&& counts[int(Outcome::Queued)] == 91
		&& counts[int(Outcome::NativeStarted)] == 1,
		"every selected identity has one result including ordinary and unsaved work");
	outcomes[1].second = Outcome::NativePlanned;
	const auto preview = Storage::CountDownloadAdmissions(outcomes);
	Check(preview[int(Outcome::NativePlanned)] == 1
		&& preview[int(Outcome::NativeStarted)] == 0,
		"mixed preview accounts for an ordinary download before it is authorized");
}

void TestS8DownloadReorder(const QTemporaryDir &dir) {
	using Status = Storage::DownloadStatus;
	using Mode = Storage::DownloadQueueMode;
	using Priority = Storage::DownloadQueuePriority;
	using Storage::AllowsDownloadReorder;
	for (const auto mode : { Mode::Automatic, Mode::Manual }) {
		Check(AllowsDownloadReorder(Status::Queued, mode, true, true),
			"editable queued row in either enabled mode");
	}
	Check(AllowsDownloadReorder(Status::Paused, Mode::Manual, true, true),
		"paused disposition preserves existing reorder eligibility");
	Check(!AllowsDownloadReorder(Status::WaitingRetry, Mode::Manual, true, false),
		"retry-blocked download cannot be a reorder source or target");
	Check(AllowsDownloadReorder(Status::WaitingRetry, Mode::Manual, true, true),
		"a displayed wait alone cannot override queued admission");
	Check(!AllowsDownloadReorder(Status::Downloading, Mode::Automatic, true, false),
		"active download cannot be reordered");
	Check(!AllowsDownloadReorder(Status::Verifying, Mode::Manual, true, true)
		&& !AllowsDownloadReorder(Status::WaitingSource, Mode::Manual, true, true)
		&& !AllowsDownloadReorder(Status::Queued, Mode::Manual, false, true)
		&& !AllowsDownloadReorder(Status::Queued, std::nullopt, true, true),
		"verifying, missing source, readonly and disabled rows cannot be reordered");
	Check(AllowsDownloadReorder(Status::Queued, Mode::Manual, true, true)
		&& !AllowsDownloadReorder(Status::WaitingRetry, Mode::Manual, true, false)
		&& AllowsDownloadReorder(Status::Queued, Mode::Manual, true, true),
		"eligibility follows live admission before, during and after a retry");

	auto first = QueueFixture(dir, 122);
	auto second = QueueFixture(dir, 123);
	auto otherBand = QueueFixture(dir, 124);
	first.queue = second.queue = Storage::PendingDownloadQueue{ .deferred = true };
	otherBand.queue = Storage::PendingDownloadQueue{
		.priority = Priority::High,
		.deferred = true,
	};
	auto jobs = Storage::PendingDownloadList();
	Check(Storage::AppendPendingDownloadQueue(jobs, { first, second, otherBand })
		== Storage::DownloadQueueResult::Applied, "seed two priority bands");
	auto order = std::vector{ first.file.id, second.file.id };
	const auto before = Storage::SerializePendingDownloads(333, jobs);
	Check(!Storage::MoveDownloadToTargetRank(order, first.file.id, otherBand.file.id)
		&& !Storage::MoveDownloadToTargetRank(order, QUuid::createUuid(), second.file.id)
		&& order == std::vector{ first.file.id, second.file.id },
		"cross-band target and stale captured source cannot produce new ranks");
	Check(!Storage::ReorderPendingDownloadQueue(jobs, Priority::Normal,
		{ first.file.id, otherBand.file.id })
		&& Storage::SerializePendingDownloads(333, jobs) == before,
		"invalid band membership leaves the registry snapshot intact");
	Check(Storage::MoveDownloadToTargetRank(order, first.file.id, second.file.id)
		&& Storage::ReorderPendingDownloadQueue(jobs, Priority::Normal, order)
		&& jobs[0].queue->order == 2 && jobs[1].queue->order == 1
		&& jobs[2].queue->order == 3,
		"valid same-band move changes only the intended ranks");
}

void TestQueueTransactions(const QTemporaryDir &dir) {
	using State = Storage::PendingDownloadState;
	using Disposition = Storage::DownloadQueueDisposition;
	using QueueResult = Storage::DownloadQueueResult;
	const auto owner = quint64(777);
	auto partial = QueueFixture(dir, 120);
	partial.file.checkpointKey = QByteArray(32, 'p');
	partial.state = State::Interrupted;
	const auto bytes = QByteArray(kPart, 'v');
	auto staging = Sink(partial.file);
	Check(staging.open(false) == Result::Ok && staging.write(0, bytes) == Result::Ok,
		"prepare a verified partial before migration");
	partial.stagingIdentity = staging.identity();
	Check(staging.suspend() == Result::Ok, "commit verified chunk");
	const auto sidecar = Read(staging.checkpointPath());
	const auto stageBytes = Read(staging.stagingPath());
	const auto registryPath = dir.filePath(u"queue-registry.bin"_s);
	const auto old = Storage::SerializePendingDownloads(owner, { partial });
	Check(Storage::ReplacePendingDownloadRegistry(registryPath, old), "publish legacy queue fixture");
	auto current = Storage::ParsePendingDownloads(owner, Read(registryPath));
	Check(current && !current->queueFormat && Read(registryPath) == old,
		"discovery leaves the old durable snapshot in place");
	auto next = *current;
	next.jobs.front().queue = Storage::PendingDownloadQueue{ .order = 1 };
	Check(Storage::SetPendingDownloadDisposition(next.jobs.front(), Disposition::Paused),
		"adopt a staged job with explicit pause intent");
	auto newJob = QueueFixture(dir, 121);
	newJob.queue = Storage::PendingDownloadQueue{ .deferred = true };
	Check(Storage::AppendPendingDownloadQueue(next.jobs, { newJob }) == QueueResult::Applied,
		"stage queue edit on a copy");
	Check(!Storage::CommitPendingDownloadRegistry(*current, next, [&](const auto &attempt) {
		Check(attempt.queueFormat && attempt.jobs.size() == 2, "V4 candidate presented to writer");
		return false;
	}) && !current->queueFormat && current->jobs.size() == 1 && Read(registryPath) == old,
		"failed durable mutation preserves memory and disk");

	const auto fixture = dir.filePath(u"queue-next.bin"_s);
	Put(fixture, Storage::SerializePendingDownloads(owner, next.jobs));
	for (const auto &phase : { u"before"_s, u"after"_s }) {
		auto child = QProcess();
		child.start(QCoreApplication::applicationFilePath(), {
			u"--queue-publication-exit"_s, registryPath, fixture, phase,
		});
		Check(child.waitForStarted() && child.waitForFinished()
			&& child.exitStatus() == QProcess::NormalExit
			&& child.exitCode() == kAbruptExitCode, "abrupt exit at queue publication");
		const auto restored = Storage::ParsePendingDownloads(owner, Read(registryPath));
		auto deferred = Sink(newJob.file);
		Check(restored && !QFileInfo::exists(deferred.stagingPath())
			&& !QFileInfo::exists(deferred.checkpointPath()), "queue publication creates no staged data");
		if (phase == u"before"_s) {
			Check(Read(registryPath) == old && !restored->queueFormat,
				"exit before commit leaves legacy registry");
		} else {
			Check(restored->queueFormat && restored->jobs.size() == 2
				&& Storage::PendingDownloadManuallyPaused(restored->jobs.front())
				&& Storage::PendingDownloadQueueEligible(restored->jobs.back())
				&& !Storage::PendingDownloadNeedsInspection(restored->jobs.back()),
				"exit after commit restores both staged and deferred jobs");
		}
	}

	const auto write = [&](const Storage::PendingDownloadRegistry &registry) {
		return Storage::ReplacePendingDownloadRegistry(registryPath,
			Storage::SerializePendingDownloads(owner, registry.jobs, registry.queueFormat));
	};
	Check(Storage::CommitPendingDownloadRegistry(*current, std::move(next), write)
		&& current->queueFormat && Read(staging.checkpointPath()) == sidecar
		&& Read(staging.stagingPath()) == stageBytes, "migration never changes a partial or sidecar");
	auto rated = *current;
	rated.jobs.front().queue->bytesPerSecond = Storage::kMinDownloadQueueRate;
	rated.jobs.back().queue->bytesPerSecond = Storage::kMaxDownloadQueueRate;
	const auto beforeRateChange = Read(registryPath);
	Check(!Storage::CommitPendingDownloadRegistry(*current, rated, [&](const auto &attempt) {
		Check(attempt.jobs.front().queue->bytesPerSecond == Storage::kMinDownloadQueueRate,
			"the rate candidate is available to the durable writer");
		return false;
	}) && current->jobs.front().queue->bytesPerSecond == 0
		&& current->jobs.back().queue->bytesPerSecond == 0 && Read(registryPath) == beforeRateChange,
		"failed bulk rate update keeps both persisted rates and the previously applied snapshot");
	Check(Storage::CommitPendingDownloadRegistry(*current, std::move(rated), write),
		"bulk rate update publishes together");
	const auto persistedRates = Storage::ParsePendingDownloads(owner, Read(registryPath));
	Check(persistedRates && persistedRates->jobs.front().queue->bytesPerSecond == Storage::kMinDownloadQueueRate
		&& persistedRates->jobs.back().queue->bytesPerSecond == Storage::kMaxDownloadQueueRate
		&& Storage::PendingDownloadManuallyPaused(persistedRates->jobs.front()),
		"limits restore from V4 alongside explicit manual intent");
	auto reopened = Sink(current->jobs.front().file);
	Check(reopened.open(true, partial.stagingIdentity) == Result::Ok
		&& reopened.committed().testBit(0) && !reopened.committed().testBit(1)
		&& reopened.suspend() == Result::Ok, "protected checkpoint still verifies after migration");
	auto admitted = *current;
	admitted.jobs.back().queue->deferred = false;
	Check(Storage::CommitPendingDownloadRegistry(*current, std::move(admitted), write),
		"publish admission before creating the new stage");
	const auto interrupted = Storage::ParsePendingDownloads(owner, Read(registryPath));
	const auto deferred = Sink(newJob.file);
	Check(interrupted && interrupted->jobs.back().state == State::Initializing
		&& !interrupted->jobs.back().queue->deferred
		&& Storage::PendingDownloadNeedsInspection(interrupted->jobs.back())
		&& !QFileInfo::exists(deferred.stagingPath()) && !QFileInfo::exists(deferred.checkpointPath()),
		"restart between durable admission and stage identification");
	auto removed = Storage::PendingDownloadRegistry{ { partial } };
	Check(Storage::CommitPendingDownloadRegistry(*current, std::move(removed), write),
		"later registry update after managed rows retire");
	const auto sticky = Storage::ParsePendingDownloads(owner, Read(registryPath));
	Check(sticky && sticky->queueFormat && !Storage::HasPendingDownloadQueue(sticky->jobs),
		"V4 envelope survives retirement of the final metadata record");
}

void TestCreationRecovery(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"reserved.bin"_s, 2 * kPart);
	auto identity = QByteArray();
	{
		auto staged = Sink(job);
		Check(!QFileInfo::exists(staged.stagingPath())
			&& !QFileInfo::exists(staged.checkpointPath()), "registry reservation has no artifact");
		Check(staged.open(false, {}, true) == Result::Ok, "create before staging identity commit");
		identity = staged.identity();
		Check(!identity.isEmpty() && !QFileInfo::exists(staged.checkpointPath()),
			"initial checkpoint deferred");
	}
	{
		auto unknown = Sink(job);
		Check(unknown.open(false, {}, true) != Result::Ok
			&& unknown.purge({}) == Result::Replaced,
			"unregistered staging identity cannot be adopted or removed");
		Check(QFileInfo::exists(unknown.stagingPath()), "unknown stage is preserved");
	}
	{
		auto known = Sink(job);
		Check(known.inspectForResume({}) == Result::Replaced
			&& known.inspectForResume(identity) == Result::InvalidCheckpoint,
			"missing checkpoint requires registered initializing state");
		Check(known.inspectForResume(identity, true) == Result::Ok
			&& !QFileInfo::exists(known.checkpointPath()),
			"startup recognizes a registered empty stage without publishing a checkpoint");
		Check(known.open(true, identity, false, true) == Result::Ok
			&& known.committed().count(true) == 0, "registered empty stage can initialize checkpoint");
		Check(known.suspend() == Result::Ok, "preserve initialized stage");
	}
	{
		auto recovered = Sink(job);
		Check(recovered.open(true, identity) == Result::Ok
			&& recovered.committed().count(true) == 0, "reopen first checkpoint after restart");
		Check(recovered.purge(identity) == kOwnedCleanup, "reconcile interrupted cancellation");
#ifndef Q_OS_WIN
		Check(QFile::remove(recovered.stagingPath()) && QFile::remove(recovered.checkpointPath()),
			"fixture operator clears deferred artifacts");
#endif
	}
	auto missing = Sink(job);
	Check(missing.open(true, identity) == Result::Missing
		&& !QFileInfo::exists(missing.stagingPath()), "never recreate known missing staging");
	Check(missing.purge(identity) == Result::Ok, "cancellation cleanup is idempotent");
}

void TestPublicationRecovery(const QTemporaryDir &dir) {
	const auto job = Job(dir, u"recover-publish.bin"_s, kPart + 3);
	const auto head = QByteArray(kPart, 'p');
	const auto body = head + "end";
	auto identity = QByteArray();
	{
		auto stage = Sink(job);
		Check(stage.open(false) == Result::Ok
			&& stage.write(0, head) == Result::Ok
			&& stage.write(kPart, "end") == Result::Ok
			&& stage.preparePublish() == Result::Ok, "crash boundary before rename");
		identity = stage.identity();
	}
	{
		auto recovered = Sink(job);
		Check(recovered.inspectPublished(identity) == Result::Missing,
			"never report completion before rename");
		Check(recovered.open(true, identity) == Result::Ok
			&& recovered.committed().count(true) == 2, "all offsets already committed");
		auto requests = Storage::PersistentDownloadRequests();
		requests.reset(recovered.committed());
		Check(requests.empty(), "publication retry needs no network bytes");
		Check(recovered.publish(true) == Result::Ok
			&& QFileInfo::exists(recovered.checkpointPath()), "retain proof after rename");
	}
	{
		auto after = Sink(job);
		Check(after.inspectPublished(identity) == Result::Ok, "crash boundary after rename");
		Check(Sha256(Read(job.destination)) == Sha256(body), "recovered final SHA-256");
		Check(after.purge(identity) == kOwnedCleanup
			&& QFileInfo::exists(after.checkpointPath()) == (kOwnedCleanup != Result::Ok),
			"completed history follows platform sidecar cleanup policy");
		Check(after.matchesPublished(identity) && QFileInfo::exists(job.destination),
			"idempotent cleanup retains completed file");
	}
	Check(QFile::rename(job.destination, dir.filePath(u"keep-complete.bin"_s)),
		"move verified completed fixture");
	Put(job.destination, body);
	auto unrelated = Sink(job);
	Check(unrelated.inspectPublished(identity) == Result::Replaced
		&& !unrelated.matchesPublished(identity), "same bytes with different identity are unrelated");
}

void TestStreamingAttachment() {
	using namespace Media::Streaming;
	auto file = DownloadAttachment();
	auto remote = PartRequestOwners();
	auto order = SharedRequestOrder();
	using Consumer = PartRequestOwners::Consumer;
	using Offset = PartRequestOwners::Offset;
	for (auto i = 0; i != 4; ++i) {
		Check(!order.takeDownload(true, true), "playback has the first four shared scheduling turns");
	}
	Check(order.takeDownload(true, true) && order.takeDownload(false, true)
		&& !order.takeDownload(true, false), "download is serviced during continued playback");
	const auto start = file.attach();
	const auto seek = quint32(1) << 31;
	const auto last = seek + 3 * kPart;
	remote.add(Consumer::Playback, seek);
	remote.add(Consumer::Playback, seek + kPart);
	Check(file.request(start, last) && file.request(start, seek),
		"first attachment accepts nonzero, noncontiguous and descending offsets");
	Check(!file.request(start, last), "duplicate attachment request is ignored");
	remote.add(Consumer::Download, last);
	remote.add(Consumer::Download, seek);
	Check(file.detach(start), "pause detaches its generation");
	Check(remote.detach(Consumer::Download) == std::set<Offset>{ last },
		"pause cancels only the download-only network offset");
	Check(remote.contains(Consumer::Playback, seek)
		&& remote.contains(Consumer::Playback, seek + kPart),
		"playback and seek requests survive pausing the download");

	const auto resumed = file.attach();
	Check(resumed != start && file.request(resumed, seek) && file.request(resumed, last),
		"reattach starts a new generation");
	Check(!file.consume(start, seek) && !file.detach(start) && !file.request(start, last),
		"queued delivery, detach and request from past generation are rejected");
	remote.add(Consumer::Download, seek);
	remote.add(Consumer::Download, last);
	Check(remote.detach(Consumer::Playback) == std::set<Offset>{ seek + kPart },
		"stopping playback leaves shared and download-only offsets scheduled");
	Check(remote.contains(Consumer::Download, seek), "shared request survives closing playback");
	Check(file.consume(resumed, last) && !file.consume(resumed, last),
		"one accepted delivery per offset per attachment");
	Check(remote.release(Consumer::Download, last)
		&& !remote.release(Consumer::Download, last), "transport accounting released once");
	Check(file.detach(resumed) && !file.consume(resumed, seek),
		"late delivery cannot apply after terminal cancellation");
	Check(remote.detach(Consumer::Download) == std::set<Offset>{ seek },
		"the last remaining download offset is released");
}

void TestStreamedCheckpoint(const QTemporaryDir &dir) {
	using namespace Media::Streaming;
	const auto fixture = Job(dir, u"streamed-chunks.bin"_s, 2 * kPart + 7);
	const auto first = QByteArray(kPart, 'a');
	const auto second = QByteArray(kPart, 'b');
	const auto tail = QByteArray(7, 'c');
	auto attachment = DownloadAttachment();
	const auto initial = attachment.attach();
	Check(attachment.request(initial, 0)
		&& attachment.request(initial, kPart)
		&& attachment.request(initial, 2 * kPart), "request initial streaming batch");
	auto identity = QByteArray();
	{
		auto sink = Sink(fixture);
		Check(sink.open(false) == Result::Ok, "create streaming staging file");
		identity = sink.identity();
		Check(IsCompletePart(fixture.size, 2 * kPart, tail.size(), kPart)
			&& attachment.consume(initial, 2 * kPart)
			&& sink.write(2 * kPart, tail) == Result::Ok, "accept cached short tail out of order");
		Check(!IsCompletePart(fixture.size, kPart, 7, kPart)
			&& attachment.pending(initial, kPart), "invalid cached chunk cannot satisfy a request");
		Check(!attachment.consume(initial, 2 * kPart)
			&& attachment.consume(initial, 0)
			&& sink.write(0, first) == Result::Ok, "ignore duplicate before writing");
		Check(sink.committed().count(true) == 0 && sink.suspend() == Result::Ok,
			"written streaming bytes become durable after checkpoint");
		Check(sink.committedSize() == kPart + tail.size(), "durable bytes include short tail");
	}
	Check(attachment.detach(initial), "suspend streaming batch");
	auto sink = Sink(fixture);
	Check(sink.open(true, identity) == Result::Ok, "reopen streaming checkpoint");
	Check(sink.committedSize() == kPart + tail.size(), "reopen reports verified durable bytes");
	auto offsets = Storage::PersistentDownloadRequests();
	offsets.reset(sink.committed());
	const auto resumed = attachment.attach();
	const auto missing = offsets.take();
	Check(missing == kPart && offsets.empty()
		&& attachment.request(resumed, missing), "resume only the missing middle offset");
	Check(!attachment.consume(initial, missing) && attachment.consume(resumed, missing)
		&& sink.write(missing, second) == Result::Ok, "write only the current attachment delivery");
	Check(sink.publish() == Result::Ok
		&& Sha256(Read(fixture.destination)) == Sha256(first + second + tail),
		"persistent streaming fixture publishes the expected SHA-256");
}

void TestStreamingMaximumOffsets() {
	using namespace Media::Streaming;
	const auto limit = qint64(4000) * 1024 * 1024;
	const auto boundary = qint64(1) << 31;
	const auto size = limit - 11;
	const auto last = limit - kPart;
	auto covered = QBitArray(limit / kPart, true);
	for (const auto offset : { boundary - kPart, boundary, boundary + kPart, last }) {
		covered.clearBit(offset / kPart);
	}
	auto requests = Storage::PersistentDownloadRequests();
	requests.reset(std::move(covered));
	for (const auto offset : { boundary - kPart, boundary, boundary + kPart, last }) {
		Check(requests.take() == offset, "preserve 64-bit signed-boundary and maximum offsets");
		Check(IsCompletePart(size, offset, (offset == last) ? kPart - 11 : kPart, kPart),
			"accept exact actual size at large offset");
	}
	Check(requests.empty() && !IsCompletePart(size, last, kPart, kPart)
		&& !IsCompletePart(size, limit, 0, kPart), "reject oversized final part and past end");
}

void TestDownloadActions() {
	using Status = Storage::DownloadStatus;
	using Action = Storage::DownloadAction;
	const auto allows = [](Status status, Action action) {
		return Storage::AllowsDownloadAction(true, status, action);
	};
	Check(allows(Status::Downloading, Action::Pause)
		&& allows(Status::Resolving, Action::Pause)
		&& allows(Status::Resuming, Action::Pause), "pause active and queued downloads");
	Check(allows(Status::Paused, Action::Resume)
		&& allows(Status::Interrupted, Action::Resume)
		&& allows(Status::Waiting, Action::Resume)
		&& allows(Status::Failed, Action::Resume), "resume and retry eligible states");
	Check(!allows(Status::Pausing, Action::Resume)
		&& !allows(Status::Verifying, Action::Resume)
		&& !allows(Status::Unavailable, Action::Resume)
		&& !allows(Status::Finalizing, Action::Cancel), "transitional action restrictions");
	for (const auto action : { Action::Pause, Action::Resume, Action::Cancel }) {
		Check(!allows(Status::Completed, action) && !allows(Status::Cancelling, action)
			&& !Storage::AllowsDownloadAction(false, Status::Downloading, action),
			"completed, cancelled and unsupported rows are ineligible");
	}
	Check(Storage::PendingDownloadTransition(
		Storage::PendingDownloadState::Interrupted,
		Storage::PendingDownloadState::Paused), "queued interruption can become manual pause");

	const auto first = Storage::PendingDownloadId{ 42, QUuid::createUuid() };
	const auto second = Storage::PendingDownloadId{ 42, QUuid::createUuid() };
	const auto other = Storage::PendingDownloadId{ 43, first.job };
	const auto snapshot = Storage::ScopedDownloadIds(42, { first, other, second, first, {} });
	Check(snapshot.size() == 2 && snapshot.front() == first && snapshot.back() == second,
		"stable selected identities are deduplicated within the requested account");
	Check(Storage::ScopedDownloadIds(43, snapshot).empty()
		&& Storage::ScopedDownloadIds(42, {}).empty(), "changed account and empty selection");
	auto states = std::array{ Status::Downloading, Status::Paused };
	const auto count = [&](Action action) {
		return std::count_if(states.begin(), states.end(), [&](Status state) {
			return allows(state, action);
		});
	};
	Check(count(Action::Pause) == 1 && count(Action::Resume) == 1
		&& count(Action::Cancel) == 2, "mixed selection supports only eligible actions");
	states[0] = Status::Completed;
	states[1] = Status::Cancelling;
	Check(count(Action::Pause) == 0 && count(Action::Resume) == 0
		&& count(Action::Cancel) == 0, "revalidating before dispatch skips completed and cancelled jobs");
}

void TestDownloadPresentation() {
	using Status = Storage::DownloadStatus;
	using Filter = Storage::DownloadFilter;
	auto matches = [](Status status, Filter filter, QStringView name, QStringView query) {
		return Storage::MatchesDownloadFilter(status, filter)
			&& Storage::MatchesDownloadName(name, query);
	};
	const auto filename = u"RÉSUMÉ α (Final).MP4"_s;
	Check(matches(Status::Paused, Filter::Paused, filename, u"résumé α"_s)
		&& matches(Status::Paused, Filter::All, filename, u").mp4"_s)
		&& !matches(Status::Paused, Filter::Completed, filename, u"mp4"_s)
		&& !matches(Status::Downloading, Filter::Active, filename, u".zip"_s),
		"case-insensitive Unicode and punctuation match combined with status");
	Check(Storage::MatchesDownloadFilter(Status::Verifying, Filter::Active)
		&& Storage::MatchesDownloadFilter(Status::Waiting, Filter::Interrupted)
		&& Storage::MatchesDownloadFilter(Status::Unavailable, Filter::Failed),
		"transitional filter buckets");
	auto found = 0;
	for (auto i = 0; i != 4096; ++i) {
		found += matches((i % 2) ? Status::Completed : Status::Interrupted,
			Filter::Completed, filename, u".MP4"_s);
	}
	Check(found == 2048, "large mixed history filter yields the expected count");

	auto total = Storage::DownloadByteTotals();
	const auto gib = qint64(1) << 30;
	total.add(3 * gib, 4 * gib);
	total.add(0, gib);
	total.add(gib, 0);
	Check(total.written == 3 * gib && total.total == 5 * gib
		&& total.percent() == 60, "aggregate uses byte weights and skips unknown sizes");
	auto rate = Storage::DownloadRate();
	rate.accept(kPart, 1000);
	Check(rate.rate(1200) == 0, "speed waits for a sample window");
	rate.accept(kPart, 1500);
	const auto measured = rate.rate(1500);
	Check(measured == 2 * kPart
		&& Storage::DownloadEta(3 * gib, 4 * gib, measured) == (gib / measured),
		"speed and ETA use monotonic samples and 64-bit remaining bytes");
	Check(rate.rate(3500) == 0 && !Storage::DownloadEta(0, 4 * gib, 0),
		"stale or missing estimates are hidden");
	rate.accept(kPart, 4000);
	Check(rate.rate(4000) == 0, "transfer after idle starts a fresh sample");
}

void TestDownloadProgressRefresh() {
	using namespace Storage;
	const auto fullCircle = 360 * 16;
	const auto previous = DownloadProgressFraction(20, 100);
	const auto next = DownloadProgressFraction(30, 100);
	Check(AnimateDownloadProgress(20, 100, 30, 100, true),
		"confirmed growth can animate at a fixed total");
	Check(!AnimateDownloadProgress(20, 100, 20, 100, true)
		&& !AnimateDownloadProgress(20, 100, 19, 100, true)
		&& !AnimateDownloadProgress(20, 100, 30, 120, true)
		&& !AnimateDownloadProgress(20, 100, 30, 100, false),
		"unchanged progress, corrections and disabled animations do not restart a tween");
	Check(DownloadProgressArcLength((previous + next) / 2, next, fullCircle)
		== fullCircle / 4,
		"the ring can show intermediate progress during a confirmed advance");
	Check(DownloadProgressArcLength(next, previous, fullCircle)
		== fullCircle / 5
		&& DownloadProgressArcLength(1., 1., fullCircle) == fullCircle - fullCircle / 100
		&& DownloadProgressFraction(30, 0) == 0.,
		"the ring honors corrections, remains open until completion and handles unknown totals");

	auto first = DownloadByteTotals();
	auto second = DownloadByteTotals();
	for (auto i = 0; i != 60; ++i) {
		first.add((i < 10) ? 20 : 0, 100);
	}
	for (auto i = 0; i != 70; ++i) {
		second.add((i < 30) ? 20 : 0, 100);
	}
	auto all = DownloadByteTotals();
	all.add(first.written, first.total);
	all.add(second.written, second.total);
	for (auto i = 0; i != 8; ++i) {
		auto &account = (i < 5) ? first : second;
		account.replaceWritten(20, 24);
		all.replaceWritten(20, 24);
	}
	Check(first.written == 220 && second.written == 612 && all.written == 832
		&& all.total == 13000,
		"eight changed jobs update two existing account snapshots with 130 pending files");
	first.replaceWritten(24, 24);
	all.replaceWritten(24, 24);
	first.replaceWritten(24, 10);
	all.replaceWritten(24, 10);
	Check(first.written == 206 && second.written == 612 && all.written == 818,
		"duplicate events and recovery corrections preserve aggregate accounting");
}

void TestDownloadPreferences() {
	using Preference = Storage::DownloadPreference;
	auto prefs = QMap<QByteArray, QByteArray>();
	const auto key = [](Preference preference) {
		const auto name = Storage::DownloadPreferenceKey(preference);
		return QByteArray(name.data(), name.size());
	};
	const auto read = [&] {
		return Storage::ReadDownloadPreferences([&](std::string_view name) {
			return prefs.value(QByteArray(name.data(), name.size()));
		});
	};
	const auto defaults = read();
	Check(!defaults.enabled && !defaults.startupResume
		&& defaults.confirmCancellation && defaults.pendingIndicator
		&& !defaults.advancedEnabled && !defaults.manualQueue,
		"pre-Milestone 5 profile receives explicit defaults");

	prefs.insert("unrelated.preference", "unchanged");
	prefs.insert(key(Preference::Enabled), Storage::DownloadBooleanValue(true));
	prefs.insert(key(Preference::StartupResume), Storage::DownloadBooleanValue(true));
	prefs.insert(key(Preference::ConfirmCancellation), Storage::DownloadBooleanValue(false));
	prefs.insert(key(Preference::PendingIndicator), Storage::DownloadBooleanValue(false));
	prefs.insert(key(Preference::AdvancedEnabled), Storage::DownloadBooleanValue(true));
	prefs.insert(key(Preference::ManualQueue), Storage::DownloadBooleanValue(true));

	auto serialized = QByteArray();
	{
		auto stream = QDataStream(&serialized, QIODevice::WriteOnly);
		stream << quint32(prefs.size());
		for (auto i = prefs.cbegin(); i != prefs.cend(); ++i) {
			stream << i.key() << i.value();
		}
		Check(stream.status() == QDataStream::Ok, "write preference map fixture");
	}
	prefs.clear();
	{
		auto stream = QDataStream(serialized);
		auto count = quint32();
		stream >> count;
		for (auto i = quint32(); i != count; ++i) {
			auto savedKey = QByteArray();
			auto value = QByteArray();
			stream >> savedKey >> value;
			prefs.insert(savedKey, value);
		}
		Check(stream.status() == QDataStream::Ok && stream.atEnd(), "read preference map fixture");
	}
	const auto saved = read();
	Check(saved.enabled && saved.startupResume
		&& !saved.confirmCancellation && !saved.pendingIndicator
		&& saved.advancedEnabled && saved.manualQueue
		&& prefs.value("unrelated.preference") == "unchanged",
		"settings round-trip preserves unrelated preferences");

	prefs.insert(key(Preference::Enabled), "true");
	prefs.insert(key(Preference::ConfirmCancellation), "2");
	const auto invalid = read();
	Check(!invalid.enabled && invalid.startupResume && invalid.confirmCancellation,
		"malformed entries affect only their own defaults");
	for (const auto preference : { Preference::Enabled, Preference::StartupResume,
			Preference::ConfirmCancellation, Preference::PendingIndicator,
			Preference::AdvancedEnabled, Preference::ManualQueue }) {
		prefs.remove(key(preference));
	}
	const auto reset = read();
	Check(!reset.enabled && !reset.startupResume && reset.confirmCancellation
		&& reset.pendingIndicator && !reset.advancedEnabled && !reset.manualQueue
		&& prefs.value("unrelated.preference") == "unchanged",
		"removing settings restores only download defaults");
}

void TestDownloadOverridesAndPolicy() {
	using Override = Storage::DownloadOverride;
	using State = Storage::PendingDownloadState;
	const auto parse = Storage::ParseDownloadOverride;
	Check(parse(false, "1") == Override::Absent
		&& parse(true, "0") == Override::Disabled
		&& parse(true, "1") == Override::Enabled
		&& parse(true, "") == Override::Invalid
		&& parse(true, " 1") == Override::Invalid
		&& parse(true, "true") == Override::Invalid,
		"overrides distinguish missing, explicit off, explicit on, and invalid");
	const auto persisted = Storage::DownloadPreferences{ .enabled = true, .startupResume = true };
	const auto disabled = Storage::ResolveDownloadActivation(persisted, {
		.enabled = Override::Disabled,
		.startupResume = Override::Enabled,
	});
	const auto invalid = Storage::ResolveDownloadActivation(persisted, {
		.enabled = Override::Invalid,
		.startupResume = Override::Invalid,
	});
	const auto cleared = Storage::ResolveDownloadActivation(persisted, {});
	const auto manual = Storage::ResolveDownloadActivation({}, { .enabled = Override::Enabled });
	const auto startupOff = Storage::ResolveDownloadActivation(persisted, {
		.startupResume = Override::Disabled,
	});
	Check(!disabled.enabled && !disabled.startupResume
		&& invalid.enabled && invalid.startupResume && cleared.enabled && cleared.startupResume
		&& manual.enabled && !manual.startupResume && startupOff.enabled && !startupOff.startupResume,
		"valid overrides take precedence without rewriting preferences");
	Check(!Storage::ResolveDownloadActivation({ .startupResume = true }, {}).startupResume,
		"the saved startup choice can exist while the effective feature is off");
	Check(!Storage::DownloadOverrideValue(Override::Absent).value_or(false)
		&& !Storage::DownloadOverrideValue(Override::Invalid).value_or(false)
		&& Storage::DownloadOverrideValue(Override::Enabled).value_or(false),
		"tracing is explicit and defaults to off");
	Check(Storage::PendingDownloadMayAutoResume(State::Downloading)
		&& Storage::PendingDownloadMayAutoResume(State::Interrupted)
		&& Storage::PendingDownloadMayAutoResume(State::Finalizing)
		&& !Storage::PendingDownloadMayAutoResume(State::Paused)
		&& !Storage::PendingDownloadMayAutoResume(State::Unavailable)
		&& !Storage::PendingDownloadMayAutoResume(State::Cancelling),
		"restoring jobs preserves manual pause and terminal intent");

	Check(Storage::ConfirmDownloadCancellation(true, false, true)
		&& Storage::ConfirmDownloadCancellation(true, true, false)
		&& !Storage::ConfirmDownloadCancellation(true, false, false)
		&& !Storage::ConfirmDownloadCancellation(false, false, true),
		"individual preference and mandatory bulk confirmation are independent");
	Check(Storage::ShowDownloadIndicatorEntry(false, true, false)
		&& Storage::ShowDownloadIndicatorEntry(true, true, false)
		&& Storage::ShowDownloadIndicatorEntry(true, false, true)
		&& !Storage::ShowDownloadIndicatorEntry(true, false, false),
		"hide idle pending entries without hiding active and ordinary transfers");

	Check(Storage::IsPendingDownloadArtifactName(u".64gram-003d241d-d0e8-43a8-9c35-63b2d944274b.part"_s)
		&& Storage::IsPendingDownloadArtifactName(u".64GRAM-003D241D-D0E8-43A8-9C35-63B2D944274B.PART.RESUME"_s)
		&& Storage::IsPendingDownloadArtifactName(u".64gram-003d241d-d0e8-43a8-9c35-63b2d944274b.part.resume.previous"_s)
		&& !Storage::IsPendingDownloadArtifactName(u"movie.part"_s)
		&& !Storage::IsPendingDownloadArtifactName(u".64gram-example.part"_s),
		"saved download names cannot claim the application-owned staging namespace");
#ifdef Q_OS_WIN
	Check(Storage::IsPendingDownloadArtifactName(u".64gram-003d241d-d0e8-43a8-9c35-63b2d944274b.part. "_s)
		&& Storage::IsPendingDownloadArtifactName(u".64gram-003d241d-d0e8-43a8-9c35-63b2d944274b.part:other"_s),
		"Windows alternate filename spellings cannot claim staging files");
#endif
}

void TestManagedBandwidthBucket() {
	using namespace Storage;
	const auto chunk = kBandwidthChunk;
	auto bucket = DownloadBandwidthBucket(kMinDownloadQueueRate, 100);
	Check(bucket.capacity() == chunk && bucket.wait(chunk, 100) == 4000,
		"finite buckets start empty and fit one full Telegram request");
	Check(bucket.wait(chunk, 101) == 3999 && bucket.wait(chunk, 500) == 3600,
		"millisecond refill retains fractional byte credit");
	Check(bucket.wait(chunk, -1) == 3600 && bucket.wait(chunk, 4100) == 0,
		"backward readings add no credit and minimum rate wakes at four seconds");
	bucket.spend(chunk);
	Check(bucket.wait(chunk, 4100) == 4000, "a transmitted chunk spends the full requested limit");
	bucket.setRate(kMinDownloadQueueRate * 2, 5100);
	Check(bucket.wait(chunk, 5100) == 1500, "raising a cap preserves earned credit");
	bucket.setRate(kMaxDownloadQueueRate, 6600);
	Check(bucket.wait(bucket.capacity(), std::numeric_limits<qint64>::max()) == 0
		&& bucket.capacity() == 4 * 1024 * 1024, "long idle safely saturates the maximum burst");
	bucket.setRate(kMinDownloadQueueRate, std::numeric_limits<qint64>::max());
	Check(bucket.capacity() == chunk && bucket.outstandingLimit() == chunk
		&& bucket.wait(chunk, std::numeric_limits<qint64>::max()) == 0,
		"reducing finite rate clamps credit and outstanding windows");
	bucket.setRate(0, std::numeric_limits<qint64>::max());
	Check(bucket.wait(10 * chunk, std::numeric_limits<qint64>::max()) == 0,
		"unlimited skips the rate check");
	bucket.setRate(kMinDownloadQueueRate, std::numeric_limits<qint64>::max());
	Check(bucket.wait(chunk, std::numeric_limits<qint64>::max()) == 4000,
		"unlimited time cannot accumulate a new finite burst");

	auto meter = DownloadBandwidthBucket(kMinDownloadQueueRate, 0);
	auto sent = qint64(0);
	for (auto now = qint64(0); now <= 20000; now += 37) {
		if (!meter.wait(chunk, now)) {
			meter.spend(chunk);
			sent += chunk;
		}
		Check(sent * 1000 <= now * kMinDownloadQueueRate,
			"admitted bytes stay inside the empty-bucket prefix envelope");
	}
}

void TestManagedBandwidthReservations() {
	using namespace Storage;
	const auto chunk = kBandwidthChunk;
	auto bandwidth = DownloadBandwidth();
	auto a = bandwidth.createJob(kMinDownloadQueueRate, 0);
	auto b = bandwidth.createJob(0, 0);
	bandwidth.setGlobalRate(2 * kMinDownloadQueueRate, 0);
	Check(a->sequence < b->sequence && !bandwidth.reserve(a, 2000),
		"an individual rejection consumes neither application tokens nor a slot");
	auto unsent = bandwidth.reserve(b, 2000);
	Check(unsent && bandwidth.outstanding() == chunk && !bandwidth.reserve(b, 2000),
		"global outstanding window spans accounts and DCs");
	Check(unsent->settle().attempts == 0 && unsent->settle().attempts == 0
		&& unsent->transmit(2000) == -1 && bandwidth.outstanding() == 0,
		"unsent cancellation and late replays settle a request exactly once");
	auto first = bandwidth.reserve(a, 4000);
	Check(first && first->transmit(4000) == 0, "both rate scopes allow the same payload attempt");
	first->park();
	Check(bandwidth.outstanding() == 0 && first->transmit(6000) == 2000,
		"server-delayed work releases outstanding capacity and needs current tokens");
	auto second = bandwidth.reserve(b, 6000);
	Check(second && second->transmit(6000) == 0 && first->transmit(8000) == -2
		&& bandwidth.hasWaitingForSlot(), "replay waits for an actual slot release");
	Check(second->settle().managedResponse && first->transmit(8000) == 0
		&& !bandwidth.hasWaitingForSlot(), "current tokens and a released slot allow the replay");
	const auto settled = first->settle();
	Check(settled.attempts == 2 && settled.managedResponse && bandwidth.outstanding() == 0
		&& !bandwidth.reserve(b, 8000), "replaying pays again and settlement never refunds sent credit");

	bandwidth.setGlobalRate(0, 9000);
	auto shared = bandwidth.reserve(b, 9000);
	Check(shared != nullptr, "unlimited accounts reserve only outstanding ownership");
	shared->promotePlayback();
	Check(shared->transmit(9000) == 0 && !shared->settle().managedResponse
		&& bandwidth.outstanding() == 0, "playback owns an unsent shared offset without a bandwidth charge");
	auto pending = bandwidth.reserve(b, 10000);
	Check(pending != nullptr, "a disconnected transport can own a pending reservation");
	bandwidth.setGlobalRate(kMinDownloadQueueRate, 12000);
	Check(pending->transmit(12000) == 4000 && pending->transmit(16000) == 0,
		"rate reduction applies before any unsent request reaches the transport");
	const auto resumed = pending->settle();
	Check(resumed.attempts == 1 && resumed.lastTransmit == 16000,
		"only authorized transmission is counted, and timing excludes the gate delay");

	auto cold = bandwidth.reserve(a, 20000);
	Check(cold && !bandwidth.reserve(b, 20000),
		"a cold session temporarily holds the finite global request slot");
	auto warm = bandwidth.reserve(b, 21000);
	Check(warm && warm->transmit(21000) == 0 && cold->transmit(21000) == -2,
		"an expired unsent claim redistributes credit to another route");
	Check(warm->settle().managedResponse && cold->transmit(21000) == 4000,
		"the cold route must reacquire current credit once it can send");
	Check(cold->settle().attempts == 0 && bandwidth.outstanding() == 0,
		"cancelling an expired unsent claim releases no extra capacity");
}

void TestManagedBandwidthMeter() {
	using namespace Storage;
	auto meter = DownloadBandwidthMeter();
	meter.add(kBandwidthChunk, 0);
	Check(!meter.speed(1000), "one useful delivery cannot establish a meaningful speed");
	meter.add(kBandwidthChunk, 4000);
	Check(meter.speed(4000) == kMinDownloadQueueRate && meter.speed(7500) > 0,
		"sparse minimum-rate chunks produce a measurement that survives the next interval");
	Check(meter.usefulSpeed(7500) > 0 && meter.usefulSpeed(12000) == 0,
		"a slow download retains its estimate between expected deliveries but loses it when stalled");
	meter.add(0, 19000);
	Check(!meter.speed(20000), "zero-byte or duplicate deliveries do not extend the window");
	meter.reset();
	Check(!meter.speed(4000), "no rate or ETA state survives an explicit transfer reset");
	for (auto at = 4000; at <= 6000; at += 100) {
		meter.add(kBandwidthChunk, at);
	}
	Check(meter.usefulSpeed(6100) > 0 && meter.usefulSpeed(8000) == 0
		&& meter.usefulSpeed(14000) == 0 && meter.speed(8000) > 0,
		"a stalled fast transfer hides its useful rate without altering the network meter");
	Check(ParseDownloadBandwidth(u"32"_s, 1024) == kMinDownloadQueueRate
		&& ParseDownloadBandwidth(u"256"_s, 1024 * 1024) == kMaxDownloadQueueRate
		&& ParseDownloadBandwidth(u"0"_s) == 0
		&& !ParseDownloadBandwidth(u"31"_s, 1024)
		&& !ParseDownloadBandwidth(u"257"_s, 1024 * 1024)
		&& !ParseDownloadBandwidth(u"999999999999999999999"_s)
		&& !ParseDownloadBandwidth(u"32.5"_s, 1024)
		&& !ParseDownloadBandwidth(u"-32"_s, 1024),
		"settings accept canonical binary rates and reject invalid values before multiplication");
}

void TestManagedReplayRecovery() {
	using namespace Storage;
	auto budget = DownloadBandwidth();
	auto job = budget.createJob(0, 1000);
	auto other = budget.createJob(0, 1000);
	auto rpc = budget.reserve(job, 1000, true);
	Check(rpc != nullptr && rpc->canDrain(), "queued request is safe to drain");
	Check(rpc->setRouteAllowed(false, true) && rpc->transmit(1100) == -2,
		"a reserved but unsent request needs strict routed capacity");
	Check(rpc->setRouteAllowed(true, true) && rpc->transmit(1200) == 0
		&& !rpc->canDrain(), "first worker authorization makes the result uncertain");
	Check(rpc->setRouteAllowed(false, true) && rpc->transmit(1300) == 0,
		"authorized route owner can replay outstanding work while fresh work waits");
	rpc->park();
	Check(rpc->canDrain() && !budget.outstanding(),
		"a parsed retry error safely releases the outstanding slot");
	rpc->deferUntil(15000);
	rpc->deferUntil(14000);
	rpc->promotePlayback();
	Check(rpc->transmit(14999) == 1 && !budget.outstanding(),
		"playback takeover and an earlier observation cannot shorten the native deadline");
	rpc->setSaveOwner(job);
	Check(rpc->transmit(15000) == -2 && !budget.outstanding(),
		"an answered RPC needs strict capacity again after the deadline");
	Check(rpc->setRouteAllowed(true, true) && rpc->transmit(15000) == 0,
		"the same logical RPC reacquires capacity at the new attempt");
	budget.revoke(*job);
	Check(rpc->transmit(16000) == -1 && !budget.reserve(job, 16000),
		"releasing a permit fences its serialized generation and new attempts");
	const auto end = rpc->settle();
	Check(end.attempts == 3 && end.managedResponse && end.lastTransmit == 15000
		&& rpc->transmittedAt().size() == 3 && !rpc->settle().attempts
		&& budget.outstanding() == 0 && !budget.hasWaitingForSlot(),
		"retry, revocation, and duplicate settlement release capacity exactly once");
	auto independent = budget.reserve(other, 16000);
	Check(independent && independent->transmit(16000) == 0,
		"one account's revocation leaves an unrelated job eligible");
	Check(independent->settle().managedResponse, "independent response settles normally");
}

void TestManagedPlaybackRecovery() {
	using namespace Storage;
	using Owners = Media::Streaming::PartRequestOwners;
	auto budget = DownloadBandwidth();
	auto job = budget.createJob(kMinDownloadQueueRate, 0);
	auto rpc = budget.playback(0);
	Check(rpc->transmit(0) == 0 && !budget.outstanding(), "playback spends no managed capacity");
	rpc->setSaveOwner(job, true);
	rpc->setSaveOwner(job);
	Check(rpc->transmit(1000) == 3000 && !budget.outstanding(),
		"seek-away makes the retained offset a rate-limited save");
	Check(rpc->transmit(4000) == 0 && budget.outstanding() == kBandwidthChunk,
		"replay charges the save bucket after playback leaves");
	const auto raced = rpc->settle();
	Check(raced.attempts == 1 && raced.ambiguousResponse
		&& raced.playbackResponse && !raced.managedResponse && !budget.outstanding(),
		"a reply with unresolved attempts on both sides is reported as ambiguous once");
	auto answered = budget.reserve(job, 8000);
	Check(answered && answered->transmit(8000) == 0, "managed attempt selected first");
	answered->park();
	answered->setSaveOwner(job, true);
	Check(answered->transmit(8001) == 0, "definitive error permits native playback replay");
	const auto playback = answered->settle();
	Check(playback.attempts == 1 && playback.playbackResponse
		&& !playback.ambiguousResponse && !playback.managedResponse,
		"the error resolves prior attempt attribution without refunding it");

	auto owners = Owners();
	owners.add(Owners::Consumer::Playback, 0);
	owners.add(Owners::Consumer::Playback, 1);
	owners.add(Owners::Consumer::Download, 1);
	owners.add(Owners::Consumer::Download, 2);
	auto shared = std::set<Owners::Offset>();
	Check(owners.detach(Owners::Consumer::Playback, &shared) == std::set<Owners::Offset>{ 0 }
		&& shared == std::set<Owners::Offset>{ 1 }
		&& owners.contains(Owners::Consumer::Download, 1),
		"stopping playback cancels only its exclusive offset and returns shared work");
	owners.add(Owners::Consumer::Playback, 2);
	shared.clear();
	Check(owners.detach(Owners::Consumer::Download, &shared) == std::set<Owners::Offset>{ 1 }
		&& shared == std::set<Owners::Offset>{ 2 }
		&& owners.contains(Owners::Consumer::Playback, 2),
		"stopping the save leaves shared playback ownership intact");
}

void TestManagedRetryPersistence() {
	using namespace Storage;
	const auto account = quint64(17);
	const auto now = qint64(1800000000000);
	const auto deadlines = DownloadRetryDeadlines{
		{ 10, now + 60000 }, { 11, now - 1 },
	};
	const auto encoded = EncodeDownloadRetryDeadlines(account, deadlines, now);
	for (const auto clock : { now, now - 9000000, now + 9000000 }) {
		Check(DecodeDownloadRetryDeadlines(encoded, account, clock) == DownloadRetryDeadlines{ { 10, 60000 } },
			"restart preserves observed remaining time across wall-clock changes");
	}
	const auto restored = DecodeDownloadRetryDeadlines(encoded, account, now + 9000000).value();
	const auto freshClock = qint64(2000);
	const auto until = freshClock + restored.at(10);
	auto bandwidth = DownloadBandwidth();
	const auto save = bandwidth.createJob(0, freshClock);
	const auto managed = bandwidth.reserve(save, freshClock);
	const auto native = bandwidth.playback(freshClock);
	Check(managed && native, "create managed and native payload gates");
	managed->deferUntil(until);
	native->deferUntil(until);
	Check(managed->transmit(until - 1) == 1 && native->transmit(until - 1) == 1
		&& managed->transmit(until) == 0 && native->transmit(until) == 0,
		"both worker dispatch paths honor the restored document wait");
	Check(DecodeDownloadRetryDeadlines(EncodeDownloadRetryDeadlines(account, deadlines, now + 60000),
			account, now) == DownloadRetryDeadlines()
		&& !DecodeDownloadRetryDeadlines(encoded.chopped(1), account, now)
		&& !DecodeDownloadRetryDeadlines(encoded + QByteArray(1, 'x'), account, now)
		&& DecodeDownloadRetryDeadlines(encoded, account + 1, now) == DownloadRetryDeadlines(),
		"expired records clear, corruption is distinguishable and account waits stay isolated");
	auto invalid = encoded;
	invalid[3] = char(3);
	Check(!DecodeDownloadRetryDeadlines(invalid, account, now), "unsupported pref format");
	auto inventory = DownloadRetryDeadlines();
	for (auto document = quint64(1); document <= kDownloadRetryCount; ++document) {
		Check(RememberDownloadWait(inventory, document, now + 60000, now), "fill bounded wait inventory");
	}
	Check(RememberDownloadWait(inventory, 1000, now + 90000, now)
		&& !RememberDownloadWait(inventory, 1001, now + 80000, now)
		&& inventory.size() == kDownloadRetryCount + 1 && inventory.at(0) == now + 90000,
		"overflow retains old records and the longest new wait");
	Check(DecodeDownloadRetryDeadlines(EncodeDownloadRetryDeadlines(account, inventory, now),
			account, now).value().at(0) == 90000,
		"overflow embargo survives restart");
	constexpr auto cacheBound = qint64(10) * 1024 * 1024;
	constexpr auto cachedPart = qint64(128) * 1024;
	constexpr auto cachedParts = Media::Streaming::MaxComplexPreloadParts(cacheBound, cachedPart);
	Check(cachedParts == 79 && (cachedPart + 8) * cachedParts + 5 < cacheBound
		&& (cachedPart + 8) * (cachedParts + 1) + 5 >= cacheBound,
		"video preload stays under the cache bound with headers and padding");
	Check(DownloadCdnHashMatches(13, 13, true)
		&& !DownloadCdnHashMatches(14, 13, true)
		&& !DownloadCdnHashMatches(13, 13, false)
		&& !DownloadCdnHashMatches(0, 0, true),
		"CDN acceptance requires both the exact authenticated range and matching digest");
}

void TestMixedDownloadOccupancy() {
	using namespace Storage;
	constexpr auto small = 1024;
	constexpr auto large = kLargeDownloadBoundary;
	for (const auto incumbent : { 17, 22 }) {
		const auto other = (incumbent == 17) ? 22 : 17;
		auto candidate = DownloadFileOccupancy(other, small, 2, 4);
		if (incumbent == 17) {
			candidate.add(incumbent, small, 2, 0);
		} else {
			candidate.reserve(incumbent, small, 2, 0);
		}
		candidate.add(incumbent, small, 2, 0);
		candidate.add(35, large, 2, 4);
		candidate.add(45, small, 7, 8);
		Check(!candidate.fits(1) && candidate.fits(2),
			"native-first and managed-first consume one original DC slot per document");
		candidate.add(45, small, 5, 4);
		candidate.add(46, small, 4, 0);
		Check(!candidate.fits(2) && candidate.fits(3), "a migrated retry must also fit its routed DC");
		candidate.reserve(other, small, 2, 4);
		Check(!candidate.fits(2), "own reservation cannot claim a saturated route ahead of active files");
		candidate.add(other, 0, 2, 4);
		Check(candidate.fits(1), "an existing shared document can drain after a limit reduction");
	}
	const auto unrelatedAccount = DownloadFileOccupancy(22, small, 2, 4);
	Check(unrelatedAccount.fits(1), "an independent account has independent occupancy");
	Check(DownloadUsesDc(2, 4, 2) && DownloadUsesDc(2, 4, 4)
		&& !DownloadUsesDc(2, 4, 3), "redirect retains original and routed DCs");
	Check(!SmallDownload(0) && !SmallDownload(kLargeDownloadBoundary)
		&& SmallDownload(kLargeDownloadBoundary - 1), "unknown and exact boundary use the large class");
}

void TestMandatoryWaitRecovery() {
	using namespace Storage;
	using Status = MandatoryWaitSnapshot::Status;
	constexpr auto account = quint64(17);
	constexpr auto document = quint64(201);
	constexpr auto wall = qint64(1800000000000);
	auto durable = QByteArray();
	auto writes = 0;
	auto storageAvailable = true;
	auto allowWrite = false;
	auto waits = MandatoryWaits();
	const auto read = [&] {
		return storageAvailable ? MandatoryWaitSnapshot{ .bytes = durable }
			: MandatoryWaitSnapshot{ .status = Status::Unavailable };
	};
	const auto write = [&](const QByteArray &bytes) {
		++writes;
		if (allowWrite) {
			durable = bytes;
		}
		return allowWrite;
	};
	waits.start(account, 100);
	Check(!waits.poll(100, wall, read, write) && !waits.next(), "fresh profile starts eligible");
	Check(waits.remember(document, 60000, 100), "observe mandatory RPC duration");
	Check(!waits.poll(100, wall, read, write) && writes == 1 && durable.isEmpty()
		&& waits.until(document, 100) == 60000 && waits.until(document + 1, 100) == 0,
		"first refused write leaves the known wait and its document scope in memory");
	Check(waits.next() == 1100 && !waits.poll(1099, wall, read, write) && writes == 1,
		"storage retry has a deadline and makes no intervening write");
	Check(!waits.poll(1100, wall, read, write) && waits.next() == 3100 && writes == 2
		&& waits.until(document, 1100) == 60000, "repeated failure backs off with no shorter wait");
	auto newSession = [&]() -> const MandatoryWaits & { return waits; };
	Check(newSession().until(document, 1200) == 60000
		&& !waits.remember(document, 2000, 1200),
		"new session and alternate source use the account's same document deadline");
	allowWrite = true;
	Check(!waits.poll(3100, wall + 9000000, read, write) && writes == 3
		&& waits.next() == 60000, "successful retry commits and stops the backoff");
	Check(DecodeDownloadRetryDeadlines(durable, account, wall - 9000000).value().at(document) == 56900,
		"retry serializes remaining monotonic time at the successful attempt");

	auto restored = MandatoryWaits();
	restored.start(account, 4000);
	storageAvailable = false;
	Check(restored.poll(4000, wall, read, write) && restored.next() == 5000
		&& restored.until(document + 1, 4000) == 4000 + kMandatoryWaitReadGrace
		&& !restored.until(document + 1, 4000, false),
		"unavailable storage gets a short recovery fence scoped to this ledger");
	Check(restored.remember(document + 1, 50000, 4200)
		&& !restored.poll(4200, wall, read, write) && writes == 3,
		"recorded wait does not overwrite an unread snapshot");
	storageAvailable = true;
	Check(restored.poll(5000, wall + 9000000, read, write) && writes == 4
		&& restored.until(document, 5000) == 61900
		&& restored.until(document + 1, 5000) == 50000
		&& restored.until(document + 2, 5000) == 0,
		"recovered storage merges live and saved waits without guessing a duration");

	auto otherAccount = MandatoryWaits();
	otherAccount.start(account + 1, 5000);
	Check(!otherAccount.poll(5000, wall, read, write) && !otherAccount.active(),
		"authenticated owner mismatch cannot impose another account's waits");
	auto corrupt = MandatoryWaits();
	corrupt.start(account, 5000);
	const auto malformed = [&] { return MandatoryWaitSnapshot{ .bytes = durable.chopped(1) }; };
	Check(!corrupt.poll(5000, wall, malformed, write) && !corrupt.active() && !corrupt.next(),
		"corrupt snapshot with no surviving evidence does not invent an account embargo");
	const auto unavailable = [] { return MandatoryWaitSnapshot{ .status = Status::Unavailable }; };
	corrupt.start(account, 5000);
	Check(corrupt.poll(5000, wall, unavailable, write)
		&& !corrupt.poll(6000, wall, unavailable, write)
		&& corrupt.poll(10000, wall, unavailable, write) && !corrupt.until(document, 10000)
		&& corrupt.next() > 10000,
		"unreadable storage does not renew the grace fence or stop bounded retries");
	allowWrite = false;
	Check(restored.poll(62000, wall, read, write) && !restored.until(document, 62000)
		&& restored.next() == 63000, "expired waits unblock in memory even if cleanup write fails");
	for (auto now = qint64(63000); now < 400000; now = *restored.next()) {
		Check(!restored.poll(now, wall, read, write) && restored.next() > now
			&& *restored.next() - now <= kMandatoryWaitRetryLimit,
			"storage retry remains bounded and schedules no Telegram work");
	}
}

void TestLegacyMandatoryWaitMigration() {
	using namespace Storage;
	constexpr auto account = quint64(17);
	constexpr auto wall = qint64(1800000000000);
	auto legacy = QByteArray();
	{
		auto output = QDataStream(&legacy, QIODevice::WriteOnly);
		output.setVersion(QDataStream::Qt_5_0);
		output << quint32(1) << quint32(3) << account
			<< quint64(10) << (wall + 42000) << quint64(11) << (wall - 1)
			<< quint64(12) << (wall + kDownloadRetryMaximum + 1);
	}
	auto migrated = QByteArray();
	auto waits = MandatoryWaits();
	waits.start(account, 1000);
	Check(waits.poll(1000, wall, [&] {
		return MandatoryWaitSnapshot{ .bytes = legacy, .migrate = true };
	}, [&](const QByteArray &bytes) {
		migrated = bytes;
		return true;
	}) && waits.until(10, 1000) == 43000 && !waits.until(11, 1000) && !waits.until(12, 1000),
		"migrate the plausible future legacy deadline without guessing expired or out-of-range waits");
	Check(DecodeDownloadRetryDeadlines(migrated, account, wall + 600000).value().at(10) == 42000,
		"migrated valid deadline is independent of later wall-clock changes");
}

void TestMandatoryWaitDiskRecovery(const QTemporaryDir &dir) {
	using namespace Storage;
	const auto path = dir.filePath(u"request-wait-fixture.bin"_s);
	const auto read = [] { return MandatoryWaitSnapshot(); };
	const auto write = [&](const QByteArray &bytes) {
		return ReplacePendingDownloadRegistry(path, bytes);
	};
	auto waits = MandatoryWaits();
	waits.start(17, 100);
	Check(!waits.poll(100, 100, read, write), "open empty cooldown fixture");
	Check(QDir().mkdir(path) && waits.remember(42, 8000, 100), "occupy checked write destination");
	Check(!waits.poll(100, 100, read, write) && QFileInfo(path).isDir()
		&& waits.until(42, 100) == 8000 && waits.next() == 1100,
		"actual atomic write refusal leaves target and live wait intact");
	Check(QDir().rmdir(path) && !waits.poll(1100, 100, read, write)
		&& DecodeDownloadRetryDeadlines(Read(path), 17, 100).value().at(42) == 6900,
		"actual atomic write retry publishes the outstanding duration");
}

void TestRevokedManagedPublication(const QTemporaryDir &dir) {
	auto job = Job(dir, u"revoked-publication.bin"_s, 3);
	job.checkpointKey = QByteArray(32, 'a');
	auto sink = Sink(job);
	Check(sink.open(false) == Result::Ok && sink.write(0, "end") == Result::Ok
		&& sink.preparePublish() == Result::Ok, "prepare an authenticated complete stage");
	const auto revoked = std::atomic<bool>(true);
	Check(sink.publish(true, &revoked) != Result::Ok
		&& !QFileInfo::exists(job.destination) && Read(sink.checkpointPath()).size() > 32,
		"worker refuses final publication after live authorization is revoked");
	const auto identity = sink.identity();
	Check(sink.suspend() == Result::Ok, "retain checkpoint data for normal recovery");
	auto recovered = Sink(job);
	Check(recovered.open(true, identity) == Result::Ok && recovered.committedSize() == 3,
		"source revocation preserves the authenticated stage");
}

void TestManagedStoragePolicy() {
	using namespace Storage;
	using Issue = DownloadStorageIssue;
	const auto id = PendingDownloadId{ 1, QUuid::createUuid() };
	const auto sameVolume = PendingDownloadId{ 2, QUuid::createUuid() };
	const auto otherVolume = PendingDownloadId{ 1, QUuid::createUuid() };
	const auto exact = 4 * kStorageMiB;
	const auto unit = qint64(4096);
	const auto full = DownloadStorageClaim(exact, 0, unit);
	const auto half = DownloadStorageClaim(exact, exact / 2, unit);
	Check(full == exact + kDownloadCheckpointAllowance + 4 * unit,
		"unknown and sparse allocation require full future claim");
	Check(full - half == exact / 2, "only measured verified allocation is credited");
	Check(DownloadStorageClaim(4097, 4095, unit) == DownloadStorageClaim(4097, 0, unit),
		"partial allocation unit receives no credit");
	Check(DownloadStorageClaim(std::numeric_limits<qint64>::max(), 0, unit)
		== std::numeric_limits<qint64>::max(), "allocation calculation saturates");
	Check(ValidDownloadReserve(kMinDownloadReserve) && ValidDownloadReserve(kMaxDownloadReserve)
		&& !ValidDownloadReserve(kMinDownloadReserve - 1)
		&& !ValidDownloadReserve(kMaxDownloadReserve + 1), "reserve range");
	Check(!DownloadStorageFits(-1, 0, 0, 0)
		&& !DownloadStorageFits(100, 75, 25, 1), "measurement and quota boundaries");
	Check(DownloadStorageFresh(kDownloadStorageFreshMs + 1, 1)
		&& !DownloadStorageFresh(kDownloadStorageFreshMs + 2, 1)
		&& !DownloadStorageFresh(1, 0) && !DownloadStorageFresh(1, 2),
		"expired, missing and non-monotonic capacity observations are refused");
	auto observation = DownloadStorageObservation{
		.location = { "one", "parent", "device" },
		.issue = Issue::None,
		.available = kDefaultDownloadReserve + full,
	};
	auto ledger = DownloadStorageReservations();
	auto lease = ledger.acquire(id, observation, full, kDefaultDownloadReserve, true);
	Check(bool(lease) && ledger.outstanding("one") == full,
		"exact reserve boundary admits first job");
	Check(!ledger.acquire(id, observation, full, 0, false)
		&& !ledger.acquire(sameVolume, observation, 1, kDefaultDownloadReserve, true),
		"duplicates and competing accounts share the same volume reserve");
	auto separate = observation;
	separate.location.volume = "two";
	auto independent = ledger.acquire(otherVolume, separate, full, kDefaultDownloadReserve, true);
	Check(bool(independent), "separate volume admits independently");
	auto readOnly = observation;
	readOnly.issue = Issue::ReadOnly;
	Check(!ledger.acquire(sameVolume, readOnly, 1, 0, false),
		"disabling preventive policy preserves availability checks");
	auto unverified = observation;
	unverified.location.directory.clear();
	Check(!ledger.acquire(sameVolume, unverified, 1, 0, false),
		"unknown volume is fail closed");
	ledger.adjust(id, "one", half);
	observation.available -= full - half;
	Check(ledger.outstanding("one") == half
		&& !ledger.acquire(sameVolume, observation, 1, kDefaultDownloadReserve, true),
		"capacity and physical credit offset each other after flush");
	auto worker = lease;
	lease.reset();
	ledger.prune();
	Check(ledger.busy(id) && ledger.outstanding("one") == half,
		"worker retains the claim when the application owner releases");
	worker.reset();
	ledger.prune();
	Check(!ledger.busy(id) && ledger.outstanding("one") == 0,
		"worker settlement releases exactly once");
	Check(!ledger.acquire(sameVolume, observation, 1, observation.available, true)
		&& bool(ledger.acquire(sameVolume, observation, 1, 0, false)),
		"live higher reserve blocks, disabling preventive reserve admits");
	Check(Storage::MatchesDownloadFilter(DownloadStatus::WaitingStorage, DownloadFilter::Blocked),
		"storage waits are shown in the blocked filter");
}

void TestManagedStorageOwnership(const QTemporaryDir &dir) {
	using namespace Storage;
	auto job = Job(dir, u"storage-destination.bin"_s, 1);
	job.checkpointKey = QByteArray(32, 'k');
	auto sink = Sink(job);
	auto observation = ObserveDownloadStorage(
		job.destination, sink.stagingPath(), sink.checkpointPath(), {}, 0, false);
	Check(observation.issue == DownloadStorageIssue::None, "discover sandbox volume");
	auto ledger = DownloadStorageReservations();
	auto wrong = observation;
	wrong.location.directory.append('!');
	sink.setStorageLease(ledger.acquire({ 1, job.id }, wrong, 1, 0, false));
	Check(sink.open(false) == Result::Replaced && !QFileInfo::exists(sink.stagingPath()),
		"changed directory refuses stage creation");
	sink.setStorageLease({});
	sink.setStorageLease(ledger.acquire({ 1, job.id }, observation, 1, 0, false));
	Check(sink.open(false) == Result::Ok && sink.write(0, "x") == Result::Ok
		&& sink.checkpoint() == Result::Ok, "create authenticated stage");
	const auto identity = sink.identity();
	Put(job.destination, "foreign file");
	Check(sink.publish() == Result::Collision && Read(job.destination) == "foreign file",
		"managed publication preserves a competing destination");
	Check(sink.suspend() == Result::Ok, "checkpoint survives a blocked publication");
	auto mismatch = identity;
	mismatch[0] = char(mismatch.at(0) ^ 1);
	Check(sink.purge(mismatch) == Result::Replaced && QFileInfo::exists(sink.stagingPath()),
		"cleanup fails closed on volume identity mismatch");
	auto resumed = Sink(job);
	Check(resumed.open(true, identity) == Result::Ok && resumed.committedSize() == 1,
		"valid checkpoint survives refusal");
	Check(resumed.cancel() == kOwnedCleanup && Read(job.destination) == "foreign file",
		"authenticated cleanup preserves unrelated destination");
}

void TestManagedStorageFlushFailure(const QTemporaryDir &dir) {
	using namespace Storage;
	auto job = Job(dir, u"storage-flush.bin"_s, 2 * kPart);
	job.checkpointKey = QByteArray(32, 'k');
	auto initial = Sink(job);
	const auto payload = QByteArray(kPart, 'z');
	Check(initial.open(false) == Result::Ok && initial.write(0, payload) == Result::Ok
		&& initial.suspend() == Result::Ok, "flush fault baseline checkpoint");
	const auto oldCheckpoint = Read(initial.checkpointPath());
	const auto identity = initial.identity();
	const auto volume = ObserveDownloadStorage(
		job.destination, initial.stagingPath(), initial.checkpointPath(), identity, kPart, false);
	auto ledger = DownloadStorageReservations();
	auto failing = Sink(job, std::make_unique<QFile>(), [](QFileDevice &) { return false; });
	auto lease = ledger.acquire({ 1, job.id }, volume, kPart, 0, false);
	Check(bool(lease), "flush fault owns storage");
	failing.setStorageLease(std::move(lease));
	Check(failing.open(true, identity) == Result::Ok && failing.write(kPart, payload) == Result::Ok,
		"uncheckpointed chunk can reach stage before flush refusal");
	Check(failing.suspend() == Result::FlushFailed && failing.committedSize() == kPart
		&& Read(initial.checkpointPath()) == oldCheckpoint,
		"failed data flush preserves the durable bitmap and sidecar");
	Check(!ledger.busy({ 1, job.id }), "failed flush closes the sink and releases its lease");
	auto resumed = Sink(job);
	Check(resumed.open(true, identity) == Result::Ok && resumed.committedSize() == kPart
		&& resumed.cancel() == kOwnedCleanup, "only authenticated coverage recovers after flush failure");
}

void TestDownloadRecoveryLanes() {
	auto lanes = Storage::DownloadRecoveryLanes();
	Check(lanes.acquire("first") && lanes.acquire(QByteArray())
		&& !lanes.acquire("first") && !lanes.acquire(QByteArray()),
		"one inspection per known volume and one for unresolved volumes");
	Check(lanes.acquire("second") && lanes.full() && !lanes.acquire("third"),
		"an unresolved operation does not consume local recovery lanes");
	lanes.release("not-admitted");
	Check(lanes.full(), "unknown completion leaves active inspections intact");
	lanes.release("first");
	Check(lanes.acquire("third") && !lanes.acquire("second"),
		"an independent destination progresses while another volume is stalled");
}

void TestUnregisteredDownloadArtifacts(const QTemporaryDir &dir) {
	using namespace Storage;
	const auto job = Job(dir, u"unregistered-destination.bin"_s, 1);
	auto sink = Sink(job);
	const auto sample = [&] {
		return ObserveDownloadStorage(
			job.destination, sink.stagingPath(), sink.checkpointPath(), {}, 0, false);
	};
	Check(sample().issue == DownloadStorageIssue::None, "fresh deferred job has no storage artifact");
	Put(sink.stagingPath(), "unknown-stage");
	Check(sample().issue == DownloadStorageIssue::Unregistered
		&& sink.purge({}) == Result::Replaced && Read(sink.stagingPath()) == "unknown-stage",
		"deferred stage without committed identity is preserved");
	Check(QFile::remove(sink.stagingPath()), "remove test-owned sentinel");
	Put(sink.checkpointPath(), "unknown-checkpoint");
	Check(sample().issue == DownloadStorageIssue::Unregistered
		&& sink.purge({}) == Result::Replaced
		&& Read(sink.checkpointPath()) == "unknown-checkpoint",
		"deferred sidecar without committed identity is preserved");
	const auto backup = PreviousDownloadCheckpointPath(sink.checkpointPath());
	Check(QFile::rename(sink.checkpointPath(), backup)
		&& sample().issue == DownloadStorageIssue::Unregistered
		&& sink.purge({}) == Result::Replaced && Read(backup) == "unknown-checkpoint",
		"backup without committed identity is preserved");
}

#ifndef Q_OS_WIN
void TestSharedDirectoryCleanupRefusal(const QTemporaryDir &dir) {
	const auto directory = dir.filePath(u"race-directory"_s);
	Check(QDir().mkdir(directory), "create disposable ownership fixture directory");
	const auto path = QFile::encodeName(directory);
	Check(::chmod(path.constData(), 0700) == 0, "make directory private");
	auto job = Job(dir, u"race-directory/file.bin"_s, 1);
	auto sink = Sink(job);
	Check(sink.open(false) == Result::Ok && sink.write(0, "x") == Result::Ok
		&& sink.suspend() == Result::Ok, "establish authenticated artifacts");
	const auto stage = Read(sink.stagingPath());
	const auto checkpoint = Read(sink.checkpointPath());
	Check(::chmod(path.constData(), 0770) == 0, "allow the fixture directory to be shared");
	Check(sink.open(true, sink.identity()) == Result::PermissionDenied
		&& sink.purge(sink.identity()) == Result::RemoveFailed,
		"refuse publication or cleanup in a directory mutable by other users");
	Check(Read(sink.stagingPath()) == stage && Read(sink.checkpointPath()) == checkpoint,
		"refusal leaves both named artifacts intact");
	Check(::chmod(path.constData(), 0700) == 0, "restore private fixture directory permissions");
	const auto other = dir.filePath(u"displaced-stage"_s);
	Check(sink.purge(sink.identity()) == Result::RemoveFailed,
		"same-user final-leaf cleanup is deferred even in a private directory");
	Check(QFile::rename(sink.stagingPath(), other), "substitute the final directory entry");
	Put(sink.stagingPath(), "unrelated");
	Check(sink.purge(sink.identity()) == Result::Replaced
		&& Read(sink.stagingPath()) == "unrelated" && Read(other) == stage
		&& Read(sink.checkpointPath()) == checkpoint, "retain both identities and the checkpoint");
}
#endif

} // namespace

int main(int argc, char **argv) {
	const auto app = QCoreApplication(argc, argv);
	const auto args = QCoreApplication::arguments();
	if (args.size() == 4 && args[1] == u"--s9-queue-child"_s) {
		ExitFromS9QueueTransaction(args[2], args[3]);
	}
	if (args.size() == 2 && args[1] == u"--bulk-resume-startup-only"_s) {
		TestBulkResumeAfterStartup();
		TestRestoredDownloadDestination();
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--s9-restart-only"_s) {
		TestS9QueueRestartWorkflow();
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--s9-admission-only"_s) {
		TestS9DownloadAdmission();
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--s9-storage-only"_s) {
		TestS9DownloadStorageProjection();
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--s9-queue-only"_s) {
		TestS9QueueStore();
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--s9-presentation-only"_s) {
		TestS9DownloadPresentation();
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--progress-refresh-only"_s) {
		TestDownloadProgressRefresh();
		TestDownloadPresentation();
		TestManagedBandwidthMeter();
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--s3-benchmark"_s) {
		BenchmarkS3();
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--s3-performance-only"_s) {
		TestS3SmartSelection();
		TestS3PayloadPresence();
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--m6-recovery-only"_s) {
		TestManagedReplayRecovery();
		TestManagedPlaybackRecovery();
		TestManagedRetryPersistence();
		return ReportChecks();
	}
	if (args.size() == 4 && args[1] == u"--write-and-exit"_s) {
		WriteAndExit(args[2], args[3]);
	}
#ifdef Q_OS_WIN
	if (args.size() == 4 && args[1] == u"--checkpoint-replacement-exit"_s) {
		ExitAtCheckpointReplacement(QUuid(args[2]), args[3]);
	}
#endif
	if (args.size() == 5 && args[1] == u"--publication-exit"_s) {
		ExitAtPublication(QUuid(args[2]), args[3], args[4] == u"after"_s);
	}
	if (args.size() == 5 && args[1] == u"--queue-publication-exit"_s) {
		ExitAtQueuePublication(args[2], args[3], args[4] == u"after"_s);
	}
	const auto dir = QTemporaryDir(QDir(QFileInfo(QDir::tempPath()).canonicalFilePath())
		.filePath(u"64gram-sink-XXXXXX"_s));
	Check(dir.isValid(), "temporary directory");
	if (args.size() == 2 && args[1] == u"--s8-reorder-only"_s) {
		TestS8DownloadReorder(dir);
		return ReportChecks();
	}
	if (args.size() == 2 && args[1] == u"--s2-requests-only"_s) {
		TestMandatoryWaitRecovery();
		TestLegacyMandatoryWaitMigration();
		TestMandatoryWaitDiskRecovery(dir);
		TestMixedDownloadOccupancy();
		TestManagedRetryPersistence();
		TestManagedAdmissionPolicy();
		TestManagedDispatchPolicy();
		TestManagedBandwidthReservations();
		TestManagedReplayRecovery();
		TestManagedPlaybackRecovery();
		TestRequestGeneration();
		TestRevokedManagedPublication(dir);
		return ReportChecks();
	}
	TestUnregisteredDownloadArtifacts(dir);
#ifdef Q_OS_WIN
	TestCheckpointReplacement(dir);
#else
	TestSharedDirectoryCleanupRefusal(dir);
#endif
	if (args.size() == 2 && args[1] == u"--s1-integrity-only"_s) {
		TestFaults(dir);
		TestOwnership(dir);
		TestDestination(dir);
		TestPublicationExit(dir);
		return ReportChecks();
	}
	TestDownloadRecoveryLanes();
	TestManagedStoragePolicy();
	TestManagedStorageOwnership(dir);
	TestManagedStorageFlushFailure(dir);
	if (args.size() == 2 && args[1] == u"--m7-storage-only"_s) {
		TestFaults(dir);
		TestRecovery(dir);
		TestPublicationExit(dir);
		return ReportChecks();
	}
	TestRoundTrip(dir);
	TestFaults(dir);
	TestRecovery(dir);
	TestReplaced(dir);
	TestDestination(dir);
	TestDestinationReplaced(dir);
	TestAbruptExit(dir);
	TestInvalidCheckpoint(dir);
	TestLargeOffset(dir);
	TestFinalReadback(dir);
	TestOwnership(dir);
	TestLinkedDirectory(dir);
	TestAuthenticatedCheckpoint(dir);
	TestShuffledTransfer(dir);
	TestBatching(dir);
	TestRequestGeneration();
	TestRegistry(dir);
	TestQueueRegistry(dir);
	TestQueueOperations(dir);
	TestQueueTransactions(dir);
	TestS8DownloadReorder(dir);
	TestS9DownloadAdmission();
	TestS9DownloadPresentation();
	TestS9QueueStore();
	TestS9DownloadStorageProjection();
	TestS9QueueRestartWorkflow();
	TestBulkResumeAfterStartup();
	TestRestoredDownloadDestination();
	TestManagedAdmissionPolicy();
	TestMixedDownloadOccupancy();
	TestRevokedManagedPublication(dir);
	TestManagedDownloadPresentation();
	TestManagedDispatchPolicy();
	TestManagedBandwidthBucket();
	TestManagedBandwidthReservations();
	TestManagedBandwidthMeter();
	TestManagedReplayRecovery();
	TestManagedPlaybackRecovery();
	TestManagedRetryPersistence();
	TestMandatoryWaitRecovery();
	TestLegacyMandatoryWaitMigration();
	TestMandatoryWaitDiskRecovery(dir);
	TestCreationRecovery(dir);
	TestPublicationRecovery(dir);
	TestPublicationExit(dir);
	TestStreamingAttachment();
	TestStreamedCheckpoint(dir);
	TestStreamingMaximumOffsets();
	TestDownloadActions();
	TestDownloadPresentation();
	TestDownloadProgressRefresh();
	TestDownloadPreferences();
	TestDownloadOverridesAndPolicy();
	TestS3SmartSelection();
	TestS3PayloadPresence();
	return ReportChecks();
}
