#include "usbdac.hpp"
#include "output.hpp"
#include "script.hpp"

#include <alsa/asoundlib.h>
#include <pthread.h>
#include <sched.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
constexpr const char* program = "/usr/sbin/mx5k-usbdac";
constexpr const char* card = "hw:UAC2Gadget";

// The two numbers that the driver of the port has for this: the rate that the other end has chosen, 0 while it
// sends nothing, and the pace that it is told to keep, in millionths.
class Port {
public:
    ~Port() { if (control_) snd_ctl_close(control_); }
    bool open() { return control_ || snd_ctl_open(&control_, card, 0) == 0 || (control_ = nullptr); }
    int rate() { return static_cast<int>(value("Capture Rate", -1)); }
    void pace(long millionths) { value("Capture Pitch 1000000", millionths); }
private:
    long value(const char* name, long set) {
        snd_ctl_elem_value_t* v;
        snd_ctl_elem_value_alloca(&v);
        snd_ctl_elem_value_set_interface(v, SND_CTL_ELEM_IFACE_PCM);
        snd_ctl_elem_value_set_name(v, name);
        if (!control_ || snd_ctl_elem_read(control_, v) < 0) return 0;
        if (set < 0) return snd_ctl_elem_value_get_integer(v, 0);
        snd_ctl_elem_value_set_integer(v, 0, set);
        return snd_ctl_elem_write(control_, v);
    }
    snd_ctl_t* control_ = nullptr;
};
// Whether a computer has taken the port into use.
bool taken() {
    std::error_code error;
    for (std::filesystem::directory_iterator it("/sys/class/udc", error), end; !error && it != end; it.increment(error)) {
        std::string word;
        std::ifstream(it->path() / "state") >> word;
        if (word == "configured") return true;
    }
    return false;
}
struct Close { void operator()(snd_pcm_t* pcm) const { snd_pcm_close(pcm); } };
std::unique_ptr<snd_pcm_t, Close> listen(int rate) {
    snd_pcm_t* raw = nullptr;
    if (snd_pcm_open(&raw, card, SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK) < 0) return nullptr;
    std::unique_ptr<snd_pcm_t, Close> pcm(raw);
    snd_pcm_hw_params_t* hard;
    snd_pcm_hw_params_alloca(&hard);
    // The driver has little room, so all of it is taken.
    snd_pcm_uframes_t buffer = static_cast<snd_pcm_uframes_t>(rate), period = static_cast<snd_pcm_uframes_t>(rate / 200);
    const bool good = snd_pcm_hw_params_any(raw, hard) >= 0 && snd_pcm_hw_params_set_access(raw, hard, SND_PCM_ACCESS_RW_INTERLEAVED) == 0 &&
                      snd_pcm_hw_params_set_format(raw, hard, SND_PCM_FORMAT_S32_LE) == 0 && snd_pcm_hw_params_set_channels(raw, hard, 2) == 0 &&
                      snd_pcm_hw_params_set_rate(raw, hard, static_cast<unsigned>(rate), 0) == 0 &&
                      snd_pcm_hw_params_set_period_size_near(raw, hard, &period, nullptr) == 0 &&
                      snd_pcm_hw_params_set_buffer_size_near(raw, hard, &buffer) == 0 && snd_pcm_hw_params(raw, hard) == 0 && snd_pcm_start(raw) == 0;
    if (!good) return nullptr;
    std::printf("USB DAC: %d Hz, 32 bits, %lu of %lu frames\n", rate, period, buffer);
    return pcm;
}
}

UsbDac::UsbDac() : thread_(&UsbDac::run, this) {}
UsbDac::~UsbDac() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ending_ = true;
    }
    wake_.notify_all();
    thread_.join();
}
void UsbDac::start() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (on_) return;
        on_ = true;
        idle_ = false;
        state_ = {};
        state_.stage = UsbDacState::Stage::Starting;
        ++revision_;
    }
    wake_.notify_all();
}
void UsbDac::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        on_ = false;
        state_ = {};
        ++revision_;
    }
    wake_.notify_all();
}
void UsbDac::wait(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    wake_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return idle_; });
}
void UsbDac::volume(double decibels) {
    std::lock_guard<std::mutex> lock(mutex_);
    volume_ = std::min(0.0, decibels);
}
void UsbDac::mute(bool on) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on_ || state_.muted == on) return;
    state_.muted = on;
    ++revision_;
}
bool UsbDac::read(unsigned& revision, UsbDacState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    state = state_;
    return true;
}
void UsbDac::tell(UsbDacState::Stage stage, int rate, bool sounds) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on_ || (stage == state_.stage && rate == state_.rate && sounds == state_.sounds)) return;
    if (stage != state_.stage)
        std::printf("USB DAC: %s\n", stage == UsbDacState::Stage::Waiting ? "waits for a computer" :
                                     stage == UsbDacState::Stage::Connected ? "connected" : "cannot be used");
    state_.stage = stage;
    state_.rate = rate;
    state_.sounds = sounds;
    ++revision_;
}
void UsbDac::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        idle_ = true;
        wake_.notify_all();
        wake_.wait(lock, [this] { return on_ || ending_; });
        if (ending_) return;
        idle_ = false;
        lock.unlock();
        {
            Port port;
            bool good = runScript(program, "start", [this] { return wanted(); });
            // The card appears when the port is ready.
            for (int i = 0; good && !port.open() && wanted(); ++i) {
                good = i < 30;
                std::this_thread::sleep_for(100ms);
            }
            if (!good) tell(UsbDacState::Stage::Failed, 0, false);
            while (good && wanted()) {
                const int rate = port.rate();
                if (rate > 0) {
                    // As the sound of the songs: before everything else. The scripts must not inherit that.
                    sched_param first{};
                    first.sched_priority = 20;
                    pthread_setschedparam(pthread_self(), SCHED_FIFO, &first);
                    sound(rate);
                    first.sched_priority = 0;
                    pthread_setschedparam(pthread_self(), SCHED_OTHER, &first);
                }
                else tell(taken() ? UsbDacState::Stage::Connected : UsbDacState::Stage::Waiting, 0, false);
                std::this_thread::sleep_for(100ms);
            }
        }
        lock.lock();
        // Failed: until the user closes the page.
        wake_.wait(lock, [this] { return !on_ || ending_; });
        lock.unlock();
        runScript(program, "stop");
        lock.lock();
    }
}
// The chip sets the pace. What waits before it tells whether the other end is too fast, and that one is told so.
void UsbDac::sound(int rate) {
    Port port;
    const auto pcm = listen(rate);
    if (!pcm || !port.open()) return;
    constexpr int room = 100;           // Milliseconds in the chip.
    constexpr double wantedFill = 0.07;  // Seconds, a little less than what it starts with.
    Output output;
    std::vector<std::int32_t> samples(static_cast<std::size_t>(rate / 100) * 2);
    double fill = wantedFill, worst = 0;
    int gaps = 0, lost = 0;
    auto heard = Clock::now(), looked = heard, report = heard + 60s;
    while (true) {
        double volume = 0;
        bool muted = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!on_ || ending_) break;
            volume = volume_;
            muted = state_.muted;
        }
        const auto now = Clock::now();
        if (now - looked > 100ms) {
            looked = now;
            if (port.rate() != rate) break;
            if (output.isOpen()) {
                const auto waits = std::max<snd_pcm_sframes_t>(0, snd_pcm_avail(pcm.get()));
                fill += (static_cast<double>(output.delay() + waits) / rate - fill) * 0.1;
                const double change = std::clamp((wantedFill - fill) * 0.03, -0.001, 0.001);
                worst = std::max(worst, std::abs(change));
                port.pace(std::lround(1000000 * (1 + change)));
            }
        }
        if (now >= report) {
            std::printf("USB DAC: pace changed by %.0f ppm at most, %.0f ms wait, %d gaps, %d losses\n", worst * 1e6, fill * 1000, gaps, lost);
            worst = gaps = lost = 0;
            report = now + 60s;
        }
        const auto got = snd_pcm_readi(pcm.get(), samples.data(), samples.size() / 2);
        if (got == -EAGAIN || got == 0) {
            snd_pcm_wait(pcm.get(), 20);
            // Nothing comes any more: the chip and its amplifier rest.
            if (now - heard > 2s) {
                output.close();
                tell(UsbDacState::Stage::Connected, rate, false);
            }
            continue;
        }
        if (got < 0) {
            ++lost;
            if (snd_pcm_recover(pcm.get(), static_cast<int>(got), 1) < 0 || snd_pcm_start(pcm.get()) < 0) break;
            continue;
        }
        heard = now;
        if (!output.isOpen()) {
            // Always the chip of this device. The port is in use, so no other one can be there.
            if (!output.find(false) || !output.volume(volume) || !output.open(rate, room)) {
                std::printf("USB DAC: the chip cannot be opened with %d Hz\n", rate);
                std::this_thread::sleep_for(500ms);
                continue;
            }
            fill = wantedFill;
        }
        if (muted) std::fill(samples.begin(), samples.begin() + got * 2, 0);
        output.volume(volume);
        const int empty = output.write(samples.data(), static_cast<int>(got));
        if (empty < 0) output.close();
        else gaps += empty;
        tell(UsbDacState::Stage::Connected, rate, !muted);
    }
    output.close();
    std::printf("USB DAC: the sound has ended, %d gaps, %d losses\n", gaps, lost);
}
