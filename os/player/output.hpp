#pragma once
// The sound chip itself, or a USB DAC, without anything between: no mixer, no change of the rate, no volume in software.
// The volume is a register of the chip, behind the point where the samples arrive.
#include <alsa/asoundlib.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

class Output {
public:
    Output() = default;
    ~Output() {
        forget();
    }
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;

    // A USB DAC that is connected: its number, or -1, the name that it gives itself, and the numbers of its maker and
    // model, as "1234:5678".
    struct Dac { int card = -1; std::string name, id; };
    static Dac dac() {
        for (int card = 0; card < 8; ++card) {
            const auto folder = "/proc/asound/card" + std::to_string(card);
            // Something with a microphone only has no such file.
            std::ifstream usb(folder + "/usbid");
            if (!usb || !std::ifstream(folder + "/pcm0p/info")) continue;
            std::string name, id;
            usb >> id;
            std::getline(std::ifstream(folder + "/stream0"), name);  // "Name at usb-..., high speed : USB Audio"
            if (const auto end = name.find(" at usb-"); end != name.npos) name.resize(end);
            return {card, name.empty() ? "USB" : name, id.empty() ? "unknown" : id};
        }
        return {};
    }
    // Looks for the chip, which some kernels bring a moment later, or for the USB DAC. False while there is none.
    bool find(bool external) {
        if (!name_.empty() && external == external_) return true;
        forget();
        external_ = external;
        const auto usb = dac();
        int first = external ? usb.card : -1;
        title_ = usb.name;
        for (int card = -1; !external && snd_card_next(&card) == 0 && card >= 0;) {
            char* name = nullptr;
            if (std::ifstream("/proc/asound/card" + std::to_string(card) + "/usbid") || snd_card_get_name(card, &name) < 0) continue;
            const std::string text = name;
            free(name);
            const bool own = text.find("es9018") != text.npos;
            // What a computer sends to this device comes in there. Nothing goes out.
            if ((first >= 0 && !own) || text.find("UAC2") != text.npos) continue;
            first = card;
            title_ = text;
            if (own) break;
        }
        if (first < 0) return false;
        const auto device = "hw:" + std::to_string(first);
        snd_pcm_t* pcm = nullptr;
        if (snd_pcm_open(&pcm, device.c_str(), SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) < 0) return false;
        snd_pcm_hw_params_t* all;
        snd_pcm_hw_params_alloca(&all);
        if (snd_pcm_hw_params_any(pcm, all) >= 0 && snd_pcm_hw_params_set_channels(pcm, all, 2) == 0)
            for (const int rate : {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 176400, 192000, 352800, 384000, 705600, 768000})
                if (snd_pcm_hw_params_test_rate(pcm, all, static_cast<unsigned>(rate), 0) == 0) rates_.push_back(rate);
        snd_pcm_close(pcm);
        if (rates_.empty()) return false;
        name_ = device;
        if (snd_ctl_open(&control_, device.c_str(), 0) < 0) control_ = nullptr;
        if (control_) external ? findVolume() : findRegister();
        std::printf("Sound: %s, %s, up to %d Hz, volume %s\n", name_.c_str(), external ? "USB DAC" : title_.c_str(), rates_.back(),
                    hasVolume() ? external ? "in the USB DAC" : "in the chip" : "in software");
        return true;
    }
    // It may be another one the next time.
    void forget() {
        close();
        if (control_) snd_ctl_close(control_);
        control_ = nullptr;
        name_.clear();
        rates_.clear();
        element_ = {};
    }
    const std::vector<int>& rates() const { return rates_; }
    // The rate to play a song of this one with: its own, or else a whole part of it.
    int rateFor(int rate) const { return rateFor(rates_, rate); }
    static int rateFor(const std::vector<int>& rates, int rate) {
        const auto known = [&](int r) { return std::find(rates.begin(), rates.end(), r) != rates.end(); };
        for (const int part : {1, 2, 4, 8}) if (rate % part == 0 && known(rate / part)) return rate / part;
        const int family = rate % 11025 == 0 ? 44100 : 48000;
        return rates.empty() || known(family) ? family : rates.back();
    }
    // After find(). Room is what waits in the chip, in milliseconds.
    bool open(int rate, int room = 160) {
        close();
        if (name_.empty() || snd_pcm_open(&pcm_, name_.c_str(), SND_PCM_STREAM_PLAYBACK, 0) < 0) { pcm_ = nullptr; return false; }
        snd_pcm_hw_params_t* hard;
        snd_pcm_hw_params_alloca(&hard);
        snd_pcm_uframes_t period = static_cast<snd_pcm_uframes_t>(rate * room / 4000), buffer = period * 4;
        bool good = snd_pcm_hw_params_any(pcm_, hard) >= 0 && snd_pcm_hw_params_set_rate_resample(pcm_, hard, 0) == 0 &&
                    snd_pcm_hw_params_set_access(pcm_, hard, SND_PCM_ACCESS_RW_INTERLEAVED) == 0 &&
                    snd_pcm_hw_params_set_channels(pcm_, hard, 2) == 0 && snd_pcm_hw_params_set_rate(pcm_, hard, static_cast<unsigned>(rate), 0) == 0;
        format_ = SND_PCM_FORMAT_UNKNOWN;
        // The widest one, for 16 and 24 bits go into it unchanged, with nothing but zeros behind them.
        for (const auto format : {SND_PCM_FORMAT_S32_LE, SND_PCM_FORMAT_S24_3LE, SND_PCM_FORMAT_S24_LE, SND_PCM_FORMAT_S16_LE})
            if (good && format_ == SND_PCM_FORMAT_UNKNOWN && snd_pcm_hw_params_set_format(pcm_, hard, format) == 0) format_ = format;
        good = good && format_ != SND_PCM_FORMAT_UNKNOWN &&
               snd_pcm_hw_params_set_buffer_size_near(pcm_, hard, &buffer) == 0 &&
               snd_pcm_hw_params_set_period_size_near(pcm_, hard, &period, nullptr) == 0 && snd_pcm_hw_params(pcm_, hard) == 0;
        snd_pcm_sw_params_t* soft;
        snd_pcm_sw_params_alloca(&soft);
        good = good && snd_pcm_sw_params_current(pcm_, soft) == 0 && snd_pcm_sw_params_set_start_threshold(pcm_, soft, buffer - period) == 0 &&
               snd_pcm_sw_params(pcm_, soft) == 0;
        if (!good) { close(); return false; }
        rate_ = rate;
        period_ = static_cast<int>(period);
        std::printf("Sound: opened with %d Hz, %s, %lu of %lu frames\n", rate, snd_pcm_format_name(format_), period, buffer);
        return true;
    }
    void close() {
        if (pcm_) snd_pcm_close(pcm_);
        pcm_ = nullptr;
        set_ = -1000000;  // Somebody else may use the chip now.
    }
    // Waits until everything was heard.
    void drain() {
        if (!pcm_) return;
        // A driver may stop a moment before the last samples are through. Then it is silence that is cut off.
        const std::vector<std::int32_t> silence(static_cast<std::size_t>(period_) * 4);
        if (write(silence.data(), period_ * 2) < 0) return;
        // A very short song has not started the chip yet.
        const auto state = snd_pcm_state(pcm_);
        if (state == SND_PCM_STATE_PREPARED && delay() > 0) snd_pcm_start(pcm_);
        if (state == SND_PCM_STATE_RUNNING || state == SND_PCM_STATE_PREPARED) snd_pcm_drain(pcm_);
    }
    bool isOpen() const { return pcm_ != nullptr; }
    int rate() const { return rate_; }
    int period() const { return period_; }
    int bits() const { return format_ == SND_PCM_FORMAT_S32_LE ? 32 : format_ == SND_PCM_FORMAT_S16_LE ? 16 : 24; }
    // How much is still to be heard.
    long delay() const {
        snd_pcm_sframes_t frames = 0;
        return pcm_ && snd_pcm_delay(pcm_, &frames) == 0 ? std::max(0L, static_cast<long>(frames)) : 0;
    }
    // Samples fill 32 bits from the top. Returns how often the chip had run empty, or -1 when it is gone.
    int write(const std::int32_t* samples, int frames) {
        int empty = 0;
        const void* data = samples;
        if (format_ == SND_PCM_FORMAT_S16_LE) {
            narrow_.resize(static_cast<std::size_t>(frames) * 2);
            for (std::size_t i = 0; i < narrow_.size(); ++i) narrow_[i] = static_cast<std::int16_t>(samples[i] >> 16);
            data = narrow_.data();
        } else if (format_ == SND_PCM_FORMAT_S24_LE) {
            shifted_.resize(static_cast<std::size_t>(frames) * 2);
            for (std::size_t i = 0; i < shifted_.size(); ++i) shifted_[i] = samples[i] >> 8;
            data = shifted_.data();
        } else if (format_ == SND_PCM_FORMAT_S24_3LE) {
            packed_.resize(static_cast<std::size_t>(frames) * 6);
            for (std::size_t i = 0; i < static_cast<std::size_t>(frames) * 2; ++i)
                for (std::size_t b = 0; b < 3; ++b) packed_[i * 3 + b] = static_cast<unsigned char>(static_cast<std::uint32_t>(samples[i]) >> (8 * b + 8));
            data = packed_.data();
        }
        for (int done = 0; done < frames;) {
            const auto* from = static_cast<const char*>(data) + snd_pcm_frames_to_bytes(pcm_, done);
            const auto wrote = snd_pcm_writei(pcm_, from, static_cast<snd_pcm_uframes_t>(frames - done));
            if (wrote >= 0) { done += static_cast<int>(wrote); continue; }
            if (++empty > 5 || snd_pcm_recover(pcm_, static_cast<int>(wrote), 1) < 0) return -1;
        }
        return empty;
    }
    // Without one of its own, the player has to change the samples.
    bool hasVolume() const { return element_.most > element_.least; }
    // Decibels below the full level. The least one is silence.
    bool volume(double decibels) {
        if (!hasVolume()) return false;
        long value = element_.most;
        if (element_.steps) value += std::lround(decibels * element_.steps);
        else if (snd_ctl_convert_from_dB(control_, elementId(), element_.top + std::lround(decibels * 100), &value, 0) < 0) return false;
        value = std::clamp(decibels <= -80 && !element_.steps ? element_.least : value, element_.least, element_.most);
        if (value == set_) return true;
        snd_ctl_elem_value_t* to;
        snd_ctl_elem_value_alloca(&to);
        snd_ctl_elem_value_set_id(to, elementId());
        for (unsigned i = 0; i < element_.sides; ++i) snd_ctl_elem_value_set_integer(to, i, value);
        const int error = snd_ctl_elem_write(control_, to);
        if (error < 0) { std::printf("Sound: volume: %s\n", snd_strerror(error)); return false; }
        set_ = value;
        return true;
    }

private:
    struct Id {
        Id() { snd_ctl_elem_id_malloc(&of); }
        ~Id() { snd_ctl_elem_id_free(of); }
        Id(const Id&) = delete;
        Id& operator=(const Id&) = delete;
        snd_ctl_elem_id_t* of = nullptr;
    };
    struct Element {
        long least = 0, most = 0, top = 0;  // Top is where nothing is taken away, in hundredths of a decibel.
        int steps = 0;                      // For each decibel, or 0 when the driver knows them.
        unsigned sides = 2;
    };
    snd_ctl_elem_id_t* elementId() const { return id_.of; }
    // The register of the chip, in steps of half a decibel.
    void findRegister() {
        snd_ctl_elem_info_t* info;
        snd_ctl_elem_info_alloca(&info);
        snd_ctl_elem_info_set_interface(info, SND_CTL_ELEM_IFACE_MIXER);
        snd_ctl_elem_info_set_name(info, "Digital Playback Volume");
        if (snd_ctl_elem_info(control_, info) != 0) return;
        snd_ctl_elem_info_get_id(info, id_.of);
        element_.most = snd_ctl_elem_info_get_max(info);
        element_.steps = 2;
    }
    // USB DACs name theirs as they like. Its driver has to know the decibels, or its steps would mean nothing.
    void findVolume() {
        snd_ctl_elem_list_t* list;
        snd_ctl_elem_list_alloca(&list);
        if (snd_ctl_elem_list(control_, list) < 0) return;
        const auto count = snd_ctl_elem_list_get_count(list);
        if (!count || snd_ctl_elem_list_alloc_space(list, count) < 0) return;
        if (snd_ctl_elem_list(control_, list) < 0) { snd_ctl_elem_list_free_space(list); return; }
        for (unsigned i = 0; i < snd_ctl_elem_list_get_used(list); ++i) {
            const std::string name = snd_ctl_elem_list_get_name(list, i);
            const auto ends = [&](const char* with) { const std::string w = with; return name.size() >= w.size() && name.compare(name.size() - w.size(), w.size(), w) == 0; };
            const bool on = ends("Playback Switch"), level = ends("Playback Volume");
            if (snd_ctl_elem_list_get_interface(list, i) != SND_CTL_ELEM_IFACE_MIXER || (!on && !level)) continue;
            Id id;
            snd_ctl_elem_list_get_id(list, i, id.of);
            snd_ctl_elem_info_t* info;
            snd_ctl_elem_info_alloca(&info);
            snd_ctl_elem_info_set_id(info, id.of);
            if (snd_ctl_elem_info(control_, info) < 0 || !snd_ctl_elem_info_is_writable(info)) continue;
            const auto type = snd_ctl_elem_info_get_type(info);
            const auto sides = snd_ctl_elem_info_get_count(info);
            if (on && type == SND_CTL_ELEM_TYPE_BOOLEAN) {  // It may have been silenced by somebody else.
                snd_ctl_elem_value_t* to;
                snd_ctl_elem_value_alloca(&to);
                snd_ctl_elem_value_set_id(to, id.of);
                for (unsigned side = 0; side < sides; ++side) snd_ctl_elem_value_set_boolean(to, side, 1);
                snd_ctl_elem_write(control_, to);
            }
            long least = 0, most = 0;
            if (!level || type != SND_CTL_ELEM_TYPE_INTEGER || hasVolume() || snd_ctl_get_dB_range(control_, id.of, &least, &most) < 0 ||
                least > -2000) continue;
            snd_ctl_elem_id_copy(id_.of, id.of);
            element_.least = snd_ctl_elem_info_get_min(info);
            element_.most = snd_ctl_elem_info_get_max(info);
            element_.top = std::min(0L, most);
            element_.sides = sides;
        }
        snd_ctl_elem_list_free_space(list);
    }

    std::string name_, title_;
    std::vector<int> rates_;
    snd_pcm_t* pcm_ = nullptr;
    snd_ctl_t* control_ = nullptr;
    snd_pcm_format_t format_ = SND_PCM_FORMAT_UNKNOWN;
    Id id_;
    Element element_;
    int rate_ = 0, period_ = 0;
    long set_ = -1000000;
    bool external_ = false;
    std::vector<std::int16_t> narrow_;
    std::vector<std::int32_t> shifted_;
    std::vector<unsigned char> packed_;
};
