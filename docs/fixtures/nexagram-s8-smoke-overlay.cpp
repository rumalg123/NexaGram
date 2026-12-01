#if defined _DEBUG || defined TDESKTOP_RELEASE_TEST_HARNESS

#include "test/test_runner.h"
#include "test/test_controller_ready.h"
#include "test/test_log.h"
#include "test/test_widgets.h"
#include "core/application.h"
#include "data/data_download_manager.h"
#include "info/downloads/info_downloads_widget.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "mainwindow.h"
#include "ui/widgets/buttons.h"
#include "window/window_session_controller.h"

#include <QtCore/QPointer>
#include <QtGui/QAccessible>

#include <algorithm>
#include <array>

namespace Test {
namespace {

std::vector<Ui::RoundButton*> ChatStatusButtons(not_null<QWidget*> root) {
	auto buttons = FindVisible<Ui::RoundButton>(root);
	std::erase_if(buttons, [](const Ui::RoundButton *button) {
		return button->objectName() != u"chatStatusFilterButton"_q;
	});
	return buttons;
}

Ui::RoundButton *BulkButton(not_null<QWidget*> root, const QString &label) {
	auto buttons = FindVisible<Ui::RoundButton>(root);
	std::erase_if(buttons, [&](const Ui::RoundButton *button) {
		return !button->accessibleName().startsWith(label + u" ("_q);
	});
	return (buttons.size() == 1) ? buttons.front() : nullptr;
}

void InspectDisabled(not_null<Ui::RoundButton*> button, const QString &name) {
	const auto state = ReadButtonState(button.get());
	Check(state.read() && state.visible && state.disabled && !state.enabled,
		name + u" disabled in Telegram and Qt"_q);
	const auto interface = QAccessible::queryAccessibleInterface(button.get());
	Check(interface && interface->state().disabled,
		name + u" disabled in the accessibility interface"_q);
	if (!state.read() || !state.disabled || state.enabled) {
		return;
	}
	const auto alive = QPointer<Ui::RoundButton>(button.get());
	auto clicks = 0;
	auto lifetime = rpl::lifetime();
	button->clicks() | rpl::on_next([&](Qt::MouseButton) {
		++clicks;
	}, lifetime);
	PressKey(button.get(), Qt::Key_Space);
	if (alive) {
		Settle([&] {
			const auto current = QAccessible::queryAccessibleInterface(alive.data());
			if (const auto action = current ? current->actionInterface() : nullptr) {
				action->doAction(QAccessibleActionInterface::pressAction());
			}
		});
	}
	Check(alive && clicks == 0, name + u" rejected activation"_q);
}

} // namespace

void SetupScenario(not_null<Runner*> runner) {
	struct Fixture {
		ControllerRequest request;
		bool empty = false;
	};
	const auto fixture = std::make_shared<Fixture>();
	runner->waitEvent(u"launch_finished"_q);
	runner->waitForSessionReady();
	runner->add({
		.name = u"S8 bind the existing test account"_q,
		.run = [=] {
			fixture->request = ExactController(
				Core::App().domain().active().maybeSession());
		},
	});
	const auto controller = [=] {
		return ResolveController(fixture->request).controller();
	};
	runner->captureAndInspect(u"s8-chat-status"_q, [=]() -> QWidget* {
		const auto current = controller();
		if (!current) {
			return nullptr;
		}
		const auto buttons = ChatStatusButtons(current->widget().get());
		return buttons.empty() ? nullptr : buttons.front()->parentWidget();
	}, {}, [](QWidget *toolbar, const QImage &) {
		const auto buttons = ChatStatusButtons(toolbar);
		Check(buttons.size() == 4, u"four visible chat-status buttons"_q);
		for (auto i = 0; i != int(buttons.size()); ++i) {
			const auto button = buttons[i];
			const auto bounds = QRect(
				button->mapTo(toolbar, QPoint()),
				button->size());
			LogGeometry(u"chat-status control %1"_q.arg(i), bounds);
			Check(!bounds.isEmpty() && toolbar->rect().contains(bounds),
				u"chat-status button fits the toolbar"_q);
			Check(!button->accessibleName().isEmpty(),
				u"chat-status button has an accessible name"_q);
			for (auto j = 0; j != i; ++j) {
				const auto other = buttons[j];
				Check(!bounds.intersects(QRect(
					other->mapTo(toolbar, QPoint()),
					other->size())), u"chat-status buttons do not overlap"_q);
			}
		}
	});
	ActOnController(runner, u"S8 open empty Downloads"_q, [=] {
		return fixture->request;
	}, [=](not_null<Window::SessionController*> current) {
		const auto &session = current->session();
		fixture->empty = Core::App().downloadManager().pendingInventory(
			session.uniqueId()) == 0;
		Check(fixture->empty, u"disposable account has no pending jobs"_q);
		if (fixture->empty) {
			current->showSection(Info::Downloads::Make(session.user()));
		}
	});
	runner->captureAndInspect(u"s8-empty-downloads-actions"_q, [=]() -> QWidget* {
		const auto current = controller();
		if (!current) {
			return nullptr;
		}
		const auto panel = FindVisible<Info::Downloads::Widget>(
			current->widget().get());
		if (panel.size() != 1) {
			return nullptr;
		}
		const auto button = BulkButton(
			panel.front(),
			tr::lng_downloads_pause_all(tr::now));
		return button ? button->parentWidget() : nullptr;
	}, {}, [=](QWidget *header, const QImage &) {
		auto buttons = std::array<QPointer<Ui::RoundButton>, 2>{
			BulkButton(header, tr::lng_downloads_pause_all(tr::now)),
			BulkButton(header, tr::lng_downloads_resume_all(tr::now)),
		};
		Check(buttons[0] && buttons[1], u"both empty-queue actions exist"_q);
		if (!buttons[0] || !buttons[1]) {
			return;
		}
		LogGeometry(u"Pause All"_q, buttons[0]->geometry());
		LogGeometry(u"Resume All"_q, buttons[1]->geometry());
		Check(header->rect().contains(buttons[0]->geometry())
			&& header->rect().contains(buttons[1]->geometry())
			&& !buttons[0]->geometry().intersects(buttons[1]->geometry()),
			u"bulk action rectangles fit without overlap"_q);
		InspectDisabled(buttons[0].data(), u"Pause All"_q);
		if (buttons[1]) {
			InspectDisabled(buttons[1].data(), u"Resume All"_q);
		}
		const auto current = controller();
		Check(current && Core::App().downloadManager().pendingInventory(
			current->session().uniqueId()) == 0,
			u"empty Downloads remained empty"_q);
	}, kDefaultStageTimeout, {}, [=] {
		return fixture->empty ? QString() : u"empty account required"_q;
	});
}

} // namespace Test

#endif
