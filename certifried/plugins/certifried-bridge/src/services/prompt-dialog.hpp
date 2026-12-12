#pragma once

// prompt.show / prompt.close (Task 2.8): Studio's question window (0.2.23, prompts.js -> main.js showPromptWindow ->
// prompt.html / prompt.js / prompt.css), as a Qt dialog showing the same things:
//   - window title: the question's title (or "CertiFried Studio"); 460 wide, 300 high for a text question, else 260;
//     not resizable, no minimize/maximize, always on top;
//   - "An automation is asking", then the message (plain text; newlines kept; scrolls past 110 px);
//   - yesno:  [No] [Yes]          (Yes is the primary button and has the focus)
//     choice: one button per choice (the first has the focus), then [Skip]
//     text:   a text box (200 characters at most, focused), then [Skip] [Send] (Enter sends)
//   - "N s left" counting down to the question's timeout;
//   - Esc, Skip and closing the window answer null; the theme (dark, light, sand) uses Studio's --cf-* colours.
// The answer is the reply to prompt.show: {value: "yes" | "no" | <choice> | <text> | null}.
//
// Never modal: it does not block the main window (the person may be live). It is centred over the main window and
// has its own taskbar button, as Electron's prompt window had; a window owned by OBS's main window would vanish
// whenever OBS is minimized. main.js closes a question at its timeout (prompt.close {promptId}); the dialog also
// closes itself 1 s after the timeout, answering null, in case that never arrives.
//
// At most 4 questions are open at once; a fifth answers error 'busy' (the engine answers null). A new prompt.show
// with the id of an open one replaces it. Everything here runs on the Qt thread.

#include "engine/host-methods.hpp"
#include "services/service-rules.hpp"

#include <QPointer>

#include <map>
#include <string>

class QDialog;

namespace cf {

class Prompts {
public:
	Prompts() = default;
	~Prompts();
	Prompts(const Prompts &) = delete;
	Prompts &operator=(const Prompts &) = delete;

	// Shows the question; the person's answer goes to `reply`. False (nothing shown) when 4 are open.
	bool show(const PromptRequest &request, Reply reply);
	// Takes the question down (its answer: null). An unknown id does nothing.
	void close(const std::string &promptId);
	// Every open question, e.g. when studio-engine restarts or the app exits.
	void closeAll();
	std::size_t openCount() const;

private:
	std::map<std::string, QPointer<QDialog>> open_;
};

// prompt.show and prompt.close on `methods`; `prompts` must outlive them.
void addPromptMethods(HostMethods &methods, Prompts &prompts);

} // namespace cf
