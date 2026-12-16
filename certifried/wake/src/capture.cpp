#include "capture.hpp"

#include "capture-rules.hpp"
#include "wake-core.hpp"
#include "wake-log.hpp"

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

// PKEY_Device_FriendlyName is defined in this file (selectany), as the bridge's wake-switch.cpp does.
#include <initguid.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>

#include <cstdint>
#include <vector>

namespace cfwake {

using Microsoft::WRL::ComPtr;

namespace {

// 200 ms of buffer in Windows' audio engine (100 ns units).
constexpr REFERENCE_TIME kBufferHns = 2000000;
// An open mic that delivers nothing at all for this long is treated as lost (shared-mode capture sends silence too).
constexpr ULONGLONG kNoAudioMs = 15000;
// While on the default device because wake.json says "default" or "communications", look this often whether that
// Windows default changed.
constexpr ULONGLONG kDefaultCheckMs = 5000;

enum class End { Stopped, Failed, ChosenBack, DefaultChanged };

struct Outcome {
	End end = End::Failed;
	HRESULT hr = S_OK;
	CaptureFault fault = CaptureFault::Failed;
	CaptureRun run; // an open that failed: no audio
	const char *what = "";
};

// Not there (no such endpoint, unplugged, disabled) versus there but refusing (privacy setting, exclusive use).
CaptureFault faultOf(HRESULT hr)
{
	return hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) || hr == E_NOTFOUND
		       ? CaptureFault::Missing
		       : CaptureFault::Failed;
}

class ComScope {
public:
	ComScope() : hr_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
	~ComScope()
	{
		if (SUCCEEDED(hr_)) {
			CoUninitialize();
		}
	}

private:
	HRESULT hr_;
};

std::wstring idOf(IMMDevice *device)
{
	LPWSTR id = nullptr;
	std::wstring out;
	if (device && SUCCEEDED(device->GetId(&id)) && id) {
		out = id;
	}
	CoTaskMemFree(id);
	return out;
}

std::wstring nameOf(IMMDevice *device)
{
	ComPtr<IPropertyStore> props;
	std::wstring name;
	if (device && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) && props) {
		PROPVARIANT v;
		PropVariantInit(&v);
		if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal) {
			name = v.pwszVal;
		}
		PropVariantClear(&v);
	}
	return name.empty() ? std::wstring(L"(unnamed mic)") : name;
}

ERole roleOf(DefaultRole role)
{
	return role == DefaultRole::Communications ? eCommunications : eConsole;
}

// `role`: which Windows default "Default" is (endpointChoice: "communications" is the one OBS opens for a mic set to
// "Default", so the mic Studio's voice hears).
HRESULT findDevice(IMMDeviceEnumerator *e, CaptureDevice which, const std::wstring &chosenId, DefaultRole role,
		   ComPtr<IMMDevice> *out)
{
	out->Reset();
	if (which == CaptureDevice::Default) {
		return e->GetDefaultAudioEndpoint(eCapture, roleOf(role), out->ReleaseAndGetAddressOf());
	}
	HRESULT hr = e->GetDevice(chosenId.c_str(), out->ReleaseAndGetAddressOf());
	if (FAILED(hr)) {
		return hr;
	}
	DWORD state = 0;
	if (FAILED((*out)->GetState(&state)) || state != DEVICE_STATE_ACTIVE) {
		out->Reset();
		return HRESULT_FROM_WIN32(ERROR_NOT_FOUND); // unplugged or disabled
	}
	return S_OK;
}

bool chosenPresent(IMMDeviceEnumerator *e, const std::wstring &chosenId)
{
	ComPtr<IMMDevice> d;
	return SUCCEEDED(findDevice(e, CaptureDevice::Chosen, chosenId, DefaultRole::Console, &d));
}

std::wstring defaultId(IMMDeviceEnumerator *e, DefaultRole role)
{
	ComPtr<IMMDevice> d;
	return SUCCEEDED(findDevice(e, CaptureDevice::Default, {}, role, &d)) ? idOf(d.Get()) : std::wstring();
}

struct Session {
	IMMDeviceEnumerator *enumerator = nullptr;
	HANDLE stop = nullptr;
	Spotter *spotter = nullptr;
	const CaptureEvents *events = nullptr;
	std::wstring chosenId;
	DefaultRole role = DefaultRole::Console; // which Windows default "the default mic" is
	bool probeChosen = false;                // the default stands in for the chosen endpoint, which was missing
	bool followDefault = false; // wake.json names no endpoint: reopen when that Windows default changes
};

void feed(Spotter &spotter, const float *samples, std::size_t frames, const CaptureEvents &events)
{
	std::vector<std::string> hits;
	spotter.accept(kSpotterSampleRate, samples, frames, &hits);
	for (std::size_t i = 0; i < hits.size(); ++i) {
		events.onHit();
	}
}

// Opens `device` and feeds the spotter until told to stop or the device fails.
Outcome captureFrom(IMMDevice *device, const Session &s)
{
	Outcome o;
	ComPtr<IAudioClient> client;
	o.hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
	if (FAILED(o.hr)) {
		o.fault = faultOf(o.hr);
		o.what = "activate";
		return o;
	}
	WAVEFORMATEX format{};
	format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
	format.nChannels = 1;
	format.nSamplesPerSec = kSpotterSampleRate;
	format.wBitsPerSample = 32;
	format.nBlockAlign = format.nChannels * format.wBitsPerSample / 8;
	format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
	o.hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
				  AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
					  AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
				  kBufferHns, 0, &format, nullptr);
	if (FAILED(o.hr)) {
		o.fault = faultOf(o.hr); // unplugged between finding it and opening it: Missing
		o.what = "initialize";
		return o;
	}
	HANDLE audio = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!audio) {
		o.hr = HRESULT_FROM_WIN32(GetLastError());
		o.what = "event";
		return o;
	}
	ComPtr<IAudioCaptureClient> capture;
	o.hr = client->SetEventHandle(audio);
	if (SUCCEEDED(o.hr)) {
		o.hr = client->GetService(__uuidof(IAudioCaptureClient), &capture);
	}
	if (SUCCEEDED(o.hr)) {
		o.hr = client->Start();
	}
	if (FAILED(o.hr)) {
		CloseHandle(audio);
		o.fault = faultOf(o.hr);
		o.what = "start";
		return o;
	}

	const std::wstring name = nameOf(device);
	const std::wstring id = idOf(device);
	s.events->onMic(name);
	logLine("mic: listening on '%s'", toUtf8(name).c_str());

	const ULONGLONG started = GetTickCount64();
	ULONGLONG lastAudio = started, lastProbe = started, lastDefaultCheck = started;
	std::vector<float> zeros;
	o.what = "read";
	for (;;) {
		const HANDLE handles[2] = {s.stop, audio};
		const DWORD w = WaitForMultipleObjects(2, handles, FALSE, 1000);
		if (w == WAIT_OBJECT_0) {
			o.end = End::Stopped;
			break;
		}
		bool failed = false;
		for (;;) {
			UINT32 packet = 0;
			o.hr = capture->GetNextPacketSize(&packet);
			if (FAILED(o.hr)) {
				failed =
					true; // AUDCLNT_E_DEVICE_INVALIDATED: unplugged, disabled, its driver restarted
				break;
			}
			if (packet == 0) {
				break;
			}
			BYTE *data = nullptr;
			UINT32 frames = 0;
			DWORD flags = 0;
			o.hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
			if (FAILED(o.hr)) {
				failed = true;
				break;
			}
			if (frames > 0) {
				lastAudio = GetTickCount64();
				if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
					zeros.assign(frames, 0.0f);
					feed(*s.spotter, zeros.data(), frames, *s.events);
				} else {
					feed(*s.spotter, reinterpret_cast<const float *>(data), frames, *s.events);
				}
			}
			capture->ReleaseBuffer(frames);
		}
		const ULONGLONG now = GetTickCount64();
		if (failed) {
			break;
		}
		if (now - lastAudio >= kNoAudioMs) {
			o.hr = S_FALSE; // a Failed fault: there, but silent
			o.what = "hear anything for 15 s from";
			break;
		}
		if (s.probeChosen && now - lastProbe >= static_cast<ULONGLONG>(kChosenProbeMs)) {
			lastProbe = now;
			if (chosenPresent(s.enumerator, s.chosenId)) {
				o.end = End::ChosenBack;
				break;
			}
		}
		if (s.followDefault && now - lastDefaultCheck >= kDefaultCheckMs) {
			lastDefaultCheck = now;
			const std::wstring nowDefault = defaultId(s.enumerator, s.role);
			if (!nowDefault.empty() && nowDefault != id) {
				o.end = End::DefaultChanged;
				break;
			}
		}
	}
	client->Stop();
	CloseHandle(audio);
	// Healthy is judged on the time it delivered audio (capture-rules.hpp), not the time it was open.
	o.run.openedMs = static_cast<std::int64_t>(started);
	o.run.lastAudioMs = static_cast<std::int64_t>(lastAudio);
	if (o.end == End::Failed) {
		o.fault = faultOf(o.hr);
	}
	return o;
}

const char *deviceWord(CaptureDevice d)
{
	return d == CaptureDevice::Chosen ? "the chosen mic" : "the default mic";
}

} // namespace

Capture::~Capture()
{
	stop();
}

void Capture::start(const std::string &endpointId, const SpotterConfig &spotter, CaptureEvents events)
{
	stop();
	stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (!stopEvent_) {
		events.onBroken("the capture could not start (no event)");
		return;
	}
	thread_ = std::thread(&Capture::run, this, endpointId, spotter, std::move(events));
}

void Capture::stop()
{
	if (thread_.joinable()) {
		SetEvent(stopEvent_);
		thread_.join();
	}
	if (stopEvent_) {
		CloseHandle(stopEvent_);
		stopEvent_ = nullptr;
	}
}

void Capture::run(std::string endpointId, SpotterConfig spotterConfig, CaptureEvents events)
{
	ComScope com;
	std::string error;
	std::unique_ptr<Spotter> spotter = Spotter::create(spotterConfig, &error);
	if (!spotter) {
		events.onBroken(error);
		return;
	}
	const EndpointChoice choice = endpointChoice(endpointId);
	const std::wstring chosenId = choice.named ? toWide(endpointId) : std::wstring();
	const bool chosenIsDefault = chosenId.empty();
	CaptureRules rules(chosenIsDefault);
	int atMax = 0;

	for (;;) {
		Outcome o;
		ComPtr<IMMDeviceEnumerator> enumerator;
		HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
					      __uuidof(IMMDeviceEnumerator), &enumerator);
		if (SUCCEEDED(hr)) {
			// Only a chosen endpoint that was missing is looked for; going back to it keeps the backoff.
			if (rules.probeChosen() && chosenPresent(enumerator.Get(), chosenId)) {
				rules.onChosenBack();
				logLine("mic: the chosen mic is back");
			}
			ComPtr<IMMDevice> device;
			hr = findDevice(enumerator.Get(), rules.current(), chosenId, choice.role, &device);
			if (SUCCEEDED(hr)) {
				Session s;
				s.enumerator = enumerator.Get();
				s.stop = stopEvent_;
				s.spotter = spotter.get();
				s.events = &events;
				s.chosenId = chosenId;
				s.role = choice.role;
				s.probeChosen = rules.probeChosen();
				s.followDefault = chosenIsDefault;
				o = captureFrom(device.Get(), s);
			} else {
				o.hr = hr;
				o.fault = CaptureFault::Missing;
				o.what = "find";
			}
		} else {
			o.hr = hr;
			o.what = "list the mics for";
		}
		if (o.end == End::Stopped) {
			break;
		}
		events.onMic(std::wstring());
		CaptureRetry next{rules.current(), kRetryMinMs};
		if (o.end == End::ChosenBack) {
			rules.onChosenBack();
			logLine("mic: the chosen mic is back");
			next = {rules.current(), kRetryMinMs};
		} else if (o.end == End::DefaultChanged) {
			logLine("mic: Windows' default mic changed");
		} else {
			const CaptureDevice failedOn = rules.current();
			next = rules.onFailure(o.fault, o.run);
			atMax = next.delayMs >= kRetryMaxMs ? atMax + 1 : 0;
			if (atMax <= 1 || atMax % 20 == 0) {
				logLine("mic: could not %s %s (0x%08lx%s); trying %s in %lld s", o.what,
					deviceWord(failedOn), static_cast<unsigned long>(o.hr),
					o.hr == E_ACCESSDENIED ? ", Windows' microphone privacy setting" : "",
					deviceWord(next.device), static_cast<long long>(next.delayMs / 1000));
			}
		}
		if (WaitForSingleObject(stopEvent_, static_cast<DWORD>(next.delayMs)) == WAIT_OBJECT_0) {
			break;
		}
	}
	logLine("mic: closed");
}

} // namespace cfwake
