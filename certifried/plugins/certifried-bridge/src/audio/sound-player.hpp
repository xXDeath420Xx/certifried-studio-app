#pragma once

// Studio's sounds, played by the app itself (Task 2.10): FFmpeg decodes (sound-decoder.hpp) and WASAPI shared mode plays
// (wasapi-out.hpp) on the Windows output device the person picked in Studio. It replaces Electron Studio's hidden audio
// window (desktop/studio/src/renderer/audio.js: HTMLAudioElement + setSinkId, and the pc-feedback tones).
//
// Host methods (addSoundMethods; studio-engine's shim maps audio:play / audio:stop / audio:devices 'audiooutput' /
// audio:pc-feedback to them). Each answers when it ACCEPTS the work; what happens later comes as events.
//   sound.devices                              -> [{id:'default', label:'Default'}, {id: endpoint id, label: name}...]
//   sound.play {id, src, volume, sinkId, sinkLabel?} -> {}; then sound.started {id}, and sound.ended {id} or
//                                                 sound.error {id, reason} (exactly one of the two, once)
//   sound.stop {id|null}                       -> {}; each sound it stops gets sound.ended (as audio.js did)
//   sound.tone {kind, sinkId, sinkLabel?}      -> {}; done / confirm / refused (tones.hpp); no events
//
// Sources (sound-rules.hpp classifySoundSource):
//   - studio-engine's http://127.0.0.1:<port>/sounds/<name>[?from=dashboard]: fetched with the engine's session cookie
//     (sound-fetch.hpp). The bridge gets a session from GET /auth?t=<token> (not following its redirect) and keeps ONE
//     per engine run: it asks again only after engine.ready (a new engine) or when /sounds/ answers 403 (once per
//     sound). The engine keeps at most 16 sessions, so asking per sound would push out the Studio dock's own. The
//     token and the session are never logged.
//   - https://: FFmpeg's own https (Schannel, certificate checked).
//   - anything else: sound.error unsupported_or_missing_file.
//
// The device: sinkId if it is an active endpoint, else the first endpoint named exactly sinkLabel (an id saved by
// Electron Studio is Chromium's, not Windows'), else Windows' default device ("communications": the default
// communications device). A device that goes away mid-sound (AUDCLNT_E_DEVICE_INVALIDATED) is replaced by the default
// device at once: the sounds playing on it carry on there, and each says sound.error playback_error once (and nothing
// after it). Sounds after that go to the default device until the picked one is back. No audio device at all (CI
// runners): playback_error.
//
// Mixing: every sound on one device is mixed in float at 48 kHz stereo, times its linear volume (0..1), and clamped.
// Up to kMaxSounds (16) sounds at once; Studio itself allows 10 overlapping plus its queue.
//
// Threads: each sound decodes on its own thread; each open device has one mixing thread (MMCSS "Audio"). Nothing
// here runs on, or waits for, the Qt thread or the engine link's reader. A device is let go after 1 s without sound.

#include "audio/sound-rules.hpp"
#include "engine/host-methods.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace cf {

struct SoundCore;

class SoundPlayer {
public:
	struct Callbacks {
		// sound.started / sound.ended / sound.error. Called on the player's threads (and on the caller's thread for
		// a sound refused at once); never after shutdown() returned.
		std::function<void(const std::string &event, const nlohmann::json &data)> event;
	};

	explicit SoundPlayer(Callbacks callbacks);
	~SoundPlayer(); // shutdown()
	SoundPlayer(const SoundPlayer &) = delete;
	SoundPlayer &operator=(const SoundPlayer &) = delete;

	// A new engine is up: its page server's port and its token (for /auth). The old session is forgotten.
	void engineReady(int port, const std::string &token);
	// The engine went away (it restarts, or the app quits): its sounds stop, with no event.
	void engineGone();

	void play(const SoundPlay &sound);
	void stop(const std::optional<std::string> &id);
	void tone(ToneKind kind, const std::string &sinkId, const std::string &sinkLabel);
	// sound.devices's answer, from a worker thread.
	void devices(Reply reply);

	// Stops everything, with no event; waits up to 1.5 s for the threads (a thread stuck in Windows is left to end on
	// its own: it holds what it uses). Later calls do nothing.
	void shutdown();

	// Sounds whose audio was decoded this run (the smoke test's proof that fetch and decode worked).
	int decodedSounds() const;

private:
	std::shared_ptr<SoundCore> core_;
};

// sound.devices, sound.play, sound.stop and sound.tone (Qt thread).
void addSoundMethods(HostMethods &methods, SoundPlayer &player);

} // namespace cf
