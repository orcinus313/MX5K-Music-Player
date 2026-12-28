#include "source.hpp"
#include "encoding.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}
#include <strings.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <initializer_list>

namespace {
struct CloseFormat { void operator()(AVFormatContext* p) const { avformat_close_input(&p); } };
struct FreeCodec { void operator()(AVCodecContext* p) const { avcodec_free_context(&p); } };
struct FreeResampler { void operator()(SwrContext* p) const { swr_free(&p); } };
struct FreeFrame { void operator()(AVFrame* p) const { av_frame_free(&p); } };
struct FreePacket { void operator()(AVPacket* p) const { av_packet_free(&p); } };
using Format = std::unique_ptr<AVFormatContext, CloseFormat>;

Format openFile(const std::string& path, int& stream) {
    av_log_set_level(AV_LOG_FATAL);  // A damaged song would fill the log.
    AVFormatContext* raw = nullptr;
    if (avformat_open_input(&raw, path.c_str(), nullptr, nullptr) < 0) return {};
    Format format(raw);
    const auto find = [&] { stream = av_find_best_stream(raw, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0); };
    find();
    // Most files tell all in their header. Only for the others the sound itself is looked at.
    if (stream < 0 || !raw->streams[stream]->codecpar->sample_rate || !raw->streams[stream]->codecpar->ch_layout.nb_channels ||
        (raw->duration <= 0 && raw->streams[stream]->duration <= 0)) {
        if (avformat_find_stream_info(raw, nullptr) < 0) return {};
        find();
    }
    return stream < 0 ? Format() : std::move(format);
}
std::string comment(const Tags& tags, std::initializer_list<const char*> names) {
    for (const char* name : names)
        for (const auto& [key, value] : tags.comments)
            if (strcasecmp(key.c_str(), name) == 0 && !value.empty()) return value;
    return {};
}
unsigned number(const std::string& text) { return static_cast<unsigned>(std::strtoul(text.c_str(), nullptr, 10)); }

Tags describe(const AVFormatContext* format, int stream) {
    Tags tags;
    const auto* audio = format->streams[stream];
    for (const auto* list : {format->metadata, audio->metadata})
        for (const AVDictionaryEntry* item = nullptr; (item = av_dict_iterate(list, item));)
            tags.comments.emplace_back(item->key, readable(item->value));
    tags.title = comment(tags, {"title"});
    tags.artist = comment(tags, {"artist"});
    tags.album = comment(tags, {"album"});
    tags.albumArtist = comment(tags, {"album_artist", "albumartist", "album artist"});
    tags.genre = comment(tags, {"genre"});
    tags.date = comment(tags, {"date", "year", "TDRC", "TYER"});
    tags.releaseId = comment(tags, {"MUSICBRAINZ_ALBUMID", "MusicBrainz Album Id"});
    tags.trackId = comment(tags, {"MUSICBRAINZ_RELEASETRACKID", "MusicBrainz Release Track Id",
                                  "MUSICBRAINZ_TRACKID", "MusicBrainz Track Id"});
    tags.disc = number(comment(tags, {"disc", "discnumber"}));
    tags.number = number(comment(tags, {"track", "tracknumber"}));

    const auto* sound = audio->codecpar;
    tags.rate = static_cast<unsigned>(std::max(0, sound->sample_rate));
    if (audio->duration > 0) tags.ms = static_cast<unsigned>(av_rescale_q(audio->duration, audio->time_base, {1, 1000}));
    else if (format->duration > 0) tags.ms = static_cast<unsigned>(format->duration / (AV_TIME_BASE / 1000));
    tags.codec = avcodec_get_name(sound->codec_id);
    if (tags.codec.rfind("pcm_", 0) == 0) tags.codec = "PCM";
    else if (tags.codec.rfind("mp3", 0) == 0) tags.codec = "MP3";
    else for (char& c : tags.codec) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (tags.codec == "FLAC" || tags.codec == "ALAC" || tags.codec == "PCM" || tags.codec == "APE") {
        const int bits = sound->bits_per_raw_sample ? sound->bits_per_raw_sample : sound->bits_per_coded_sample;
        tags.bits = static_cast<unsigned>(std::max(0, bits));
    }
    return tags;
}
}

bool isMusicFile(const std::string& name) {
    static const std::array<const char*, 13> known{".flac", ".mp3", ".m4a", ".aac", ".ogg", ".oga", ".opus", ".wav",
                                                   ".aif", ".aiff", ".ape", ".caf", ".w64"};
    const auto dot = name.rfind('.');
    // Computers of Apple put files whose names begin with "._" beside the songs.
    return dot != std::string::npos && name[0] != '.' &&
           std::any_of(known.begin(), known.end(), [&](const char* end) { return strcasecmp(name.c_str() + dot, end) == 0; });
}

GainTags gainTags(const Tags& tags) {
    const auto level = [&](std::initializer_list<const char*> plain, const char* r128) {
        const auto text = comment(tags, plain), other = comment(tags, {r128});
        const auto& from = text.empty() ? other : text;
        char* end = nullptr;
        const double value = std::strtod(from.c_str(), &end);
        if (end == from.c_str() || !std::isfinite(value)) return static_cast<double>(NAN);
        // R128 values are 1/256 dB, and 5 dB below the level of ReplayGain.
        return text.empty() ? value / 256 + 5 : value;
    };
    const auto peak = [&](const char* name) {
        const double value = std::strtod(comment(tags, {name}).c_str(), nullptr);
        return std::isfinite(value) && value > 0 ? value : 0;
    };
    // JRiver leaves out the first one when there is nothing to change, but not its own.
    return {level({"replaygain_track_gain", "Volume Level (ReplayGain)"}, "R128_TRACK_GAIN"), peak("replaygain_track_peak"),
            level({"replaygain_album_gain"}, "R128_ALBUM_GAIN"), peak("replaygain_album_peak")};
}
double gainFactor(const Tags& tags, GainMode mode, double albumGain) {
    if (mode == GainMode::Off) return 1;
    const auto has = gainTags(tags);
    const auto factor = [](double level) { return std::pow(10, std::clamp(level, -51.0, 24.0) / 20); };
    if (mode == GainMode::Album && std::isnan(has.album) && !std::isnan(albumGain)) return factor(albumGain);
    const bool album = mode == GainMode::Album ? !std::isnan(has.album) : std::isnan(has.track);
    const double level = album ? has.album : has.track, peak = album ? has.albumPeak : has.trackPeak;
    if (std::isnan(level)) return 1;
    return peak > 0 ? std::min(factor(level), std::max(1 / peak, std::min(1.0, factor(level)))) : factor(level);
}

bool readTags(const std::string& path, Tags& tags) {
    int stream = -1;
    const auto format = openFile(path, stream);
    if (!format) return false;
    tags = describe(format.get(), stream);
    return true;
}

std::vector<unsigned char> readPicture(const std::string& path) {
    AVFormatContext* raw = nullptr;
    if (avformat_open_input(&raw, path.c_str(), nullptr, nullptr) < 0) return {};
    const Format format(raw);
    for (unsigned i = 0; i < raw->nb_streams; ++i) {
        const auto* stream = raw->streams[i];
        if ((stream->disposition & AV_DISPOSITION_ATTACHED_PIC) && stream->attached_pic.size > 0)
            return {stream->attached_pic.data, stream->attached_pic.data + stream->attached_pic.size};
    }
    return {};
}

struct Source::Parts {
    Format format;
    std::unique_ptr<AVCodecContext, FreeCodec> codec;
    std::unique_ptr<SwrContext, FreeResampler> resampler;
    std::unique_ptr<AVFrame, FreeFrame> frame{av_frame_alloc()};
    std::unique_ptr<AVPacket, FreePacket> packet{av_packet_alloc()};
    int stream = -1, inRate = 0, inFormat = -1, inChannels = 0;
};

// One channel goes to both sides as it is, and not 3 dB lower. out has room for both already.
void Source::twoSided(std::vector<std::int32_t>& out, std::size_t before, int made) const {
    const auto frames = static_cast<std::size_t>(std::max(0, made));
    if (parts_->inChannels == 1)
        for (std::size_t i = frames; i-- > 0;) out[before + i * 2] = out[before + i * 2 + 1] = out[before + i];
    out.resize(before + frames * 2);
}
Source::Source() : parts_(std::make_unique<Parts>()) {}
Source::~Source() = default;

bool Source::open(const std::string& path, std::function<int(int)> rateFor, unsigned startMs) {
    auto& p = *parts_;
    p.format = openFile(path, p.stream);
    if (!p.format) return false;
    tags_ = describe(p.format.get(), p.stream);
    auto* stream = p.format->streams[p.stream];
    // Covers would only be read over and over.
    for (unsigned i = 0; i < p.format->nb_streams; ++i)
        if (static_cast<int>(i) != p.stream) p.format->streams[i]->discard = AVDISCARD_ALL;
    const auto* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    p.codec.reset(decoder ? avcodec_alloc_context3(decoder) : nullptr);
    if (!p.codec || avcodec_parameters_to_context(p.codec.get(), stream->codecpar) < 0) return false;
    p.codec->pkt_timebase = stream->time_base;  // With it the silence that encoders add is cut off.
    if (avcodec_open2(p.codec.get(), decoder, nullptr) < 0) return false;
    rateFor_ = std::move(rateFor);
    rate_ = 0;
    skipTo_ = 0;
    if (startMs) {
        const auto first = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
        const auto to = first + av_rescale_q(startMs, {1, 1000}, stream->time_base);
        if (av_seek_frame(p.format.get(), p.stream, to, AVSEEK_FLAG_BACKWARD) >= 0) skipTo_ = startMs / 1000.0;
    }
    const auto result = decode(first_);
    if (!rate_) rate_ = rateFor_(static_cast<int>(tags_.rate));  // A jump to the very end.
    return result != Result::Error && rate_ > 0;
}
Source::Result Source::read(std::vector<std::int32_t>& out) {
    if (first_.empty()) return decode(out);
    out.insert(out.end(), first_.begin(), first_.end());
    first_.clear();
    return Result::Sound;
}

// Whatever is in the frame goes through the converter, which is made anew when the format changes. With the
// same rate and one or two channels of whole numbers it only moves the samples to the top of 32 bits.
void Source::convert(std::vector<std::int32_t>& out) {
    auto& p = *parts_;
    const auto* frame = p.frame.get();
    if (!rate_) rate_ = rateFor_(frame->sample_rate);
    if (!p.resampler || p.inRate != frame->sample_rate || p.inFormat != frame->format || p.inChannels != frame->ch_layout.nb_channels) {
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO, mono = AV_CHANNEL_LAYOUT_MONO, in{};
        const int channels = frame->ch_layout.nb_channels;
        // Two channels are left and right, whatever a file calls them.
        if (channels <= 2) av_channel_layout_copy(&in, channels == 1 ? &mono : &stereo);
        else if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&in, channels);
        else av_channel_layout_copy(&in, &frame->ch_layout);
        SwrContext* made = nullptr;
        swr_alloc_set_opts2(&made, channels == 1 ? &mono : &stereo, AV_SAMPLE_FMT_S32, rate_, &in, static_cast<AVSampleFormat>(frame->format),
                            frame->sample_rate, 0, nullptr);
        av_channel_layout_uninit(&in);
        p.resampler.reset(made);
        if (made) {
            // More than two channels are mixed so that they cannot clip.
            av_opt_set_double(made, "rematrix_maxval", 1, 0);
            av_opt_set_int(made, "filter_size", 64, 0);
            av_opt_set_double(made, "cutoff", 0.97, 0);
            if (swr_init(made) < 0) p.resampler.reset();
        }
        if (!p.resampler) return;
        p.inRate = frame->sample_rate;
        p.inFormat = frame->format;
        p.inChannels = channels;
        const auto kind = av_get_packed_sample_fmt(static_cast<AVSampleFormat>(frame->format));
        const bool whole = kind == AV_SAMPLE_FMT_U8 || kind == AV_SAMPLE_FMT_S16 || kind == AV_SAMPLE_FMT_S32;
        exact_ = whole && tags_.bits > 0 && channels <= 2 && frame->sample_rate == rate_;
    }
    const int room = swr_get_out_samples(p.resampler.get(), frame->nb_samples);
    if (room <= 0) return;
    const auto before = out.size();
    out.resize(before + static_cast<std::size_t>(room) * 2);
    auto* to = reinterpret_cast<std::uint8_t*>(out.data() + before);
    const int made = swr_convert(p.resampler.get(), &to, room, const_cast<const std::uint8_t**>(frame->extended_data), frame->nb_samples);
    twoSided(out, before, made);

    if (skipTo_ <= 0) return;
    const auto* stream = p.format->streams[p.stream];
    if (frame->best_effort_timestamp == AV_NOPTS_VALUE) { skipTo_ = 0; return; }
    const auto first = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
    const double at = static_cast<double>(frame->best_effort_timestamp - first) * av_q2d(stream->time_base);
    const auto late = static_cast<long long>((skipTo_ - at) * rate_);
    const auto made2 = static_cast<long long>((out.size() - before) / 2);
    const auto cut = std::clamp(late, 0LL, made2);
    out.erase(out.begin() + static_cast<long>(before), out.begin() + static_cast<long>(before) + cut * 2);
    if (cut < made2) skipTo_ = 0;
}

Source::Result Source::decode(std::vector<std::int32_t>& out) {
    auto& p = *parts_;
    for (;;) {
        const int got = avcodec_receive_frame(p.codec.get(), p.frame.get());
        if (got >= 0) {
            errors_ = 0;
            const auto before = out.size();
            convert(out);
            av_frame_unref(p.frame.get());
            if (out.size() > before) return Result::Sound;
            continue;
        }
        if (got == AVERROR_EOF || draining_) {
            if (flushed_ || !p.resampler) return Result::End;
            flushed_ = true;
            // The resampler still holds the last moment.
            const int room = swr_get_out_samples(p.resampler.get(), 0);
            if (room <= 0) return Result::End;
            const auto before = out.size();
            out.resize(before + static_cast<std::size_t>(room) * 2);
            auto* to = reinterpret_cast<std::uint8_t*>(out.data() + before);
            const int made = swr_convert(p.resampler.get(), &to, room, nullptr, 0);
            twoSided(out, before, made);
            return made > 0 ? Result::Sound : Result::End;
        }
        if (got != AVERROR(EAGAIN) && ++errors_ > 200) return Result::Error;
        const int next = av_read_frame(p.format.get(), p.packet.get());
        if (next == AVERROR_EOF || (next < 0 && ++errors_ > 20)) {
            // A card that was pulled out is an error, not the end of the song.
            if (next != AVERROR_EOF || (p.format->pb && p.format->pb->error < 0)) return Result::Error;
            avcodec_send_packet(p.codec.get(), nullptr);
            draining_ = true;
            continue;
        }
        if (next < 0) continue;
        // A damaged piece is left out.
        if (p.packet->stream_index == p.stream && avcodec_send_packet(p.codec.get(), p.packet.get()) < 0 && ++errors_ > 200) {
            av_packet_unref(p.packet.get());
            return Result::Error;
        }
        av_packet_unref(p.packet.get());
    }
}
