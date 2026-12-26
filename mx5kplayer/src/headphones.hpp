#pragma once
// Notices that headphones were pulled out or put in, wherever the kernel tells it: as a switch of an input
// device, as a "Headphone Jack" control of a sound card, or as an extcon cable. The player only looks.
// The kernel that came with some devices with the RK3326 has such a cable but never changes it (GKD Pixel2
// with plumOS). There the level of the pin itself is read. Also with other systems on the GKD Pixel2: the
// driver tells of a change 150 ms late, and the system moves the sound to the speaker (ZyperOS) before the
// player could stop.
#include <fcntl.h>
#include <linux/input.h>
#include <sound/asound.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

class Headphones {
public:
    // changed is called from the thread that watches, with whether they are in now, so that the music
    // stops at once. root is only for tests.
    explicit Headphones(std::function<void(bool)> changed, std::string root = {}) : root_(std::move(root)), changed_(std::move(changed)) {
        openInputs();
        openControls();
        openCables();
        openPin();
        state_ = look();
        for (const auto& source : sources_) std::printf("Headphones: %s\n", source.name.c_str());
        std::printf("Headphones: %s\n", state_ < 0 ? "unknown" : state_ ? "in" : "out");
        if (!sources_.empty()) thread_ = std::thread(&Headphones::run, this);
    }
    ~Headphones() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        for (const auto& source : sources_) close(source.fd);
    }
    Headphones(const Headphones&) = delete;
    Headphones& operator=(const Headphones&) = delete;
    // 1 in use, 0 empty, -1 unknown.
    int state() const { return state_; }

private:
    enum class Kind { Input, Control, Cable, Pin };
    struct Source { Kind kind; int fd; std::string name; unsigned numid; const volatile std::uint32_t* levels = nullptr; };
    using Switches = std::array<unsigned long, SW_MAX / (8 * sizeof(unsigned long)) + 1>;

    static int value(const Source& source) {
        if (source.kind == Kind::Input) {
            Switches bits{};
            return ioctl(source.fd, EVIOCGSW(sizeof bits), bits.data()) < 0 ? -1 : bits[0] >> SW_HEADPHONE_INSERT & 1;
        }
        if (source.kind == Kind::Control) {
            snd_ctl_elem_value now{};
            now.id.numid = source.numid;
            return ioctl(source.fd, SNDRV_CTL_IOCTL_ELEM_READ, &now) < 0 ? -1 : now.value.integer.value[0] != 0;
        }
        if (source.kind == Kind::Pin) return *source.levels >> source.numid & 1;
        char now = 0;
        return pread(source.fd, &now, 1, 0) != 1 ? -1 : now == '1';
    }
    // A source that the driver never updates stays at "empty", so one that says "in use" is enough.
    // The pin is ahead of the others. It counts alone as soon as it was seen to work.
    int look() {
        int all = -1;
        for (const auto& source : sources_) {
            const int now = value(source);
            if (source.kind == Kind::Pin) {
                pinWorks_ = pinWorks_ || now == 1;
                if (pinWorks_) return now;
            }
            all = std::max(all, now);
        }
        return all;
    }
    void run() {
        while (!stop_) {
            const int now = look();
            if (now >= 0 && now != state_) {
                state_ = now;
                std::printf("Headphones: %s\n", now ? "in" : "out");
                changed_(now != 0);
            }
            // What is played before the pause may come out of the speaker, so look often while they are in.
            // The other way round, it may come out of the headphones as loud as it was for the speaker.
            std::this_thread::sleep_for(std::chrono::milliseconds(state_ == 1 ? 5 : 10));
        }
    }
    void openInputs() {
        for (int i = 0; i < 32; ++i) {
            const auto path = root_ + "/dev/input/event" + std::to_string(i);
            const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) continue;
            Switches bits{};
            if (ioctl(fd, EVIOCGBIT(EV_SW, sizeof bits), bits.data()) >= 0 && (bits[0] >> SW_HEADPHONE_INSERT & 1))
                sources_.push_back({Kind::Input, fd, path, 0});
            else close(fd);
        }
    }
    void openControls() {
        for (int card = 0; card < 8; ++card) {
            const auto path = root_ + "/dev/snd/controlC" + std::to_string(card);
            const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) continue;
            unsigned numid = 0;
            std::string name;
            snd_ctl_elem_list list{};
            if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) >= 0 && list.count) {
                std::vector<snd_ctl_elem_id> ids(list.count);
                list.space = list.count;
                list.pids = ids.data();
                if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) >= 0)
                    for (unsigned i = 0; i < std::min(list.used, list.space) && !numid; ++i) {
                        name = reinterpret_cast<const char*>(ids[i].name);
                        if (name.find("Jack") != name.npos && name.find("Head") != name.npos && name.find("Mic") == name.npos)
                            numid = ids[i].numid;
                    }
            }
            if (numid) sources_.push_back({Kind::Control, fd, path + " " + name, numid});
            else close(fd);
        }
    }
    void openCables() {
        for (int i = 0; i < 16; ++i)
            for (int cable = 0; cable < 16; ++cable) {
                const auto path = root_ + "/sys/class/extcon/extcon" + std::to_string(i) + "/cable." + std::to_string(cable);
                std::ifstream file(path + "/name");
                std::string name;
                if (!(file >> name)) break;
                if (name != "HEADPHONE") continue;
                const int fd = open((path + "/state").c_str(), O_RDONLY | O_CLOEXEC);
                if (fd >= 0) sources_.push_back({Kind::Cable, fd, path, 0});
            }
    }

    // Pin C6 of the second GPIO block, high while something is plugged in. Known from the GKD Pixel2. The page is
    // mapped for reading only, and only on that device or where the cable is all that the kernel offers.
    void openPin() {
        std::ifstream file(root_ + "/proc/device-tree/compatible");
        std::string chip;
        std::getline(file, chip);
        if (chip.find("rockchip,rk3326") == chip.npos && chip.find("rockchip,px30") == chip.npos) return;
        const bool cable = !sources_.empty() && std::all_of(sources_.begin(), sources_.end(),
                                                            [](const Source& source) { return source.kind == Kind::Cable; });
        if (!cable && chip.find("gamekiddy,gkd-pixel2") == chip.npos) return;
        constexpr long long block = 0xff260000;
        constexpr unsigned levels = 0x50, pin = 22;
        const int fd = open((root_ + "/dev/mem").c_str(), O_RDONLY | O_SYNC | O_CLOEXEC);
        if (fd < 0) return;
        void* page = mmap(nullptr, 4096, PROT_READ, MAP_SHARED, fd, block);
        close(fd);
        if (page == MAP_FAILED) return;
        sources_.push_back({Kind::Pin, -1, "pin gpio2:22", pin,
                            reinterpret_cast<const volatile std::uint32_t*>(static_cast<const char*>(page) + levels)});
    }

    std::string root_;
    std::function<void(bool)> changed_;
    std::vector<Source> sources_;
    bool pinWorks_ = false;
    std::atomic<int> state_{-1};
    std::atomic<bool> stop_{false};
    std::thread thread_;
};
