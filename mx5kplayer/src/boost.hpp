#pragma once
// plumOS makes the sound of games up to 15 dB louder for the small speaker, and cuts off what does not fit
// into 16 bits then. Songs are often as loud as they can be already, so they would crackle, and be too loud
// in headphones. The player lowers its sound by as much as the system raises it. It only reads.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

class Boost {
public:
    Boost() : root_(std::getenv("MX5KPLAYER_TEST_ROOT") ? std::getenv("MX5KPLAYER_TEST_ROOT") : "") {
        std::error_code error;
        there_ = std::filesystem::exists(root_ + "/run/plumos/volume", error);
    }
    // Decibels that the system adds now; 0 on every other system.
    double decibels() const {
        if (!there_ || usb()) return 0;
        for (const char* file : {"/run/plumos/volume/speaker-boost-step", "/mnt/plumos/config/system/speaker-boost-step"}) {
            std::ifstream in(root_ + file);
            int steps = 0;
            if (in >> steps && steps >= 0 && steps <= 30) return steps * 0.5;
        }
        return 0;  // An older version, which adds nothing.
    }

private:
    // The system prefers a USB sound card, and adds nothing there.
    bool usb() const {
        std::error_code error;
        for (int i = 0; i < 8; ++i) {
            const auto card = root_ + "/proc/asound/card" + std::to_string(i);
            if (std::filesystem::exists(card + "/usbid", error) && std::filesystem::exists(card + "/pcm0p", error)) return true;
        }
        return false;
    }

    const std::string root_;
    bool there_ = false;
};
