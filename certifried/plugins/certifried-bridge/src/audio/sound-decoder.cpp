#include "audio/sound-decoder.hpp"

#include "audio/sound-rules.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace cf {

namespace {

constexpr int kRate = 48000;
constexpr int kAvioBuffer = 64 * 1024;
// Studio's sound file types (sound.js AUDIO_EXT): FFmpeg's demuxer names. "mov" is mov,mp4,m4a,3gp,3g2,mj2; "matroska"
// is matroska,webm; ogg carries vorbis and opus (.ogg, .oga, .opus).
constexpr const char *kFormats = "mp3,wav,ogg,mov,aac,flac,matroska";
// A few broken packets are skipped (as browsers do); this many in a row is a broken sound.
constexpr int kMaxBadPackets = 100;

int interruptCallback(void *opaque)
{
	const auto *f = static_cast<const std::function<bool()> *>(opaque);
	return (*f && (*f)()) ? 1 : 0;
}

} // namespace

// The sound's bytes from studio-engine, read by FFmpeg as a seekable file.
int SoundDecoder::memoryRead(void *opaque, uint8_t *buf, int size)
{
	auto *m = static_cast<Memory *>(opaque);
	const long long total = (long long)m->data.size();
	if (size <= 0 || m->pos >= total) {
		return AVERROR_EOF;
	}
	const int n = (int)std::min<long long>(size, total - m->pos);
	std::memcpy(buf, m->data.data() + m->pos, (std::size_t)n);
	m->pos += n;
	return n;
}

int64_t SoundDecoder::memorySeek(void *opaque, int64_t offset, int whence)
{
	auto *m = static_cast<Memory *>(opaque);
	const long long total = (long long)m->data.size();
	if (whence & AVSEEK_SIZE) {
		return total;
	}
	long long base = 0;
	switch (whence & ~AVSEEK_FORCE) {
	case SEEK_SET:
		base = 0;
		break;
	case SEEK_CUR:
		base = m->pos;
		break;
	case SEEK_END:
		base = total;
		break;
	default:
		return AVERROR(EINVAL);
	}
	const long long to = base + offset;
	if (to < 0 || to > total) {
		return AVERROR(EINVAL);
	}
	m->pos = to;
	return to;
}

SoundDecoder::SoundDecoder(std::function<bool()> interrupted) : interrupted_(std::move(interrupted)) {}

SoundDecoder::~SoundDecoder()
{
	swr_free(&swr_);
	av_packet_free(&packet_);
	av_frame_free(&frame_);
	avcodec_free_context(&codec_);
	avformat_close_input(&fmt_);
	if (avio_) {
		av_freep(&avio_->buffer);
		avio_context_free(&avio_);
	}
}

bool SoundDecoder::openMemory(std::vector<unsigned char> bytes, std::string &reason)
{
	memory_.data = std::move(bytes);
	memory_.pos = 0;
	auto *buffer = static_cast<unsigned char *>(av_malloc(kAvioBuffer));
	if (!buffer) {
		reason = kSoundPlayback;
		return false;
	}
	avio_ = avio_alloc_context(buffer, kAvioBuffer, 0, &memory_, memoryRead, nullptr, memorySeek);
	if (!avio_) {
		av_free(buffer);
		reason = kSoundPlayback;
		return false;
	}
	remote_ = false;
	return open("", reason);
}

bool SoundDecoder::openRemote(const std::string &url, std::string &reason)
{
	remote_ = true;
	return open(url.c_str(), reason);
}

std::string SoundDecoder::openReason(int err) const
{
	if (err == AVERROR_EXIT || (interrupted_ && interrupted_())) {
		return "";
	}
	switch (err) {
	case AVERROR_HTTP_BAD_REQUEST:
	case AVERROR_HTTP_UNAUTHORIZED:
	case AVERROR_HTTP_FORBIDDEN:
	case AVERROR_HTTP_NOT_FOUND:
	case AVERROR_HTTP_TOO_MANY_REQUESTS:
	case AVERROR_HTTP_OTHER_4XX:
	case AVERROR_HTTP_SERVER_ERROR:
	case AVERROR_INVALIDDATA:
	case AVERROR_DEMUXER_NOT_FOUND:
	case AVERROR_DECODER_NOT_FOUND:
	case AVERROR_STREAM_NOT_FOUND:
	case AVERROR_PROTOCOL_NOT_FOUND:
	case AVERROR_PATCHWELCOME:
	case AVERROR_EOF:
	case AVERROR(EINVAL): // also: a format or protocol not on the whitelist
	case AVERROR(ENOSYS):
		return kSoundMissing;
	default:
		return remote_ ? kSoundNetwork : kSoundMissing;
	}
}

bool SoundDecoder::open(const char *url, std::string &reason)
{
	reason.clear();
	fmt_ = avformat_alloc_context();
	frame_ = av_frame_alloc();
	packet_ = av_packet_alloc();
	if (!fmt_ || !frame_ || !packet_) {
		reason = kSoundPlayback;
		return false;
	}
	fmt_->interrupt_callback.callback = interruptCallback;
	fmt_->interrupt_callback.opaque = &interrupted_;
	if (avio_) {
		fmt_->pb = avio_;
		fmt_->flags |= AVFMT_FLAG_CUSTOM_IO;
	}
	AVDictionary *opts = nullptr;
	av_dict_set(&opts, "format_whitelist", kFormats, 0);
	if (remote_) {
		av_dict_set(&opts, "protocol_whitelist", "https,tls,tcp", 0);
		av_dict_set(&opts, "tls_verify", "1", 0);
		av_dict_set(&opts, "rw_timeout", "15000000", 0);
		av_dict_set(&opts, "reconnect", "0", 0);
	} else {
		// Nothing may be opened by name from a sound's bytes.
		av_dict_set(&opts, "protocol_whitelist", "none", 0);
	}
	int err = avformat_open_input(&fmt_, url, nullptr, &opts); // frees fmt_ on failure
	av_dict_free(&opts);
	if (err < 0) {
		reason = openReason(err);
		return false;
	}
	err = avformat_find_stream_info(fmt_, nullptr);
	if (err < 0) {
		reason = openReason(err);
		return false;
	}
	const AVCodec *codec = nullptr;
	stream_ = av_find_best_stream(fmt_, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
	if (stream_ < 0 || !codec) {
		reason = kSoundMissing;
		return false;
	}
	for (unsigned i = 0; i < fmt_->nb_streams; ++i) {
		if ((int)i != stream_) {
			fmt_->streams[i]->discard = AVDISCARD_ALL; // cover art and the like
		}
	}
	const AVCodecParameters *par = fmt_->streams[stream_]->codecpar;
	if (!soundInputOk(par->sample_rate, par->ch_layout.nb_channels, true)) {
		reason = kSoundMissing; // e.g. a WAV header saying 1 Hz or 64 channels
		return false;
	}
	codec_ = avcodec_alloc_context3(codec);
	if (!codec_ || avcodec_parameters_to_context(codec_, fmt_->streams[stream_]->codecpar) < 0) {
		reason = kSoundMissing;
		return false;
	}
	codec_->pkt_timebase = fmt_->streams[stream_]->time_base;
	if (avcodec_open2(codec_, codec, nullptr) < 0 ||
	    !soundInputOk(codec_->sample_rate, codec_->ch_layout.nb_channels, true)) {
		reason = kSoundMissing;
		return false;
	}
	return true;
}

bool SoundDecoder::convert(const AVFrame *frame, std::vector<float> &out)
{
	const int inChannels = frame->ch_layout.nb_channels;
	if (!soundInputOk(frame->sample_rate, inChannels, false) || frame->nb_samples < 0 ||
	    projectedOutFrames(frame->nb_samples, frame->sample_rate, kRate) > kMaxDecodeStepFrames) {
		return false;
	}
	AVChannelLayout in{};
	if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
		av_channel_layout_default(&in, inChannels);
	} else if (av_channel_layout_copy(&in, &frame->ch_layout) < 0) {
		return false;
	}
	if (!swr_ || frame->sample_rate != swrRate_ || frame->format != swrFormat_ || in.nb_channels != swrChannels_) {
		flush(out); // whatever the old resampler still holds
		swr_free(&swr_);
		swrMono_ = in.nb_channels == 1;
		AVChannelLayout outLayout{};
		av_channel_layout_default(&outLayout, swrMono_ ? 1 : 2);
		if (swr_alloc_set_opts2(&swr_, &outLayout, AV_SAMPLE_FMT_FLT, kRate, &in, (AVSampleFormat)frame->format,
					frame->sample_rate, 0, nullptr) < 0 ||
		    swr_init(swr_) < 0) {
			swr_free(&swr_);
			av_channel_layout_uninit(&in);
			return false;
		}
		swrRate_ = frame->sample_rate;
		swrFormat_ = frame->format;
		swrChannels_ = in.nb_channels;
	}
	av_channel_layout_uninit(&in);

	// In pieces of at most 1 s of input (so at most about 1 s of output each).
	const AVSampleFormat format = (AVSampleFormat)frame->format;
	const bool planar = av_sample_fmt_is_planar(format) != 0;
	const int bytes = av_get_bytes_per_sample(format);
	if (bytes <= 0 || !frame->extended_data) {
		return false;
	}
	const int planes = planar ? inChannels : 1;
	const int stride = planar ? bytes : bytes * inChannels; // bytes per input frame within a plane
	const int channels = swrMono_ ? 1 : 2;
	const uint8_t *in_[kMaxInputChannels];
	for (int done = 0; done < frame->nb_samples;) {
		const int n = std::min(frame->nb_samples - done, frame->sample_rate);
		for (int p = 0; p < planes; ++p) {
			in_[p] = frame->extended_data[p] + (std::ptrdiff_t)done * stride;
		}
		const int room = swr_get_out_samples(swr_, n);
		if (room < 0) {
			return false;
		}
		scratch_.resize((std::size_t)room * channels + channels);
		uint8_t *dst = reinterpret_cast<uint8_t *>(scratch_.data());
		const int got = swr_convert(swr_, &dst, room, in_, n);
		if (got < 0) {
			return false;
		}
		if (swrMono_) {
			for (int i = 0; i < got; ++i) {
				out.push_back(scratch_[(std::size_t)i]);
				out.push_back(scratch_[(std::size_t)i]);
			}
		} else {
			out.insert(out.end(), scratch_.begin(), scratch_.begin() + (std::ptrdiff_t)got * 2);
		}
		done += n;
	}
	return true;
}

void SoundDecoder::flush(std::vector<float> &out)
{
	if (!swr_) {
		return;
	}
	const int channels = swrMono_ ? 1 : 2;
	for (int guard = 0; guard < 64; ++guard) {
		const int room = std::max(256, swr_get_out_samples(swr_, 0));
		scratch_.resize((std::size_t)room * channels);
		uint8_t *dst = reinterpret_cast<uint8_t *>(scratch_.data());
		const int n = swr_convert(swr_, &dst, room, nullptr, 0);
		if (n <= 0) {
			return;
		}
		for (int i = 0; i < n; ++i) {
			if (swrMono_) {
				out.push_back(scratch_[(std::size_t)i]);
				out.push_back(scratch_[(std::size_t)i]);
			} else {
				out.push_back(scratch_[(std::size_t)i * 2]);
				out.push_back(scratch_[(std::size_t)i * 2 + 1]);
			}
		}
	}
}

SoundDecoder::Step SoundDecoder::next(std::vector<float> &out, std::string &reason)
{
	reason.clear();
	if (!codec_) {
		reason = kSoundPlayback;
		return Step::Failed;
	}
	for (;;) {
		if (interrupted_ && interrupted_()) {
			return Step::Failed;
		}
		int ret = avcodec_receive_frame(codec_, frame_);
		if (ret == 0) {
			const bool ok = convert(frame_, out);
			av_frame_unref(frame_);
			if (!ok) {
				reason = kSoundDecode;
				return Step::Failed;
			}
			return Step::Audio;
		}
		if (ret == AVERROR_EOF) {
			flush(out);
			return Step::End;
		}
		if (ret != AVERROR(EAGAIN)) {
			reason = kSoundDecode;
			return Step::Failed;
		}
		if (draining_) {
			// The decoder wants more after the end was sent: nothing more will come.
			flush(out);
			return Step::End;
		}
		ret = av_read_frame(fmt_, packet_);
		if (ret == AVERROR_EOF || (ret < 0 && fmt_->pb && avio_feof(fmt_->pb) && !remote_)) {
			draining_ = true;
			avcodec_send_packet(codec_, nullptr);
			continue;
		}
		if (ret < 0) {
			if (ret == AVERROR_EXIT || (interrupted_ && interrupted_())) {
				return Step::Failed;
			}
			reason = remote_ && ret != AVERROR_INVALIDDATA ? kSoundNetwork : kSoundDecode;
			return Step::Failed;
		}
		if (packet_->stream_index != stream_) {
			av_packet_unref(packet_);
			continue;
		}
		ret = avcodec_send_packet(codec_, packet_);
		av_packet_unref(packet_);
		if (ret == AVERROR_INVALIDDATA) {
			if (++badPackets_ > kMaxBadPackets) {
				reason = kSoundDecode;
				return Step::Failed;
			}
			continue;
		}
		if (ret < 0 && ret != AVERROR(EAGAIN)) {
			reason = kSoundDecode;
			return Step::Failed;
		}
		badPackets_ = 0;
	}
}

} // namespace cf
