#include "veyra-source.hpp"

#include "core/control-rules.hpp"
#include "frame-reader.hpp"
#include "veyra-control.hpp"

#include <graphics/graphics.h>
#include <obs.hpp>
#include <util/platform.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <set>

using Microsoft::WRL::ComPtr;

namespace cf::veyra {

namespace {

constexpr const char *kId = "certifried_veyra_source";
constexpr uint32_t kDefaultWidth = 1920, kDefaultHeight = 1080;
constexpr uint32_t kStatusBackground = 0xFF141218; // ABGR: a dark grey
constexpr uint32_t kStatusTextColor = 0xFFE8E8E8;

// Settings keys.
constexpr const char *kDevice = "device";
constexpr const char *kPreset = "preset";
constexpr const char *kKeepRunning = "keep_running";
constexpr const char *kStopDelay = "stop_delay";
constexpr const char *kRest = "rest_unseen";
// No install-folder setting (security ruling): scene collections are shared and imported. An earlier beta's
// "veyra_folder" key is ignored (parseSourceSettings).

const char *displayName(Display d)
{
	switch (d) {
	case Display::Frame:
		return "frame";
	case Display::LastFrame:
		return "last-frame";
	case Display::Status:
		return "status";
	}
	return "status";
}

const char *verdictName(HeaderVerdict v)
{
	switch (v) {
	case HeaderVerdict::NotReady:
		return "not-ready";
	case HeaderVerdict::Unknown:
		return "unknown";
	case HeaderVerdict::ProducerGone:
		return "producer-gone";
	case HeaderVerdict::AdapterMismatch:
		return "adapter-mismatch";
	case HeaderVerdict::NoObjects:
		return "no-objects";
	case HeaderVerdict::Ready:
		return "ready";
	}
	return "unknown";
}

// Fix round 1 (review I1): one arbiter for every source of the module, which share the one capture.
std::shared_ptr<CaptureArbiter> sharedArbiter()
{
	static const auto arbiter = std::make_shared<CaptureArbiter>();
	return arbiter;
}

struct VeyraSource;
std::mutex g_sourcesMutex;
std::set<VeyraSource *> g_sources;
std::atomic<uint32_t> g_adapterLow{0};
std::atomic<int32_t> g_adapterHigh{0};

struct VeyraSource {
	obs_source_t *self = nullptr;
	obs_source_t *text = nullptr; // a private "text_gdiplus" for the status frame; null when that module is off
	std::unique_ptr<VeyraControl> control;
	FrameReader reader;

	// Graphics thread.
	gs_texture_t *tex = nullptr;
	uint32_t texW = 0, texH = 0;
	bool adapterKnown = false;
	bool notD3D11 = false;
	Luid adapter;
	// Set on the graphics thread, read by the properties (UI thread) for the runtime note's wording (final review m6).
	std::atomic<GpuVendorId> vendor{GpuVendorId::Unknown};
	bool lossRegistered = false;

	std::atomic<uint32_t> width{0}, height{0};

	std::mutex smokeMutex;
	SourceSmoke smoke;

	explicit VeyraSource(obs_source_t *source) : self(source)
	{
		OBSDataAutoRelease ts = obs_data_create();
		text = obs_source_create_private("text_gdiplus", "veyra-status-text", ts);
		control = std::make_unique<VeyraControl>(sharedArbiter(),
							  [this](const std::string &t, uint32_t h) { applyText(t, h); });
		obs_enter_graphics();
		gs_device_loss loss{};
		loss.device_loss_release = [](void *data) {
			auto *s = static_cast<VeyraSource *>(data);
			// The device goes: every opened shared object goes with it (OBS rebuilds our own texture itself).
			s->reader.releaseAll();
		};
		loss.device_loss_rebuild = [](void *, void *data) {
			static_cast<VeyraSource *>(data)->adapterKnown = false;
		};
		loss.data = this;
		if (gs_get_device_type() == GS_DEVICE_DIRECT3D_11) {
			gs_register_loss_callbacks(&loss);
			lossRegistered = true;
		}
		obs_leave_graphics();
		std::lock_guard<std::mutex> lock(g_sourcesMutex);
		g_sources.insert(this);
	}

	~VeyraSource()
	{
		{
			std::lock_guard<std::mutex> lock(g_sourcesMutex);
			g_sources.erase(this);
		}
		control->stop(); // before the text child goes: the worker applies text to it
		obs_enter_graphics();
		if (lossRegistered) {
			gs_unregister_loss_callbacks(this);
		}
		reader.releaseAll();
		if (tex) {
			gs_texture_destroy(tex);
		}
		tex = nullptr;
		obs_leave_graphics();
		control.reset();
		if (text) {
			obs_source_release(text);
		}
	}

	uint32_t cx() const
	{
		const uint32_t w = width.load();
		return w ? w : kDefaultWidth;
	}
	uint32_t cy() const
	{
		const uint32_t h = height.load();
		return h ? h : kDefaultHeight;
	}

	void update(obs_data_t *settings)
	{
		// The values with their defaults (obs_data_get_json leaves defaults out).
		OBSDataAutoRelease full = obs_data_create();
		obs_data_set_string(full, kDevice, obs_data_get_string(settings, kDevice));
		obs_data_set_string(full, kPreset, obs_data_get_string(settings, kPreset));
		obs_data_set_bool(full, kKeepRunning, obs_data_get_bool(settings, kKeepRunning));
		obs_data_set_int(full, kStopDelay, obs_data_get_int(settings, kStopDelay));
		obs_data_set_bool(full, kRest, obs_data_get_bool(settings, kRest));
		const char *json = obs_data_get_json(full);
		control->setSettings(parseSourceSettings(json ? json : ""));
	}

	// Worker thread (veyra-control.hpp): the status frame's text child.
	void applyText(const std::string &t, uint32_t h)
	{
		if (!text) {
			return;
		}
		const uint32_t w = cx();
		OBSDataAutoRelease s = obs_data_create();
		OBSDataAutoRelease font = obs_data_create();
		obs_data_set_string(font, "face", "Segoe UI");
		obs_data_set_int(font, "size", std::clamp<int>(static_cast<int>(h / 22), 14, 160));
		obs_data_set_int(font, "flags", 0);
		obs_data_set_obj(s, "font", font);
		obs_data_set_string(s, "text", t.c_str());
		obs_data_set_int(s, "color", kStatusTextColor);
		obs_data_set_string(s, "align", "center");
		obs_data_set_string(s, "valign", "center");
		obs_data_set_bool(s, "extents", true);
		obs_data_set_bool(s, "extents_wrap", true);
		obs_data_set_int(s, "extents_cx", static_cast<int>(w * 8 / 10));
		obs_data_set_int(s, "extents_cy", static_cast<int>(h * 6 / 10));
		obs_source_update(text, s);
	}

	// The adapter OBS renders on, and its vendor (for the runtime note's wording).
	void learnAdapter(ID3D11Device *device)
	{
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> a;
		DXGI_ADAPTER_DESC desc{};
		if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&a)) ||
		    FAILED(a->GetDesc(&desc))) {
			return;
		}
		adapter = {static_cast<uint32_t>(desc.AdapterLuid.LowPart), static_cast<int32_t>(desc.AdapterLuid.HighPart)};
		vendor = vendorFromPciId(desc.VendorId);
		adapterKnown = true;
		g_adapterLow = adapter.low;
		g_adapterHigh = adapter.high;
		control->setAdapter(adapter);
	}

	// The source's own texture, exactly w x h (GS_RGBA: R8G8B8A8, typeless with an sRGB view).
	ID3D11Texture2D *dest(uint32_t w, uint32_t h)
	{
		if (!tex || texW != w || texH != h) {
			if (tex) {
				gs_texture_destroy(tex);
			}
			tex = gs_texture_create(w, h, GS_RGBA, 1, nullptr, 0);
			texW = tex ? w : 0;
			texH = tex ? h : 0;
		}
		return tex ? static_cast<ID3D11Texture2D *>(gs_texture_get_obj(tex)) : nullptr;
	}

	void drawTexture()
	{
		gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		const bool previous = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(true);
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect, "image"), tex);
		while (gs_effect_loop(effect, "Draw")) {
			gs_draw_sprite(tex, 0, texW, texH);
		}
		gs_blend_state_pop();
		gs_enable_framebuffer_srgb(previous);
	}

	void drawStatus(uint32_t w, uint32_t h)
	{
		gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
		struct vec4 color;
		vec4_from_rgba(&color, kStatusBackground);
		gs_effect_set_vec4(gs_effect_get_param_by_name(solid, "color"), &color);
		while (gs_effect_loop(solid, "Solid")) {
			gs_draw_sprite(nullptr, 0, w, h);
		}
		if (text) {
			const uint32_t tw = obs_source_get_width(text), th = obs_source_get_height(text);
			gs_matrix_push();
			gs_matrix_translate3f(static_cast<float>((static_cast<int>(w) - static_cast<int>(tw)) / 2),
					      static_cast<float>((static_cast<int>(h) - static_cast<int>(th)) / 2), 0.0f);
			obs_source_video_render(text);
			gs_matrix_pop();
		}
	}

	void render()
	{
		ReaderStep step;
		notD3D11 = gs_get_device_type() != GS_DEVICE_DIRECT3D_11;
		auto *device = notD3D11 ? nullptr : static_cast<ID3D11Device *>(gs_get_device_obj());
		if (device) {
			if (!adapterKnown) {
				learnAdapter(device);
			}
			ComPtr<ID3D11DeviceContext> context;
			device->GetImmediateContext(&context);
			reader.setSession(control->session());
			reader.setFenceOpener(control->opener());
			step = reader.step(device, context.Get(), adapter, static_cast<int64_t>(os_gettime_ns() / 1000000),
					   [this](uint32_t w, uint32_t h) { return dest(w, h); });
		}
		if (step.width && step.height) {
			width = step.width;
			height = step.height;
		}

		StatusInputs in;
		in.needsD3D11 = notD3D11;
		in.resting = control->resting();
		setHeaderInputs(in, step.verdict, step.live, step.statusText);
		in.child = control->child();
		in.childText = control->childText();
		in.vendor = vendor;
		const std::string statusText = statusFrameText(in);
		control->setStatusText(statusText, cy());

		const bool frame = device && tex && step.display != Display::Status;
		if (frame) {
			drawTexture();
		} else {
			drawStatus(cx(), cy());
		}

		std::lock_guard<std::mutex> lock(smokeMutex);
		smoke.width = cx();
		smoke.height = cy();
		smoke.framesCopied = reader.framesCopied();
		smoke.opens = reader.opens();
		smoke.openObjects = reader.openObjects();
		smoke.display = frame ? displayName(step.display) : "status";
		smoke.verdict = verdictName(step.verdict);
		smoke.text = frame ? std::string() : statusText;
	}
};

// ---- obs_source_info ------------------------------------------------------------------------------------------------

const char *getName(void *)
{
	return "Veyra (enhanced capture)";
}

void *create(obs_data_t *settings, obs_source_t *source)
{
	try {
		auto *s = new VeyraSource(source);
		s->update(settings);
		return s;
	} catch (...) {
		blog(LOG_WARNING, "[veyra-source] the source could not be made");
		return nullptr;
	}
}

void destroy(void *data)
{
	try {
		delete static_cast<VeyraSource *>(data);
	} catch (...) {
		blog(LOG_WARNING, "[veyra-source] the source could not be closed cleanly");
	}
}

void update(void *data, obs_data_t *settings)
{
	try {
		static_cast<VeyraSource *>(data)->update(settings);
	} catch (...) {
	}
}

void getDefaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, kDevice, "");
	obs_data_set_default_string(settings, kPreset, "");
	obs_data_set_default_bool(settings, kKeepRunning, false);
	obs_data_set_default_int(settings, kStopDelay, 10);
	obs_data_set_default_bool(settings, kRest, true);
}

void show(void *data)
{
	static_cast<VeyraSource *>(data)->control->setShowing(true);
}

void hide(void *data)
{
	static_cast<VeyraSource *>(data)->control->setShowing(false);
}

uint32_t getWidth(void *data)
{
	return static_cast<VeyraSource *>(data)->cx();
}

uint32_t getHeight(void *data)
{
	return static_cast<VeyraSource *>(data)->cy();
}

void videoRender(void *data, gs_effect_t *)
{
	// Nothing may escape into OBS's render loop.
	try {
		static_cast<VeyraSource *>(data)->render();
	} catch (...) {
	}
}

std::string statusLine(const ControlView &v, const Gate &g, GpuVendorId vendor, bool resting)
{
	if (!g.available) {
		return std::string(kTextNotAvailable) + ": " + g.reason + ".";
	}
	if (resting) {
		return kTextResting;
	}
	std::string line;
	if (!v.connected) {
		switch (v.child) {
		case ChildState::Starting:
			line = kTextStarting;
			break;
		case ChildState::Failed:
			line = v.childText.empty() ? std::string(kTextStopped) : v.childText;
			break;
		case ChildState::NoExe:
			line = kTextNoExe;
			break;
		case ChildState::NoBridge:
			line = "CertiFried Studio's bridge is not loaded.";
			break;
		case ChildState::ReadyElsewhere:
			// Final review m7: Veyra runs for another source; this one connects when it is shown.
			line = std::string(kTextRunningElsewhere) + " It shows here when this source is shown.";
			break;
		default:
			line = "Veyra starts when this source is shown.";
			break;
		}
	} else if (v.status) {
		const VeyraStatus &s = *v.status;
		if (s.state == VeyraState::Running && s.width && s.height) {
			char buf[128];
			std::snprintf(buf, sizeof(buf), "Veyra is running: %ux%u at %.1f fps", s.width, s.height, s.fps);
			line = buf;
		} else if (!s.statusText.empty()) {
			// Final review m6: Veyra's own text names every vendor's runtimes; say only what this graphics card needs.
			line = wordRuntimeNote(s.statusText, vendor);
		} else {
			line = kTextStopped;
		}
	} else {
		line = kTextStarting;
	}
	if (!v.refused.empty()) {
		line += "\nLast change refused: " + v.refused;
	}
	if (!v.shared.empty()) {
		line += "\n" + v.shared;
	}
	return line;
}

bool refreshClicked(obs_properties_t *, obs_property_t *, void *)
{
	return true; // OBS rebuilds the properties
}

obs_properties_t *getProperties(void *data)
{
	auto *s = static_cast<VeyraSource *>(data);
	obs_properties_t *props = obs_properties_create();
	try {
		OBSDataAutoRelease settings = s ? obs_source_get_settings(s->self) : nullptr;
		ControlView v = s ? s->control->view() : ControlView{};
		const BridgeAnswer info = s ? s->control->infoNow() : BridgeAnswer{};
		if (info.state != ChildState::NoBridge) {
			v.install = info.install;
		}
		const Gate g = gate(v.install, VeyraControl::guardNow());

		obs_property_t *status = obs_properties_add_text(props, "status", statusLine(v, g, s ? s->vendor.load() : GpuVendorId::Unknown, s && s->control->resting()).c_str(), OBS_TEXT_INFO);
		obs_property_text_set_info_type(status, g.available ? OBS_TEXT_INFO_NORMAL : OBS_TEXT_INFO_WARNING);
		obs_property_text_set_info_word_wrap(status, true);
		if (g.installLink) {
			obs_property_t *link = obs_properties_add_button2(props, "install", "Get Veyra (official releases page)",
									  nullptr, nullptr);
			obs_property_button_set_type(link, OBS_BUTTON_URL);
			obs_property_button_set_url(link, const_cast<char *>(kVeyraReleasesUrl));
		}
		if (g.atLimit) {
			obs_property_t *limit = obs_properties_add_text(props, "limit", kTextAtLimit, OBS_TEXT_INFO);
			obs_property_text_set_info_type(limit, OBS_TEXT_INFO_WARNING);
		}

		obs_property_t *device = obs_properties_add_list(props, kDevice, "Capture device", OBS_COMBO_TYPE_LIST,
								 OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(device, "The device Veyra used last", "");
		const std::string current = settings ? obs_data_get_string(settings, kDevice) : "";
		bool haveCurrent = current.empty();
		for (const VeyraDevice &d : v.devices.devices) {
			const std::string id = d.id.empty() ? d.name : d.id;
			obs_property_list_add_string(device, (d.name.empty() ? d.id : d.name).c_str(), id.c_str());
			haveCurrent = haveCurrent || id == current;
		}
		if (!haveCurrent) {
			obs_property_list_add_string(device, (current + " (not connected now)").c_str(), current.c_str());
		}
		obs_property_t *preset = obs_properties_add_list(props, kPreset, "Quality preset", OBS_COMBO_TYPE_LIST,
								 OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(preset, "Veyra's current effects", "");
		const std::string currentPreset = settings ? obs_data_get_string(settings, kPreset) : "";
		bool havePreset = currentPreset.empty();
		for (const std::string &p : v.presets) {
			obs_property_list_add_string(preset, p.c_str(), p.c_str());
			havePreset = havePreset || p == currentPreset;
		}
		if (!havePreset) {
			obs_property_list_add_string(preset, currentPreset.c_str(), currentPreset.c_str());
		}
		if (!v.connected) {
			obs_property_set_long_description(device, "The list fills in once Veyra runs (show this source).");
			obs_property_set_long_description(preset, "The list fills in once Veyra runs (show this source).");
		}
		obs_properties_add_bool(props, kKeepRunning, "Keep Veyra running when hidden");
		obs_property_t *delay = obs_properties_add_int(props, kStopDelay, "Stop Veyra after it is hidden for", 0, 600, 1);
		obs_property_int_set_suffix(delay, " s");
		obs_property_t *rest = obs_properties_add_bool(props, kRest, "Rest while nothing is live, recorded or on screen");
		obs_property_set_long_description(
			rest,
			"A minute after you minimise the app, send it to the tray or your monitors turn off, Veyra stops and gives "
			"the graphics memory back; the sound it plays from your capture device stops too. Going live, recording, "
			"the replay buffer, the virtual camera or opening the app starts it again.\n"
			"\"Keep Veyra running when hidden\" then counts only while one of those is on.");
		obs_property_t *where = obs_properties_add_text(
			props, "folder_hint",
			"Veyra is found by itself. If it is not, choose its folder in Tools > CertiFried Studio > Veyra folder.",
			OBS_TEXT_INFO);
		obs_property_text_set_info_word_wrap(where, true);
		obs_properties_add_button2(props, "refresh", "Refresh", refreshClicked, nullptr);
		if (!g.available) {
			obs_property_set_enabled(device, false);
			obs_property_set_enabled(preset, false);
			obs_property_set_enabled(delay, false);
			obs_property_set_enabled(obs_properties_get(props, kKeepRunning), false);
			obs_property_set_enabled(rest, false);
		}
	} catch (...) {
		blog(LOG_WARNING, "[veyra-source] the properties could not be made");
	}
	return props;
}

} // namespace

void registerVeyraSource()
{
	obs_source_info info{};
	info.id = kId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
	info.get_name = getName;
	info.create = create;
	info.destroy = destroy;
	info.update = update;
	info.get_defaults = getDefaults;
	info.get_properties = getProperties;
	info.show = show;
	info.hide = hide;
	info.get_width = getWidth;
	info.get_height = getHeight;
	info.video_render = videoRender;
	info.icon_type = OBS_ICON_TYPE_CAMERA;
	obs_register_source(&info);
}

void followAppUse(bool on)
{
	signal_handler_t *sh = obs_get_signal_handler();
	if (!sh) {
		return;
	}
	const signal_callback_t changed = [](void *, calldata_t *) {
		std::lock_guard<std::mutex> lock(g_sourcesMutex);
		for (VeyraSource *s : g_sources) {
			s->control->wake();
		}
	};
	if (on) {
		signal_handler_connect(sh, "certifried_app_use_changed", changed, nullptr);
	} else {
		signal_handler_disconnect(sh, "certifried_app_use_changed", changed, nullptr);
	}
}

std::vector<SourceSmoke> smokeSources()
{
	std::vector<SourceSmoke> out;
	std::lock_guard<std::mutex> lock(g_sourcesMutex);
	for (VeyraSource *s : g_sources) {
		SourceSmoke copy;
		{
			std::lock_guard<std::mutex> l(s->smokeMutex);
			copy = s->smoke;
		}
		copy.name = obs_source_get_name(s->self) ? obs_source_get_name(s->self) : "";
		out.push_back(std::move(copy));
	}
	return out;
}

void smokeAdapter(uint32_t &low, int32_t &high)
{
	low = g_adapterLow.load();
	high = g_adapterHigh.load();
}

} // namespace cf::veyra
