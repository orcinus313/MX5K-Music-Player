#pragma once
// Moves a sound chip that PipeWire holds at 44100 Hz to 48000 Hz. MustardOS 2612 holds that of the Allwinner
// A133 so, but it then plays at about the speed of 48000 Hz all the same, mostly after a sleep: it runs empty
// several times each second and crackles without an end. At 48000 Hz it is right, as it was before 2612.
// PipeWire is told, no file is changed, and it lasts until the system is started again.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

// One playing device of the kernel, such as card 0, device 0, and its rate.
struct Pcm {
    int card = -1, device = 0, rate = 0;
};

class ChipRate {
public:
    ChipRate() : root_(std::getenv("MX5KPLAYER_TEST_ROOT") ? std::getenv("MX5KPLAYER_TEST_ROOT") : "") {}
    // To be called while the player has no output open. What happened, for the log.
    std::string raise(const Pcm& chip) const {
        if (chip.rate != 44100) return "left at " + std::to_string(chip.rate) + " Hz";
        const auto card = root_ + "/proc/asound/card" + std::to_string(chip.card);
        std::error_code error;
        if (std::filesystem::exists(card + "/usbid", error)) return "left as it is, for it is a USB device";
        // "id 54, type PipeWire:Interface:Node"
        const auto told = answer("LC_ALL=C timeout 2 wpctl inspect @DEFAULT_AUDIO_SINK@ 2>/dev/null");
        const int id = told.rfind("id ", 0) == 0 ? std::atoi(told.c_str() + 3) : 0;
        if (id <= 0) return "left as it is, for the sound server does not tell its output";
        const auto node = std::to_string(id);
        answer("timeout 2 pw-cli set-param " + node + " Props '{ params = [ \"audio.rate\" 48000 ] }' 2>/dev/null");
        // It takes the new rate when it opens the chip the next time, so it has to let go of it first, as it
        // does by itself when nothing plays for a while.
        answer("timeout 2 pw-cli send-command " + node + " Suspend '{}' 2>/dev/null");
        const auto status = card + "/pcm" + std::to_string(chip.device) + "p/sub0/status";
        for (int i = 0; i < 50 && !closed(status); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return closed(status) ? "moved to 48000 Hz" : "told to move to 48000 Hz, but the sound server keeps it open";
    }

private:
    static std::string answer(const std::string& command) {
        std::string text;
        if (FILE* pipe = popen(command.c_str(), "r")) {
            char part[256];
            while (std::fgets(part, sizeof part, pipe)) if (text.size() < 4096) text += part;
            pclose(pipe);
        }
        return text;
    }
    static bool closed(const std::string& status) {
        std::string word;
        std::ifstream(status) >> word;
        return word == "closed";
    }

    const std::string root_;
};
