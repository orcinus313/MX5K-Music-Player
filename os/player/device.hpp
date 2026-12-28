#pragma once
// Everything on the device that can be pressed or plugged in, read from the kernel itself. The buttons
// come out as those of a game controller of SDL, by the letter that is printed on them.
#include "input.hpp"

#include <SDL.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

class Device {
public:
    // What comes out as an SDL_USEREVENT, in its code.
    enum Key { VolumeUp = 1, VolumeDown, PowerShort, PowerLong };

    // jack is called from the thread that reads, with whether the headphones are in now, so that the music
    // stops at once.
    explicit Device(std::function<void(bool)> jack) : jack_(std::move(jack)), stop_(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
        search();
        std::printf("Headphones: %s\n", headphones_ < 0 ? "unknown" : headphones_ ? "in" : "out");
        thread_ = std::thread(&Device::run, this);
    }
    ~Device() {
        const std::uint64_t one = 1;
        if (write(stop_, &one, sizeof one) < 0) {}
        thread_.join();
        for (const auto& source : sources_) close(source.fd);
        close(stop_);
    }
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // 1 in use, 0 empty, -1 unknown.
    int state() const { return headphones_; }
    // Until something was pressed, or for so long.
    void wait(int ms) {
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return !events_.empty(); });
    }
    bool next(SDL_Event& event) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (events_.empty()) return false;
        event = events_.front();
        events_.pop_front();
        return true;
    }
    // The press that woke the device is not one to put it to sleep again.
    void woke() {
        std::lock_guard<std::mutex> lock(mutex_);
        deafUntil_ = Clock::now() + std::chrono::milliseconds(1500);
        events_.clear();
    }

private:
    using Clock = std::chrono::steady_clock;
    struct Axis { int low = 0, high = 0, way = 0; };
    struct Source { int fd; std::string path; bool jack; std::map<int, Axis> axes; };
    template <std::size_t bits> using Bits = std::array<unsigned long, bits / (8 * sizeof(unsigned long)) + 1>;
    template <std::size_t size> static bool has(const std::array<unsigned long, size>& bits, int at) {
        constexpr int word = 8 * sizeof(unsigned long);
        return bits[static_cast<std::size_t>(at / word)] >> (at % word) & 1;
    }

    // musl takes the request as an int, glibc as an unsigned long.
    static int ask(int fd, unsigned long what, void* to) { return ioctl(fd, static_cast<decltype(requestOf(&ioctl))>(what), to); }
    template <class Request> static Request requestOf(int (*)(int, Request, ...));
    template <class Request> static Request requestOf(int (*)(int, Request, ...) noexcept);

    static int button(int code) {
        switch (code) {
        case BTN_EAST: case KEY_ENTER: return SDL_CONTROLLER_BUTTON_A;
        case BTN_SOUTH: case KEY_ESC: return SDL_CONTROLLER_BUTTON_B;
        case BTN_NORTH: case KEY_X: return SDL_CONTROLLER_BUTTON_X;
        case BTN_WEST: case KEY_Y: return SDL_CONTROLLER_BUTTON_Y;
        case BTN_SELECT: case KEY_BACKSPACE: return SDL_CONTROLLER_BUTTON_BACK;
        case BTN_START: case KEY_SPACE: return SDL_CONTROLLER_BUTTON_START;
        // On the device the menu button is the one that is called "mode", as the user found.
        case BTN_TRIGGER_HAPPY1: case KEY_HOME: return SDL_CONTROLLER_BUTTON_GUIDE;
        case BTN_MODE: case KEY_F1: return ButtonMenu;
        case BTN_TL: case KEY_Q: return SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
        case BTN_TR: case KEY_E: return SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
        case BTN_TL2: case KEY_1: return ButtonL2;
        case BTN_TR2: case KEY_2: return ButtonR2;
        case BTN_DPAD_UP: case KEY_UP: return SDL_CONTROLLER_BUTTON_DPAD_UP;
        case BTN_DPAD_DOWN: case KEY_DOWN: return SDL_CONTROLLER_BUTTON_DPAD_DOWN;
        case BTN_DPAD_LEFT: case KEY_LEFT: return SDL_CONTROLLER_BUTTON_DPAD_LEFT;
        case BTN_DPAD_RIGHT: case KEY_RIGHT: return SDL_CONTROLLER_BUTTON_DPAD_RIGHT;
        default: return -1;
        }
    }
    void push(const SDL_Event& event) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (Clock::now() < deafUntil_ && event.type != SDL_CONTROLLERBUTTONUP) return;
            if (events_.size() < 256) events_.push_back(event);
        }
        wake_.notify_one();
    }
    void press(int button, bool down) {
        // The stick and the cross may both hold a direction.
        auto& held = held_[button];
        held = std::max(0, held + (down ? 1 : -1));
        if (down ? held != 1 : held != 0) return;
        SDL_Event event{};
        event.type = down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
        event.cbutton.timestamp = SDL_GetTicks();
        event.cbutton.button = static_cast<Uint8>(button);
        event.cbutton.state = down ? SDL_PRESSED : SDL_RELEASED;
        push(event);
    }
    void key(Key code) {
        SDL_Event event{};
        event.type = SDL_USEREVENT;
        event.user.code = code;
        push(event);
    }
    // Buttons and jacks that are there by now. Some drivers come later than the player.
    void search() {
        for (int i = 0; i < 32; ++i) {
            const auto path = "/dev/input/event" + std::to_string(i);
            if (std::any_of(sources_.begin(), sources_.end(), [&](const Source& s) { return s.path == path; }) || refused_.count(path)) continue;
            const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) continue;
            Bits<EV_MAX> kinds{};
            Bits<SW_MAX> switches{};
            Bits<ABS_MAX> axes{};
            ask(fd, EVIOCGBIT(0, sizeof kinds), kinds.data());
            // BlueZ makes one for each phone. Nobody but the user of this device presses its buttons.
            input_id id{};
            const bool remote = ask(fd, EVIOCGID, &id) >= 0 && id.bustype == BUS_BLUETOOTH;
            Source source{fd, path, false, {}};
            if (has(kinds, EV_SW) && ask(fd, EVIOCGBIT(EV_SW, sizeof switches), switches.data()) >= 0) source.jack = has(switches, SW_HEADPHONE_INSERT);
            if (has(kinds, EV_ABS) && ask(fd, EVIOCGBIT(EV_ABS, sizeof axes), axes.data()) >= 0)
                for (const int axis : {ABS_X, ABS_Y, ABS_HAT0X, ABS_HAT0Y}) {
                    input_absinfo info{};
                    if (has(axes, axis) && ask(fd, EVIOCGABS(axis), &info) >= 0 && info.minimum != info.maximum)
                        source.axes[axis] = {std::min(info.minimum, info.maximum), std::max(info.minimum, info.maximum), 0};
                }
            if (remote || (!source.jack && source.axes.empty() && !has(kinds, EV_KEY))) {
                close(fd);
                refused_.insert(path);
                continue;
            }
            char name[80] = "?";
            ask(fd, EVIOCGNAME(sizeof name), name);
            std::printf("Input: %s %s\n", path.c_str(), name);
            sources_.push_back(std::move(source));
            if (sources_.back().jack) plugged(sources_.back(), thread_.joinable());
        }
    }
    void plugged(const Source& source, bool tell) {
        Bits<SW_MAX> now{};
        if (ask(source.fd, EVIOCGSW(sizeof now), now.data()) < 0) return;
        const int in = has(now, SW_HEADPHONE_INSERT);
        if (headphones_.exchange(in) == in || !tell) return;
        std::printf("Headphones: %s\n", in ? "in" : "out");
        jack_(in != 0);
    }
    // The rest of the stick is not in the middle, so a direction counts far out only.
    void move(int code, Axis& axis, int value) {
        const double at = static_cast<double>(value - axis.low) / (axis.high - axis.low);
        const int way = at < (axis.way < 0 ? 0.25 : 0.14) ? -1 : at > (axis.way > 0 ? 0.75 : 0.86) ? 1 : 0;
        if (way == axis.way) return;
        const bool sideways = code == ABS_X || code == ABS_HAT0X;
        const auto named = [&](int to) {
            return sideways ? (to < 0 ? SDL_CONTROLLER_BUTTON_DPAD_LEFT : SDL_CONTROLLER_BUTTON_DPAD_RIGHT) :
                              (to < 0 ? SDL_CONTROLLER_BUTTON_DPAD_UP : SDL_CONTROLLER_BUTTON_DPAD_DOWN);
        };
        if (axis.way) press(named(axis.way), false);
        axis.way = way;
        if (way) press(named(way), true);
    }
    void take(Source& source, const input_event& event) {
        if (event.type == EV_SW && event.code == SW_HEADPHONE_INSERT) plugged(source, true);
        if (event.type == EV_SYN && event.code == SYN_DROPPED && source.jack) plugged(source, true);
        if (event.type == EV_ABS)
            if (const auto axis = source.axes.find(event.code); axis != source.axes.end()) move(event.code, axis->second, event.value);
        if (event.type != EV_KEY || event.value == 2) return;
        const bool down = event.value != 0;
        const auto now = Clock::now();
        if (event.code == KEY_VOLUMEUP || event.code == KEY_VOLUMEDOWN) {
            volume_ = down ? event.code == KEY_VOLUMEUP ? VolumeUp : VolumeDown : 0;
            volumeAt_ = now + std::chrono::milliseconds(400);
            if (down) key(static_cast<Key>(volume_));
        } else if (event.code == KEY_POWER) {
            // A release without its press belongs to the one that woke the device.
            if (down) { power_ = true; powerAt_ = now + std::chrono::seconds(2); }
            else if (std::exchange(power_, false)) key(PowerShort);
        } else if (const int name = button(event.code); name >= 0) {
            press(name, down);
        }
    }
    // Keys that are held on. Returns how long there is nothing to do.
    int held() {
        const auto now = Clock::now();
        if (power_ && now >= powerAt_) {
            power_ = false;
            key(PowerLong);
        }
        if (volume_ && now >= volumeAt_) {
            volumeAt_ = now + std::chrono::milliseconds(90);
            key(static_cast<Key>(volume_));
        }
        auto next = now + std::chrono::seconds(60);
        if (searches_ > 0) next = std::min(next, searchAt_);
        if (power_) next = std::min(next, powerAt_);
        if (volume_) next = std::min(next, volumeAt_);
        return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(next - now).count()) + 1;
    }
    void run() {
        for (;;) {
            if (searches_ > 0 && Clock::now() >= searchAt_) {
                --searches_;
                searchAt_ = Clock::now() + std::chrono::seconds(2);
                search();
            }
            std::vector<pollfd> all{{stop_, POLLIN, 0}};
            for (const auto& source : sources_) all.push_back({source.fd, POLLIN, 0});
            if (poll(all.data(), all.size(), held()) < 0 && errno != EINTR) return;
            if (all[0].revents) return;
            for (std::size_t i = all.size() - 1; i > 0; --i) {
                auto& source = sources_[i - 1];
                input_event events[32];
                const auto got = all[i].revents ? read(source.fd, events, sizeof events) : 0;
                for (std::size_t e = 0; got > 0 && e < static_cast<std::size_t>(got) / sizeof *events; ++e) take(source, events[e]);
                if (all[i].revents & (POLLERR | POLLHUP) || (got < 0 && errno != EAGAIN && errno != EINTR)) {
                    close(source.fd);
                    sources_.erase(sources_.begin() + static_cast<long>(i - 1));
                }
            }
        }
    }

    const std::function<void(bool)> jack_;
    const int stop_;
    std::atomic<int> headphones_{-1};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<SDL_Event> events_;
    Clock::time_point deafUntil_{};
    // Used by the thread only.
    std::vector<Source> sources_;
    std::set<std::string> refused_;
    std::map<int, int> held_;
    int volume_ = 0, searches_ = 10;
    bool power_ = false;
    Clock::time_point volumeAt_{}, powerAt_{}, searchAt_ = Clock::now() + std::chrono::seconds(1);
    std::thread thread_;
};
