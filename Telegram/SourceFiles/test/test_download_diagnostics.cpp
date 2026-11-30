/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "test/test_download_diagnostics.h"

#if defined _DEBUG

#include "base/timer.h"
#include "core/application.h"
#include "logs.h"
#include "main/main_app_config.h"
#include "main/main_session.h"
#include "media/streaming/media_streaming_loader.h"
#include "settings.h"
#include "storage/download_manager_mtproto.h"

#include <QtCore/QHash>
#include <QtCore/QTemporaryFile>
#include <QtCore/QUuid>

#include <cmath>
#include <initializer_list>
#include <limits>
#include <map>
#include <utility>

namespace Test {
namespace {

constexpr auto kInterval = crl::time(500);
constexpr auto kSampleInterval = crl::time(250);
constexpr auto kMaxRowsPerBatch = 512;
constexpr auto kMaxLogBytes = 32 * 1024 * 1024;
constexpr auto kMaxFiles = 4096;
constexpr auto kMaxTasks = 2048;
constexpr auto kMaxRequests = 8192;

struct Ids {
	int account = 0;
	int file = 0;
	int task = 0;
	int job = 0;
	int rpc = 0;
	int dc = 0;
};

struct TaskStats {
	Ids ids;
	const char *backend = "other";
	int64 size = 0;
	bool automatic = false;
	bool queued = false;
	bool wasQueued = false;
	bool dirty = false;
	int priority = 0;
	int64 requeues = 0;
	crl::time nextQueueEvent = 0;
	int outstanding = 0;
	int peakOutstanding = 0;
	int parked = 0;
	int64 sent = 0;
	int64 replies = 0;
	int64 received = 0;
	int64 delivered = 0;
	int64 deliveredBytes = 0;
	int64 cancelled = 0;
	int64 failed = 0;
	int64 redirected = 0;
	int64 playback = 0;
	int64 save = 0;
	int64 shared = 0;
	crl::time firstSend = -1;
	crl::time lastSend = -1;
	crl::time maxGap = 0;
	crl::time lastReply = -1;
	int64 lastPayloadBatch = 0;
	int64 lastOffset = -1;
	int route = 0;
	int index = 0;
};

struct Request {
	TaskStats *task = nullptr;
	int id = 0;
	int route = 0;
	int session = 0;
	int64 offset = 0;
	DownloadRpcKind kind = DownloadRpcKind::Part;
	bool parked = false;
};

struct SinkStats {
	Ids ids;
	bool dirty = false;
	int limit = 0;
	int outstanding = 0;
	int peakOutstanding = 0;
	int writes = 0;
	int peakWrites = 0;
	int64 written = 0;
	int64 committed = 0;
};

struct FileStats {
	Ids ids;
	bool dirty = false;
	bool hidden = false;
	int64 ready = 0;
	int64 total = 0;
	int64 updates = 0;
};

struct AccountStats {
	int id = 0;
	QHash<uint64, FileStats> files;
	QHash<QUuid, SinkStats> jobs;
};

struct DcStats {
	crl::time nextWindow = 0;
	crl::time nextCandidates = 0;
	int64 attempts = 0;
	int64 full = 0;
	bool dirty = false;
};

using Fields = std::initializer_list<std::pair<const char*, int64>>;

void AppendField(QByteArray &line, const char *key, int64 value) {
	line += ' ';
	line += key;
	line += '=';
	line += QByteArray::number(qlonglong(value));
}

void AppendField(QByteArray &line, const char *key, const char *value) {
	line += ' ';
	line += key;
	line += '=';
	line += value;
}

[[nodiscard]] const char *RpcKind(DownloadRpcKind kind) {
	switch (kind) {
	case DownloadRpcKind::Part: return "part";
	case DownloadRpcKind::CdnPart: return "cdn_part";
	case DownloadRpcKind::CdnHashes: return "cdn_hashes";
	case DownloadRpcKind::CdnReupload: return "cdn_reupload";
	}
	Unexpected("Download RPC kind");
}

[[nodiscard]] bool IsPayload(DownloadRpcKind kind) {
	return kind == DownloadRpcKind::Part || kind == DownloadRpcKind::CdnPart;
}

class Trace final {
public:
	Trace();

	[[nodiscard]] crl::time now() const { return crl::now() - _start; }
	[[nodiscard]] crl::time relative(crl::time at) const { return at - _start; }
	[[nodiscard]] int64 batch() const { return _batch; }
	[[nodiscard]] bool enabled() const { return _file.isOpen(); }
	void drop() { ++_dropped; }
	bool record(const char *event, Ids ids = {}, Fields fields = {},
		const char *kind = nullptr);
	void flush();
	void stop();

	void track(Main::Session *session, rpl::lifetime &lifetime);
	void untrack(Main::Session *session);
	[[nodiscard]] AccountStats *account(Main::Session *session);
	[[nodiscard]] FileStats *file(AccountStats &account, uint64 document);
	[[nodiscard]] SinkStats *job(Main::Session *session, const QUuid &id);
	[[nodiscard]] TaskStats *task(const DownloadTask *task);
	[[nodiscard]] Request *request(int request);
	void registerTask(const DownloadTask *task, Main::Session *session);
	void removeTask(const DownloadTask *task);
	void send(const DownloadTask *task, int request, int64 offset,
		int route, int index, DownloadRpcKind kind);
	void finish(int request, DownloadRpcEnd end);
	[[nodiscard]] Ids newJob(AccountStats &account, uint64 document);

	void config(Main::Session *session, const char *phase);
	bool windowSample(Main::Session *session, int dc, int selected, int bytes);
	bool candidateSample(const DownloadTask *first,
		const DownloadTask *selected, bool restricted, int queued, int observed);
	void sample(TaskStats &task);
	void sample(FileStats &file);
	void sample(SinkStats &sink);

private:
	void append(const char *event, Ids ids, Fields fields, const char *kind);

	const crl::time _start = crl::now();
	QTemporaryFile _file;
	QByteArray _buffer;
	base::Timer _timer;
	rpl::lifetime _lifetime;
	std::map<Main::Session*, AccountStats> _accounts;
	std::map<const DownloadTask*, TaskStats> _tasks;
	QHash<int, Request> _requests;
	std::map<std::pair<int, int>, DcStats> _dcs;
	int64 _samples = 0;
	int64 _written = 0;
	int64 _dropped = 0;
	int64 _batch = 1;
	int _rows = 0;
	int _nextAccount = 0;
	int _nextFile = 0;
	int _nextTask = 0;
	int _nextRpc = 0;
	int _nextJob = 0;

};

std::unique_ptr<Trace> ActiveTrace;

[[nodiscard]] Trace *Capture() {
	return (ActiveTrace && ActiveTrace->enabled()) ? ActiveTrace.get() : nullptr;
}

Trace::Trace()
: _file(cWorkingDir() + u"download-diagnostics-XXXXXX.log"_q)
, _timer([=] { flush(); }) {
	if (!_file.open()) {
		LOG(("M1 download diagnostics could not open its log."));
		return;
	}
	_file.setAutoRemove(false);
	_buffer.reserve(32 * 1024);
	_requests.reserve(1024);
	record("trace_start", {}, {
		{ "version", 1 },
		{ "bucket_ms", kInterval },
		{ "probe_ms", kSampleInterval },
		{ "part_bytes", Storage::kDownloadPartSize },
	});
	_timer.callEach(kInterval, Qt::CoarseTimer);
	Core::App().appDeactivatedValue(
	) | rpl::on_next([=](bool inactive) {
		record("application", {}, { { "inactive", inactive } });
	}, _lifetime);
	LOG(("M1 download diagnostics enabled. See download-diagnostics-*.log."));
}

void Trace::append(
		const char *event, Ids ids, Fields fields, const char *kind) {
	_buffer += "NDM1";
	AppendField(_buffer, "at", now());
	AppendField(_buffer, "event", event);
	AppendField(_buffer, "batch", _batch);
	if (ids.account) AppendField(_buffer, "account", ids.account);
	if (ids.file) AppendField(_buffer, "file", ids.file);
	if (ids.task) AppendField(_buffer, "task", ids.task);
	if (ids.job) AppendField(_buffer, "job", ids.job);
	if (ids.rpc) AppendField(_buffer, "rpc", ids.rpc);
	if (ids.dc) AppendField(_buffer, "dc", ids.dc);
	if (kind) AppendField(_buffer, "kind", kind);
	for (const auto &[key, value] : fields) {
		AppendField(_buffer, key, value);
	}
	_buffer += '\n';
}

bool Trace::record(const char *event, Ids ids, Fields fields, const char *kind) {
	if (_rows >= kMaxRowsPerBatch) {
		drop();
		return false;
	}
	++_rows;
	append(event, ids, fields, kind);
	return true;
}

void Trace::flush() {
	for (auto &[key, task] : _tasks) {
		sample(task);
	}
	for (auto &[key, account] : _accounts) {
		for (auto &file : account.files) {
			sample(file);
		}
		for (auto &job : account.jobs) {
			sample(job);
		}
	}
	for (auto &[key, dc] : _dcs) {
		if (dc.dirty && record("window_totals",
				{ .account = key.first, .dc = key.second }, {
					{ "attempts", dc.attempts },
					{ "full", dc.full },
				})) {
			dc.dirty = false;
		}
	}
	if (_dropped) {
		append("gap", {}, { { "dropped", std::exchange(_dropped, 0) } }, nullptr);
	}
	if (!_buffer.isEmpty()) {
		const auto atLimit = (_written + _buffer.size() > kMaxLogBytes - 128);
		if (atLimit) {
			_buffer.clear();
			append("trace_limit", {}, {}, nullptr);
		}
		const auto saved = (_file.write(_buffer) == _buffer.size()) && _file.flush();
		if (!saved) {
			LOG(("M1 download diagnostics stopped after a log write failure."));
		}
		if (atLimit || !saved) {
			_file.close();
			_timer.cancel();
		} else {
			_written += _buffer.size();
		}
		_buffer.clear();
		++_batch;
	}
	_rows = 0;
}

void Trace::stop() {
	if (enabled()) {
		flush();
		if (enabled()) {
			record("trace_end");
			flush();
		}
	}
}

void Trace::track(Main::Session *session, rpl::lifetime &lifetime) {
	auto &entry = _accounts[session];
	entry.id = ++_nextAccount;
	record("account_start", { .account = entry.id });
	config(session, "initial");
	session->appConfig().refreshed(
	) | rpl::on_next([=] {
		if (Capture()) {
			config(session, "refreshed");
		}
	}, lifetime);
	lifetime.add([=] {
		if (const auto trace = Capture()) {
			trace->untrack(session);
		}
	});
}

void Trace::untrack(Main::Session *session) {
	const auto i = _accounts.find(session);
	if (i == end(_accounts)) {
		return;
	}
	for (auto &file : i->second.files) {
		sample(file);
	}
	for (auto &job : i->second.jobs) {
		sample(job);
	}
	record("account_end", { .account = i->second.id });
	_accounts.erase(i);
}

AccountStats *Trace::account(Main::Session *session) {
	const auto i = _accounts.find(session);
	return (i != end(_accounts)) ? &i->second : nullptr;
}

FileStats *Trace::file(AccountStats &account, uint64 document) {
	const auto i = account.files.find(document);
	if (i != account.files.end()) {
		return &i.value();
	} else if (account.files.size() >= kMaxFiles) {
		drop();
		return nullptr;
	}
	return &account.files.insert(document, {
		.ids = { .account = account.id, .file = ++_nextFile },
	}).value();
}

Ids Trace::newJob(AccountStats &account, uint64 document) {
	const auto data = file(account, document);
	return {
		.account = account.id,
		.file = data ? data->ids.file : 0,
		.job = ++_nextJob,
	};
}

SinkStats *Trace::job(Main::Session *session, const QUuid &id) {
	if (const auto data = account(session)) {
		const auto i = data->jobs.find(id);
		return (i != data->jobs.end()) ? &i.value() : nullptr;
	}
	return nullptr;
}

TaskStats *Trace::task(const DownloadTask *task) {
	const auto i = _tasks.find(task);
	return (i != end(_tasks)) ? &i->second : nullptr;
}

Request *Trace::request(int request) {
	const auto i = _requests.find(request);
	return (i != _requests.end()) ? &i.value() : nullptr;
}

void Trace::registerTask(const DownloadTask *task, Main::Session *session) {
	const auto owner = account(session);
	if (!owner) {
		return;
	} else if (_tasks.size() >= kMaxTasks) {
		drop();
		return;
	}
	const auto location = std::get_if<StorageFileLocation>(&task->location().data);
	const auto file = (location && location->type() == StorageFileLocation::Type::Document)
		? this->file(*owner, task->objectId())
		: nullptr;
	_tasks.emplace(task, TaskStats{
		.ids = {
			.account = owner->id,
			.file = file ? file->ids.file : ++_nextFile,
			.task = ++_nextTask,
			.dc = task->dcId(),
		},
	});
}

void Trace::removeTask(const DownloadTask *task) {
	const auto i = _tasks.find(task);
	if (i != end(_tasks)) {
		auto &stats = i->second;
		sample(stats);
		if (stats.outstanding) {
			for (auto j = _requests.begin(); j != _requests.end();) {
				if (j.value().task == &stats) {
					j = _requests.erase(j);
				} else {
					++j;
				}
			}
			drop();
		}
		if (stats.firstSend >= 0 || stats.wasQueued) {
			record("task_end", stats.ids);
		}
		_tasks.erase(i);
	}
}

void Trace::send(
		const DownloadTask *task,
		int request,
		int64 offset,
		int route,
		int index,
		DownloadRpcKind kind) {
	const auto data = this->task(task);
	if (!data) {
		return;
	} else if (_requests.size() >= kMaxRequests) {
		drop();
		return;
	}
	const auto id = ++_nextRpc;
	_requests.insert(request, { data, id, route, index, offset, kind });
	++data->outstanding;
	data->peakOutstanding = std::max(data->peakOutstanding, data->outstanding);
	data->dirty = true;
	if (IsPayload(kind)) {
		const auto at = now();
		if (data->lastSend >= 0) {
			data->maxGap = std::max(data->maxGap, at - data->lastSend);
		} else {
			data->firstSend = at;
			auto ids = data->ids;
			ids.rpc = id;
			record("first_send", ids, {
				{ "offset", offset }, { "route", route }, { "session", index },
			}, RpcKind(kind));
		}
		++data->sent;
		data->lastSend = at;
		data->lastOffset = offset;
		data->route = route;
		data->index = index;
	} else {
		auto ids = data->ids;
		ids.rpc = id;
		record("cdn_control_send", ids, {
			{ "offset", offset }, { "route", route }, { "session", index },
		}, RpcKind(kind));
	}
}

void Trace::finish(int request, DownloadRpcEnd end) {
	const auto data = this->request(request);
	if (!data) {
		return;
	}
	auto &stats = *data->task;
	stats.dirty = true;
	--stats.outstanding;
	stats.parked -= data->parked ? 1 : 0;
	if (end == DownloadRpcEnd::Cancel) {
		++stats.cancelled;
	} else if (end == DownloadRpcEnd::Failure) {
		++stats.failed;
	} else if (end == DownloadRpcEnd::Redirect) {
		++stats.redirected;
	}
	if (!IsPayload(data->kind) || data->parked || end == DownloadRpcEnd::Failure) {
		auto ids = stats.ids;
		ids.rpc = data->id;
		record("rpc_end", ids, {
			{ "result", int(end) }, { "route", data->route },
			{ "session", data->session }, { "offset", data->offset },
		}, RpcKind(data->kind));
	}
	_requests.remove(request);
}

void Trace::config(Main::Session *session, const char *phase) {
	const auto data = account(session);
	if (!data) {
		return;
	}
	const auto read = [&](const QString &key) {
		const auto value = session->appConfig().get<double>(
			key, std::numeric_limits<double>::quiet_NaN());
		if (std::isnan(value)) {
			return std::pair(0, 0);
		} else if (!std::isfinite(value)
			|| value < std::numeric_limits<int>::min()
			|| value > std::numeric_limits<int>::max()
			|| std::trunc(value) != value) {
			return std::pair(0, 2);
		}
		return std::pair(int(value), (value > 0) ? 1 : 2);
	};
	const auto [small, smallStatus] = read(u"small_queue_max_active_operations_count"_q);
	const auto [large, largeStatus] = read(u"large_queue_max_active_operations_count"_q);
	record("app_config", { .account = data->id }, {
		{ "small", small }, { "small_status", smallStatus },
		{ "large", large }, { "large_status", largeStatus },
	}, phase);
}

bool Trace::windowSample(
		Main::Session *session, int dc, int selected, int bytes) {
	const auto data = account(session);
	if (!data) {
		return false;
	}
	auto &stats = _dcs[{ data->id, dc }];
	++stats.attempts;
	stats.full += (selected < 0) ? 1 : 0;
	stats.dirty = true;
	const auto at = now();
	if (at < stats.nextWindow) {
		return false;
	}
	stats.nextWindow = at + kSampleInterval;
	return record("window", { .account = data->id, .dc = dc }, {
		{ "selected_session", selected }, { "inflight_bytes", bytes },
		{ "attempt", stats.attempts },
	});
}

bool Trace::candidateSample(
		const DownloadTask *first,
		const DownloadTask *selected,
		bool restricted,
		int queued,
		int observed) {
	const auto data = task(first);
	if (!data) {
		return false;
	}
	auto &stats = _dcs[{ data->ids.account, data->ids.dc }];
	const auto at = now();
	if (at < stats.nextCandidates) {
		return false;
	}
	stats.nextCandidates = at + kSampleInterval;
	const auto chosen = task(selected);
	return record("candidates", {
		.account = data->ids.account,
		.dc = data->ids.dc,
	}, {
		{ "probe", ++_samples }, { "attempt", stats.attempts },
		{ "selected", chosen ? chosen->ids.task : 0 },
		{ "restricted", restricted }, { "queued", queued }, { "observed", observed },
	});
}

void Trace::sample(TaskStats &data) {
	if ((data.dirty || data.outstanding) && record("task_totals", data.ids, {
			{ "sent", data.sent }, { "replies", data.replies },
			{ "received", data.received }, { "delivered", data.delivered },
			{ "delivered_bytes", data.deliveredBytes },
			{ "cancelled", data.cancelled }, { "failed", data.failed },
			{ "redirected", data.redirected },
			{ "outstanding", data.outstanding }, { "parked", data.parked },
			{ "peak_outstanding", data.peakOutstanding },
			{ "requeues", data.requeues },
			{ "playback", data.playback }, { "save", data.save }, { "shared", data.shared },
			{ "first_send", data.firstSend }, { "last_send", data.lastSend },
			{ "last_reply", data.lastReply },
			{ "last_payload_batch", data.lastPayloadBatch },
			{ "max_send_gap", data.maxGap }, { "last_offset", data.lastOffset },
			{ "route", data.route }, { "session", data.index },
		}, data.backend)) {
		data.dirty = false;
	}
}

void Trace::sample(FileStats &data) {
	if (data.dirty && record("row_progress", data.ids, {
			{ "ready", data.ready }, { "total", data.total },
			{ "hidden", data.hidden }, { "updates", data.updates },
		})) {
		data.dirty = false;
	}
}

void Trace::sample(SinkStats &data) {
	if ((data.dirty || data.outstanding) && record("sink", data.ids, {
			{ "limit", data.limit }, { "outstanding", data.outstanding },
			{ "peak_outstanding", data.peakOutstanding },
			{ "writes_pending", data.writes }, { "peak_writes", data.peakWrites },
			{ "written", data.written }, { "committed", data.committed },
		})) {
		data.dirty = false;
		data.peakOutstanding = data.outstanding;
		data.peakWrites = data.writes;
	}
}

} // namespace

void TrackDownloadDiagnostics(Main::Session *session, rpl::lifetime &lifetime) {
	static const auto enabled = qgetenv("TDESKTOP_DOWNLOAD_DIAGNOSTICS") == "1";
	if (enabled && !ActiveTrace) {
		ActiveTrace = std::make_unique<Trace>();
	}
	if (const auto trace = Capture()) {
		trace->track(session, lifetime);
	}
}

void FinishDownloadDiagnostics() {
	if (ActiveTrace) {
		ActiveTrace->stop();
		ActiveTrace.reset();
	}
}

void DownloadDiagnosticsEvent(const char *event, int64 value) {
	if (const auto trace = Capture()) {
		trace->record(event, {}, { { "value", value } });
	}
}

bool DownloadDiagnosticsActive() {
	return Capture() != nullptr;
}

void DownloadBandwidthAttempts(Main::Session *session, const QUuid &id, int request,
		std::span<const qint64> attempts, qint64 bytes) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->job(session, id) : nullptr) {
		auto ids = data->ids;
		if (const auto rpc = trace->request(request)) {
			ids.rpc = rpc->id;
		}
		auto ordinal = 0;
		for (const auto at : attempts) {
			trace->record("bandwidth_transmit", ids, {
				{ "value", bytes }, { "transmit_at", trace->relative(at) },
				{ "attempt", ++ordinal },
			});
		}
	}
}

void RegisterDownloadTask(const DownloadTask *task, Main::Session *session) {
	if (const auto trace = Capture()) {
		trace->registerTask(task, session);
	}
}

void DownloadTaskBackend(const DownloadTask *task, const char *backend,
		int64 size, bool automatic) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->task(task) : nullptr) {
		data->backend = backend;
		data->size = size;
		data->automatic = automatic;
	}
}

void DownloadTaskQueued(const DownloadTask *task, int priority) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->task(task) : nullptr) {
		const auto at = trace->now();
		if (data->queued) {
			++data->requeues;
		}
		if (!data->queued || data->priority != priority || at >= data->nextQueueEvent) {
			trace->record(data->queued ? "reenqueue" : "enqueue", data->ids, {
				{ "priority", priority }, { "previous", data->priority },
				{ "size", data->size }, { "automatic", data->automatic },
			}, data->backend);
			data->nextQueueEvent = at + kSampleInterval;
		}
		data->queued = true;
		data->wasQueued = true;
		data->dirty = true;
		data->priority = priority;
	}
}

void DownloadTaskDemoted(const DownloadTask *task) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->task(task) : nullptr) {
		trace->record("priority_demoted", data->ids, { { "priority", -1 } });
		data->priority = -1;
	}
}

void DownloadTaskRemoved(const DownloadTask *task) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->task(task) : nullptr; data && data->queued) {
		data->queued = false;
		trace->record("queue_remove", data->ids);
	}
}

void DownloadTaskDestroyed(const DownloadTask *task) {
	if (const auto trace = Capture()) {
		trace->removeTask(task);
	}
}

void DownloadTaskEvent(const DownloadTask *task, const char *event,
		int64 value, int64 aux) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->task(task) : nullptr) {
		trace->record(event, data->ids, { { "value", value }, { "aux", aux } });
	}
}

void DownloadDcEvent(Main::Session *session, int dc, const char *event,
		int value) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->account(session) : nullptr) {
		trace->record(event, { .account = data->id, .dc = dc }, { { "value", value } });
	}
}

bool DownloadWindowSample(Main::Session *session, int dc, int selected, int bytes) {
	const auto trace = Capture();
	return trace && trace->windowSample(session, dc, selected, bytes);
}

void DownloadSessionWindow(Main::Session *session, int dc, int index,
		int requested, int budget) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->account(session) : nullptr) {
		trace->record("session_window", { .account = data->id, .dc = dc }, {
			{ "session", index }, { "inflight_bytes", requested }, { "budget", budget },
			{ "accounted_requests", requested / Storage::kDownloadPartSize },
		});
	}
}

bool DownloadCandidateSample(const DownloadTask *first, const DownloadTask *selected,
		bool restricted, int queued, int observed) {
	const auto trace = Capture();
	return trace && trace->candidateSample(first, selected, restricted, queued, observed);
}

void DownloadCandidate(const DownloadTask *task, int priority, int position,
		const char *reason, bool ready) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->task(task) : nullptr) {
		trace->record("candidate", data->ids, {
			{ "priority", priority }, { "position", position }, { "ready", ready },
			{ "sent", data->sent }, { "outstanding", data->outstanding },
			{ "parked", data->parked },
		}, reason);
	}
}

void DownloadRequestSent(const DownloadTask *task, int request, int64 offset,
		int route, int index, DownloadRpcKind kind) {
	if (const auto trace = Capture()) {
		trace->send(task, request, offset, route, index, kind);
	}
}

void DownloadRequestReply(int request, int64 bytes) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->request(request) : nullptr) {
		auto &stats = *data->task;
		if (IsPayload(data->kind) && bytes >= 0) {
			++stats.replies;
			stats.received += bytes;
			stats.lastReply = trace->now();
			if (bytes > 0) {
				stats.lastPayloadBatch = trace->batch();
			}
			stats.dirty = true;
		}
	}
}

void DownloadRequestFinished(int request, DownloadRpcEnd end) {
	if (const auto trace = Capture()) {
		trace->finish(request, end);
	}
}

void DownloadRpcEvent(int request, const char *event, int value, int route) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->request(request) : nullptr) {
		auto &stats = *data->task;
		if (route) {
			data->route = route;
			stats.route = route;
		}
		const auto wasParked = data->parked;
		const auto name = QByteArrayView(event);
		if (name == "server_wait"
			|| name == "premium_wait"
			|| name == "rpc_backoff"
			|| name == "authorization_wait") {
			data->parked = true;
		} else if (name == "rpc_replay") {
			data->parked = false;
		}
		stats.parked += int(data->parked) - int(wasParked);
		stats.dirty = true;
		auto ids = stats.ids;
		ids.rpc = data->id;
		trace->record(event, ids, {
			{ "value", value }, { "route", data->route },
			{ "session", data->session }, { "offset", data->offset },
		}, RpcKind(data->kind));
	}
}

void DownloadPartDelivered(const DownloadTask *task, int64 bytes) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->task(task) : nullptr) {
		++data->delivered;
		data->deliveredBytes += bytes;
		data->dirty = true;
	}
}

void DownloadFileEvent(Main::Session *session, uint64 document, const char *event,
		int64 value, int64 aux) {
	const auto trace = Capture();
	const auto owner = trace ? trace->account(session) : nullptr;
	if (const auto data = owner ? trace->file(*owner, document) : nullptr) {
		trace->record(event, data->ids, { { "value", value }, { "aux", aux } });
	}
}

void DownloadRowProgress(Main::Session *session, uint64 document,
		int64 ready, int64 total, bool hidden) {
	const auto trace = Capture();
	const auto owner = trace ? trace->account(session) : nullptr;
	if (const auto data = owner ? trace->file(*owner, document) : nullptr) {
		++data->updates;
		data->ready = ready;
		data->total = total;
		data->hidden = hidden;
		data->dirty = true;
	}
}

void RegisterDownloadJob(Main::Session *session, const QUuid &id, uint64 document,
		int state, const char *event) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->account(session) : nullptr) {
		const auto ids = trace->newJob(*data, document);
		data->jobs.insert(id, { .ids = ids });
		trace->record(event, ids, { { "state", state } });
	}
}

void DownloadJobEvent(Main::Session *session, const QUuid &id, const char *event,
		int64 value, int64 aux) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->job(session, id) : nullptr) {
		trace->record(event, data->ids, { { "value", value }, { "aux", aux } });
		if (QByteArrayView(event) == "job_retire") {
			trace->sample(*data);
			trace->account(session)->jobs.remove(id);
		}
	}
}

void DownloadSinkLimit(Main::Session *session, const QUuid &id, int limit) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->job(session, id) : nullptr) {
		data->limit = limit;
		data->dirty = true;
	}
}

void DownloadSinkProgress(Main::Session *session, const QUuid &id,
		int outstanding, int delta, int64 written, int64 committed) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->job(session, id) : nullptr) {
		data->outstanding = outstanding;
		data->peakOutstanding = std::max(data->peakOutstanding, outstanding);
		data->writes += delta;
		data->peakWrites = std::max(data->peakWrites, data->writes);
		data->written = written;
		data->committed = committed;
		data->dirty = true;
	}
}

void DownloadSinkReset(Main::Session *session, const QUuid &id) {
	const auto trace = Capture();
	if (const auto data = trace ? trace->job(session, id) : nullptr) {
		trace->sample(*data);
		data->outstanding = data->writes = 0;
		data->peakOutstanding = data->peakWrites = 0;
		trace->record("sink_reset", data->ids);
	}
}

void DownloadStreamPart(const Media::Streaming::Loader *loader, DownloadStreamOwner owner) {
	const auto trace = Capture();
	const auto task = trace ? dynamic_cast<const DownloadTask*>(loader) : nullptr;
	if (const auto data = task ? trace->task(task) : nullptr) {
		switch (owner) {
		case DownloadStreamOwner::Playback: ++data->playback; break;
		case DownloadStreamOwner::Save: ++data->save; break;
		case DownloadStreamOwner::Shared: ++data->shared; break;
		}
		data->dirty = true;
	}
}

} // namespace Test

#else

namespace Test {

void TrackDownloadDiagnostics(Main::Session*, rpl::lifetime&) {}
void FinishDownloadDiagnostics() {}
void DownloadDiagnosticsEvent(const char*, int64) {}
bool DownloadDiagnosticsActive() { return false; }
void DownloadBandwidthAttempts(Main::Session*, const QUuid&, int, std::span<const qint64>, qint64) {}
void RegisterDownloadTask(const DownloadTask*, Main::Session*) {}
void DownloadTaskBackend(const DownloadTask*, const char*, int64, bool) {}
void DownloadTaskQueued(const DownloadTask*, int) {}
void DownloadTaskDemoted(const DownloadTask*) {}
void DownloadTaskRemoved(const DownloadTask*) {}
void DownloadTaskDestroyed(const DownloadTask*) {}
void DownloadTaskEvent(const DownloadTask*, const char*, int64, int64) {}
void DownloadDcEvent(Main::Session*, int, const char*, int) {}
bool DownloadWindowSample(Main::Session*, int, int, int) { return false; }
void DownloadSessionWindow(Main::Session*, int, int, int, int) {}
bool DownloadCandidateSample(const DownloadTask*, const DownloadTask*,
		bool, int, int) { return false; }
void DownloadCandidate(const DownloadTask*, int, int, const char*, bool) {}
void DownloadRequestSent(const DownloadTask*, int, int64, int, int, DownloadRpcKind) {}
void DownloadRequestReply(int, int64) {}
void DownloadRequestFinished(int, DownloadRpcEnd) {}
void DownloadRpcEvent(int, const char*, int, int) {}
void DownloadPartDelivered(const DownloadTask*, int64) {}
void DownloadFileEvent(Main::Session*, uint64, const char*, int64, int64) {}
void DownloadRowProgress(Main::Session*, uint64, int64, int64, bool) {}
void RegisterDownloadJob(Main::Session*, const QUuid&, uint64, int, const char*) {}
void DownloadJobEvent(Main::Session*, const QUuid&, const char*, int64, int64) {}
void DownloadSinkLimit(Main::Session*, const QUuid&, int) {}
void DownloadSinkProgress(Main::Session*, const QUuid&, int, int, int64, int64) {}
void DownloadSinkReset(Main::Session*, const QUuid&) {}
void DownloadStreamPart(const Media::Streaming::Loader*, DownloadStreamOwner) {}

} // namespace Test

#endif
