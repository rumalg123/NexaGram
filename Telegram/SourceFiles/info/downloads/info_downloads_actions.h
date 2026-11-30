/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_download_manager.h"

namespace Ui::Menu {
struct MenuCallback;
} // namespace Ui::Menu

namespace Window {
class SessionController;
} // namespace Window

namespace Info::Downloads {

[[nodiscard]] QString ManagedActionText(Data::ManagedQueueAction action);
[[nodiscard]] QString ActionSummary(const Data::DownloadActionResult &result);
[[nodiscard]] QString BandwidthLimitText(qint64 rate);
void EditGlobalBandwidth(not_null<Window::SessionController*> window);
void EditDownloadBandwidth(
	not_null<Window::SessionController*> window,
	std::vector<Storage::PendingDownloadId> ids);

void ExecuteManagedActions(
	not_null<Window::SessionController*> window,
	std::vector<Storage::PendingDownloadId> ids,
	Data::ManagedQueueAction action);
void AddManagedDownloadActions(
	const Ui::Menu::MenuCallback &add,
	not_null<Window::SessionController*> window,
	const Storage::PendingDownloadId &id);

} // namespace Info::Downloads
