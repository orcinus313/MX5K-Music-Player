#pragma once
// Sets a sound chip right that was measured to play faster than it tells, so that it runs empty several times
// each second and crackles without an end. On the Allwinner A133 with MustardOS 2612 the clock for 44100 Hz
// is eight percent too fast after a sleep, and its driver does not know. The rates of 48000 Hz have a clock
// of their own. PipeWire is told to go there; no file is changed, and it lasts until the system starts again.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

// What a program of the system says.
inline std::string answer(const std::string& command) {
    std::string text;
    if (FILE* pipe = popen(command.c_str(), "r")) {
        char part[256];
        while (std::fgets(part, sizeof part, pipe)) if (text.size() < 4096) text += part;
        pclose(pipe);
    }
    return text;
}

// One playing device of the kernel, such as card 0, device 0, the rate that it tells, and its true speed.
struct Pcm {
    int card = -1, device = 0, rate = 0;
    double speed = 1;
};

class ChipRate {
public:
    ChipRate() : root_(std::getenv("MX5KPLAYER_TEST_ROOT") ? std::getenv("MX5KPLAYER_TEST_ROOT") : "") {}
    // To be called while the player has no output open. What happened, for the log.
    std::string raise(const Pcm& chip) const {
        const auto card = root_ + "/proc/asound/card" + std::to_string(chip.card);
        std::error_code error;
        if (std::filesystem::exists(card + "/usbid", error)) return "left as it is, for it is a USB device";
        // "id 54, type PipeWire:Interface:Node"
        const auto told = answer("LC_ALL=C timeout 2 wpctl inspect @DEFAULT_AUDIO_SINK@ 2>/dev/null");
        const int id = told.rfind("id ", 0) == 0 ? std::atoi(told.c_str() + 3) : 0;
        if (id <= 0) return "left as it is, for the sound server does not tell its output";
        const auto node = std::to_string(id);
        const bool move = chip.rate % 11025 == 0;
        if (move) answer("timeout 2 pw-cli set-param " + node + " Props '{ params = [ \"audio.rate\" 48000 ] }' 2>/dev/null");
        // It takes the new rate when it opens the chip the next time, so it has to let go of it first, as it
        // does by itself when nothing plays for a while.
        answer("timeout 2 pw-cli send-command " + node + " Suspend '{}' 2>/dev/null");
        const auto status = card + "/pcm" + std::to_string(chip.device) + "p/sub0/status";
        for (int i = 0; i < 50 && !closed(status); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return std::string(move ? "moved to 48000 Hz" : "stopped, to begin anew") + (closed(status) ? "" : ", but the sound server keeps it open");
    }

private:
    static bool closed(const std::string& status) {
        std::string word;
        std::ifstream(status) >> word;
        return word == "closed";
    }

    const std::string root_;
};

// Notices that the clock of the system is being put right by running slower or faster. chrony does so by up to
// 8.3 percent, on MustardOS some ten seconds after a sleep, when the network is back. PipeWire sends its sound
// by that clock, so the chip runs empty meanwhile, within a fifth of a second. To be asked often enough for that.
class SystemClock {
public:
    // Whether it is off since the last time.
    bool off() {
        // The raw one is never put right. Neither counts a sleep.
        const double before = now(CLOCK_MONOTONIC_RAW), clock = now(CLOCK_MONOTONIC), raw = now(CLOCK_MONOTONIC_RAW);
        if (raw - before > 0.0002) return off_;  // Something came between.
        const double passed = raw - raw_;
        if (passed >= 0 && passed < 0.02) return off_;
        if (raw_ > 0 && passed > 0 && passed < 2) {
            speed_ = (clock - clock_) / passed;
            off_ = std::abs(speed_ - 1) > 0.03;  // Less than that the sound server can follow.
        }
        clock_ = clock;
        raw_ = raw;
        return off_;
    }
    // chrony is asked to put it right in one step, as MustardOS itself does when it connects. What came of it.
    std::string step() {
        auto told = answer("LC_ALL=C timeout 2 chronyc -a makestep 2>/dev/null");
        told = told.substr(0, told.find('\n')).substr(0, 100);
        char text[200];
        std::snprintf(text, sizeof text, "Clock: that of the system runs at %.1f %% of its speed, chrony is asked to put it right in one step: %s",
                      speed_ * 100, told.empty() ? "no answer" : told.c_str());
        raw_ = 0;  // Measured anew from here.
        return text;
    }

private:
    static double now(clockid_t clock) {
        timespec time{};
        clock_gettime(clock, &time);
        return static_cast<double>(time.tv_sec) + static_cast<double>(time.tv_nsec) / 1e9;
    }

    double clock_ = 0, raw_ = 0, speed_ = 1;
    bool off_ = false;
};
