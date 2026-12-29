// control-rules (Task 5.4): the source's parsing of the bridge's answers, headless Veyra's control API answers and
// the performance guard's JSON (all untrusted: wrong types, huge values, missing fields), the /start outcomes, and the
// gating of spec 6.5.

#include "control-rules.hpp"

#include "check.hpp"

#include <string>

using namespace cf::veyra;

namespace {

const std::string kToken = "abcdefABCDEF0123456789-_.~+/=xyz";

void settings()
{
	SourceSettings s = parseSourceSettings(R"({"device":"usb#1","preset":"Shooter","keep_running":true,"stop_delay":30})");
	CHECK(s.device == "usb#1" && s.preset == "Shooter" && s.keepRunning && s.stopDelaySeconds == 30);
	// Resting is on until somebody turns it off, also for a source saved before the setting existed.
	CHECK(s.rest && parseSourceSettings("not json").rest && parseSourceSettings(R"({"rest_unseen":"no"})").rest);
	CHECK(parseSourceSettings(R"({"rest_unseen":true})").rest && !parseSourceSettings(R"({"rest_unseen":false})").rest);
	s = parseSourceSettings("{}");
	CHECK(s.device.empty() && s.preset.empty() && !s.keepRunning && s.stopDelaySeconds == 10);
	CHECK(parseSourceSettings(R"({"stop_delay":100000})").stopDelaySeconds == 10);
	CHECK(parseSourceSettings("not json").stopDelaySeconds == 10);
	// Security ruling: a scene collection's folder (an earlier beta's "veyra_folder", or any other key) changes nothing.
	const SourceSettings plain = parseSourceSettings(R"({"device":"d"})");
	const SourceSettings withFolder = parseSourceSettings(R"({"device":"d","veyra_folder":"C:/Users/x/Downloads/evil"})");
	CHECK(withFolder.device == plain.device && withFolder.preset == plain.preset &&
	      withFolder.keepRunning == plain.keepRunning && withFolder.stopDelaySeconds == plain.stopDelaySeconds);
}

void bridge()
{
	BridgeAnswer a = parseBridgeAnswer(R"({"state":"ready","port":50123,"session":"0123456789abcdef","token":")" +
					   kToken + R"(","install":{"found":true,"nvidia":true,"amd":false,"intel":false}})");
	CHECK(a.state == ChildState::Ready);
	CHECK(a.port == 50123);
	CHECK(a.session == "0123456789abcdef");
	CHECK(a.token == kToken);
	CHECK(a.install.found && a.install.nvidia && !a.install.amd && !a.install.intel);

	// Ready without a usable port, session or token is Failed, and nothing of it is kept.
	for (const char *bad : {R"({"state":"ready","port":0,"session":"0123456789abcdef","token":"abcdefghijklmnop"})",
				R"({"state":"ready","port":70000,"session":"0123456789abcdef","token":"abcdefghijklmnop"})",
				R"({"state":"ready","port":"50123","session":"0123456789abcdef","token":"abcdefghijklmnop"})",
				R"({"state":"ready","port":50123,"session":"0123456789abcdeg","token":"abcdefghijklmnop"})",
				R"({"state":"ready","port":50123,"session":"0123456789abcde","token":"abcdefghijklmnop"})",
				R"({"state":"ready","port":50123,"session":"0123456789abcdef","token":"short"})",
				R"({"state":"ready","port":50123,"session":"0123456789abcdef","token":"has space in it!!"})",
				R"({"state":"ready","port":50123,"session":"0123456789abcdef"})"}) {
		const BridgeAnswer b = parseBridgeAnswer(bad);
		CHECK(b.state == ChildState::Failed);
		CHECK(b.port == 0 && b.session.empty() && b.token.empty());
	}
	// Final review m7: the info proc's "ready" (no port, session or token at all) is Veyra running for another source,
	// not a failure; its text says so.
	const BridgeAnswer info =
		parseBridgeAnswer(R"({"state":"ready","install":{"found":true,"nvidia":true,"amd":false,"intel":false}})");
	CHECK(info.state == ChildState::ReadyElsewhere);
	CHECK(info.port == 0 && info.session.empty() && info.token.empty() && info.install.nvidia);
	StatusInputs elsewhere;
	elsewhere.child = info.state;
	CHECK(statusFrameText(elsewhere) == kTextRunningElsewhere);
	CHECK(statusFrameText(elsewhere) != kTextStopped);
	elsewhere.producerGone = true;
	CHECK(statusFrameText(elsewhere) == kTextStopped);
	// Only a token, or only a session, is still a broken connection: Failed.
	CHECK(parseBridgeAnswer(R"({"state":"ready","token":"abcdefghijklmnop"})").state == ChildState::Failed);
	CHECK(parseBridgeAnswer(R"({"state":"ready","session":"0123456789abcdef"})").state == ChildState::Failed);
	CHECK(parseBridgeAnswer(R"({"state":"no_install","install":{"found":false}})").state == ChildState::NoInstall);
	CHECK(parseBridgeAnswer(R"({"state":"no_exe"})").state == ChildState::NoExe);
	CHECK(parseBridgeAnswer(R"({"state":"starting"})").state == ChildState::Starting);
	CHECK(parseBridgeAnswer(R"({"state":"off"})").state == ChildState::Off);
	const BridgeAnswer f = parseBridgeAnswer(R"({"state":"failed","text":"Veyra stopped unexpectedly.\u0007"})");
	CHECK(f.state == ChildState::Failed);
	CHECK(f.text == "Veyra stopped unexpectedly.?");
	// Not JSON, not an object, an unknown state, wrong types: never throws.
	CHECK(parseBridgeAnswer("").state == ChildState::NoBridge);
	CHECK(parseBridgeAnswer("not json").state == ChildState::NoBridge);
	CHECK(parseBridgeAnswer("[1,2]").state == ChildState::NoBridge);
	CHECK(parseBridgeAnswer(R"({"state":"what"})").state == ChildState::Unknown);
	CHECK(parseBridgeAnswer(R"({"state":7,"install":"yes"})").state == ChildState::Unknown);
	const BridgeAnswer g = parseBridgeAnswer(R"({"state":"off","install":{"found":1,"nvidia":"true"}})");
	CHECK(!g.install.found && !g.install.nvidia);
	// A huge text is capped.
	const BridgeAnswer h = parseBridgeAnswer(R"({"state":"failed","text":")" + std::string(5000, 'x') + R"("})");
	CHECK(h.text.size() <= 512);
}

void status()
{
	auto s = parseStatus(
		R"({"state":"running","device":"Cam Link 4K","preset":"Default","fps":119.87,"width":2560,"height":1440,"statusText":"Veyra is running.","errorCode":""})");
	CHECK(s && s->state == VeyraState::Running);
	CHECK(s->device == "Cam Link 4K" && s->preset == "Default");
	CHECK(s->fps > 119 && s->fps < 120);
	CHECK(s->width == 2560 && s->height == 1440);
	CHECK(s->statusText == "Veyra is running." && s->errorCode.empty());

	s = parseStatus(R"({"state":"error","errorCode":"runtime_missing","statusText":"Install Veyra to use this."})");
	CHECK(s && s->state == VeyraState::Error && s->errorCode == "runtime_missing");
	CHECK(parseStatus(R"({"state":"device_busy"})")->state == VeyraState::DeviceBusy);
	CHECK(parseStatus(R"({"state":"idle"})")->state == VeyraState::Idle);
	CHECK(parseStatus(R"({"state":"starting"})")->state == VeyraState::Starting);
	CHECK(parseStatus(R"({"state":"stopping"})")->state == VeyraState::Stopping);
	CHECK(parseStatus(R"({"state":"what"})")->state == VeyraState::Unknown);
	// Wrong types and out-of-range numbers are dropped.
	s = parseStatus(R"({"state":"running","fps":1e300,"width":-5,"height":99999999,"errorCode":"Bad Code!","device":12})");
	CHECK(s && s->fps == 0 && s->width == 0 && s->height == 0 && s->errorCode.empty() && s->device.empty());
	CHECK(!parseStatus("nope"));
	CHECK(!parseStatus("[]"));
	s = parseStatus(R"({"statusText":")" + std::string(4000, 'y') + R"("})");
	CHECK(s && s->statusText.size() <= 512);
}

void devicesAndPresets()
{
	auto d = parseDevices(
		R"({"devices":[{"id":"usb#1","name":"Cam Link 4K","selected":true},{"id":"usb#2","name":"USB Video"},{"id":5},"x"],"stale":false,"refreshing":false})");
	CHECK(d && d->devices.size() == 2);
	CHECK(d->devices[0].id == "usb#1" && d->devices[0].name == "Cam Link 4K" && d->devices[0].selected);
	CHECK(d->devices[1].name == "USB Video" && !d->devices[1].selected);
	CHECK(!d->stale && !d->refreshing);
	d = parseDevices(R"({"devices":[],"stale":true,"refreshing":true})");
	CHECK(d && d->devices.empty() && d->stale && d->refreshing);
	std::string many = R"({"devices":[)";
	for (int i = 0; i < 500; ++i) {
		many += (i ? "," : "") + std::string(R"({"id":"d)") + std::to_string(i) + R"(","name":"n"})";
	}
	many += "]}";
	d = parseDevices(many);
	CHECK(d && d->devices.size() == 64);
	CHECK(!parseDevices("{"));

	auto p = parsePresets(R"({"presets":["Default","Shooter",7,null,""]})");
	CHECK(p && p->size() == 2 && (*p)[0] == "Default" && (*p)[1] == "Shooter");
	CHECK(!parsePresets("[]"));
	CHECK(parsePresets("{}")->empty());
}

void bodies()
{
	CHECK(startBody("", "") == "{}");
	CHECK(startBody("Cam \"Link\"", "") == R"({"device":"Cam \"Link\""})");
	CHECK(startBody("", "Default") == R"({"preset":"Default"})");
	CHECK(startBody("a", "b") == R"({"device":"a","preset":"b"})");
	CHECK(presetBody("x\\y") == R"({"name":"x\\y"})");
	// Invalid UTF-8 in a name never throws.
	CHECK(!startBody("\xff", "").empty());
}

void startOutcomes()
{
	CHECK(classifyStart(true, 202, R"({"state":"starting"})").outcome == StartOutcome::Accepted);
	CHECK(classifyStart(true, 200, R"({"state":"device_busy"})").outcome == StartOutcome::Accepted);
	// "starting" right after launch (the exe resumed by itself): the start is already under way.
	CHECK(classifyStart(true, 409, R"({"ok":false,"error":"starting","message":"x"})").outcome ==
	      StartOutcome::Accepted);
	const StartAnswer rm = classifyStart(true, 409, R"({"ok":false,"error":"runtime_missing","message":"Install Veyra to use this."})");
	CHECK(rm.outcome == StartOutcome::RuntimeMissing);
	const StartAnswer nf = classifyStart(true, 404, R"({"ok":false,"error":"preset_not_found","message":"No such preset."})");
	CHECK(nf.outcome == StartOutcome::Refused && nf.code == "preset_not_found" && nf.message == "No such preset.");
	CHECK(classifyStart(true, 409, R"({"ok":false,"error":"node_preset","message":"m"})").outcome == StartOutcome::Refused);
	CHECK(classifyStart(true, 503, R"({"ok":false,"error":"busy"})").outcome == StartOutcome::Retry);
	CHECK(classifyStart(false, 0, "").outcome == StartOutcome::Retry);
	CHECK(classifyStart(true, 401, "").outcome == StartOutcome::AuthFailed);
	CHECK(classifyStart(true, 403, "").outcome == StartOutcome::AuthFailed);
	// A broken body still classifies by status.
	CHECK(classifyStart(true, 409, "garbage").outcome == StartOutcome::Refused);
	CHECK(classifyStart(true, 200, "garbage").outcome == StartOutcome::Accepted);
}

void guard()
{
	GuardView g = parseGuard(
		R"({"facts":{"gpuVendor":"nvidia","gpuName":"NVIDIA GeForce RTX 5080","vramMB":16303},"findings":[{"id":"render_lag"},{"id":"vram_pressure"}]})");
	CHECK(g.haveFacts && g.vendor == GpuVendorId::Nvidia && g.gpuName == "NVIDIA GeForce RTX 5080");
	CHECK(g.atLimit);
	g = parseGuard(R"({"facts":null,"findings":[{"id":"gpu_saturated"}]})");
	CHECK(!g.haveFacts && g.atLimit);
	g = parseGuard(R"({"facts":{"gpuVendor":"amd","gpuName":"Radeon"},"findings":[{"id":"gpu_hot"}]})");
	CHECK(g.haveFacts && g.vendor == GpuVendorId::Amd && !g.atLimit);
	g = parseGuard(R"({"facts":{"gpuVendor":5},"findings":"x"})");
	CHECK(g.haveFacts && g.vendor == GpuVendorId::Unknown && !g.atLimit);
	g = parseGuard("");
	CHECK(!g.haveFacts && !g.atLimit);
}

void gating()
{
	InstallInfo none;
	GuardView rtx;
	rtx.haveFacts = true;
	rtx.vendor = GpuVendorId::Nvidia;
	rtx.gpuName = "NVIDIA GeForce RTX 5080";

	Gate g = gate(none, rtx);
	CHECK(!g.available && g.reason == kTextInstall && g.installLink);

	InstallInfo nv;
	nv.found = true;
	nv.nvidia = true;
	g = gate(nv, rtx);
	CHECK(g.available && g.reason.empty() && !g.installLink && !g.atLimit);

	// GTX: no NGX path.
	GuardView gtx = rtx;
	gtx.gpuName = "NVIDIA GeForce GTX 1080";
	g = gate(nv, gtx);
	CHECK(!g.available && g.reason == kTextUnsupportedGpu && !g.installLink);
	// RTX but the install has only FidelityFX.
	InstallInfo ffx;
	ffx.found = true;
	ffx.amd = true;
	CHECK(!gate(ffx, rtx).available);
	// AMD or Intel cards with FidelityFX or XeSS.
	GuardView amd;
	amd.haveFacts = true;
	amd.vendor = GpuVendorId::Amd;
	amd.gpuName = "AMD Radeon RX 7900 XTX";
	CHECK(gate(ffx, amd).available);
	InstallInfo xess;
	xess.found = true;
	xess.intel = true;
	CHECK(gate(xess, amd).available);
	GuardView arc = amd;
	arc.vendor = GpuVendorId::Intel;
	arc.gpuName = "Intel Arc A770";
	CHECK(gate(xess, arc).available);
	CHECK(gate(ffx, arc).available);
	CHECK(!gate(nv, arc).available); // NVIDIA runtimes only, on an Intel card
	CHECK(!gate(nv, amd).available);
	// Another vendor (a software adapter): no path.
	GuardView other = amd;
	other.vendor = GpuVendorId::Unknown;
	CHECK(!gate(ffx, other).available);
	// No facts yet: any family counts.
	GuardView unknown;
	CHECK(gate(ffx, unknown).available);
	InstallInfo empty;
	empty.found = true;
	g = gate(empty, unknown);
	CHECK(!g.available && g.reason == kTextUnsupportedGpu);
	// At the limit: available, with the warning.
	rtx.atLimit = true;
	g = gate(nv, rtx);
	CHECK(g.available && g.atLimit);
}

} // namespace

int main()
{
	settings();
	bridge();
	status();
	devicesAndPresets();
	bodies();
	startOutcomes();
	guard();
	gating();
	return CHECK_RESULT();
}
