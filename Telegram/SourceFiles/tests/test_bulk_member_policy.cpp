/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "api/api_bulk_member_policy.h"

#include <QtCore/QDebug>

namespace {

using Result = Api::BulkMemberResult;
using namespace Qt::StringLiterals;

void Check(bool valid, const char *message) {
	if (!valid) {
		qFatal("Bulk member policy: %s", message);
	}
}

} // namespace

int main() {
	Check(Api::BulkMemberQuery(u"  @Example "_s) == u"Example"_s, "normalize username query");
	Check(Api::BulkMemberQuery(u"  First Last "_s) == u"First Last"_s, "retain display name words");
	Check(Api::BulkMemberQuery(u"@"_s).isEmpty(), "empty username clears search");
	Check(Api::BulkMemberFloodDelay(QStringView(u"FLOOD_WAIT_42")) == 42010,
		"retain mandatory wait including native timing margin");
	Check(Api::BulkMemberFloodDelay(QStringView(u"FLOOD_PREMIUM_WAIT_2")) == 2010
		&& Api::BulkMemberFloodDelay(QStringView(u"CHAT_ADMIN_REQUIRED")) == 0,
		"recognize rate errors separately from permission errors");
	Check(Api::BulkMemberFloodDelay(QStringView(u"FLOOD_WAIT_999999999999999"))
		== qint64(std::numeric_limits<int>::max()) * 1000 + 10,
		"large server waits remain conservative");

	auto queue = Api::BulkMemberQueue({ 3, 6, 6, 5, 0, 4 }, 1);
	Check(queue.summary().requested == 5, "deduplicate by participant ID");
	Check(queue.take() == 3 && queue.take() == 0, "one active participant");
	Check(!queue.settle(6, Result::Removed) && queue.settle(3, Result::Removed)
		&& !queue.settle(3, Result::Removed), "reject stale and duplicate callbacks");
	Check(queue.take() == 4 && queue.settle(4, Result::Absent), "reconcile presence");
	Check(queue.take() == 5 && queue.settle(5, Result::Failed), "continue after a definite failure");
	Check(queue.take() == 6, "acquire final participant");
	queue.stop();
	Check(queue.active() && queue.take() == 0 && queue.settle(6, Result::Removed)
		&& queue.finished(), "stop preserves the in-flight result");
	const auto &summary = queue.summary();
	Check(summary.processed() == 5 && summary.removed == 2 && summary.absent == 1
		&& summary.skipped == 1 && summary.failed == 1, "report separate outcomes");

	auto uncertain = Api::BulkMemberQueue({ 1, 2, 3 }, 0);
	Check(uncertain.take() == 1 && uncertain.settle(1, Result::Uncertain)
		&& uncertain.take() == 0 && uncertain.summary().uncertain == 1
		&& uncertain.summary().stopped == 2, "do not retry after uncertain mutation");

	auto permissions = Api::BulkMemberQueue({ 1, 2 }, 0);
	Check(permissions.take() == 1 && permissions.settle(1, Result::AccessLost)
		&& permissions.take() == 0 && permissions.summary().failed == 1
		&& permissions.summary().stopped == 1, "rights loss stops the rest");

	auto ids = std::vector<quint64>();
	for (auto i = 1; i <= Api::kBulkMemberLimit + 1; ++i) {
		ids.push_back(i);
	}
	auto bounded = Api::BulkMemberQueue(ids, 0);
	Check(bounded.summary().skipped == 1 && bounded.summary().requested == int(ids.size()),
		"account for rows above the queue limit");
}
