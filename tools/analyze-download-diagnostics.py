"""Summarize one NexaGram download diagnostic capture."""

import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass
from itertools import groupby
from pathlib import Path


def read_rows(path, quality):
    with path.open(encoding="utf-8", errors="replace") as source:
        for line in source:
            if not line.startswith("NDM1 "):
                if line.strip():
                    quality["unrecognized"] += 1
                continue
            try:
                fields = [token.split("=", 1) for token in line.split()[1:]]
                row = {
                    key: value if key in ("event", "kind") else int(value)
                    for key, value in fields
                }
                if (len(row) != len(fields) or not row.get("event")
                        or row["at"] < 0 or row["batch"] < 1):
                    raise ValueError
            except (KeyError, ValueError):
                quality["malformed"] += 1
            else:
                yield row


@dataclass
class Span:
    start: int
    last: int
    signature: object
    observations: int = 1


class Spans:
    def __init__(self, sample_gap):
        self.sample_gap = sample_gap
        self.open = {}
        self.closed = []

    def observe(self, key, at, signature):
        previous = self.open.get(key)
        if previous and previous.signature == signature:
            if at - previous.last <= self.sample_gap:
                previous.last = at
                previous.observations += 1
                return
        self.close(key)
        if signature is not None:
            self.open[key] = Span(at, at, signature)

    def close(self, key):
        previous = self.open.pop(key, None)
        if previous and previous.observations > 1:
            self.closed.append((key, previous))

    def close_all(self):
        for key in list(self.open):
            self.close(key)


def mean_kib_per_sec(byte_count, first_ms, last_ms):
    return (f"{byte_count * 1000 / (1024 * (last_ms - first_ms)):.1f} KiB/s"
            if byte_count and 0 <= first_ms < last_ms else "unknown")


class Analysis:
    WAIT_EVENTS = {"server_wait", "premium_wait", "rpc_backoff", "authorization_wait"}
    WAIT_LIFECYCLE = WAIT_EVENTS | {"rpc_replay", "rpc_end"}
    RECOVERY_EVENTS = {
        "managed_ownership_begin", "managed_replay_route", "managed_retry_deadline",
        "managed_retry_expired", "managed_network_restored", "reference_refresh",
        "reference_refreshed", "reference_unchanged", "reference_stale",
        "reference_source_rejected", "reference_retry_exhausted", "reference_timeout", "source_timeout",
        "managed_account_teardown", "managed_playback_join", "managed_playback_leave",
        "managed_response_ambiguous", "file_migrate", "cdn_redirect",
        "cdn_token_retry", "cdn_hash_invalid", "cdn_reupload_needed", "cdn_reupload_exhausted",
    }
    TOTALS = ("sent", "replies", "received", "delivered", "cancelled", "failed")
    MANAGED_EVENTS = (
        "admission_wake", "admission_cap", "admission_cap_drain",
        "admission_eligible", "admission_now", "admission_attempt", "admission_rotate",
        "admission_success", "admission_destination", "admission_dc_block",
        "admission_write_failure", "admission_loader_failure",
        "admission_small_limit", "admission_large_limit", "permit_acquire",
        "permit_release", "permit_route", "permit_drain", "permit_shared_playback",
        "permit_retry_deadline", "managed_dispatch", "admission_shutdown",
    )

    def __init__(self, account, file_id, bandwidth_window=None):
        self.account = account
        self.file_id = file_id
        self.quality = Counter()
        self.events = Counter()
        self.tasks = {}
        self.window_totals = {}
        self.window_samples = defaultdict(lambda: [0, 0, 0])
        self.open_waits = {}
        self.closed_waits = []
        self.interrupted_waits = []
        self.ready = Spans(1000)
        self.sink = Spans(1500)
        self.overlap_buckets = 0
        self.largest_overlap = 0
        self.overlap_examples = []
        self.bandwidth_window = bandwidth_window
        self.bandwidth_jobs = defaultdict(Counter)
        self.bandwidth_peak = 0
        self.bandwidth_seconds = Counter()
        self.bandwidth_limits = []
        self.bandwidth_waits = {}
        self.bandwidth_closed = []
        self.first_at = None
        self.last_at = 0
        self.recovery = Counter()
        self.recovery_rpcs = defaultdict(Counter)
        self.storage = defaultdict(Counter)
        self.storage_owners = Counter()
        self.storage_waits = Counter()

    def selected(self, row):
        return ((self.account is None or self.account == row.get("account"))
                and (self.file_id is None or self.file_id == row.get("file")))

    def analyze(self, path):
        previous_batch = 0
        previous_at = -1
        for batch, rows in groupby(read_rows(path, self.quality), key=lambda row: row["batch"]):
            observations = list(rows)
            malformed_before = self.quality["malformed"]
            if batch != previous_batch + 1 or observations[0]["at"] < previous_at:
                self.quality["discontinuous_batches"] += 1
            previous_batch = batch
            previous_at = observations[-1]["at"]
            lost = any(row["event"] in {"gap", "trace_limit"} for row in observations)
            incomplete = bool(malformed_before or lost or self.quality["discontinuous_batches"])
            if incomplete:
                self.ready.close_all()
                self.sink.close_all()
                self.interrupted_waits.extend(self.open_waits.values())
                self.open_waits.clear()
                self.bandwidth_waits.clear()
            self.batch(observations, incomplete)
        self.ready.close_all()
        self.sink.close_all()

    def batch(self, rows, incomplete):
        progress = set()
        probe = None
        candidates = []
        for row in rows:
            event = row["event"]
            self.events[event] += 1
            selected = self.selected(row)
            if selected and event in self.RECOVERY_EVENTS:
                self.recovery[event] += 1
            if selected and row.get("rpc") and (
                    event in self.RECOVERY_EVENTS
                    or event in self.WAIT_LIFECYCLE
                    or event == "bandwidth_transmit"):
                key = (row.get("account", 0), row["rpc"])
                self.recovery_rpcs[key][event] += 1
            if self.first_at is None:
                self.first_at = row["at"]
            self.last_at = row["at"]
            if event == "bandwidth_global_rate" or (selected and (
                    event.startswith("bandwidth_") or event in {"queue_rate", "job_retire"})):
                self.observe_bandwidth(row, incomplete)
            if selected and event.startswith("storage_"):
                self.observe_storage(row)
            if event == "gap":
                self.quality["dropped_observations"] += row.get("dropped", 1)
            if event != "candidate" and probe:
                self.candidates(probe, candidates, incomplete)
                probe = None
                candidates = []
            if event == "candidates":
                probe = row
            elif event == "candidate" and probe:
                candidates.append(row)
            elif event == "task_totals" and selected:
                previous = self.tasks.get(row.get("task"))
                if (row.get("last_payload_batch") == row["batch"]
                        and row.get("received", 0) > (previous or {}).get("received", 0)):
                    progress.add((row.get("account"), row.get("file")))
                self.tasks[row.get("task")] = row
            elif event == "sink" and selected and not incomplete:
                limit = row.get("limit", 0)
                blocked = (limit and row.get("outstanding", 0) >= limit
                           and row.get("writes_pending", 0) > 0)
                self.sink.observe(
                    (row.get("account"), row.get("file"), row.get("job")),
                    row["at"], row.get("written") if blocked else None,
                )
            elif event == "sink_reset" and selected:
                self.sink.close((row.get("account"), row.get("file"), row.get("job")))
            elif event in {"window_totals", "session_window"}:
                if self.account is None or self.account == row.get("account"):
                    self.window(row)
            elif event in self.WAIT_LIFECYCLE and selected:
                if not incomplete:
                    self.transport_wait(row)
                elif event in self.WAIT_EVENTS:
                    self.interrupted_waits.append(row)
            elif event in {"task_end", "queue_remove"} and selected:
                self.ready.close((row.get("account"), row.get("dc"), row.get("task")))
        if probe:
            self.candidates(probe, candidates, incomplete)
        if len(progress) > 1 and not incomplete:
            self.overlap_buckets += 1
            self.largest_overlap = max(self.largest_overlap, len(progress))
            if len(self.overlap_examples) < 8:
                self.overlap_examples.append((rows[0]["batch"], sorted(progress)))

    def candidates(self, probe, candidates, incomplete):
        scope = (probe.get("account"), probe.get("dc"))
        keys = set()
        if len(candidates) != probe.get("observed"):
            self.quality["incomplete_candidate_sets"] += 1
            incomplete = True
        if probe.get("observed", 0) < probe.get("queued", 0):
            self.quality["candidate_sets_with_unobserved_tail"] += 1
        if not incomplete:
            for row in candidates:
                if not self.selected(row):
                    continue
                key = (*scope, row.get("task"))
                keys.add(key)
                skipped = (probe.get("selected", 0) > 0 and row.get("ready") == 1
                           and not any(job[:2] == (row.get("account", 0), row.get("file", 0))
                                       for job in self.bandwidth_waits)
                           and row.get("kind") in {"later", "priority"})
                self.ready.observe(key, row["at"],
                                   (row.get("file"), row.get("sent")) if skipped else None)
        for key in list(self.ready.open):
            if key[:2] == scope and key not in keys:
                self.ready.close(key)

    def window(self, row):
        scope = (row.get("account"), row.get("dc"))
        if row["event"] == "window_totals":
            self.window_totals[scope] = row
        elif row.get("budget", 0) > 0:
            sample = self.window_samples[(*scope, row.get("session"))]
            sample[0] += 1
            sample[1] += row.get("inflight_bytes", 0)
            sample[2] += row["budget"]

    def transport_wait(self, row):
        key = (row.get("account"), row.get("rpc"))
        if row["event"] in self.WAIT_EVENTS:
            if key not in self.open_waits:
                self.open_waits[key] = row
        elif key in self.open_waits:
            self.closed_waits.append((self.open_waits.pop(key), row))

    def observe_bandwidth(self, row, incomplete):
        event = row["event"]
        key = (row.get("account", 0), row.get("file", 0), row.get("job", 0))
        at = row.get("transmit_at", row["at"])
        value = row.get("value", 0)
        if event in {"bandwidth_global_rate", "bandwidth_job_rate", "queue_rate"}:
            self.bandwidth_limits.append((at, event, key, value))
        elif event in {"bandwidth_wait", "job_retire"}:
            if not incomplete and event == "bandwidth_wait" and value:
                self.bandwidth_waits.setdefault(key, at)
            elif key in self.bandwidth_waits:
                self.bandwidth_closed.append((key, self.bandwidth_waits.pop(key), at))
        if event in {"bandwidth_reserve", "bandwidth_settle"}:
            stats = self.bandwidth_jobs[key]
            stats[event] += 1
            if event == "bandwidth_settle":
                stats["settled_attempts"] += value
                if not value:
                    stats["unsent"] += 1
            self.bandwidth_peak = max(self.bandwidth_peak, row.get("aux", 0))
        if self.bandwidth_window:
            start, end = self.bandwidth_window
            if not start <= at < end:
                return
        if event in {"bandwidth_transmit", "bandwidth_received", "bandwidth_useful_network",
                     "bandwidth_useful_cache", "bandwidth_useful_shared"}:
            self.bandwidth_jobs[key][event] += value
            if event == "bandwidth_transmit":
                self.bandwidth_jobs[key]["timestamped_attempts"] += 1
                self.bandwidth_seconds[at // 1000] += value

    def print_bandwidth(self):
        if not self.bandwidth_jobs and not self.bandwidth_limits:
            print("No M5 bandwidth observations in this scope.")
            return
        start, end = self.bandwidth_window or (self.first_at, self.last_at + 1)
        print(f"M5 observed payload over [{start}, {end}) ms. Worker transmit times are "
              "published at settlement. These are RPC observations, not socket measurements.")
        for at, event, key, rate in self.bandwidth_limits[:60]:
            print(f"  {at} ms {event} {key}: {rate} B/s" if rate else
                  f"  {at} ms {event} {key}: unlimited")
        if len(self.bandwidth_limits) > 60:
            print("  Additional rate changes are available in the timeline.")
        accounts = defaultdict(Counter)
        for key, stats in sorted(self.bandwidth_jobs.items()):
            accounts[key[0]].update(stats)
            admitted = stats["bandwidth_transmit"]
            received = stats["bandwidth_received"]
            useful = sum(stats[name] for name in (
                "bandwidth_useful_network", "bandwidth_useful_cache", "bandwidth_useful_shared"))
            print(f"  {key}: admitted {admitted} B, received {received} B, useful {useful} B "
                  f"(shared {stats['bandwidth_useful_shared']} B, "
                  f"cache {stats['bandwidth_useful_cache']} B)")
            if stats["bandwidth_reserve"] != stats["bandwidth_settle"]:
                print("    Reservation boundaries are incomplete. Work may still be active or "
                      "evidence may be missing.")
            if not self.bandwidth_window and stats["settled_attempts"] != stats["timestamped_attempts"]:
                print("    Some attempts lack timestamps. The admitted-byte timeline is partial.")
        total = Counter()
        for account, stats in sorted(accounts.items()):
            total.update(stats)
            print(f"  Account {account}: {mean_kib_per_sec(stats['bandwidth_transmit'], start, end)} "
                  f"admitted, {mean_kib_per_sec(stats['bandwidth_received'], start, end)} received")
        print(f"  Total admitted: {total['bandwidth_transmit']} B. "
              f"Total received: {total['bandwidth_received']} B.")
        print(f"  Observed peak outstanding snapshot: {self.bandwidth_peak} B. "
              f"Largest aligned 1-second transmit bucket: "
              f"{max(self.bandwidth_seconds.values(), default=0)} B.")
        for key, began, ended in self.bandwidth_closed[:30]:
            print(f"  Bandwidth wait {key}: {began}–{ended} ms (UI-observed)")
        for key, began in list(self.bandwidth_waits.items())[:30]:
            print(f"  Bandwidth wait {key}: {began} ms, no matching end observed")

    def observe_storage(self, row):
        event = row["event"]
        volume = row.get("value", 0)
        aux = row.get("aux", 0)
        if event == "storage_state":
            self.storage_waits[volume] += 1
            return
        if event not in {"storage_reserve", "storage_release", "storage_observed",
                         "storage_outstanding"} or volume <= 0:
            return
        stats = self.storage[volume]
        stats[event] += 1
        key = (volume, row.get("account", 0), row.get("job", 0))
        if event == "storage_reserve":
            self.storage_owners[key] += 1
        elif event == "storage_release":
            self.storage_owners[key] -= 1
            stats["worker_handoffs"] += bool(aux)
        elif event == "storage_outstanding":
            stats["last_claim"] = aux
            stats["peak_claim"] = max(stats["peak_claim"], aux)
        else:
            stats["last_available"] = aux

    def print_storage(self):
        if not self.storage and not self.storage_waits:
            return
        print("M7 destination storage, grouped by run-local volume alias.")
        for volume, stats in sorted(self.storage.items()):
            print(f"  Volume {volume}: last available {stats.get('last_available', 'unobserved')} B, "
                  f"last claim {stats.get('last_claim', 'unobserved')} B, "
                  f"peak observed claim {stats['peak_claim']} B, "
                  f"{stats['storage_reserve']} scheduler acquisitions, "
                  f"{stats['storage_release']} scheduler releases, "
                  f"{stats['worker_handoffs']} worker handoffs.")
        if self.storage_waits:
            print(f"  Storage-state transitions by reason: {dict(sorted(self.storage_waits.items()))}")
        for key, balance in sorted(self.storage_owners.items()):
            if balance:
                print(f"  Alias {key}: unmatched scheduler ownership balance {balance}.")
        print("  Unmatched ownership can reflect live work, worker teardown or missing events. "
              "It does not establish a reservation leak.")

    def print_report(self, minimum_ms):
        if not self.events["trace_start"]:
            print("Missing trace_start. Check that this is an M1 diagnostic log.")
        if not self.events["trace_end"] or self.quality:
            print("Incomplete evidence. Absence of events does not establish absence of stalls.")
        for issue, count in sorted(self.quality.items()):
            print(f"  {issue}: {count}")
        if not self.events["trace_end"]:
            print("  No clean trace_end. Final counters or observations may be missing.")
        files = defaultdict(list)
        for row in self.tasks.values():
            files[(row.get("account"), row.get("file"))].append(row)
        all_first = []
        all_last = []
        all_bytes = 0
        for (account, file_id), tasks in sorted(files.items()):
            totals = {field: sum(row.get(field, 0) for row in tasks) for field in self.TOTALS}
            first = min((row["first_send"] for row in tasks if row.get("first_send", -1) >= 0),
                        default=-1)
            last = max(row.get("last_reply", -1) for row in tasks)
            gap = max(row.get("max_send_gap", 0) for row in tasks)
            peak = max(row.get("peak_outstanding", 0) for row in tasks)
            rate = mean_kib_per_sec(totals["received"], first, last)
            print(f"Account {account} file {file_id}: {totals}, {rate}, "
                  f"max same-task send gap {gap} ms, peak single-task RPCs {peak}")
            if first >= 0:
                all_first.append(first)
            if last >= 0:
                all_last.append(last)
            all_bytes += totals["received"]
        print("Aggregate observed payload:",
              mean_kib_per_sec(all_bytes, min(all_first, default=-1), max(all_last, default=-1)))
        for scope, row in sorted(self.window_totals.items()):
            print(f"Account {scope[0]} DC {scope[1]}: {row.get('full', 0)} window-full "
                  f"decisions of {row.get('attempts', 0)}")
        for scope, (count, used, budget) in sorted(self.window_samples.items()):
            print(f"Account {scope[0]} DC {scope[1]} session {scope[2]}: "
                  f"{100 * used / budget:.1f}% sample-weighted utilization in {count} probes")
        print(f"Overlapping payload progress in {self.overlap_buckets} captured batches "
              f"(up to {self.largest_overlap} files in one batch)")
        for batch, files in self.overlap_examples:
            print(f"  Batch {batch}: {files}")
        for label, spans in (("Ready without dispatch while another task won", self.ready),
                             ("Sink cap with unacknowledged writes and flat written bytes", self.sink)):
            matches = [(key, span) for key, span in spans.closed
                       if span.last - span.start >= minimum_ms]
            print(f"{label}: {len(matches)} observed spans")
            for key, span in sorted(matches, key=lambda match: match[1].start)[:30]:
                print(f"  {key}: {span.start}–{span.last} ms ({span.observations} samples), "
                      f"value={span.signature}")
        for start, finish in self.closed_waits[:30]:
            print(f"  {start['event']} on RPC {start.get('rpc')} file {start.get('file')}: "
                  f"{start['at']}–{finish['at']} ms, ended at {finish['event']}")
        for row in self.open_waits.values():
            print(f"  {row['event']} on RPC {row.get('rpc')} file {row.get('file')}: "
                  f"start at {row['at']} ms, no matching end observed")
        if self.interrupted_waits:
            print(f"  {len(self.interrupted_waits)} wait observations cannot be paired "
                  "across evidence gaps")
        print("Priority and queue events:",
              {kind: self.events[kind] for kind in ("enqueue", "reenqueue", "priority_demoted")})
        managed = {kind: self.events[kind] for kind in self.MANAGED_EVENTS if self.events[kind]}
        if managed:
            print("Observed managed scheduling events:", managed)
            print("Use the timeline to pair permits and distinguish capacity blocks from local readiness. "
                  "Missing or filtered events do not prove an imbalance.")
        self.print_bandwidth()
        self.print_storage()
        if self.recovery:
            print("Observed recovery events:", dict(sorted(self.recovery.items())))
            owned = {key: events for key, events in self.recovery_rpcs.items()
                     if events["managed_ownership_begin"]}
            open_owners = [key for key, events in owned.items() if not events["rpc_end"]]
            replayed = sum(events["bandwidth_transmit"] > 1 for events in owned.values())
            ambiguous = sum(events["managed_response_ambiguous"] for events in owned.values())
            print(f"Managed RPC aliases: {len(owned)} observed, {replayed} with multiple "
                  f"authorized attempts, {ambiguous} with ambiguous responses.")
            if open_owners:
                print("Ownership starts without observed settlement (first 30):", open_owners[:30])
                print("An open alias can reflect active work, sampling, or missing end events.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--account", type=int, help="Filter by process-local account alias")
    parser.add_argument("--file", type=int, help="Filter by process-local file alias")
    parser.add_argument("--minimum-ms", type=int, default=1500,
                        help="Minimum duration of an observed stall interval")
    parser.add_argument("--timeline", action="store_true",
                        help="Print matching events, including their original timestamps")
    parser.add_argument("--bandwidth-window", nargs=2, type=int, metavar=("START_MS", "END_MS"),
                        help="Restrict M5 byte totals to a capture-relative half-open interval")
    arguments = parser.parse_args()
    if arguments.bandwidth_window:
        start, end = arguments.bandwidth_window
        if not 0 <= start < end:
            parser.error("--bandwidth-window requires 0 <= START_MS < END_MS")
    analysis = Analysis(arguments.account, arguments.file, arguments.bandwidth_window)
    try:
        if arguments.timeline:
            for row in read_rows(arguments.log, Counter()):
                if analysis.selected(row) or row["event"] == "bandwidth_global_rate":
                    print(" ".join(f"{key}={value}" for key, value in row.items()))
        else:
            analysis.analyze(arguments.log)
            analysis.print_report(max(0, arguments.minimum_ms))
    except OSError as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
