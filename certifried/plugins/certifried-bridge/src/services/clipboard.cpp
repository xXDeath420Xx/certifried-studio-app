#include "services/clipboard.hpp"

#include "services/service-rules.hpp"

#include <QClipboard>
#include <QGuiApplication>
#include <QString>

namespace cf {

void addClipboardMethods(HostMethods &methods)
{
	methods.add("clipboard.write", [](const nlohmann::json &params, Reply reply) {
		std::string text;
		const std::string why = parseClipboardWrite(params, text);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		QClipboard *clipboard = QGuiApplication::clipboard();
		if (!clipboard) {
			reply.fail("failed", "the clipboard is not available");
			return;
		}
		QString t = QString::fromStdString(text).left(2000);
		if (!t.isEmpty() && t.back().isHighSurrogate()) {
			t.chop(1); // never half a character
		}
		clipboard->setText(t);
		reply.ok(nlohmann::json::object());
	});
}

} // namespace cf
