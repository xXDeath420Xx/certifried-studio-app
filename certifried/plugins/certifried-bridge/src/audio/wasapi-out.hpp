#pragma once

// Windows audio output for Studio's sounds (Task 2.10, audio/sound-player.hpp): the active render endpoints
// (sound.devices) and one WASAPI shared-mode render stream on one endpoint.
//
// The stream is always 48 kHz stereo 32-bit float. AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM (with SRC_DEFAULT_QUALITY) has
// Windows' audio engine convert that to the device's own mix format (rate and channels), so the player mixes in one
// fixed format whatever the device. Event driven, with a 50 ms buffer; volume and mute are not remembered by Windows
// for this session (NOPERSIST).
//
// Every function needs COM on the calling thread (the player's threads call CoInitializeEx MTA).

#include "audio/sound-rules.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <vector>

struct IAudioClient;
struct IAudioRenderClient;

namespace cf {

constexpr int kOutRate = 48000;
constexpr int kOutChannels = 2;

// The active render endpoints: {IMMDevice id, friendly name}. Empty when there are none or Windows' audio is off.
std::vector<Endpoint> activeRenderEndpoints();

// The default render endpoint's id for the console or the communications role; "" when there is none (no audio device,
// as on CI runners).
std::string defaultRenderEndpoint(bool communications);

// The endpoint id for a choice (sound-rules.hpp pickEndpoint); "" when there is no such device now.
std::string endpointFor(const EndpointChoice &choice);

// The device was unplugged, disabled or changed format (AUDCLNT_E_DEVICE_INVALIDATED), or the endpoint is gone.
bool deviceGone(HRESULT hr);

// "0x8889000A" for the log.
std::string hrText(HRESULT hr);

// One render stream of 48 kHz interleaved stereo float on one endpoint. WasapiOut is the real one; the sound player
// takes any (tests use a fake).
class OutputStream {
public:
	virtual ~OutputStream() = default;
	// Opens the stream on the endpoint (not started). S_OK, or the HRESULT that failed.
	virtual HRESULT open(const std::string &endpointId) = 0;
	virtual void close() = 0;
	// Signalled whenever the stream can take more audio (the player also wakes every 100 ms).
	virtual HANDLE event() const = 0;
	// How many frames can be written now.
	virtual HRESULT writable(UINT32 &frames) = 0;
	// Writes `frames` frames (at most writable()). Starts the stream on the first write.
	virtual HRESULT write(const float *interleaved, UINT32 frames) = 0;
};

class WasapiOut : public OutputStream {
public:
	WasapiOut() = default;
	~WasapiOut() override;
	WasapiOut(const WasapiOut &) = delete;
	WasapiOut &operator=(const WasapiOut &) = delete;

	HRESULT open(const std::string &endpointId) override;
	void close() override;
	HANDLE event() const override { return event_; }
	HRESULT writable(UINT32 &frames) override;
	HRESULT write(const float *interleaved, UINT32 frames) override;

private:
	IAudioClient *client_ = nullptr;
	IAudioRenderClient *render_ = nullptr;
	HANDLE event_ = nullptr;
	UINT32 bufferFrames_ = 0;
	bool started_ = false;
};

} // namespace cf
