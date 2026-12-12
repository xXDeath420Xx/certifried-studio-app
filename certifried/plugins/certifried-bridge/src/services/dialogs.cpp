#include "services/dialogs.hpp"

#include "services/service-rules.hpp"

#include <obs-frontend-api.h>

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMainWindow>
#include <QStringList>

#include <memory>

namespace cf {

namespace {

constexpr int kMaxOpenDialogs = 4;
int g_openDialogs = 0; // Qt thread only

// The main window, unless it is hidden or minimized (a dialog owned by a minimized window would be hidden with it).
QWidget *dialogParent()
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	return main && main->isVisible() && !main->isMinimized() ? main : nullptr;
}

} // namespace

void addDialogMethods(HostMethods &methods)
{
	methods.add("dialog.open", [](const nlohmann::json &params, Reply reply) {
		OpenDialogRequest req;
		const std::string why = parseOpenDialog(params, req);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		if (g_openDialogs >= kMaxOpenDialogs) {
			reply.fail("busy", "too many file dialogs are open");
			return;
		}

		auto *dlg = new QFileDialog(dialogParent());
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->setAcceptMode(QFileDialog::AcceptOpen);
		if (!req.title.empty()) {
			dlg->setWindowTitle(QString::fromStdString(req.title));
		}
		if (req.directory) {
			dlg->setFileMode(QFileDialog::Directory);
			dlg->setOption(QFileDialog::ShowDirsOnly, true);
		} else {
			dlg->setFileMode(req.multi ? QFileDialog::ExistingFiles : QFileDialog::ExistingFile);
			QStringList filters;
			for (const std::string &f : req.nameFilters) {
				filters << QString::fromStdString(f);
			}
			if (!filters.isEmpty()) {
				dlg->setNameFilters(filters);
			}
		}
		if (!req.defaultPath.empty()) {
			const QString path = QDir::fromNativeSeparators(QString::fromStdString(req.defaultPath));
			if (QFileInfo(path).isDir()) {
				dlg->setDirectory(path);
			} else {
				dlg->selectFile(path);
			}
		}
		if (!req.buttonLabel.empty()) {
			dlg->setLabelText(QFileDialog::Accept, QString::fromStdString(req.buttonLabel));
		}

		++g_openDialogs;
		// One answer, when the dialog finishes; destroyed without finishing (the app closing), the Reply answers
		// 'no_reply', which the engine also reads as canceled.
		auto answered = std::make_shared<bool>(false);
		QObject::connect(dlg, &QDialog::finished, dlg, [dlg, reply, answered](int result) {
			if (*answered) {
				return;
			}
			*answered = true;
			nlohmann::json paths = nlohmann::json::array();
			if (result == QDialog::Accepted) {
				for (const QString &f : dlg->selectedFiles()) {
					paths.push_back(QDir::toNativeSeparators(f).toStdString());
				}
			}
			reply.ok(nlohmann::json{{"canceled", paths.empty()}, {"filePaths", paths}});
		});
		QObject::connect(dlg, &QObject::destroyed, [] { --g_openDialogs; });
		dlg->open();
	});
}

} // namespace cf
