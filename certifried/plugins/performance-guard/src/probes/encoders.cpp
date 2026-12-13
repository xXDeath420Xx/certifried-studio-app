#include "encoders.hpp"

#include "probe-rules.hpp"

#include <obs.h>

#include <map>
#include <string>
#include <vector>

namespace cf::guard {
namespace {

constexpr size_t kMaxEncoderTypes = 512; // far more than any OBS build registers

bool outputActiveProc(void *param, obs_output_t *output)
{
	if (obs_output_active(output)) {
		*static_cast<bool *>(param) = true;
		return false; // stop
	}
	return true;
}

bool testCreate(const std::string &id)
{
	obs_data_t *settings = obs_data_create();
	if (!settings) {
		return false;
	}
	obs_data_set_string(settings, "rate_control", "CBR");
	obs_data_set_int(settings, "bitrate", 2500);
	obs_encoder_t *enc = obs_video_encoder_create(id.c_str(), "certifried-guard-probe", settings, nullptr);
	obs_data_release(settings);
	if (!enc) {
		return false;
	}
	const char *codec = obs_encoder_get_codec(enc);
	const bool ok = codec && *codec;
	obs_encoder_release(enc); // the only reference: destroyed here
	return ok;
}

} // namespace

bool anyOutputActive()
{
	bool active = false;
	try {
		obs_enum_outputs(&outputActiveProc, &active);
	} catch (...) {
		return true; // unsure: behave as if live
	}
	return active;
}

EncoderProbe probeEncoders()
{
	EncoderProbe out;
	try {
		// Each guard encoder can come from several OBS ids (NVENC texture and system-memory variants); keep them in
		// registration order and try them until one creates.
		std::map<Encoder, std::vector<std::string>> candidates;
		const char *id = nullptr;
		for (size_t i = 0; i < kMaxEncoderTypes && obs_enum_encoder_types(i, &id); ++i) {
			if (!id) {
				continue;
			}
			const uint32_t caps = obs_get_encoder_caps(id);
			if (caps & (OBS_ENCODER_CAP_DEPRECATED | OBS_ENCODER_CAP_INTERNAL)) {
				continue;
			}
			if (obs_get_encoder_type(id) != OBS_ENCODER_VIDEO) {
				continue;
			}
			const char *codec = obs_get_encoder_codec(id);
			const auto enc = classifyEncoder(id, codec ? codec : "");
			if (enc) {
				candidates[*enc].emplace_back(id);
			}
		}

		out.skipped = anyOutputActive();
		for (const auto &[enc, ids] : candidates) {
			if (!isHardware(enc) || out.skipped) {
				out.encoders.insert(enc);
				continue;
			}
			++out.tested;
			bool created = false;
			for (const std::string &candidate : ids) {
				if (testCreate(candidate)) {
					created = true;
					break;
				}
			}
			if (created) {
				out.encoders.insert(enc);
			} else {
				++out.failed;
			}
		}
	} catch (...) {
		// Whatever was found so far stands; x264 is always there in a normal build.
	}
	return out;
}

} // namespace cf::guard
