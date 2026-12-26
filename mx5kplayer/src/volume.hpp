#pragma once
// The volume of the device, only to show it. The system keeps it and its buttons change it.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

class SystemVolume {
public:
    enum { Unknown = -1, Muted = -2 };
    explicit SystemVolume(std::string root) : root_(std::move(root)), thread_([this] { run(); }) {}
    ~SystemVolume() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }
    SystemVolume(const SystemVolume&) = delete;
    SystemVolume& operator=(const SystemVolume&) = delete;

    // Percent, or one of the above.
    int level() const { return level_; }
    // It is only asked for while it is on the screen, for each time starts a program.
    void show(bool shown) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (shown == shown_) return;
            shown_ = shown;
        }
        wake_.notify_one();
    }
    // A key was pressed, which may be one for the volume.
    void look() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            soon_ = true;
        }
        wake_.notify_one();
    }

private:
    static std::string answer(const char* command) {
        std::string text;
        if (FILE* pipe = popen(command, "r")) {
            char part[256];
            while (std::fgets(part, sizeof part, pipe)) if (text.size() < 4096) text += part;
            pclose(pipe);
        }
        return text;
    }
    int ask(int source) const {
        if (source == 0) {  // plumOS has no sound server that could be asked, but this file, from 0 to 20.
            std::ifstream file(root_ + "/run/plumos/volume/current");
            int steps = 0;
            return file >> steps && steps >= 0 && steps <= 20 ? steps * 5 : Unknown;
        }
        if (source == 1) {
            const auto text = answer("LC_ALL=C timeout 2 wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null");
            const auto at = text.find("Volume: ");
            if (at == text.npos) return Unknown;
            if (text.find("MUTED") != text.npos) return Muted;
            return static_cast<int>(std::strtod(text.c_str() + at + 8, nullptr) * 100 + 0.5);
        }
        const auto text = answer("LC_ALL=C timeout 2 pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null");
        const auto end = text.find('%');
        if (end == text.npos) return Unknown;
        const auto begin = text.find_last_not_of("0123456789", end - 1);
        return std::atoi(text.c_str() + (begin == text.npos ? 0 : begin + 1));
    }
    void run() {
        static const char* const names[] = {"file of plumOS", "wpctl", "pactl"};
        std::unique_lock<std::mutex> lock(mutex_);
        int source = -1, failed = 0;
        while (!stop_) {
            if (!shown_) { wake_.wait(lock, [this] { return stop_ || shown_; }); continue; }
            if (soon_) {
                // The system needs a moment to act on the key.
                wake_.wait_for(lock, std::chrono::milliseconds(150), [this] { return stop_; });
                soon_ = false;
                if (stop_) return;
            }
            lock.unlock();
            int found = Unknown;
            if (source >= 0) found = ask(source);
            for (int i = 0; source < 0 && i < 3; ++i)
                if ((found = ask(i)) != Unknown) {
                    source = i;
                    std::printf("Volume of the system: %s\n", names[i]);
                }
            level_ = found;
            failed = found == Unknown ? failed + 1 : 0;
            if (source < 0 && failed == 5) std::printf("Volume of the system: unknown\n");
            lock.lock();
            // Where nothing answers, it is not worth asking again and again.
            if (source < 0 && failed >= 5) { wake_.wait(lock, [this] { return stop_; }); return; }
            wake_.wait_for(lock, std::chrono::seconds(2), [this] { return stop_ || soon_; });
        }
    }

    const std::string root_;
    std::atomic<int> level_{Unknown};
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false, shown_ = false, soon_ = false;
    std::thread thread_;
};
