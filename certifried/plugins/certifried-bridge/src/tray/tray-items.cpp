#include "tray/tray-items.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QAction>
#include <QMainWindow>
#include <QMenu>
#include <QSystemTrayIcon>

namespace cf {

namespace {

const QString kMenuTitle = QStringLiteral("CertiFried Studio");

// The tray menu's Exit: its last action that is not a separator (OBSBasic::SystemTrayInit adds it last).
QAction *exitAction(QMenu *trayMenu)
{
	const auto actions = trayMenu->actions();
	for (auto it = actions.rbegin(); it != actions.rend(); ++it) {
		if (!(*it)->isSeparator()) {
			return *it;
		}
	}
	return nullptr;
}

} // namespace

TrayItems::TrayItems(Click click) : click_(std::move(click)) {}

TrayItems::~TrayItems()
{
	close();
}

void TrayItems::attach()
{
	if (menu_ || closed_) {
		return;
	}
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	if (!main) {
		return;
	}
	QMenu *trayMenu = nullptr;
	for (QSystemTrayIcon *tray : main->findChildren<QSystemTrayIcon *>()) {
		if (tray->contextMenu()) {
			trayMenu = tray->contextMenu();
			break;
		}
	}
	if (trayMenu) {
		menu_ = new QMenu(kMenuTitle, trayMenu);
		QAction *exit = exitAction(trayMenu);
		trayMenu->insertMenu(exit, menu_);
		separator_ = trayMenu->insertSeparator(exit);
		return;
	}
	// No tray icon (no notification area): Tools -> CertiFried Studio.
	auto *action = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(kMenuTitle.toUtf8().constData()));
	if (!action) {
		return;
	}
	menu_ = new QMenu(kMenuTitle, main);
	action->setMenu(menu_);
	toolsAction_ = action;
}

void TrayItems::set(const std::vector<TrayItem> &items)
{
	attach();
	if (!menu_) {
		return;
	}
	menu_->clear();
	for (const TrayItem &item : items) {
		// '&' would be read as a keyboard shortcut marker
		QString label = QString::fromStdString(item.label);
		label.replace(QLatin1Char('&'), QStringLiteral("&&"));
		QAction *action = menu_->addAction(label);
		action->setEnabled(item.enabled);
		const std::string id = item.id;
		QObject::connect(action, &QAction::triggered, menu_, [this, id]() {
			if (click_) {
				click_(id);
			}
		});
	}
	menu_->setEnabled(running_ && !items.empty());
}

const char *TrayItems::place() const
{
	return separator_ ? "tray" : toolsAction_ ? "tools" : "";
}

void TrayItems::setEngineRunning(bool running)
{
	running_ = running;
	if (menu_) {
		menu_->setEnabled(running_ && !menu_->actions().isEmpty());
	}
}

void TrayItems::close()
{
	if (closed_) {
		return;
	}
	closed_ = true;
	// Deleting an action takes it out of every menu; deleting the submenu also takes out its own entry.
	if (toolsAction_) {
		delete toolsAction_.data();
	}
	if (separator_) {
		delete separator_.data();
	}
	if (menu_) {
		delete menu_.data();
	}
}

} // namespace cf
