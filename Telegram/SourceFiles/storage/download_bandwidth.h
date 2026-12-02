/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "storage/download_scheduling.h"

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace Storage {

inline constexpr auto kBandwidthChunk = qint64(128) * 1024;
inline constexpr auto kBandwidthOutstanding = qint64(16) * 1024 * 1024;
inline constexpr auto kBandwidthReservationLease = qint64(1000);
inline constexpr auto kBandwidthGlobalCredit = 1;
inline constexpr auto kBandwidthFileCredit = 2;
inline constexpr auto kBandwidthGlobalWindow = 4;
inline constexpr auto kBandwidthFileWindow = 8;
inline constexpr auto kBandwidthRouteBlocked = 16;

[[nodiscard]] inline std::optional<qint64> ParseDownloadBandwidth(
		QStringView input,
		qint64 unit = 1) {
	if (input.isEmpty() || input.size() > 9
		|| (unit != 1 && unit != 1024 && unit != 1024 * 1024)) {
		return std::nullopt;
	}
	auto value = qint64(0);
	for (const auto ch : input) {
		const auto digit = ch.unicode() - u'0';
		if (digit < 0 || digit > 9) {
			return std::nullopt;
		}
		value = value * 10 + digit;
	}
	const auto bytes = value * unit;
	return ValidDownloadQueueRate(bytes) ? std::optional(bytes) : std::nullopt;
}

class DownloadBandwidthBucket {
public:
	explicit DownloadBandwidthBucket(qint64 rate = 0, qint64 now = 0)
	: _rate(rate)
	, _updated(std::max(now, qint64(0))) {
	}

	[[nodiscard]] qint64 rate() const { return _rate; }
	[[nodiscard]] qint64 capacity() const {
		return std::clamp(_rate / 4, kBandwidthChunk, qint64(4) * 1024 * 1024);
	}
	[[nodiscard]] qint64 outstandingLimit() const {
		return _rate
			? std::clamp((_rate / 2 / kBandwidthChunk) * kBandwidthChunk,
				kBandwidthChunk, kBandwidthOutstanding)
			: kBandwidthOutstanding;
	}

	void setRate(qint64 rate, qint64 now) {
		if (_rate == rate) {
			return;
		}
		refill(now);
		_rate = rate;
		_credit = rate ? std::min(_credit, capacity() * 1000) : 0;
	}

	[[nodiscard]] qint64 wait(qint64 bytes, qint64 now) {
		refill(now);
		const auto shortfall = bytes * 1000 - _credit;
		return (_rate && shortfall > 0) ? (shortfall + _rate - 1) / _rate : 0;
	}

	void spend(qint64 bytes) {
		if (_rate) {
			_credit -= bytes * 1000;
		}
	}

private:
	void refill(qint64 now) {
		if (now <= _updated) {
			return;
		}
		const auto elapsed = now - _updated;
		_updated = now;
		if (_rate) {
			const auto missing = capacity() * 1000 - _credit;
			_credit += (elapsed >= (missing + _rate - 1) / _rate)
				? missing
				: elapsed * _rate;
		}
	}

	qint64 _rate = 0;
	qint64 _updated = 0;
	qint64 _credit = 0;

};

class DownloadBandwidthMeter {
public:
	void add(qint64 bytes, qint64 now) {
		if (bytes <= 0 || now < _last) {
			return;
		}
		if (!_first || now - _last >= kWindow) {
			reset();
			_first = now;
		} else if (now > _last) {
			const auto interval = now - _last;
			_interval = _interval ? (2 * _interval + interval) / 3 : interval;
		}
		const auto second = now / 1000;
		auto &sample = _samples[second % _samples.size()];
		if (sample.second != second) {
			sample = { second, 0 };
		}
		sample.bytes += bytes;
		_last = now;
		++_deliveries;
	}

	[[nodiscard]] qint64 speed(qint64 now) const {
		if (!_first || now < _last || now - _last >= kWindow
			|| now - *_first < 1000 || _deliveries < 2) {
			return 0;
		}
		const auto window = std::min(now - *_first, kWindow);
		const auto cutoff = (now - window) / 1000;
		auto bytes = qint64(0);
		for (const auto &sample : _samples) {
			if (sample.second > cutoff) {
				bytes += sample.bytes;
			}
		}
		return bytes * 1000 / window;
	}

	[[nodiscard]] qint64 usefulSpeed(qint64 now) const {
		const auto silence = std::clamp(2 * _interval, qint64(2000), kWindow);
		return now - _last < silence ? speed(now) : 0;
	}

	void reset() { *this = DownloadBandwidthMeter(); }

private:
	static constexpr auto kWindow = qint64(16000);
	struct Sample {
		qint64 second = -1;
		qint64 bytes = 0;
	};
	std::array<Sample, 17> _samples = {};
	std::optional<qint64> _first;
	qint64 _last = 0;
	qint64 _interval = 0;
	qint64 _deliveries = 0;

};

class DownloadBandwidth {
	struct State;

public:
	class Request;
	struct Job {
		const quint64 sequence;

	private:
		friend class DownloadBandwidth;
		friend struct State;
		friend class Request;
		Job(quint64 sequence, qint64 rate, qint64 now)
		: sequence(sequence), bucket(rate, now) {
		}

		DownloadBandwidthBucket bucket;
		qint64 outstanding = 0;
		qint64 pending = 0;
		bool live = true;

	};

	class Request {
	public:
		struct Settlement {
			int attempts = 0;
			bool managedResponse = false;
			std::optional<qint64> lastTransmit;
			bool ambiguousResponse = false;
			bool playbackResponse = false;
		};
		~Request() {
			if (_active) {
				settle();
			}
		}
		[[nodiscard]] qint64 transmit(qint64 now);
		[[nodiscard]] int blockReason() const;
		[[nodiscard]] bool canDrain() const;
		[[nodiscard]] bool hasSaveOwner() const;
		[[nodiscard]] std::span<const qint64> transmittedAt() const;
		void park();
		void deferUntil(qint64 deadline);
		bool setRouteAllowed(bool fresh, bool replay);
		void setSaveOwner(std::shared_ptr<Job> job, bool playback = false);
		void promotePlayback();
		Settlement settle();

	private:
		friend class DownloadBandwidth;
		friend struct State;
		Request(std::shared_ptr<State> state, std::shared_ptr<Job> job, qint64 now)
		: _state(std::move(state))
		, _job(std::move(job))
		, _reservedAt(std::max(now, qint64(0))) {
		}
		void releasePending();
		void releaseSlot();

		const std::shared_ptr<State> _state;
		std::shared_ptr<Job> _job;
		std::shared_ptr<Job> _slotJob;
		const qint64 _reservedAt;
		std::unique_ptr<std::array<qint64, 16>> _trace;
		std::optional<qint64> _lastTransmit;
		int _attempts = 0;
		int _unresolvedAttempts = 0;
		bool _playback = false;
		bool _managedAttempt = false;
		bool _playbackAttempt = false;
		bool _unanswered = false;
		bool _routeAllowed = true;
		bool _replayRouteAllowed = true;
		qint64 _retryUntil = 0;
		bool _pending = false;
		bool _waitingForSlot = false;
		int _blockReason = 0;
		bool _settled = false;
		bool _active = false;

	};

	[[nodiscard]] qint64 globalRate() const;
	void setGlobalRate(qint64 rate, qint64 now);
	void setRate(Job &job, qint64 rate, qint64 now);
	void revoke(Job &job);
	[[nodiscard]] std::shared_ptr<Job> createJob(qint64 rate, qint64 now);
	[[nodiscard]] qint64 wait(Job &job, qint64 now) const;
	[[nodiscard]] int observeBlock(const Job &job, qint64 now) const;
	[[nodiscard]] std::shared_ptr<Request> reserve(
		std::shared_ptr<Job> job, qint64 now, bool trace = false);
	[[nodiscard]] std::shared_ptr<Request> playback(qint64 now, bool trace = false);
	[[nodiscard]] qint64 outstanding() const;
	[[nodiscard]] bool hasWaitingForSlot() const;

private:
	struct State {
		void expire(qint64 now);

		std::mutex mutex;
		DownloadBandwidthBucket bucket;
		qint64 outstanding = 0;
		qint64 pending = 0;
		int waitingForSlot = 0;
		std::vector<Request*> leases;
	};

	[[nodiscard]] qint64 waitLocked(Job &job, qint64 now) const;
	const std::shared_ptr<State> _state = std::make_shared<State>();
	quint64 _sequence = 0;

};

inline qint64 DownloadBandwidth::globalRate() const {
	const auto lock = std::lock_guard(_state->mutex);
	return _state->bucket.rate();
}

inline void DownloadBandwidth::setGlobalRate(qint64 rate, qint64 now) {
	const auto lock = std::lock_guard(_state->mutex);
	_state->bucket.setRate(rate, now);
}

inline void DownloadBandwidth::setRate(Job &job, qint64 rate, qint64 now) {
	const auto lock = std::lock_guard(_state->mutex);
	job.bucket.setRate(rate, now);
}

inline void DownloadBandwidth::revoke(Job &job) {
	const auto lock = std::lock_guard(_state->mutex);
	job.live = false;
}

inline std::shared_ptr<DownloadBandwidth::Job> DownloadBandwidth::createJob(
		qint64 rate,
		qint64 now) {
	return std::shared_ptr<Job>(new Job(++_sequence, rate, now));
}

inline qint64 DownloadBandwidth::wait(Job &job, qint64 now) const {
	const auto lock = std::lock_guard(_state->mutex);
	return waitLocked(job, now);
}

inline int DownloadBandwidth::observeBlock(const Job &job, qint64 now) const {
	const auto lock = std::lock_guard(_state->mutex);
	const auto reason = [&](DownloadBandwidthBucket bucket,
			qint64 pending, qint64 outstanding, int window, int credit) {
		if (bucket.rate()
			&& (outstanding >= bucket.outstandingLimit() || pending + kBandwidthChunk > bucket.capacity())) {
			return window;
		}
		return bucket.wait(pending + kBandwidthChunk, now) ? credit : 0;
	};
	return reason(_state->bucket, _state->pending, _state->outstanding,
		kBandwidthGlobalWindow, kBandwidthGlobalCredit)
		| reason(job.bucket, job.pending, job.outstanding, kBandwidthFileWindow, kBandwidthFileCredit);
}

inline qint64 DownloadBandwidth::waitLocked(Job &job, qint64 now) const {
	if (!job.live) {
		return -1;
	}
	_state->expire(now);
	const auto &state = *_state;
	const auto globalWindow = state.bucket.rate()
		&& (state.outstanding >= state.bucket.outstandingLimit()
			|| state.pending + kBandwidthChunk > state.bucket.capacity());
	const auto jobWindow = job.bucket.rate()
		&& (job.outstanding >= job.bucket.outstandingLimit()
			|| job.pending + kBandwidthChunk > job.bucket.capacity());
	if (globalWindow || jobWindow) {
		return state.leases.empty() ? -1
			: kBandwidthReservationLease
				- (std::max(now, state.leases.front()->_reservedAt) - state.leases.front()->_reservedAt);
	}
	// A worker settles first-send credit at transmission, including after connection setup.
	const auto global = _state->bucket.wait(state.pending + kBandwidthChunk, now);
	const auto individual = job.bucket.wait(job.pending + kBandwidthChunk, now);
	return std::max(global, individual);
}

inline std::shared_ptr<DownloadBandwidth::Request> DownloadBandwidth::reserve(
		std::shared_ptr<Job> job,
		qint64 now,
		bool trace) {
	const auto lock = std::lock_guard(_state->mutex);
	if (waitLocked(*job, now)) {
		return {};
	}
	auto result = std::shared_ptr<Request>(new Request(_state, job, now));
	if (trace) {
		result->_trace = std::make_unique<std::array<qint64, 16>>();
	}
	_state->leases.push_back(result.get());
	result->_active = true;
	result->_pending = true;
	result->_slotJob = job;
	_state->outstanding += kBandwidthChunk;
	_state->pending += kBandwidthChunk;
	job->outstanding += kBandwidthChunk;
	job->pending += kBandwidthChunk;
	return result;
}

inline std::shared_ptr<DownloadBandwidth::Request> DownloadBandwidth::playback(
		qint64 now,
		bool trace) {
	auto result = std::shared_ptr<Request>(new Request(_state, nullptr, now));
	if (trace) {
		result->_trace = std::make_unique<std::array<qint64, 16>>();
	}
	result->_active = true;
	result->_playback = true;
	return result;
}

inline qint64 DownloadBandwidth::outstanding() const {
	const auto lock = std::lock_guard(_state->mutex);
	return _state->outstanding;
}

inline bool DownloadBandwidth::hasWaitingForSlot() const {
	const auto lock = std::lock_guard(_state->mutex);
	return _state->waitingForSlot != 0;
}

inline qint64 DownloadBandwidth::Request::transmit(qint64 now) {
	const auto lock = std::lock_guard(_state->mutex);
	if (_settled) {
		return -1;
	} else if (now < _retryUntil) {
		return _retryUntil - now;
	} else if (_playback) {
		if (std::exchange(_waitingForSlot, false)) {
			--_state->waitingForSlot;
		}
		_blockReason = 0;
		_playbackAttempt = _unanswered = true;
		_unresolvedAttempts = std::min(_unresolvedAttempts + 1, 2);
		_lastTransmit = now;
		return 0;
	} else if (!_job || !_job->live) {
		return -1;
	} else if (!((_unanswered && _managedAttempt) ? _replayRouteAllowed : _routeAllowed)) {
		if (std::exchange(_waitingForSlot, false)) {
			--_state->waitingForSlot;
		}
		_blockReason = kBandwidthRouteBlocked;
		return -2;
	}
	_state->expire(now);
	const auto globalWindow = !_slotJob && _state->bucket.rate()
		&& _state->outstanding >= _state->bucket.outstandingLimit();
	const auto jobWindow = _slotJob != _job && _job->bucket.rate()
		&& _job->outstanding >= _job->bucket.outstandingLimit();
	const auto slotBlocked = globalWindow || jobWindow;
	if (std::exchange(_waitingForSlot, slotBlocked) != slotBlocked) {
		_state->waitingForSlot += slotBlocked ? 1 : -1;
	}
	if (slotBlocked) {
		_blockReason = (globalWindow ? kBandwidthGlobalWindow : 0)
			| (jobWindow ? kBandwidthFileWindow : 0);
		return -2;
	}
	const auto global = _state->bucket.wait(kBandwidthChunk, now);
	const auto individual = _job->bucket.wait(kBandwidthChunk, now);
	_blockReason = (global ? kBandwidthGlobalCredit : 0)
		| (individual ? kBandwidthFileCredit : 0);
	if (_blockReason) {
		return std::max(global, individual);
	}
	releasePending();
	if (!_slotJob) {
		_state->outstanding += kBandwidthChunk;
	} else if (_slotJob != _job) {
		_slotJob->outstanding -= kBandwidthChunk;
	}
	if (_slotJob != _job) {
		_job->outstanding += kBandwidthChunk;
		_slotJob = _job;
	}
	if (_trace && size_t(_attempts) < _trace->size()) {
		(*_trace)[_attempts] = now;
	}
	++_attempts;
	_managedAttempt = _unanswered = true;
	_unresolvedAttempts = std::min(_unresolvedAttempts + 1, 2);
	_lastTransmit = now;
	_state->bucket.spend(kBandwidthChunk);
	_job->bucket.spend(kBandwidthChunk);
	return 0;
}

inline void DownloadBandwidth::State::expire(qint64 now) {
	const auto first = std::find_if(leases.begin(), leases.end(), [&](const Request *request) {
		return now <= request->_reservedAt || now - request->_reservedAt < kBandwidthReservationLease;
	});
	for (auto i = leases.begin(); i != first; ++i) {
		const auto request = *i;
		request->_pending = false;
		pending -= kBandwidthChunk;
		request->_slotJob->pending -= kBandwidthChunk;
		outstanding -= kBandwidthChunk;
		request->_slotJob->outstanding -= kBandwidthChunk;
		request->_slotJob.reset();
	}
	leases.erase(leases.begin(), first);
}

inline void DownloadBandwidth::Request::releasePending() {
	if (std::exchange(_pending, false)) {
		_state->pending -= kBandwidthChunk;
		_slotJob->pending -= kBandwidthChunk;
		std::erase(_state->leases, this);
	}
}

inline void DownloadBandwidth::Request::releaseSlot() {
	releasePending();
	if (_slotJob) {
		_state->outstanding -= kBandwidthChunk;
		_slotJob->outstanding -= kBandwidthChunk;
		_slotJob.reset();
	}
}

inline bool DownloadBandwidth::Request::canDrain() const {
	const auto lock = std::lock_guard(_state->mutex);
	return !_unanswered;
}

inline bool DownloadBandwidth::Request::hasSaveOwner() const {
	const auto lock = std::lock_guard(_state->mutex);
	return bool(_job);
}

inline int DownloadBandwidth::Request::blockReason() const {
	const auto lock = std::lock_guard(_state->mutex);
	return _settled ? 0 : _blockReason;
}

inline std::span<const qint64> DownloadBandwidth::Request::transmittedAt() const {
	const auto lock = std::lock_guard(_state->mutex);
	return (_settled && _trace)
		? std::span<const qint64>(*_trace).first(std::min(size_t(_attempts), _trace->size()))
		: std::span<const qint64>();
}

inline void DownloadBandwidth::Request::park() {
	const auto lock = std::lock_guard(_state->mutex);
	if (_settled) {
		return;
	}
	if (_unresolvedAttempts <= 1) {
		_managedAttempt = _playbackAttempt = false;
		_unresolvedAttempts = 0;
	}
	_unanswered = false;
	releaseSlot();
}

inline void DownloadBandwidth::Request::deferUntil(qint64 deadline) {
	const auto lock = std::lock_guard(_state->mutex);
	_retryUntil = std::max(_retryUntil, deadline);
}

inline bool DownloadBandwidth::Request::setRouteAllowed(bool fresh, bool replay) {
	const auto lock = std::lock_guard(_state->mutex);
	const auto changed = (_routeAllowed != fresh || _replayRouteAllowed != replay);
	_routeAllowed = fresh;
	_replayRouteAllowed = replay;
	return changed;
}

inline void DownloadBandwidth::Request::setSaveOwner(std::shared_ptr<Job> job, bool playback) {
	const auto lock = std::lock_guard(_state->mutex);
	_job = std::move(job);
	_playback = playback;
	if (playback && std::exchange(_waitingForSlot, false)) {
		--_state->waitingForSlot;
	}
	if (playback && !_unanswered) {
		releaseSlot();
	}
}

inline void DownloadBandwidth::Request::promotePlayback() {
	const auto lock = std::lock_guard(_state->mutex);
	if (_settled) {
		return;
	}
	_playback = true;
	if (std::exchange(_waitingForSlot, false)) {
		--_state->waitingForSlot;
	}
	if (!_unanswered) {
		releaseSlot();
	}
}

inline DownloadBandwidth::Request::Settlement DownloadBandwidth::Request::settle() {
	const auto lock = std::lock_guard(_state->mutex);
	if (std::exchange(_settled, true)) {
		return {};
	}
	if (std::exchange(_waitingForSlot, false)) {
		--_state->waitingForSlot;
	}
	releaseSlot();
	return { _attempts, _managedAttempt && !_playbackAttempt, _lastTransmit,
		_managedAttempt && _playbackAttempt, _playbackAttempt };
}

} // namespace Storage
