#include "plugins-view.hpp"

#include "plugin-rules.hpp"

#include <obs-module.h>

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QPointer>
#include <QTableWidget>
#include <QVBoxLayout>

#include <windows.h>

#include <algorithm>

namespace cf::guard {

namespace {

constexpr size_t kMaxPlugins = 512;
constexpr DWORD kCrashLogReadBytes = 2 * 1024 * 1024;
constexpr size_t kCrashLogsRead = 3;

std::wstring widen(const char *s)
{
	if (!s || !*s) {
		return {};
	}
	const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
	if (n <= 1) {
		return {};
	}
	std::wstring out(static_cast<size_t>(n - 1), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
	return out;
}

std::string lower(std::string s)
{
	for (char &c : s) {
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
	}
	return s;
}

std::string readHead(const std::filesystem::path &file, DWORD maxBytes)
{
	HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		return {};
	}
	std::string out(maxBytes, '\0');
	DWORD got = 0;
	if (!ReadFile(h, out.data(), maxBytes, &got, nullptr)) {
		got = 0;
	}
	CloseHandle(h);
	out.resize(got);
	return out;
}

struct EnumCtx {
	std::wstring appDir;
	std::wstring exeDir; // libobs's module paths are relative to it
	const std::set<std::string> *crash = nullptr;
	std::vector<PluginEntry> out;
};

void enumModule(void *param, obs_module_t *module)
{
	auto *ctx = static_cast<EnumCtx *>(param);
	if (!module || ctx->out.size() >= kMaxPlugins) {
		return;
	}
	const char *path = obs_get_module_binary_path(module);
	if (!path || !moduleIsThirdParty(widen(path), ctx->exeDir, ctx->appDir)) {
		return;
	}
	PluginEntry e;
	const char *file = obs_get_module_file_name(module);
	const char *name = obs_get_module_name(module);
	e.file = file ? file : "";
	e.name = name ? name : "";
	e.path = path;
	uint32_t ver = 0;
	if (HMODULE lib = static_cast<HMODULE>(obs_get_module_lib(module))) {
		using VerFn = uint32_t (*)(void);
		if (auto fn = reinterpret_cast<VerFn>(GetProcAddress(lib, "obs_module_ver"))) {
			ver = fn();
		}
	}
	e.version = formatApiVersion(ver);
	e.inCrashLog = ctx->crash && ctx->crash->count(lower(e.file)) > 0;
	ctx->out.push_back(std::move(e));
}

QPointer<QDialog> g_dialog;

// This exe, long form; empty when Windows cannot say.
std::filesystem::path exePath()
{
	std::vector<wchar_t> buf(32768);
	const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
	if (n == 0 || n >= buf.size()) {
		return {};
	}
	std::vector<wchar_t> longBuf(32768);
	const DWORD ln = GetLongPathNameW(buf.data(), longBuf.data(), static_cast<DWORD>(longBuf.size()));
	return ln > 0 && ln < longBuf.size() ? std::wstring(longBuf.data(), ln) : std::wstring(buf.data(), n);
}

// The exe's folder: the base of libobs's relative module paths ("../../obs-plugins/64bit/x.dll").
std::wstring exeFolder()
{
	return exePath().parent_path().wstring();
}

} // namespace

std::wstring appFolder()
{
	// <app>\bin\64bit\certifried-studio.exe
	return exePath().parent_path().parent_path().parent_path().wstring();
}

std::set<std::string> recentCrashModules(const std::filesystem::path &crashesDir)
{
	std::vector<std::string> names;
	std::error_code ec;
	size_t seen = 0;
	for (std::filesystem::directory_iterator it(crashesDir, ec), end; !ec && it != end && seen < 4096;
	     it.increment(ec), ++seen) {
		std::error_code fec;
		if (it->is_regular_file(fec)) {
			names.push_back(it->path().filename().u8string());
		}
	}
	std::set<std::string> out;
	for (const std::string &name : newestCrashLogs(names, kCrashLogsRead)) {
		for (const std::string &m :
		     crashLogModules(readHead(crashesDir / std::filesystem::u8path(name), kCrashLogReadBytes))) {
			out.insert(m);
		}
	}
	return out;
}

std::vector<PluginEntry> thirdPartyModules(const std::wstring &appDir, const std::set<std::string> &crashModules)
{
	EnumCtx ctx;
	ctx.appDir = appDir;
	ctx.exeDir = exeFolder();
	ctx.crash = &crashModules;
	if (appDir.empty()) {
		return {};
	}
	obs_enum_modules(enumModule, &ctx);
	std::sort(ctx.out.begin(), ctx.out.end(),
		  [](const PluginEntry &a, const PluginEntry &b) { return lower(a.file) < lower(b.file); });
	return ctx.out;
}

void showPluginsDialog(QWidget *parent, const std::vector<PluginEntry> &plugins)
{
	if (g_dialog) {
		g_dialog->raise();
		g_dialog->activateWindow();
		return;
	}
	auto *dialog = new QDialog(parent);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->setWindowTitle(QStringLiteral("Third-party plugins"));
	auto *v = new QVBoxLayout(dialog);
	auto *intro = new QLabel(
		QStringLiteral(
			"CertiFried Studio also loads plugins installed for OBS Studio. A plugin built for another "
			"OBS version can make the app crash. This list shows each plugin from outside CertiFried "
			"Studio's own folder and the OBS version it was built for. A plugin named in one of the last "
			"3 crash reports is marked. Nothing here is changed: to remove a plugin, use its own "
			"uninstaller or delete its folder while CertiFried Studio is closed."),
		dialog);
	intro->setWordWrap(true);
	intro->setTextFormat(Qt::PlainText);
	v->addWidget(intro);

	auto *table = new QTableWidget(static_cast<int>(plugins.size()), 4, dialog);
	table->setHorizontalHeaderLabels({QStringLiteral("Plugin"), QStringLiteral("Built for OBS"),
					  QStringLiteral("In a recent crash"), QStringLiteral("File")});
	table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	table->setSelectionBehavior(QAbstractItemView::SelectRows);
	table->verticalHeader()->setVisible(false);
	int row = 0;
	for (const PluginEntry &p : plugins) {
		const QString name = QString::fromStdString(p.name.empty() ? p.file : p.name + " (" + p.file + ")");
		table->setItem(row, 0, new QTableWidgetItem(name));
		table->setItem(row, 1, new QTableWidgetItem(QString::fromStdString(p.version)));
		table->setItem(row, 2, new QTableWidgetItem(p.inCrashLog ? QStringLiteral("Yes") : QString()));
		table->setItem(row, 3, new QTableWidgetItem(QString::fromStdString(p.path)));
		++row;
	}
	table->resizeColumnsToContents();
	table->horizontalHeader()->setStretchLastSection(true);
	v->addWidget(table);
	if (plugins.empty()) {
		auto *none = new QLabel(QStringLiteral("No third-party plugins are loaded."), dialog);
		v->addWidget(none);
	}
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
	QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
	v->addWidget(buttons);
	dialog->resize(760, 360);
	g_dialog = dialog;
	dialog->show();
}

} // namespace cf::guard
