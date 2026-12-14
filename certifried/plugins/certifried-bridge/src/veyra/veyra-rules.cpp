#include "veyra/veyra-rules.hpp"

#include "path-rules.hpp" // certifried/shared

#include <nlohmann/json.hpp>

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <cwctype>
#include <fstream>

namespace cf::veyra {

namespace fs = std::filesystem;

namespace {

// A small regular file's bytes, or nullopt when it is missing, unreadable, empty or larger than `limit`.
std::optional<std::string> readSmall(const fs::path &p, std::size_t limit)
{
	std::error_code ec;
	if (!fs::is_regular_file(p, ec)) {
		return std::nullopt;
	}
	const auto size = fs::file_size(p, ec);
	if (ec || size == 0 || size > limit) {
		return std::nullopt;
	}
	std::ifstream in(p, std::ios::binary);
	std::string data(static_cast<std::size_t>(size), '\0');
	if (!in.read(data.data(), static_cast<std::streamsize>(size))) {
		return std::nullopt;
	}
	return data;
}

bool isFile(const fs::path &p)
{
	std::error_code ec;
	return fs::is_regular_file(p, ec);
}

bool isDir(const fs::path &p)
{
	std::error_code ec;
	return fs::is_directory(p, ec);
}

bool reservedDeviceName(std::wstring_view part)
{
	std::wstring stem(part.substr(0, part.find(L'.')));
	while (!stem.empty() && stem.back() == L' ') {
		stem.pop_back();
	}
	for (auto &c : stem) {
		c = static_cast<wchar_t>(std::towupper(c));
	}
	if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL") {
		return true;
	}
	return stem.size() == 4 && (stem.rfind(L"COM", 0) == 0 || stem.rfind(L"LPT", 0) == 0) && stem[3] >= L'1' &&
	       stem[3] <= L'9';
}

fs::path withoutTrailingSeparators(fs::path p)
{
	while (!p.has_filename() && p.has_relative_path()) {
		p = p.parent_path();
	}
	return p;
}

bool sameName(const std::wstring &a, const wchar_t *b)
{
	return CompareStringOrdinal(a.c_str(), -1, b, -1, TRUE) == CSTR_EQUAL;
}

// Text from the child made safe to log and show: control characters and non-ASCII bytes become '?', at most `max`.
std::string safeAscii(std::string_view s, std::size_t max)
{
	std::string out;
	for (char c : s) {
		if (out.size() >= max) {
			break;
		}
		const auto u = static_cast<unsigned char>(c);
		out += (u < 0x20 || u >= 0x7F) ? '?' : c;
	}
	return out;
}

std::string hex(const unsigned char *bytes, std::size_t n)
{
	static const char digits[] = "0123456789abcdef";
	std::string out;
	out.reserve(n * 2);
	for (std::size_t i = 0; i < n; ++i) {
		out += digits[bytes[i] >> 4];
		out += digits[bytes[i] & 15];
	}
	return out;
}

} // namespace

bool validVersionName(std::string_view name)
{
	const std::size_t dash = name.find('-');
	std::string_view version = name.substr(0, dash);
	// X.Y.Z, each part 0..65535 without leading zeros.
	for (int i = 0; i < 3; ++i) {
		const std::size_t dot = version.find('.');
		if ((i < 2) != (dot != std::string_view::npos)) {
			return false;
		}
		const std::string_view part = version.substr(0, dot);
		if (part.empty() || part.size() > 5 || (part.size() > 1 && part.front() == '0')) {
			return false;
		}
		int v = 0;
		const auto r = std::from_chars(part.data(), part.data() + part.size(), v);
		if (r.ec != std::errc{} || r.ptr != part.data() + part.size() || v < 0 || v > 65535) {
			return false;
		}
		version.remove_prefix(part.size() + (dot != std::string_view::npos ? 1 : 0));
	}
	if (dash == std::string_view::npos) {
		return true;
	}
	const std::string_view suffix = name.substr(dash + 1);
	return suffix.size() == 12 &&
	       std::all_of(suffix.begin(), suffix.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::optional<std::string> parseCurrentVersion(std::string_view data)
{
	if (data.empty() || data.size() > 128 || data.back() != '\n') {
		return std::nullopt;
	}
	const std::size_t newline = data.find('\n');
	const std::string current(data.substr(0, newline));
	std::string_view previous = data.substr(newline + 1);
	if (previous.empty()) {
		return std::nullopt; // the second line must be there, even empty
	}
	previous.remove_suffix(1);
	if (!validVersionName(current) || (!previous.empty() && !validVersionName(previous)) || current == previous) {
		return std::nullopt;
	}
	return current;
}

std::string packageFlavor(std::string_view marker)
{
	if (marker == "VEYRA_PORTABLE_V1\nNVIDIA\n") {
		return "NVIDIA";
	}
	if (marker == "VEYRA_PORTABLE_V1\nAMD\n") {
		return "AMD";
	}
	return {};
}

bool validLocalFolder(const std::wstring &path)
{
	if (path.size() < 3 || path.size() > 1024) {
		return false;
	}
	const wchar_t drive = path[0];
	if (!((drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z')) || path[1] != L':' ||
	    (path[2] != L'\\' && path[2] != L'/')) {
		return false;
	}
	std::wstring_view rest = std::wstring_view(path).substr(3);
	bool named = false;
	while (!rest.empty()) {
		const auto end = rest.find_first_of(L"\\/");
		const auto part = rest.substr(0, end);
		rest = end == std::wstring_view::npos ? std::wstring_view{} : rest.substr(end + 1);
		if (part.empty()) {
			if (rest.empty()) {
				break; // one trailing separator
			}
			return false;
		}
		if (part == L"." || part == L".." || part.back() == L'.' || part.back() == L' ' || reservedDeviceName(part)) {
			return false;
		}
		for (const wchar_t c : part) {
			if (c < 0x20 || c == L':' || c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|') {
				return false;
			}
		}
		named = true;
	}
	return named;
}

std::optional<VeyraInstall> installAt(const fs::path &rootIn)
{
	try {
		const fs::path root = withoutTrailingSeparators(rootIn);
		if (!validLocalFolder(root.wstring())) {
			return std::nullopt;
		}
		const auto marker = readSmall(root / L"portable-package.txt", 128);
		const std::string flavor = marker ? packageFlavor(*marker) : std::string();
		if (flavor.empty()) {
			return std::nullopt;
		}
		const auto state = readSmall(root / L"current-version.txt", 128);
		const auto current = state ? parseCurrentVersion(*state) : std::nullopt;
		if (!current) {
			return std::nullopt;
		}
		VeyraInstall in;
		in.root = root;
		in.flavor = flavor;
		in.version = *current;
		in.versionDir = root / L"versions" / fs::path(std::wstring(current->begin(), current->end()));
		in.dataDir = root / L"runtime_local" / L"user-data-2.0.0";
		if (!isDir(in.versionDir) || !validLocalFolder(in.versionDir.wstring()) ||
		    !validLocalFolder(in.dataDir.wstring())) {
			return std::nullopt;
		}
		// As headless Veyra looks (RuntimePaths localRuntimeDirectory / localDataDirectory, findVendorRuntimes).
		const fs::path runtimeDir = isDir(in.versionDir / L"runtime") ? in.versionDir / L"runtime" / L"experimental"
									  : in.versionDir / L"runtime_local" / L"nvidia";
		if (isFile(runtimeDir.parent_path() / L"config" / L"ngx-local.json")) {
			for (const wchar_t *dll : {L"nvngx_vsr.dll", L"nvngx_dlss.dll", L"nvngx_dlssg.dll", L"nvngx_truehdr.dll",
						   L"nr-ampere\\nvngx_dlssnr.dll", L"nr-original\\nvngx_dlssnr.dll"}) {
				if (isFile(runtimeDir / dll)) {
					in.nvidia = true;
				}
			}
		}
		const fs::path local = in.versionDir / L"runtime_local";
		in.amd = isFile(local / L"amd" / L"fidelityfx" / L"amd_fidelityfx_loader_dx12.dll");
		in.intel = isFile(local / L"intel" / L"experimental" / L"libxess.dll") ||
			   isFile(local / L"intel" / L"experimental" / L"libxess_fg.dll");
		return in;
	} catch (...) {
		return std::nullopt;
	}
}

fs::path rootFromProgram(const fs::path &exe)
{
	try {
		if (exe.empty() || !exe.has_parent_path()) {
			return {};
		}
		const std::wstring name = exe.filename().wstring();
		if (sameName(name, L"Veyra.exe")) {
			return exe.parent_path();
		}
		if (sameName(name, L"veyra_qml_ui.exe")) {
			const fs::path version = exe.parent_path();
			const fs::path versions = version.parent_path();
			if (!sameName(versions.filename().wstring(), L"versions")) {
				return {};
			}
			const std::wstring v = version.filename().wstring();
			if (v.find_first_not_of(L"0123456789abcdef.-") != std::wstring::npos) {
				return {};
			}
			std::string ascii;
			for (wchar_t c : v) {
				ascii += static_cast<char>(c); // ASCII only (checked above)
			}
			if (!validVersionName(ascii)) {
				return {};
			}
			return versions.parent_path();
		}
		return {};
	} catch (...) {
		return {};
	}
}

fs::path programFromCommand(const std::wstring &command)
{
	std::size_t at = command.find_first_not_of(L" \t");
	if (at == std::wstring::npos) {
		return {};
	}
	if (command[at] == L'"') {
		const std::size_t end = command.find(L'"', at + 1);
		if (end == std::wstring::npos) {
			return {};
		}
		return fs::path(command.substr(at + 1, end - at - 1));
	}
	const std::size_t end = command.find_first_of(L" \t", at);
	return fs::path(command.substr(at, end == std::wstring::npos ? std::wstring::npos : end - at));
}

const std::vector<std::wstring> &uninstallKeyNames()
{
	static const std::vector<std::wstring> names = {L"Veyra.Win64.NVIDIA_is1", L"Veyra.Win64.AMD_is1"};
	return names;
}

std::wstring quoteArg(const std::wstring &arg)
{
	std::wstring out = L"\"";
	std::size_t backslashes = 0;
	for (wchar_t c : arg) {
		if (c == L'\\') {
			++backslashes;
			continue;
		}
		if (c == L'"') {
			out.append(backslashes * 2 + 1, L'\\');
		} else {
			out.append(backslashes, L'\\');
		}
		backslashes = 0;
		out += c;
	}
	out.append(backslashes * 2, L'\\');
	out += L'"';
	return out;
}

std::wstring headlessCommandLine(const HeadlessArgs &a)
{
	return quoteArg(a.exe.wstring()) + L" --session " + std::wstring(a.session.begin(), a.session.end()) +
	       L" --control-port 0 --data-dir " + quoteArg(a.dataDir.wstring()) + L" --runtime-root " +
	       quoteArg(a.runtimeRoot.wstring()) + L" --parent-pid " + std::to_wstring(a.parentPid);
}

std::string pathProblem(const fs::path &dataDir, const fs::path &runtimeRoot, const fs::path &appDir,
			const std::vector<fs::path> &refused)
{
	const std::wstring data = dataDir.wstring();
	const std::wstring root = withoutTrailingSeparators(runtimeRoot).wstring();
	if (!validLocalFolder(data)) {
		return "the Veyra profile folder is not a local folder";
	}
	if (!validLocalFolder(root)) {
		return "the Veyra version folder is not a local folder";
	}
	// Lexically and, where they exist, resolved (junctions, 8.3 names).
	const auto resolved = [](const std::wstring &p) {
		std::error_code ec;
		const fs::path c = fs::weakly_canonical(fs::path(p), ec);
		return ec ? p : c.wstring();
	};
	const auto inside = [&](const std::wstring &child, const std::wstring &parent) {
		return cf_paths::samePath(child, parent) || cf_paths::isUnderDir(child, parent) ||
		       cf_paths::isUnderDir(resolved(child), resolved(parent)) ||
		       cf_paths::samePath(resolved(child), resolved(parent));
	};
	if (inside(data, root)) {
		return "the Veyra profile folder is inside the Veyra version folder";
	}
	const std::wstring app = appDir.wstring();
	if (!app.empty() && (inside(data, app) || inside(root, app))) {
		return "a Veyra folder is inside CertiFried Studio's install folder";
	}
	for (const fs::path &r : refused) {
		const std::wstring dir = withoutTrailingSeparators(r).wstring();
		if (!dir.empty() && inside(root, dir)) {
			return "it is in a temporary, downloads or scene-collection folder";
		}
	}
	return {};
}

std::vector<wchar_t> childEnvironment(const wchar_t *block)
{
	std::vector<wchar_t> out;
	if (block) {
		for (const wchar_t *p = block; *p; p += wcslen(p) + 1) {
			const std::wstring entry(p);
			const std::wstring prefix = L"VEYRA_TEST_";
			if (entry.size() >= prefix.size() &&
			    CompareStringOrdinal(entry.c_str(), static_cast<int>(prefix.size()), prefix.c_str(),
						 static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL) {
				continue;
			}
			out.insert(out.end(), entry.begin(), entry.end());
			out.push_back(L'\0');
		}
	}
	if (out.empty()) {
		out.push_back(L'\0');
	}
	out.push_back(L'\0');
	return out;
}

ReadyLine parseReadyLine(std::string_view line)
{
	ReadyLine r;
	while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
		line.remove_suffix(1);
	}
	if (line.empty() || line.size() > 4096) {
		return r;
	}
	const nlohmann::json j = nlohmann::json::parse(line.begin(), line.end(), nullptr, false);
	if (!j.is_object()) {
		return r;
	}
	const auto ready = j.find("ready");
	if (ready == j.end() || !ready->is_boolean()) {
		return r;
	}
	if (ready->get<bool>()) {
		const auto port = j.find("port");
		if (port != j.end() && port->is_number_unsigned()) {
			const auto p = port->get<uint64_t>();
			if (p >= 1 && p <= 65535) {
				r.ok = true;
				r.port = static_cast<int>(p);
			}
		}
		return r;
	}
	const auto error = j.find("error");
	if (error != j.end() && error->is_string()) {
		r.error = safeAscii(error->get_ref<const std::string &>(), 200);
	}
	return r;
}

std::string sessionFromBytes(const unsigned char bytes[8])
{
	return hex(bytes, 8);
}

std::string tokenFromBytes(const unsigned char bytes[32])
{
	return hex(bytes, 32);
}

std::string hostJson(const HostView &v)
{
	nlohmann::json j;
	j["state"] = v.state;
	if (!v.text.empty()) {
		j["text"] = v.text;
	}
	j["install"] = {{"found", v.install.has_value()},
			{"nvidia", v.install && v.install->nvidia},
			{"amd", v.install && v.install->amd},
			{"intel", v.install && v.install->intel}};
	if (v.port > 0 && !v.session.empty() && !v.token.empty()) {
		j["port"] = v.port;
		j["session"] = v.session;
		j["token"] = v.token;
	}
	return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

} // namespace cf::veyra
