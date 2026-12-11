#include "engine/engine-config.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>

namespace cf {

using nlohmann::json;

ObsConnection obsFromWebsocketConfig(std::string_view jsonText)
{
	ObsConnection c;
	const json j = json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
	if (!j.is_object()) {
		return c;
	}
	const auto port = j.find("server_port");
	if (port != j.end() && port->is_number_integer()) {
		const auto p = port->get<long long>();
		if (p > 0 && p < 65536) {
			c.port = static_cast<int>(p);
		}
	}
	const auto pw = j.find("server_password");
	if (pw != j.end() && pw->is_string()) {
		c.password = pw->get<std::string>();
	}
	return c;
}

std::string handshakeLine(const Handshake &h)
{
	json obs{{"port", h.obs.port > 0 ? json(h.obs.port) : json()}, {"password", h.obs.password}};
	json j{{"v", 1},
	       {"userData", h.userData},
	       {"resourcesPath", h.resourcesPath},
	       {"appVersion", h.appVersion},
	       {"hostExe", h.hostExe},
	       {"obs", obs},
	       {"token", h.token},
	       {"httpPort", 0}};
	// dump() escapes control characters, so the line has no '\n' of its own.
	return j.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
}

bool tokenShapeOk(std::string_view token)
{
	if (token.size() < 16 || token.size() > 256) {
		return false;
	}
	for (char c : token) {
		const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
				c == '_' || c == '-';
		if (!ok) {
			return false;
		}
	}
	return true;
}

std::string toHex(const unsigned char *bytes, std::size_t size)
{
	static const char digits[] = "0123456789abcdef";
	std::string out;
	out.reserve(size * 2);
	for (std::size_t i = 0; i < size; ++i) {
		out.push_back(digits[bytes[i] >> 4]);
		out.push_back(digits[bytes[i] & 0x0f]);
	}
	return out;
}

bool mentionsSecret(std::string_view text, const std::vector<std::string> &secrets)
{
	for (const auto &s : secrets) {
		if (!s.empty() && text.find(s) != std::string_view::npos) {
			return true;
		}
	}
	return false;
}

std::string engineLogFileName(int year, int month, int day)
{
	char name[64];
	std::snprintf(name, sizeof(name), "studio-engine-%04d-%02d-%02d.log", year, month, day);
	return name;
}

void LineSplitter::push(const char *data, std::size_t size, const Sink &sink)
{
	for (std::size_t i = 0; i < size; ++i) {
		const char c = data[i];
		if (c == '\n') {
			if (skipping_) {
				skipping_ = false;
			} else {
				if (!line_.empty() && line_.back() == '\r') {
					line_.pop_back();
				}
				sink(line_, false);
			}
			line_.clear();
			continue;
		}
		if (skipping_) {
			continue;
		}
		line_.push_back(c);
		// maxLine counts the text without its line ending; one extra byte allows a trailing '\r'.
		if (line_.size() > maxLine_ + 1 || (line_.size() == maxLine_ + 1 && c != '\r')) {
			line_.clear();
			skipping_ = true;
			sink(std::string_view(), true);
		}
	}
}

void LineSplitter::finish(const Sink &sink)
{
	if (!skipping_ && !line_.empty()) {
		if (line_.back() == '\r') {
			line_.pop_back();
		}
		sink(line_, false);
	}
	line_.clear();
	skipping_ = false;
}

} // namespace cf
