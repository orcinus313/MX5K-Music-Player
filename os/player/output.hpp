#pragma once
// The sound chip itself, without anything between: no mixer, no change of the rate, no volume in software.
// The volume is a register of the chip, behind the point where the samples arrive.
#include <alsa/asoundlib.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

class Output {
public:
    Output() = default;
    ~Output() {
        close();
        if (control_) snd_ctl_close(control_);
    }
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;

    // Looks for the chip, which some kernels bring a moment later. False while there is none.
    bool find() {
        if (!name_.empty()) return true;
        int first = -1;
        for (int card = -1; snd_card_next(&card) == 0 && card >= 0;) {
            char* name = nullptr;
            if (snd_card_get_name(card, &name) < 0) continue;
            const std::string text = name;
            free(name);
            const bool own = text.find("es9018") != text.npos;
            if (first >= 0 && !own) continue;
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
        if (snd_pcm_hw_params_any(pcm, all) >= 0)
            for (const int rate : {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 176400, 192000})
                if (snd_pcm_hw_params_test_rate(pcm, all, static_cast<unsigned>(rate), 0) == 0) rates_.push_back(rate);
        snd_pcm_close(pcm);
        if (rates_.empty()) return false;
        name_ = device;
        if (snd_ctl_open(&control_, device.c_str(), 0) < 0) control_ = nullptr;
        volumeOf_ = 0;
        if (control_) {
            snd_ctl_elem_info_t* info;
            snd_ctl_elem_info_alloca(&info);
            snd_ctl_elem_info_set_interface(info, SND_CTL_ELEM_IFACE_MIXER);
            snd_ctl_elem_info_set_name(info, "Digital Playback Volume");
            if (snd_ctl_elem_info(control_, info) == 0) volumeOf_ = static_cast<int>(snd_ctl_elem_info_get_max(info));
        }
        std::printf("Sound: %s, %s, up to %d Hz, volume %s\n", name_.c_str(), title_.c_str(), rates_.back(), volumeOf_ ? "in the chip" : "in software");
        return true;
    }
    // The rate to play a song of this one with: its own, or else a whole part of it.
    int rateFor(int rate) const {
        const auto known = [&](int r) { return std::find(rates_.begin(), rates_.end(), r) != rates_.end(); };
        for (const int part : {1, 2, 4, 8}) if (rate % part == 0 && known(rate / part)) return rate / part;
        const int family = rate % 11025 == 0 ? 44100 : 48000;
        return rates_.empty() || known(family) ? family : rates_.back();
    }
    bool open(int rate) {
        close();
        if (!find() || snd_pcm_open(&pcm_, name_.c_str(), SND_PCM_STREAM_PLAYBACK, 0) < 0) { pcm_ = nullptr; return false; }
        snd_pcm_hw_params_t* hard;
        snd_pcm_hw_params_alloca(&hard);
        snd_pcm_uframes_t period = static_cast<snd_pcm_uframes_t>(rate / 25), buffer = period * 4;
        bool good = snd_pcm_hw_params_any(pcm_, hard) >= 0 && snd_pcm_hw_params_set_rate_resample(pcm_, hard, 0) == 0 &&
                    snd_pcm_hw_params_set_access(pcm_, hard, SND_PCM_ACCESS_RW_INTERLEAVED) == 0;
        format_ = SND_PCM_FORMAT_UNKNOWN;
        // The widest one, for 16 and 24 bits go into it unchanged, with nothing but zeros behind them.
        for (const auto format : {SND_PCM_FORMAT_S32_LE, SND_PCM_FORMAT_S24_LE, SND_PCM_FORMAT_S16_LE})
            if (good && format_ == SND_PCM_FORMAT_UNKNOWN && snd_pcm_hw_params_set_format(pcm_, hard, format) == 0) format_ = format;
        good = good && format_ != SND_PCM_FORMAT_UNKNOWN && snd_pcm_hw_params_set_channels(pcm_, hard, 2) == 0 &&
               snd_pcm_hw_params_set_rate(pcm_, hard, static_cast<unsigned>(rate), 0) == 0 &&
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
        set_ = -1;  // Somebody else may use the chip now.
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
    int bits() const { return format_ == SND_PCM_FORMAT_S32_LE ? 32 : format_ == SND_PCM_FORMAT_S24_LE ? 24 : 16; }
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
        }
        for (int done = 0; done < frames;) {
            const auto* from = static_cast<const char*>(data) + snd_pcm_frames_to_bytes(pcm_, done);
            const auto wrote = snd_pcm_writei(pcm_, from, static_cast<snd_pcm_uframes_t>(frames - done));
            if (wrote >= 0) { done += static_cast<int>(wrote); continue; }
            if (++empty > 5 || snd_pcm_recover(pcm_, static_cast<int>(wrote), 1) < 0) return -1;
        }
        return empty;
    }
    // Without a register for it, the player has to change the samples.
    bool hasVolume() const { return volumeOf_ > 0; }
    // In steps of half a decibel below the full level. The least one is silence.
    bool volume(double decibels) {
        if (!hasVolume()) return false;
        const int value = std::clamp(volumeOf_ + static_cast<int>(std::lround(decibels * 2)), 0, volumeOf_);
        if (value == set_) return true;
        snd_ctl_elem_value_t* to;
        snd_ctl_elem_value_alloca(&to);
        snd_ctl_elem_value_set_interface(to, SND_CTL_ELEM_IFACE_MIXER);
        snd_ctl_elem_value_set_name(to, "Digital Playback Volume");
        snd_ctl_elem_value_set_integer(to, 0, value);
        snd_ctl_elem_value_set_integer(to, 1, value);
        const int error = snd_ctl_elem_write(control_, to);
        if (error < 0) { std::printf("Sound: volume: %s\n", snd_strerror(error)); return false; }
        set_ = value;
        return true;
    }

private:
    std::string name_, title_;
    std::vector<int> rates_;
    snd_pcm_t* pcm_ = nullptr;
    snd_ctl_t* control_ = nullptr;
    snd_pcm_format_t format_ = SND_PCM_FORMAT_UNKNOWN;
    int rate_ = 0, period_ = 0, volumeOf_ = 0, set_ = -1;
    std::vector<std::int16_t> narrow_;
    std::vector<std::int32_t> shifted_;
};
