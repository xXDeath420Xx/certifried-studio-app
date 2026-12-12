#include "audio/wasapi-out.hpp"

#include "services/win-text.hpp"

// The property keys and format GUIDs below are defined in this file (selectany).
#include <initguid.h>

#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propkeydef.h>

// After propkeydef.h (DEFINE_PROPERTYKEY).
#include <functiondiscoverykeys_devpkey.h>

#include <cstdio>
#include <cstring>

namespace cf {

namespace {

constexpr REFERENCE_TIME kBuffer = 500000; // 50 ms, in 100 ns units

template<class T> void release(T *&p)
{
	if (p) {
		p->Release();
		p = nullptr;
	}
}

IMMDeviceEnumerator *enumerator()
{
	IMMDeviceEnumerator *e = nullptr;
	if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
				    reinterpret_cast<void **>(&e)))) {
		return nullptr;
	}
	return e;
}

std::string deviceId(IMMDevice *d)
{
	LPWSTR id = nullptr;
	std::string out;
	if (SUCCEEDED(d->GetId(&id)) && id) {
		out = toUtf8(id);
	}
	CoTaskMemFree(id);
	return out;
}

std::string friendlyName(IMMDevice *d)
{
	IPropertyStore *props = nullptr;
	std::string out;
	if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &props)) && props) {
		PROPVARIANT v;
		PropVariantInit(&v);
		if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal) {
			out = toUtf8(v.pwszVal);
		}
		PropVariantClear(&v);
	}
	release(props);
	return out;
}

} // namespace

std::vector<Endpoint> activeRenderEndpoints()
{
	std::vector<Endpoint> list;
	IMMDeviceEnumerator *e = enumerator();
	if (!e) {
		return list;
	}
	IMMDeviceCollection *all = nullptr;
	UINT count = 0;
	if (SUCCEEDED(e->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &all)) && all &&
	    SUCCEEDED(all->GetCount(&count))) {
		for (UINT i = 0; i < count && i < 256; ++i) {
			IMMDevice *d = nullptr;
			if (SUCCEEDED(all->Item(i, &d)) && d) {
				Endpoint ep{deviceId(d), friendlyName(d)};
				if (!ep.id.empty()) {
					if (ep.label.empty()) {
						ep.label = ep.id;
					}
					list.push_back(std::move(ep));
				}
			}
			release(d);
		}
	}
	release(all);
	release(e);
	return list;
}

std::string defaultRenderEndpoint(bool communications)
{
	IMMDeviceEnumerator *e = enumerator();
	if (!e) {
		return "";
	}
	IMMDevice *d = nullptr;
	std::string id;
	if (SUCCEEDED(e->GetDefaultAudioEndpoint(eRender, communications ? eCommunications : eConsole, &d)) && d) {
		id = deviceId(d);
	}
	release(d);
	release(e);
	return id;
}

std::string endpointFor(const EndpointChoice &choice)
{
	switch (choice.role) {
	case EndpointChoice::Role::Device:
		return choice.id;
	case EndpointChoice::Role::Communications:
		return defaultRenderEndpoint(true);
	case EndpointChoice::Role::Console:
	default:
		return defaultRenderEndpoint(false);
	}
}

bool deviceGone(HRESULT hr)
{
	return hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_RESOURCES_INVALIDATED ||
	       hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

std::string hrText(HRESULT hr)
{
	char buf[16];
	std::snprintf(buf, sizeof(buf), "0x%08lX", (unsigned long)hr);
	return buf;
}

WasapiOut::~WasapiOut()
{
	close();
}

void WasapiOut::close()
{
	if (client_ && started_) {
		client_->Stop();
	}
	release(render_);
	release(client_);
	if (event_) {
		CloseHandle(event_);
		event_ = nullptr;
	}
	bufferFrames_ = 0;
	started_ = false;
}

HRESULT WasapiOut::open(const std::string &endpointId)
{
	close();
	std::wstring wid;
	if (endpointId.empty() || !toWide(endpointId, wid)) {
		return E_INVALIDARG;
	}
	IMMDeviceEnumerator *e = enumerator();
	if (!e) {
		return REGDB_E_CLASSNOTREG;
	}
	IMMDevice *device = nullptr;
	HRESULT hr = e->GetDevice(wid.c_str(), &device);
	release(e);
	if (FAILED(hr) || !device) {
		return FAILED(hr) ? hr : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
	}
	DWORD state = 0;
	if (SUCCEEDED(device->GetState(&state)) && state != DEVICE_STATE_ACTIVE) {
		release(device);
		return AUDCLNT_E_DEVICE_INVALIDATED;
	}
	hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client_));
	release(device);
	if (FAILED(hr) || !client_) {
		client_ = nullptr;
		return FAILED(hr) ? hr : E_FAIL;
	}

	WAVEFORMATEXTENSIBLE fmt{};
	fmt.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
	fmt.Format.nChannels = kOutChannels;
	fmt.Format.nSamplesPerSec = kOutRate;
	fmt.Format.wBitsPerSample = 32;
	fmt.Format.nBlockAlign = (WORD)(kOutChannels * sizeof(float));
	fmt.Format.nAvgBytesPerSec = kOutRate * fmt.Format.nBlockAlign;
	fmt.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
	fmt.Samples.wValidBitsPerSample = 32;
	fmt.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
	fmt.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

	const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_NOPERSIST |
			    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
	hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBuffer, 0,
				 reinterpret_cast<const WAVEFORMATEX *>(&fmt), nullptr);
	if (SUCCEEDED(hr)) {
		event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		hr = event_ ? client_->SetEventHandle(event_) : HRESULT_FROM_WIN32(GetLastError());
	}
	if (SUCCEEDED(hr)) {
		hr = client_->GetBufferSize(&bufferFrames_);
	}
	if (SUCCEEDED(hr)) {
		hr = client_->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&render_));
	}
	if (FAILED(hr)) {
		close();
		return hr;
	}
	return S_OK;
}

HRESULT WasapiOut::writable(UINT32 &frames)
{
	frames = 0;
	if (!client_) {
		return E_UNEXPECTED;
	}
	UINT32 padding = 0;
	const HRESULT hr = client_->GetCurrentPadding(&padding);
	if (FAILED(hr)) {
		return hr;
	}
	frames = padding < bufferFrames_ ? bufferFrames_ - padding : 0;
	return S_OK;
}

HRESULT WasapiOut::write(const float *interleaved, UINT32 frames)
{
	if (!client_ || !render_) {
		return E_UNEXPECTED;
	}
	if (frames == 0) {
		return S_OK;
	}
	BYTE *data = nullptr;
	HRESULT hr = render_->GetBuffer(frames, &data);
	if (FAILED(hr)) {
		return hr;
	}
	std::memcpy(data, interleaved, (std::size_t)frames * kOutChannels * sizeof(float));
	hr = render_->ReleaseBuffer(frames, 0);
	if (FAILED(hr)) {
		return hr;
	}
	if (!started_) {
		hr = client_->Start();
		if (FAILED(hr)) {
			return hr;
		}
		started_ = true;
	}
	return S_OK;
}

} // namespace cf
