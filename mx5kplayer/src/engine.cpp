#include "engine.hpp"
#include "held.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <utility>

using namespace std::chrono_literals;

namespace {
// Seconds that the device has spent asleep since it was started.
double asleep() {
    timespec all{}, awake{};
    clock_gettime(CLOCK_MONOTONIC, &awake);
    clock_gettime(CLOCK_BOOTTIME, &all);
    return static_cast<double>(all.tv_sec - awake.tv_sec) + static_cast<double>(all.tv_nsec - awake.tv_nsec) / 1e9;
}
}

Engine::Engine() : thread_(&Engine::run, this) {}
Engine::~Engine() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

void Engine::play(int token, const std::string& path, unsigned ms) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        wanted_ = {token, path, ms};
        next_ = {};
        failed_ = 0;
        playRequest_ = true;
        stopRequest_ = false;
        paused_ = false;
    }
    wake_.notify_one();
}
void Engine::follow(int token, const std::string& path) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!marks_.empty() && marks_.back().at > read_) {
            // Its sound is already waiting. That of another song is taken back.
            if (marks_.back().item.token == token) return;
            write_ = marks_.back().at;
            marks_.pop_back();
            forget();
        }
        next_ = {token, path, 0};
    }
    wake_.notify_one();
}
void Engine::pause(bool paused) {
    std::lock_guard<std::mutex> lock(mutex_);
    paused_ = paused;
}
void Engine::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        next_ = {};
        playRequest_ = false;
        stopRequest_ = true;
    }
    wake_.notify_one();
}
void Engine::hush() {
    std::lock_guard<std::mutex> lock(mutex_);
    hushUntil_ = std::chrono::steady_clock::now() + 1s;
    if (!paused_ && !marks_.empty()) journal_.note("Sound: silent for a moment, for the headphones were put in");
}
void Engine::volume(double decibels) {
    std::lock_guard<std::mutex> lock(mutex_);
    volume_ = std::pow(10, std::min(0.0, decibels) / 20);
}
void Engine::gain(GainMode mode) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mode == mode_) return;
    mode_ = mode;
    for (auto& mark : marks_) mark.scale = gainFactor(mark.tags, mode);
}
Engine::State Engine::state() {
    std::lock_guard<std::mutex> lock(mutex_);
    State now;
    now.failed = failed_;
    now.noOutput = noOutput_;
    now.rate = rate_;
    now.finished = !playRequest_ && ended_ && !next_.token && read_ == write_;
    if (playRequest_) {
        now.token = wanted_.token;
        now.ms = wanted_.ms;
        return now;
    }
    if (marks_.empty()) return now;
    const auto& mark = marks_.front();
    now.token = mark.item.token;
    now.tags = mark.tags;
    now.ms = place(mark);
    return now;
}
unsigned Engine::place(const Mark& mark) const {
    return mark.item.ms + static_cast<unsigned>((read_ - mark.at) * 1000 / static_cast<unsigned>(rate_));
}
// The current source is not needed any more.
void Engine::forget() {
    source_.reset();
    piece_.clear();
    used_ = 0;
    ended_ = true;
}

void Engine::callback(void* self, Uint8* stream, int bytes) {
    static_cast<Engine*>(self)->fill(reinterpret_cast<std::int16_t*>(stream), bytes / 4);
}
void Engine::fill(std::int16_t* out, int frames) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++calls_;
    asked_ += static_cast<unsigned>(frames);
    const auto now = std::chrono::steady_clock::now();
    // While it is opened it takes its time, also until it asks first.
    if (askedAt_ - openedAt_ > 1s) {
        pause_ = std::max(pause_, now - askedAt_);
        wait_ = std::max(wait_, now - askedAt_);
    }
    // It breaks off without a warning then, but may at least come back without a click.
    if (now - askedAt_ > 700ms) level_ = 0;
    // The output often stands still while the system changes over, and the volume may come a little later.
    if (askedAt_ < hushUntil_ && now - askedAt_ > 100ms) hushUntil_ = std::max(hushUntil_, now + 500ms);
    askedAt_ = now;
    const bool hushed = now < hushUntil_;
    soft_ = soft_ || hushed;
    if (const double all = asleep(); all - sleptBefore_ > 0.05) {
        sleptBefore_ = all;
        woke_ = true;
    }
    const double step = 1.0 / (rate_ * 0.01), rise = soft_ ? step / 40 : step;
    for (int i = 0; i < frames; ++i, out += 2) {
        // The next song begins to be the current one with its first sample.
        while (marks_.size() > 1 && marks_[1].at <= read_) marks_.pop_front();
        const double target = paused_ || fading_ || woke_ || doubtful_ || hushed || marks_.empty() ? 0 : volume_ * marks_.front().scale;
        if (read_ == write_ || (target == 0 && level_ == 0)) {
            if (read_ == write_) level_ = 0;
            out[0] = out[1] = 0;
            continue;
        }
        level_ = level_ < target ? std::min(target, level_ + rise) : std::max(target, level_ - step);
        const auto* from = &ring_[read_ % capacity_ * 2];
        // At full volume the samples of a 16-bit song come out as they are.
        for (int side = 0; side < 2; ++side)
            out[side] = static_cast<std::int16_t>(std::clamp(std::lrint(from[side] * level_ * 32768), -32768L, 32767L));
        ++read_;
    }
    if (!hushed && level_ > 0 && !marks_.empty() && level_ >= volume_ * marks_.front().scale) soft_ = false;
    if (fading_ && level_ == 0) faded_.notify_one();
    wake_.notify_one();
}

bool Engine::openDevice(int rate) {
    if (device_) return true;
    SDL_AudioSpec want{}, have{};
    want.freq = rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = static_cast<Uint16>(block_);
    // main() makes PipeWire work in blocks of 512, for chips that hold only 2048 frames, and any other
    // program may ask for small ones too. This goes before both. It counts for the streams of this process
    // only, and ends with them. Other sound systems do not know it.
    if (block_ == largeBlock) setenv("PIPEWIRE_PROPS", "{ node.force-quantum = 2048 }", 0);
    want.callback = callback;
    want.userdata = this;
    if (SDL_WasInit(SDL_INIT_AUDIO) || SDL_InitSubSystem(SDL_INIT_AUDIO) == 0)
        device_ = SDL_OpenAudioDevice(nullptr, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (!device_) {
        std::printf("Sound: %s\n", SDL_GetError());
        closeDevice();
        return false;
    }
    std::printf("Sound: %s, %d Hz, %d frames\n", SDL_GetCurrentAudioDriver(), have.freq, have.samples);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        rate_ = have.freq;
        capacity_ = static_cast<std::size_t>(rate_) * 8;
        ring_.assign(capacity_ * 2, 0);
        read_ = write_ = 0;
        level_ = 0;
        marks_.clear();
        sleptBefore_ = asleep();
        doubtful_ = false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        openedAt_ = askedAt_ = std::chrono::steady_clock::now();
        pause_ = {};
    }
    measured_ = off_ = false;
    tellServer();
    SDL_PauseAudioDevice(device_, 0);
    return true;
}
// The version of PipeWire, once, when its library came with the output. What it does after a chip ran
// empty differs between them.
void Engine::tellServer() {
    if (std::exchange(toldServer_, true)) return;
    std::ifstream maps("/proc/self/maps");
    for (std::string row; std::getline(maps, row);) {
        const auto from = row.find('/');
        if (from == row.npos || row.find("/libpipewire-0.3.so") == row.npos) continue;
        pipewire_ = true;
        void* library = SDL_LoadObject(row.substr(from).c_str());
        if (!library) return;
        using Version = const char* (*)();
        if (const auto version = reinterpret_cast<Version>(SDL_LoadFunction(library, "pw_get_library_version")))
            journal_.note(std::string("Sound server: PipeWire ") + version());
        SDL_UnloadObject(library);
        return;
    }
}
// With its driver, which looks for the sound server anew when it starts. SDL 2.0.10 crashes when it
// opens a device while the server that it knew is gone.
void Engine::closeDevice() {
    if (device_) SDL_CloseAudioDevice(device_);
    device_ = 0;
    if (SDL_WasInit(SDL_INIT_AUDIO)) SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
// The output is about to be closed. The current song goes on from here when it is open again.
void Engine::keepPlace() {
    if (playRequest_ || stopRequest_ || marks_.empty()) return;
    wanted_ = marks_.front().item;
    wanted_.ms = place(marks_.front());
    if (marks_.size() > 1) next_ = marks_.back().item;
    playRequest_ = true;
}
// After a sleep the clock of a sound chip may be wrong, so that the music is too fast or crackles. A
// driver may set the clock only when the rate changes between the families of 44.1 and 48 kHz. So
// open the output with the other one for a moment, without sound. Opening it anew also makes a sound server
// begin anew: PipeWire up to 1.2 keeps a wrong correction of its speed after the chip ran empty.
// Not with the other rate there: on every device so far PipeWire left the chip at 48 kHz, and on MustardOS
// two starts of the chip so shortly after each other made the speaker play although headphones were in.
void Engine::openAnew(std::unique_lock<std::mutex>& lock, bool stop, bool otherRate) {
    keepPlace();
    silence(lock);
    const int other = rate_ % 11025 == 0 ? 48000 : 44100;
    lock.unlock();
    closeDevice();
    // A newer sound server that lets the chip run on also keeps its rate, so the other one is only silence.
    const bool stopped = !stop || awaitStop();
    if (otherRate && !pipewire_ && (stopped || !mended_) && openDevice(other)) {
        std::this_thread::sleep_for(400ms);
        journal_.note("Sound: opened with the other rate for a moment", true);  // Shows if the chip followed.
        std::this_thread::sleep_for(100ms);
        closeDevice();
        awaitStop();
    }
    closeDevice();
    if (const auto chip = std::exchange(fast_, {})) journal_.note("Sound: the chip was " + chipRate_.raise(*chip), true);
    lock.lock();
}
// A sound server only forgets its correction when it stops the chip, which it does a moment after nobody
// plays any more. When the output is opened again before that, nothing has changed.
bool Engine::awaitStop() {
    const auto from = std::chrono::steady_clock::now();
    while (!chips_.running().empty()) {
        if (std::chrono::steady_clock::now() - from > 1s) {
            journal_.note("Sound: the chip did not stop, although the output was closed");
            return false;
        }
        std::this_thread::sleep_for(20ms);
    }
    return true;
}
// Compares how much sound the output asks for with its rate, all the time.
void Engine::checkSpeed() {
    if (!device_) return;
    // At first it fills its buffers. askedAt_ may still be from before it was opened.
    if (askedAt_ - openedAt_ < 1s) return;
    if (measuredFrom_ < openedAt_) {
        askedBefore_ = asked_;
        measuredFrom_ = askedAt_;
        wait_ = {};
    }
    const std::chrono::duration<double> time = askedAt_ - measuredFrom_;
    if (time < 4s * (block_ / smallBlock)) return;
    const bool first = !std::exchange(measured_, true);
    const double speed = static_cast<double>(asked_ - askedBefore_) / time.count() / rate_;
    // One block more or less is half a percent, so larger ones are measured for longer.
    const bool off = std::abs(speed - 1) > 0.012, wrong = std::abs(speed - 1) > 0.02 || (off && off_);
    // Where the chip tells nothing, an output that is a little slow is mostly right again by itself, as after
    // a change to the headphones. Opening it anew would only add a gap, so that has to wait. When the output
    // also made longer breaks, some sound was missing, and larger blocks help.
    const bool slow = !chips_.seen() && speed < 1 && speed > 0.95;
    const bool breaks = slow && std::chrono::duration<double>(wait_).count() > 1.8 * block_ / rate_;
    slow_ = slow && off ? slow_ + 1 : 0;
    const bool patient = slow && slow_ < (breaks ? 2 : 5);
    off_ = off;
    if (first || (wrong && ++told_ <= 20)) {
        char text[120];
        std::snprintf(text, sizeof text, "Sound: the output runs at %.1f %% of its rate (%.1f s, longest wait %.2f s)", speed * 100,
                      time.count(), std::chrono::duration<double>(wait_).count());
        journal_.note(text, first);
    }
    // Go on with the next four seconds.
    askedBefore_ = asked_;
    measuredFrom_ = askedAt_;
    wait_ = {};
    right_ = off ? 0 : right_ + 1;
    if (right_ == 15) {
        repairs_ = 4;
        told_ = 0;
    }
    if (wrong && !patient && repairs_ > 0) {
        --repairs_;
        if (breaks && block_ < largeBlock) {
            block_ = largeBlock;
            journal_.note("Sound: some of it is missing again and again, so more waits from now on", true);
        }
        wrongClock_ = true;
    }
}
// True while the clock of the system is off, by which the chip seems to be too fast.
bool Engine::checkClock(std::unique_lock<std::mutex>& lock) {
    if (!clock_.off() || !device_) return false;
    const auto now = std::chrono::steady_clock::now();
    if (clockRepairs_ > 0 && now - clockAskedAt_ > 1s) {
        --clockRepairs_;
        clockAskedAt_ = now;
        lock.unlock();
        const auto told = clock_.step();
        lock.lock();
        journal_.note(told, true);
    }
    return true;
}
// A chip that ran empty may crackle from then on without any difference in speed. On MustardOS it does
// so some twenty seconds after a sleep, when the network comes back. A newer sound server sets itself
// right, and opening the output again would only make the gap longer. There, a chip that runs empty while
// nothing else happens gets more sound to wait with, once.
bool Engine::justWoken() const {
    return sleptAt_ != std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now() - sleptAt_ < 60s;
}
void Engine::checkChips(std::unique_lock<std::mutex>& lock) {
    const auto now = std::chrono::steady_clock::now();
    if (!device_ || now - openedAt_ < 500ms || now - chipsAt_ < (justWoken() || now - openedAt_ < 10s || chips_.restless() ? 50ms : 250ms)) return;
    chipsAt_ = now;
    if (std::exchange(chipsFrom_, openedAt_) != openedAt_) chips_.forget();
    lock.unlock();  // Reading takes a moment, and the output must not wait for it.
    // At once, for it may crackle meanwhile. It may run empty some more times within a few seconds, so
    // the last repair is kept for when that is over.
    const bool restarted = chips_.restarted(mended_ || chipRepairs_ > 1 ? 200ms : 4000ms);
    // Two blocks are in the chip at times, and there has to be some room left, or it runs too fast unseen.
    const bool fits = restarted && chips_.room() >= 3 * largeBlock;
    // An older sound server goes another way, below.
    auto fast = mended_ ? chips_.tooFast() : std::nullopt;
    lock.lock();
    // Not before the last repair, which waits for seconds.
    doubtful_ = !mended_ && chipRepairs_ > 1 && (restarted || chips_.restless());
    if (fast && fastRepairs_ > 0) {
        --fastRepairs_;
        fast_ = fast;
        wrongChip_ = true;
        char text[120];
        std::snprintf(text, sizeof text, "Sound: the chip tells %d Hz but plays at %.1f %% of that, so the output is opened again", fast->rate,
                      fast->speed * 100);
        journal_.note(text, true);
        return;
    }
    if (!restarted) return;
    if (!mended_ && chipRepairs_ > 0) {
        --chipRepairs_;
        wrongChip_ = true;
        journal_.note("Sound: the chip ran empty and was started anew, so the output is opened again", true);
    } else if (block_ < largeBlock && fits && !justWoken()) {
        block_ = largeBlock;
        smallOutput_ = true;
        journal_.note("Sound: the chip ran empty and was started anew, so more sound waits from now on", true);
    } else {
        journal_.note("Sound: the chip ran empty and was started anew", mended_);
    }
}
// Fades out and throws away what waits.
void Engine::silence(std::unique_lock<std::mutex>& lock) {
    fading_ = true;
    if (device_) faded_.wait_for(lock, 300ms, [this] { return level_ == 0; });
    fading_ = false;
    level_ = 0;
    read_ = write_;
    marks_.clear();
    forget();
}
// Called without the lock, for a file may take its time.
bool Engine::begin(const Item& item) {
    auto fresh = std::make_unique<Source>();
    const bool good = fresh->open(item.path, rate_, item.ms);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!good) {
        failed_ = item.token;
        return false;
    }
    forget();
    source_ = std::move(fresh);
    ended_ = false;
    marks_.push_back({write_, item, source_->tags(), gainFactor(source_->tags(), mode_)});
    return true;
}

void Engine::run() {
    std::uint64_t seen = 0;
    auto alive = std::chrono::steady_clock::now();
    double slept = asleep();
    int goneOn = continued;
    std::chrono::steady_clock::time_point goneOnAt{};
    const auto wasHeld = [&] {
        if (const int now = continued; now != goneOn) {
            goneOn = now;
            goneOnAt = alive = std::chrono::steady_clock::now();
        }
        return std::chrono::steady_clock::now() - goneOnAt < 2s;
    };
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        const auto room = [this] { return capacity_ - static_cast<std::size_t>(write_ - read_); };
        const auto busy = [&] {
            return stopping_ || woke_ || playRequest_ || stopRequest_ || (ended_ ? next_.token != 0 : room() > capacity_ / 8);
        };  // Woken by each callback; an eighth is one second.
        wake_.wait_for(lock, justWoken() ? 25ms : 500ms, busy);
        if (stopping_) {
            silence(lock);
            break;
        }
        bool held = wasHeld();
        // A sleep that ended as it began is not counted as one, but the output stands still meanwhile.
        const double all = std::max(asleep(), slept), still = std::chrono::duration<double>(std::exchange(pause_, {})).count();
        if (woke_ || all - slept > 0.05 || still > 0.15) {
            const bool asleep = woke_ || all - slept > 0.05;
            if (!asleep && still > 0.7 && !held) {
                lock.unlock();  // The signal that tells of it may come a moment later.
                std::this_thread::sleep_for(20ms);
                lock.lock();
                held = wasHeld();
            }
            char text[120];
            std::snprintf(text, sizeof text, "Sound: the device slept for %.1f s, the output stood still for %.2f s%s", all - slept, still,
                          held && !asleep ? ", for the system had stopped the player" : "");
            journal_.note(text, true);
            if (held && !asleep) {
                // The chip only ran empty, and its clock is as it was. Opening the output anew would add a
                // second of silence. Should the speed be wrong after all, that is still noticed.
                chips_.forget();
                repairs_ = 4;
                told_ = 0;
            } else if (asleep || still > 0.7) {
                repairs_ = 4;
                chipRepairs_ = 5;
                fastRepairs_ = clockRepairs_ = 3;
                sleptAt_ = std::chrono::steady_clock::now();
                told_ = 0;
                wrongClock_ = true;
            }
            slept = all;
            // Measure without the break.
            askedBefore_ = asked_;
            measuredFrom_ = askedAt_;
            wait_ = {};
        }
        checkSpeed();
        if (checkClock(lock)) chips_.forget();
        else checkChips(lock);
        // Without an open output there is nothing to set. It is measured when it is opened.
        const bool clock = std::exchange(wrongClock_, false), chip = std::exchange(wrongChip_, false),
                   small = std::exchange(smallOutput_, false);
        if ((clock || chip || small) && device_) {
            const bool whole = (clock || chip) && !fast_;  // That one is stopped in its own way.
            openAnew(lock, whole, whole);
            woke_ = false;
            alive = std::chrono::steady_clock::now();
            continue;
        }
        woke_ = false;
        // An output that asks for nothing has died, for example during a sleep. Open it again and go on
        // from the same place.
        const auto now = std::chrono::steady_clock::now();
        // SDL itself goes on asking after an output has gone, but tells so.
        const bool gone = device_ && SDL_GetAudioDeviceStatus(device_) == SDL_AUDIO_STOPPED;
        if (!gone && (calls_ != seen || !device_)) {
            seen = calls_;
            alive = now;
        } else if (gone || now - alive > 3s) {
            keepPlace();
            lock.unlock();
            std::printf("Sound: the output is gone or stands still, and is opened again\n");
            closeDevice();
            lock.lock();
            alive = now;
            continue;
        }
        if (stopRequest_) {
            stopRequest_ = false;
            silence(lock);
            continue;
        }
        if (playRequest_) {
            silence(lock);
            if (!playRequest_) continue;  // Stopped meanwhile.
            const Item item = wanted_;
            lock.unlock();
            const bool opened = openDevice();
            lock.lock();
            noOutput_ = !opened;
            alive = std::chrono::steady_clock::now();  // It may take seconds to open.
            if (!opened) {
                // Another program may have the output for a moment.
                wake_.wait_for(lock, 1s, [&] { return stopping_ || stopRequest_ || wanted_.token != item.token; });
                continue;
            }
            lock.unlock();
            const bool good = begin(item);
            lock.lock();
            // Another song may have been chosen while this one was opened.
            if (wanted_.token == item.token) playRequest_ = false;
            if (!good) ended_ = true;
            continue;
        }
        if (ended_) {
            if (!next_.token) continue;
            const Item item = next_;
            lock.unlock();
            const bool good = begin(item);
            lock.lock();
            if (next_.token != item.token) {
                // Something else is to follow now, so this one goes again.
                if (good && !marks_.empty() && marks_.back().item.token == item.token) {
                    marks_.pop_back();
                    forget();
                }
                continue;
            }
            next_ = {};
            continue;
        }
        if (used_ < piece_.size()) {
            const auto count = std::min((piece_.size() - used_) / 2, room());
            for (std::size_t i = 0; i < count; ++i, ++write_, used_ += 2) {
                ring_[write_ % capacity_ * 2] = piece_[used_];
                ring_[write_ % capacity_ * 2 + 1] = piece_[used_ + 1];
            }
            continue;
        }
        if (room() <= capacity_ / 8 || !source_) continue;
        // The song may be taken back while it is read.
        const int token = marks_.back().item.token;
        auto source = std::move(source_);
        std::vector<float> piece;
        lock.unlock();
        const auto result = source->read(piece);
        lock.lock();
        if (ended_ || marks_.empty() || marks_.back().item.token != token) continue;
        if (result == Source::Result::Sound) {
            source_ = std::move(source);
            piece_ = std::move(piece);
            used_ = 0;
        } else {
            forget();
            if (result == Source::Result::Error) failed_ = token;
        }
    }
    lock.unlock();
    closeDevice();
}
