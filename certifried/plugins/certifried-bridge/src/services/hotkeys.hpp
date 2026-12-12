#pragma once

// Global hotkeys (Task 2.8): Electron's globalShortcut for studio-engine.
//
//   hotkey.register {id, accelerator}  -> {} ; the accelerator is parsed as Electron does (accelerator.hpp) and
//                                         registered with RegisterHotKey (MOD_NOREPEAT: holding the keys fires once).
//                                         Already taken by another program (or by another id): error 'in_use', the
//                                         same "false" Electron's register returns; studio-engine logs it and drops
//                                         the entry. A bad accelerator: 'bad_params'. Over 256 hotkeys: 'too_many'.
//                                         The same id again replaces its earlier hotkey.
//   hotkey.unregister {id}             -> {} ; an id the bridge does not hold is fine (nothing to do).
//   a press                            -> the `pressed` callback with the id (the plugin sends the engine the event
//                                         hotkey.pressed {id}).
//
// The hotkeys belong to a message-only window owned by one thread of their own, with its own message loop: WM_HOTKEY
// arrives there, never on OBS's Qt thread, and registering never waits on the Qt thread. Requests are posted to that
// thread and answered from it. unregisterAll() runs whenever studio-engine stops or restarts (its hotkeys go with it;
// the new engine registers its own again). Windows only.

#include "engine/host-methods.hpp"

#include <functional>
#include <memory>
#include <string>

namespace cf {

class GlobalHotkeys {
public:
	// Called on the hotkey thread.
	using Pressed = std::function<void(const std::string &id)>;

	explicit GlobalHotkeys(Pressed pressed);
	~GlobalHotkeys(); // stop()
	GlobalHotkeys(const GlobalHotkeys &) = delete;
	GlobalHotkeys &operator=(const GlobalHotkeys &) = delete;

	void registerKey(const std::string &id, unsigned mods, unsigned vk, Reply reply);
	void unregisterKey(const std::string &id, Reply reply);
	void unregisterAll();
	// Unregisters everything and ends the thread (waits for it).
	void stop();

	struct State;

private:
	std::shared_ptr<State> state_;
};

// hotkey.register and hotkey.unregister on `methods`; `hotkeys` must outlive them.
void addHotkeyMethods(HostMethods &methods, GlobalHotkeys &hotkeys);

} // namespace cf
