#include "engine.hpp"

#include <pthread.h>
#include <sched.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

using namespace std::chrono_literals;

Engine::Engine() : reader_(&Engine::read, this), writer_(&Engine::write, this) {}
Engine::~Engine() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    readerWake_.notify_all();
    writerWake_.notify_all();
    reader_.join();
    writer_.join();
}

void Engine::play(int token, const std::string& path, unsigned ms, double albumGain) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        wanted_ = {token, path, ms, albumGain};
        next_ = {};
        failed_ = 0;
        playRequest_ = true;
        stopRequest_ = false;
        paused_ = false;
        ++epoch_;
    }
    readerWake_.notify_one();
    writerWake_.notify_one();
}
void Engine::follow(int token, const std::string& path, double albumGain) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!playRequest_ && marks_.size() > 1 && marks_.back().at > read_) {
            // Its sound is already waiting. That of another song is taken back.
            if (marks_.back().item.token == token) return;
            write_ = marks_.back().at;
            marks_.pop_back();
            forget();
        } else if (opening_ && opening_ != token && !playRequest_ && !marks_.empty()) {
            forget();
        } else if (opening_ && opening_ == token) {
            return;
        }
        next_ = {token, path, 0, albumGain};
    }
    readerWake_.notify_one();
}
void Engine::pause(bool paused) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = paused;
    }
    writerWake_.notify_one();
}
void Engine::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        next_ = {};
        playRequest_ = false;
        stopRequest_ = true;
        ++epoch_;
    }
    readerWake_.notify_one();
    writerWake_.notify_one();
}
// The driver is silent for half a second itself, while the outputs change.
void Engine::hush() {
    std::lock_guard<std::mutex> lock(mutex_);
    hushUntil_ = Clock::now() + 700ms;
}
void Engine::volume(double decibels) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        volume_ = std::min(0.0, decibels);
    }
    writerWake_.notify_one();
}
void Engine::route(bool external, double decibels) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        external_ = external;
        volume_ = std::min(0.0, decibels);
        found_ = false;
        next_ = {};
        playRequest_ = false;
        read_ = write_;
        marks_.clear();
        filling_ = true;
        level_ = 0;
        forget();
    }
    writerWake_.notify_one();
}
void Engine::gain(GainMode mode) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mode == mode_) return;
    mode_ = mode;
    for (auto& mark : marks_) mark.gain = 20 * std::log10(gainFactor(mark.tags, mode, mark.item.albumGain));
}
Engine::State Engine::state() {
    std::lock_guard<std::mutex> lock(mutex_);
    State now;
    now.failed = failed_;
    now.noOutput = noOutput_;
    now.rate = outRate_;
    now.bits = outBits_;
    now.finished = !playRequest_ && ended_ && !next_.token && !opening_ && read_ == write_;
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
    now.exact = mark.exact && outRate_ == mark.rate && (!soft_ || wanted() >= 0) && static_cast<int>(mark.tags.bits) <= outBits_;
    return now;
}
unsigned Engine::place(const Mark& mark) const {
    return mark.item.ms + static_cast<unsigned>((read_ - mark.at) * 1000 / static_cast<unsigned>(mark.rate));
}
// What is being read is not needed any more.
void Engine::forget() {
    ++epoch_;
    ended_ = true;
}
// Decibels for the chip, with the ReplayGain of the current song.
double Engine::wanted() const { return volume_ + (marks_.empty() ? 0 : marks_.front().gain); }
std::size_t Engine::room() const {
    const auto rate = marks_.empty() ? 48000 : marks_.back().rate;
    const auto most = std::min(capacity, static_cast<std::size_t>(rate) * 8), waits = static_cast<std::size_t>(write_ - read_);
    return waits < most ? most - waits : 0;
}

// Fades out and throws away what waits.
void Engine::silence(std::unique_lock<std::mutex>& lock) {
    fading_ = true;
    writerWake_.notify_one();
    if (running_) faded_.wait_for(lock, 500ms, [this] { return level_ == 0 || !running_; });
    fading_ = false;
    level_ = 0;
    read_ = write_;
    marks_.clear();
    filling_ = true;
    ended_ = true;
}
// The song begins behind what waits already.
bool Engine::begin(std::unique_lock<std::mutex>& lock, const Item& item) {
    opening_ = item.token;
    const auto epoch = ++epoch_;
    lock.unlock();
    // The rates are known when the chip is there. Until then nothing can be heard anyway.
    for (int i = 0; i < 50 && !found_; ++i) std::this_thread::sleep_for(20ms);
    auto fresh = std::make_unique<Source>();
    std::vector<int> rates;
    if (found_) {
        std::lock_guard<std::mutex> guard(mutex_);
        rates = rates_;
    }
    const bool good = fresh->open(item.path, [rates](int rate) { return rates.empty() ? rate : Output::rateFor(rates, rate); }, item.ms);
    lock.lock();
    opening_ = 0;
    if (epoch != epoch_) return false;
    if (!good) {
        failed_ = item.token;
        return false;
    }
    source_ = std::move(fresh);
    ended_ = false;
    marks_.push_back({write_, item, source_->tags(), 20 * std::log10(gainFactor(source_->tags(), mode_, item.albumGain)), source_->rate(), source_->exact()});
    return true;
}
void Engine::read() {
    std::vector<std::int32_t> piece;
    std::size_t used = 0;
    unsigned of = 0;  // The epoch of the source.
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        const auto busy = [&] {
            return stopping_ || playRequest_ || stopRequest_ || (ended_ ? next_.token != 0 : room() > capacity / 64);
        };
        readerWake_.wait(lock, busy);
        if (stopping_) break;
        if (stopRequest_ || playRequest_) {
            silence(lock);
            stopRequest_ = false;
            piece.clear();
            used = 0;
            if (!playRequest_) { source_.reset(); continue; }
            playRequest_ = false;
            if (begin(lock, Item(wanted_))) of = epoch_;
            continue;
        }
        if (ended_) {
            piece.clear();
            used = 0;
            if (begin(lock, std::exchange(next_, {}))) of = epoch_;
            continue;
        }
        if (used * 2 >= piece.size()) {
            piece.clear();
            used = 0;
            lock.unlock();
            const auto result = source_->read(piece);
            lock.lock();
            if (of != epoch_) { piece.clear(); continue; }
            if (result != Source::Result::Sound) {
                if (result == Source::Result::Error) failed_ = marks_.empty() ? 0 : marks_.back().item.token;
                ended_ = true;
                writerWake_.notify_one();
                continue;
            }
        }
        std::size_t count = std::min(piece.size() / 2 - used, room());
        while (count > 0) {
            const auto at = static_cast<std::size_t>(write_ % capacity), run = std::min(count, capacity - at);
            std::copy_n(piece.data() + used * 2, run * 2, ring_.data() + at * 2);
            write_ += run;
            used += run;
            count -= run;
        }
        if (filling_) writerWake_.notify_one();
    }
    source_.reset();
}

// Copies what is to be heard next. Returns fewer frames when a song with another rate begins, or 0 when the
// sound has ended.
int Engine::mix(std::int32_t* out, int frames) {
    const double step = 1.0 / (outRate_ * 0.01);
    const bool hushed = Clock::now() < hushUntil_;
    int done = 0;
    while (done < frames) {
        // The next song begins to be the current one with its first sample.
        while (marks_.size() > 1 && marks_[1].at <= read_) marks_.pop_front();
        const auto waits = static_cast<std::size_t>(write_ - read_);
        if (filling_ && (ended_ || waits > static_cast<std::size_t>(outRate_) / 4)) filling_ = false;
        const bool quiet = paused_ || fading_ || hushed || marks_.empty();
        const double target = quiet ? 0 : soft_ ? std::pow(10, std::min(0.0, wanted()) / 20) : 1;
        if (!marks_.empty() && marks_.front().rate != outRate_) {
            level_ = 0;
            break;
        }
        if (!waits || filling_ || (target == 0 && level_ == 0)) {
            if (!waits && !ended_) filling_ = true;
            level_ = 0;
            std::fill_n(out + done * 2, (frames - done) * 2, 0);
            done = frames;
            break;
        }
        // Fading in is for places within a song. From its beginning on it is played as it is.
        if (level_ == 0 && marks_.front().at == read_ && marks_.front().item.ms == 0) level_ = target;
        auto count = std::min({static_cast<std::size_t>(frames - done), waits, capacity - static_cast<std::size_t>(read_ % capacity)});
        if (marks_.size() > 1) count = std::min(count, static_cast<std::size_t>(marks_[1].at - read_));
        const auto* from = ring_.data() + read_ % capacity * 2;
        auto* to = out + done * 2;
        if (level_ == 1 && target == 1) {
            std::copy_n(from, count * 2, to);  // As it is in the file.
        } else {
            for (std::size_t i = 0; i < count; ++i) {
                level_ = level_ < target ? std::min(target, level_ + step) : std::max(target, level_ - step);
                // Silent now: the rest of the song waits.
                if (level_ == 0 && target == 0) { count = i; break; }
                to[i * 2] = static_cast<std::int32_t>(std::lrint(from[i * 2] * level_));
                to[i * 2 + 1] = static_cast<std::int32_t>(std::lrint(from[i * 2 + 1] * level_));
                if (level_ == 1 && target == 1) { count = i + 1; break; }
            }
        }
        read_ += count;
        done += static_cast<int>(count);
    }
    if (level_ == 0) faded_.notify_all();
    return done;
}
void Engine::write() {
    // Before everything else, so that drawing the screen or reading a card is not heard.
    sched_param first{};
    first.sched_priority = 20;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &first) != 0) journal_.note("Sound: no priority");
    std::vector<std::int32_t> chunk;
    auto heard = Clock::now();  // When there was something to hear last.
    double gain = 0, nextGain = 0;  // The ReplayGain in the chip, and that of the song that is on its way there.
    Clock::time_point gainAt{};
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
        if (!found_) {
            const bool external = external_;
            lock.unlock();
            output_.forget();
            const bool good = output_.find(external);
            lock.lock();
            running_ = false;
            faded_.notify_all();
            outRate_ = outBits_ = 0;
            if (stopping_) break;
            if (external != external_) continue;
            if (!good) {
                noOutput_ = playRequest_ || !marks_.empty() || opening_;
                writerWake_.wait_for(lock, 300ms, [&] { return stopping_ || external != external_; });
                continue;
            }
            rates_ = output_.rates();
            soft_ = !output_.hasVolume();
            noOutput_ = false;
            found_ = true;
        }
        const auto sounds = [this] {
            const bool waits = !marks_.empty() && write_ > read_ && !paused_;
            return waits && (ended_ || !filling_ || write_ - read_ > static_cast<std::uint64_t>(marks_.front().rate) / 4);
        };
        if (!output_.isOpen()) {
            running_ = false;
            faded_.notify_all();
            writerWake_.wait(lock, [&] { return stopping_ || !found_ || sounds(); });
            if (stopping_) break;
            if (!found_) continue;
            const int rate = marks_.front().rate;
            gain = nextGain = marks_.front().gain;
            const double level = volume_ + gain;
            lock.unlock();
            const bool set = output_.volume(level);  // Before the first sound.
            const bool good = output_.open(rate);
            lock.lock();
            soft_ = !set;
            noOutput_ = !good;
            outRate_ = good ? rate : 0;
            outBits_ = good ? output_.bits() : 0;
            if (!good) {
                journal_.note("Sound: the chip cannot be opened with " + std::to_string(rate) + " Hz");
                writerWake_.wait_for(lock, 1s, [this] { return stopping_ || !found_; });
                found_ = false;  // It may have gone.
                continue;
            }
            running_ = true;
            level_ = 0;
            heard = Clock::now();
        }
        if (!found_) continue;  // Another output is wanted.
        const auto now = Clock::now();
        chunk.resize(static_cast<std::size_t>(output_.period()) * 2);
        const int count = mix(chunk.data(), output_.period());
        const bool changes = count < output_.period();  // The next song has another rate.
        // The volume follows a button at once, but ReplayGain when the last song has left the chip.
        if (!changes && !marks_.empty() && marks_.front().gain != nextGain) {
            nextGain = marks_.front().gain;
            gainAt = now + std::chrono::milliseconds((output_.delay() + count) * 1000 / output_.rate());
        }
        if (now >= gainAt) gain = nextGain;
        const double level = volume_ + gain;
        if (level_ > 0) heard = now;
        const bool rests = level_ == 0 && now - heard > 5s;
        const bool stops = stopping_ && level_ == 0;
        if (room() > capacity / 64) readerWake_.notify_one();
        lock.unlock();
        if (stops) {
            output_.drain();
            lock.lock();
            break;
        }
        output_.volume(level);  // Does nothing when it is the same.
        const int empty = count > 0 ? output_.write(chunk.data(), count) : 0;
        if (empty > 0) journal_.note("Sound: the chip ran empty", true);
        if (empty < 0) journal_.note("Sound: the chip does not answer, so it is opened again");
        // After some seconds of silence the chip and its amplifier are switched off.
        if (changes) output_.drain();
        if (changes || rests || empty < 0) output_.close();
        lock.lock();
        if (!output_.isOpen() && !changes) outRate_ = outBits_ = 0;
    }
    running_ = false;
    faded_.notify_all();
    lock.unlock();
    output_.close();
}
