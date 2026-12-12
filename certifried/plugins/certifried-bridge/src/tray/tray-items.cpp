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

TrayItems::TrayItems(Click click, std::function<QMenu *()> toolsMenu)
	: click_(std::move(click)),
	  toolsMenu_(std::move(toolsMenu))
{
}

TrayItems::~TrayItems()
{
	close();
}

void TrayItems::attach()
{
	if (menu_ || host_ || closed_) {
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
	// No tray icon (no notification area): the shared Tools -> CertiFried Studio submenu, Studio's items at its top.
	QMenu *host = toolsMenu_ ? toolsMenu_() : nullptr;
	if (!host) {
		return;
	}
	host_ = host;
	const auto actions = host->actions();
	hostSeparator_ = host->insertSeparator(actions.isEmpty() ? nullptr : actions.first());
	hostSeparator_->setVisible(false);
}

void TrayItems::set(const std::vector<TrayItem> &items)
{
	attach();
	if (menu_) {
		menu_->clear();
	} else if (host_ && hostSeparator_) {
		for (const QPointer<QAction> &old : hostItems_) {
			if (old) {
				delete old.data();
			}
		}
		hostItems_.clear();
	} else {
		return;
	}
	for (const TrayItem &item : items) {
		// '&' would be read as a keyboard shortcut marker
		QString label = QString::fromStdString(item.label);
		label.replace(QLatin1Char('&'), QStringLiteral("&&"));
		QAction *action = nullptr;
		if (menu_) {
			action = menu_->addAction(label);
			action->setEnabled(item.enabled);
		} else {
			action = new QAction(label, host_);
			host_->insertAction(hostSeparator_, action);
			action->setProperty("cfEnabled", item.enabled);
			action->setEnabled(running_ && item.enabled);
			hostItems_.emplace_back(action);
		}
		const std::string id = item.id;
		QObject::connect(action, &QAction::triggered, action, [this, id]() {
			if (click_) {
				click_(id);
			}
		});
	}
	if (menu_) {
		menu_->setEnabled(running_ && !items.empty());
	} else {
		hostSeparator_->setVisible(!items.empty());
	}
}

const char *TrayItems::place() const
{
	return separator_ ? "tray" : host_ ? "tools" : "";
}

void TrayItems::setEngineRunning(bool running)
{
	running_ = running;
	if (menu_) {
		menu_->setEnabled(running_ && !menu_->actions().isEmpty());
	}
	for (const QPointer<QAction> &action : hostItems_) {
		if (action) {
			action->setEnabled(running_ && action->property("cfEnabled").toBool());
		}
	}
}

void TrayItems::close()
{
	if (closed_) {
		return;
	}
	closed_ = true;
	// Deleting an action takes it out of every menu; deleting the submenu also takes out its own entry. The shared Tools
	// submenu is not ours: only Studio's items and our separator leave it.
	for (const QPointer<QAction> &action : hostItems_) {
		if (action) {
			delete action.data();
		}
	}
	hostItems_.clear();
	if (hostSeparator_) {
		delete hostSeparator_.data();
	}
	if (separator_) {
		delete separator_.data();
	}
	if (menu_) {
		delete menu_.data();
	}
}

} // namespace cf
