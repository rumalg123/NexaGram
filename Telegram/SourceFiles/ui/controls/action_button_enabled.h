/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "ui/abstract_button.h"

namespace Ui {

inline void SetActionButtonEnabled(not_null<AbstractButton*> button, bool enabled) {
	button->setDisabled(!enabled);
	button->setEnabled(enabled);
}

} // namespace Ui
