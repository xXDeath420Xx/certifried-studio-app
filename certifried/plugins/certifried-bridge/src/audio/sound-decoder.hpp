#pragma once

// One sound, decoded to 48 kHz interleaved stereo float (Task 2.10), with the FFmpeg the app already ships: avformat,
// avcodec and swresample from the official package (bin/64bit avformat-62.dll, avcodec-62.dll, swresample-6.dll,
// avutil-60.dll, FFmpeg n8.1.2); the plugin links the import libraries of the same build in .deps.
//
// Two ways in:
//   - openMemory: the bytes of a sound from studio-engine's /sounds/ (sound-fetch.hpp), read through a custom
//     AVIOContext. Seekable, as the file:// sounds Electron Studio played were (an .m4a with its index at the end
//     plays).
//   - openRemote: an https:// address, streamed by FFmpeg's own https. The official FFmpeg build has the tls protocol
//     on Schannel (Windows' TLS: avformat-62.dll imports Secur32/Crypt32/ncrypt and lists https, tls). FFmpeg checks
//     no certificate by default, so tls_verify=1 is set: Schannel then checks the chain and the host name. Only
//     https, tls and tcp may be opened (a redirect to http:, file: or anything else is refused), and reads time out
//     after 15 s.
// In both, only audio containers are accepted (mp3, wav, ogg, mov/mp4/m4a, aac, flac, matroska/webm: Studio's own
// sound file types), so a file can never make FFmpeg open another address or file (a playlist, concat, ...).
//
// Bounds: an input below 8000 Hz or above 384000 Hz, or with more than 32 channels, is refused when it opens
// (unsupported_or_missing_file) and on every frame (decode_error); one decoded frame may make at most
// kMaxDecodeStepFrames of output (more: decode_error), and it is resampled in pieces of at most 1 s, so one step of next()
// adds at most that much to `out`.
//
// Mono comes out as the same signal on both channels (as Chromium plays it); anything with more channels is mixed down
// to stereo by swresample.
//
// Error reasons are today's sound.error codes (audio.js, from Chromium's MediaError):
//   unsupported_or_missing_file  the source could not be opened as audio: an HTTP error (404, 403, 5xx), not an audio
//                                file, no audio stream, no decoder
//   network_error                a remote source's connection failed (refused, timed out, TLS, broke off mid-sound)
//   decode_error                 the audio stopped decoding part way

#include <functional>
#include <string>
#include <vector>

struct AVFormatContext;
struct AVIOContext;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwrContext;

namespace cf {

// The most output (48 kHz frames, 5 s) one step of SoundDecoder::next may add.
constexpr long long kMaxDecodeStepFrames = 5LL * 48000;

class SoundDecoder {
public:
	// `interrupted` is polled by FFmpeg while it waits on the network (sound.stop, the app quitting).
	explicit SoundDecoder(std::function<bool()> interrupted);
	~SoundDecoder();
	SoundDecoder(const SoundDecoder &) = delete;
	SoundDecoder &operator=(const SoundDecoder &) = delete;

	// True when ready to decode; else `reason` is a sound.error reason ("" after an interruption).
	bool openMemory(std::vector<unsigned char> bytes, std::string &reason);
	bool openRemote(const std::string &url, std::string &reason);

	enum class Step {
		Audio,  // samples were appended
		End,    // the sound is over (the last samples may have been appended)
		Failed, // `reason` says why ("" when interrupted)
	};
	// Appends the next decoded samples (interleaved stereo float at 48 kHz) to `out`.
	Step next(std::vector<float> &out, std::string &reason);

private:
	bool open(const char *url, std::string &reason);
	std::string openReason(int err) const;
	bool convert(const AVFrame *frame, std::vector<float> &out);
	void flush(std::vector<float> &out);

	struct Memory {
		std::vector<unsigned char> data;
		long long pos = 0;
	};
	static int memoryRead(void *opaque, unsigned char *buf, int size);
	static long long memorySeek(void *opaque, long long offset, int whence);

	std::function<bool()> interrupted_;
	Memory memory_;
	bool remote_ = false;
	AVFormatContext *fmt_ = nullptr;
	AVIOContext *avio_ = nullptr;
	AVCodecContext *codec_ = nullptr;
	AVFrame *frame_ = nullptr;
	AVPacket *packet_ = nullptr;
	SwrContext *swr_ = nullptr;
	int stream_ = -1;
	// The input the resampler was made for (a stream may change it part way).
	int swrRate_ = 0, swrFormat_ = -1, swrChannels_ = 0;
	bool swrMono_ = false;
	bool draining_ = false;
	int badPackets_ = 0;
	std::vector<float> scratch_;
};

} // namespace cf
