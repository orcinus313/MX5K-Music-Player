#pragma once
// Notices that a sound chip ran empty and was started anew by the sound server, by the time of its last
// start in /proc/asound. PipeWire up to 1.2 goes on with a wrong correction of its speed after that,
// which crackles although the chip and the player run at the right speed; 1.4.6 begins a new one by
// itself. It only reads.
#include "clock.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>

// The library of PipeWire with its version, such as libpipewire-0.3.so.0.1406.0 for 1.4.6. Empty without it.
inline std::string soundServer(const std::string& root) {
    for (const char* folder : {"/usr/lib", "/usr/lib64", "/usr/lib/aarch64-linux-gnu", "/lib"}) {
        std::error_code error;
        const auto file = std::filesystem::read_symlink(root + folder + "/libpipewire-0.3.so.0", error);
        if (!error) return file.filename().string();
    }
    return {};
}

class Chips {
public:
    Chips() : root_(std::getenv("MX5KPLAYER_TEST_ROOT") ? std::getenv("MX5KPLAYER_TEST_ROOT") : "") {}
    // Whether the sound server is known to correct its speed anew by itself.
    bool mended() const {
        const std::string name = soundServer(root_), before = "libpipewire-0.3.so.0.";
        return name.rfind(before, 0) == 0 && std::atoi(name.c_str() + before.size()) >= 1406;
    }
    // How many frames fit into the chips that run: the least of them, or 0 when it is not known.
    int room() const {
        int least = 0;
        for (const auto& [status, time] : running()) {
            std::ifstream file(status.substr(0, status.rfind('/')) + "/hw_params");
            int size = 0;
            for (std::string row; std::getline(file, row);)
                if (row.rfind("buffer_size:", 0) == 0) size = std::atoi(row.c_str() + 12);
            if (size == 0) return 0;
            least = least == 0 ? size : std::min(least, size);
        }
        return least;
    }
    // Whether a chip was found since the output was opened. Some kernels are built without telling of them.
    bool seen() const { return !begun_.empty(); }
    // There are sound cards, but the kernel was built without telling what their chips do.
    bool silent() const {
        bool card = false;
        std::error_code error;
        for (int i = 0; i < 4; ++i) {
            const auto folder = root_ + "/proc/asound/card" + std::to_string(i);
            card = card || std::filesystem::exists(folder, error);
            for (int device = 0; device < 4; ++device)
                if (std::filesystem::exists(folder + "/pcm" + std::to_string(device) + "p/sub0/status", error)) return false;
        }
        return card;
    }
    // The output was opened anew, which starts the chip too.
    void forget() {
        begun_.clear();
        changed_ = {};
        looks_ = 0;
        run_ = {};
        frames_ = starts_ = 0;
        seconds_ = 0;
    }
    // To be asked after restarted(), often enough to see a run of less than a fifth of a second. The chip, when
    // it was started again and again and plays clearly faster than its rate. Its position belongs to the time
    // beside it, so it does not matter when this is called.
    std::optional<Pcm> tooFast() {
        if (begun_.size() != 1) return {};
        const auto& path = begun_.begin()->first;
        std::ifstream file(path);
        Run now;
        bool running = false;
        for (std::string row; std::getline(file, row);) {
            const auto colon = row.find(':');
            if (colon == row.npos) continue;
            const auto value = row.c_str() + colon + 1;
            if (row.rfind("state", 0) == 0) running = row.find("RUNNING") != row.npos;
            if (row.rfind("trigger_time", 0) == 0) now.begun = value;
            if (row.rfind("tstamp", 0) == 0) now.time = std::atof(value);
            if (row.rfind("hw_ptr", 0) == 0) now.place = std::atoll(value);
        }
        if (!running || now.begun.empty()) return {};
        if (now.begun == run_.begun) {
            if (now.time > run_.time && now.place >= run_.place) {
                frames_ += now.place - run_.place;
                seconds_ += now.time - run_.time;
            }
        } else if (!run_.begun.empty()) {
            ++starts_;
        }
        run_ = now;
        if (seconds_ < 0.5) return {};
        Pcm chip;
        std::ifstream rates(path.substr(0, path.rfind('/')) + "/hw_params");
        for (std::string row; std::getline(rates, row);)
            if (row.rfind("rate:", 0) == 0) chip.rate = std::atoi(row.c_str() + 5);
        if (chip.rate > 0) chip.speed = static_cast<double>(frames_) / seconds_ / chip.rate;
        const bool fast = starts_ >= 3 && chip.speed > 1.04;
        if (fast || seconds_ > 2) {
            frames_ = starts_ = 0;
            seconds_ = 0;
        }
        if (!fast || std::sscanf(path.c_str() + root_.size(), "/proc/asound/card%d/pcm%dp/", &chip.card, &chip.device) != 2) return {};
        return chip;
    }
    // The chips that run, each with the time of its start.
    std::map<std::string, std::string> running() const {
        std::map<std::string, std::string> found;
        for (int card = 0; card < 4; ++card)
            for (int device = 0; device < 4; ++device) {
                const auto file = root_ + "/proc/asound/card" + std::to_string(card) + "/pcm" + std::to_string(device) + "p/sub0/status";
                if (const auto time = begun(file)) found[file] = *time;
            }
        return found;
    }
    // To be asked again and again. True once, when a chip was started anew and has run steadily for so long.
    bool restarted(std::chrono::milliseconds steady) {
        const auto now = Clock::now();
        if (begun_.empty()) {
            // It may start a little after the output was opened. Some systems never tell of any.
            if (looks_ < 20 && ++looks_) begun_ = running();
            return false;
        }
        for (auto& [file, before] : begun_) {
            const auto time = begun(file);
            if (!time || *time == before) continue;
            before = *time;
            changed_ = now;
        }
        if (changed_ == Clock::time_point{} || now - changed_ < steady) return false;
        changed_ = {};
        return true;
    }

    // One was started anew, and it is not known yet whether it runs steadily.
    bool restless() const { return changed_ != Clock::time_point{}; }

private:
    using Clock = std::chrono::steady_clock;
    struct Run { std::string begun; double time = 0; long long place = 0; };
    // When a chip that runs was started.
    static std::optional<std::string> begun(const std::string& path) {
        std::ifstream file(path);
        bool running = false;
        for (std::string row; std::getline(file, row);) {
            if (row.rfind("state:", 0) == 0) running = row.find("RUNNING") != row.npos;
            if (running && row.rfind("trigger_time", 0) == 0) return row;
        }
        return {};
    }

    const std::string root_;
    std::map<std::string, std::string> begun_;
    int looks_ = 0;
    Clock::time_point changed_{};
    Run run_;  // As it was seen last.
    long long frames_ = 0;
    double seconds_ = 0;
    int starts_ = 0;
};
