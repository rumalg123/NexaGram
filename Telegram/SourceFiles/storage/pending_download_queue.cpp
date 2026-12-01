/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "storage/pending_download_queue.h"

#include <QtCore/QDataStream>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlError>
#include <QtSql/QSqlQuery>

namespace Storage {
namespace {

using namespace Qt::StringLiterals;
constexpr auto kMarker = quint32(0x53495131);
constexpr auto kSchemaVersion = quint32(1);
constexpr auto kMaxRecordBytes = 16 * 1024;
constexpr auto kPageSize = 256;

template <typename... Args>
QByteArray Pack(const Args &...args) {
	auto bytes = QByteArray();
	auto stream = QDataStream(&bytes, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	(stream << ... << args);
	return bytes;
}

template <typename... Args>
bool Unpack(const QByteArray &bytes, Args &...args) {
	auto stream = QDataStream(bytes);
	stream.setVersion(QDataStream::Qt_5_1);
	(stream >> ... >> args);
	return stream.status() == QDataStream::Ok && stream.atEnd();
}

std::optional<QByteArray> ReadRegistryFile(const QString &path) {
	auto file = QFile(path);
	if (!SafePersistentDownloadPath(path) || !QFileInfo(path).isFile()
		|| !file.open(QIODevice::ReadOnly | QIODevice::ExistingOnly)
		|| file.size() > kPendingDownloadRegistrySize + 64) {
		return std::nullopt;
	}
	auto bytes = file.read(kPendingDownloadRegistrySize + 65);
	return (file.error() == QFileDevice::NoError
		&& bytes.size() == file.size()
		&& bytes.size() <= kPendingDownloadRegistrySize + 64)
		? std::make_optional(std::move(bytes))
		: std::nullopt;
}

std::optional<QUuid> DecodeMarker(quint64 account, const QByteArray &plain) {
	auto magic = quint32();
	auto version = quint32();
	auto owner = quint64();
	auto store = QUuid();
	return (Unpack(plain, magic, version, owner, store) && magic == kMarker
		&& version == kSchemaVersion && owner == account && !store.isNull())
		? std::make_optional(store) : std::nullopt;
}

QString DatabasePath(const QString &path, const QUuid &id) {
	return path + u"."_s + id.toString(QUuid::WithoutBraces) + u".sqlite"_s;
}

class Connection final {
public:
	explicit Connection(const QString &path, bool create);
	~Connection();
	Connection(const Connection &) = delete;
	Connection &operator=(const Connection &) = delete;

	QSqlDatabase db;
};

Connection::Connection(const QString &path, bool create) {
	if (!SafePersistentDownloadPath(path)
		|| !SafePersistentDownloadPath(path + u"-journal"_s)
		|| !PersistentDownloadPathMissing(path + u"-wal"_s)
		|| !PersistentDownloadPathMissing(path + u"-shm"_s)
		|| (create ? !PersistentDownloadPathMissing(path) : !QFileInfo(path).isFile())
		|| !QSqlDatabase::isDriverAvailable(u"QSQLITE"_s)) {
		return;
	}
	db = QSqlDatabase::addDatabase(u"QSQLITE"_s, QUuid::createUuid().toString());
	db.setDatabaseName(path);
	db.setConnectOptions(u"QSQLITE_BUSY_TIMEOUT=0"_s);
	if (db.open()) {
		auto query = QSqlQuery(db);
		if (!query.exec(u"PRAGMA synchronous=FULL"_s)) {
			db.close();
		}
	}
}

Connection::~Connection() {
	if (db.isValid()) {
		const auto name = db.connectionName();
		db.close();
		db = QSqlDatabase();
		QSqlDatabase::removeDatabase(name);
	}
}

struct Indexes {
	QByteArray id;
	QByteArray document;
	QByteArray source;
	QByteArray destination;
	QByteArray rank;
};

Indexes RecordKeys(const PendingDownloadCodec &codec, const PendingDownload &job) {
	const auto destination = PendingDownloadDestinationKey(job.file.destination);
	return {
		codec.index(Pack(quint8(1), job.file.id)),
		codec.index(Pack(quint8(2), job.document)),
		codec.index(Pack(quint8(3), job.peer, job.message)),
		codec.index(Pack(quint8(4), destination)),
		job.queue ? codec.index(Pack(quint8(5), job.queue->order)) : QByteArray(),
	};
}

bool ReadMeta(
		const QSqlDatabase &db,
		quint64 account,
		const PendingDownloadCodec &codec,
		PendingDownloadRegistry &registry,
		qint64 &count) {
	auto query = QSqlQuery(db);
	if (!query.exec(u"PRAGMA user_version"_s) || !query.next()
		|| query.value(0).toUInt() != kSchemaVersion
		|| !query.prepare(u"SELECT value FROM metadata WHERE key=1 AND length(value)<=?"_s)) {
		return false;
	}
	query.bindValue(0, kMaxRecordBytes);
	if (!query.exec() || !query.next()) {
		return false;
	}
	const auto encrypted = query.value(0).toByteArray();
	if (encrypted.size() > kMaxRecordBytes) {
		return false;
	}
	auto version = quint32();
	auto owner = quint64();
	auto store = QUuid();
	auto queueFormat = quint8();
	auto &batch = registry.batch;
	return Unpack(codec.open(encrypted), version, owner, store, registry.transaction,
		count, queueFormat, batch.completedBytes, batch.completed, batch.cancelled)
		&& version == kSchemaVersion && owner == account && registry.store == store
		&& !registry.transaction.isNull() && count >= 0 && queueFormat <= 1
		&& batch.completedBytes >= 0 && batch.completed >= 0 && batch.cancelled >= 0
		&& ((registry.queueFormat = (queueFormat == 1)), true);
}

bool CreateTables(QSqlDatabase &db) {
	auto query = QSqlQuery(db);
	return query.exec(u"PRAGMA user_version=1"_s)
		&& query.exec(u"CREATE TABLE metadata(key INTEGER PRIMARY KEY CHECK(key=1),value BLOB NOT NULL)"_s)
		&& query.exec(u"CREATE TABLE jobs(id BLOB PRIMARY KEY NOT NULL,document BLOB UNIQUE NOT NULL,"
			"source BLOB UNIQUE NOT NULL,destination BLOB UNIQUE NOT NULL,rank BLOB UNIQUE,"
			"value BLOB NOT NULL) WITHOUT ROWID"_s);
}

std::optional<PendingDownloadRegistry> ReadDatabase(
		const QString &path,
		quint64 account,
		const PendingDownloadCodec &codec,
		const QUuid &store) {
	auto connection = Connection(DatabasePath(path, store), false);
	auto &db = connection.db;
	auto result = PendingDownloadRegistry{ .store = store };
	auto count = qint64();
	if (!db.isOpen() || !ReadMeta(db, account, codec, result, count)) {
		return std::nullopt;
	}
	auto page = QSqlQuery(db);
	page.setForwardOnly(true);
	if (!page.prepare(u"SELECT id,document,source,destination,rank,"
		"CASE WHEN length(value)<=? THEN value ELSE NULL END "
		"FROM jobs WHERE id>? ORDER BY id LIMIT ?"_s)) {
		return std::nullopt;
	}
	auto cursor = QByteArray("", 0);
	auto read = qint64();
	do {
		page.bindValue(0, kMaxRecordBytes);
		page.bindValue(1, cursor);
		page.bindValue(2, kPageSize);
		if (!page.exec()) {
			return std::nullopt;
		}
		read = 0;
		while (page.next()) {
			cursor = page.value(0).toByteArray();
			const auto encrypted = page.value(5).toByteArray();
			const auto plain = encrypted.isEmpty() ? QByteArray() : codec.open(encrypted);
			if (plain.size() <= 16 || plain.first(16) != store.toRfc4122()) {
				return std::nullopt;
			}
			auto job = ParsePendingDownloadRecord(account, plain.sliced(16));
			if (!job) {
				return std::nullopt;
			}
			const auto keys = RecordKeys(codec, *job);
			if (cursor != keys.id || page.value(1).toByteArray() != keys.document
				|| page.value(2).toByteArray() != keys.source
				|| page.value(3).toByteArray() != keys.destination
				|| page.value(4).toByteArray() != keys.rank
				|| qint64(result.jobs.size()) >= count) {
				return std::nullopt;
			}
			result.jobs.push_back(std::move(*job));
			++read;
		}
		if (page.lastError().isValid()) {
			return std::nullopt;
		}
		page.finish();
	} while (read == kPageSize);
	return (qint64(result.jobs.size()) == count)
		? std::make_optional(std::move(result))
		: std::nullopt;
}

bool WriteRecords(
		QSqlDatabase &db,
		quint64 account,
		const PendingDownloadCodec &codec,
		const PendingDownloadRegistry &previous,
		const PendingDownloadRegistry &next) {
	auto old = QHash<QUuid, const PendingDownload*>();
	for (const auto &job : previous.jobs) {
		old.insert(job.file.id, &job);
	}
	auto changes = std::vector<const PendingDownload*>();
	auto remove = QSqlQuery(db);
	if (!remove.prepare(u"DELETE FROM jobs WHERE id=?"_s)) {
		return false;
	}
	const auto erase = [&](const QUuid &id) {
		remove.bindValue(0, codec.index(Pack(quint8(1), id)));
		return remove.exec() && remove.numRowsAffected() == 1;
	};
	for (const auto &job : next.jobs) {
		const auto before = old.take(job.file.id);
		if (!before || *before != job) {
			if (before && !erase(job.file.id)) {
				return false;
			}
			changes.push_back(&job);
		}
	}
	for (auto i = old.cbegin(); i != old.cend(); ++i) {
		if (!erase(i.key())) {
			return false;
		}
	}
	auto add = QSqlQuery(db);
	if (!add.prepare(u"INSERT INTO jobs(id,document,source,destination,rank,value) VALUES(?,?,?,?,?,?)"_s)) {
		return false;
	}
	for (const auto job : changes) {
		const auto record = SerializePendingDownloadRecord(account, *job);
		const auto encrypted = record.isEmpty()
			? QByteArray()
			: codec.seal(next.store.toRfc4122() + record);
		if (encrypted.isEmpty() || encrypted.size() > kMaxRecordBytes) {
			return false;
		}
		const auto keys = RecordKeys(codec, *job);
		add.bindValue(0, keys.id);
		add.bindValue(1, keys.document);
		add.bindValue(2, keys.source);
		add.bindValue(3, keys.destination);
		add.bindValue(4, keys.rank);
		add.bindValue(5, encrypted);
		if (!add.exec()) {
			return false;
		}
	}
	auto meta = QSqlQuery(db);
	if (!meta.prepare(u"INSERT OR REPLACE INTO metadata(key,value) VALUES(1,?)"_s)) {
		return false;
	}
	const auto encrypted = codec.seal(Pack(
		kSchemaVersion, account, next.store, next.transaction,
		qint64(next.jobs.size()), quint8(next.queueFormat),
		next.batch.completedBytes, next.batch.completed, next.batch.cancelled));
	meta.bindValue(0, encrypted);
	return !encrypted.isEmpty() && meta.exec();
}

bool CommitDatabase(
		const QString &path,
		quint64 account,
		const PendingDownloadCodec &codec,
		const PendingDownloadRegistry &previous,
		const PendingDownloadRegistry &next,
		bool create) {
	auto connection = Connection(DatabasePath(path, next.store), create);
	auto &db = connection.db;
	if (!db.isOpen() || !db.transaction()) {
		return false;
	}
	auto current = PendingDownloadRegistry{ .store = next.store };
	auto count = qint64();
	const auto ready = create
		? CreateTables(db)
		: ReadMeta(db, account, codec, current, count)
			&& current.transaction == previous.transaction
			&& count == qint64(previous.jobs.size());
	if (!ready || !WriteRecords(db, account, codec, previous, next) || !db.commit()) {
		db.rollback();
		return false;
	}
	return true;
}

} // namespace

std::optional<PendingDownloadRegistry> LoadPendingDownloadQueue(
		const QString &path,
		quint64 account,
		const PendingDownloadCodec &codec) {
	if (PersistentDownloadPathMissing(path)) {
		return PendingDownloadRegistry();
	}
	const auto bytes = ReadRegistryFile(path);
	if (!bytes) {
		return std::nullopt;
	}
	const auto plain = codec.open(*bytes);
	if (const auto store = DecodeMarker(account, plain)) {
		return ReadDatabase(path, account, codec, *store);
	}
	return ParsePendingDownloads(account, plain);
}

bool StorePendingDownloadQueue(
		const QString &path,
		quint64 account,
		const PendingDownloadCodec &codec,
		const PendingDownloadRegistry &previous,
		PendingDownloadRegistry &next) {
	const auto create = previous.store.isNull();
	next.store = create ? QUuid::createUuid() : previous.store;
	next.transaction = QUuid::createUuid();
	const auto legacy = ReadRegistryFile(path);
	if (!create) {
		return legacy && DecodeMarker(account, codec.open(*legacy)) == previous.store
			&& CommitDatabase(path, account, codec, previous, next, false);
	}
	if (legacy) {
		const auto decoded = ParsePendingDownloads(account, codec.open(*legacy));
		if (!decoded || decoded->jobs != previous.jobs) {
			return false;
		}
	} else if (!previous.jobs.empty() || !PersistentDownloadPathMissing(path)) {
		return false;
	}
	if (!CommitDatabase(path, account, codec, {}, next, true)) {
		return false;
	}
	auto check = ReadDatabase(path, account, codec, next.store);
	if (!check || check->transaction != next.transaction
		|| check->jobs.size() != next.jobs.size() || check->batch != next.batch) {
		return false;
	}
	if (legacy && !ReplacePendingDownloadRegistry(path + u".legacy"_s, *legacy)) {
		return false;
	}
	return ReplacePendingDownloadRegistry(path,
		codec.seal(Pack(kMarker, kSchemaVersion, account, next.store)));
}

} // namespace Storage
