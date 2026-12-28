#include "wifi.hpp"
#include "script.hpp"

extern "C" {
#include <libavutil/hmac.h>
}
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <utility>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
constexpr const char* program = "/usr/sbin/mx5k-wifi";
constexpr const char* theirs = "/run/wpa_supplicant/wlan0";
constexpr const char* ours = "/run/mx5k-wifi.socket";

std::string hex(const std::string& bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string text;
    for (const unsigned char c : bytes) { text += digits[c >> 4]; text += digits[c & 15]; }
    return text;
}
std::string unhex(const std::string& text) {
    std::string bytes;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) bytes += static_cast<char>(std::strtol(text.substr(i, 2).c_str(), nullptr, 16));
    return bytes;
}
// Names come with what is no letter written as \xe3 and the like.
std::string plain(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 >= text.size()) { out += text[i]; continue; }
        const char next = text[++i];
        if (next == 'x' && i + 2 < text.size()) { out += unhex(text.substr(i + 1, 2)); i += 2; }
        else out += next == 'n' ? '\n' : next == 'r' ? '\r' : next == 't' ? '\t' : next == 'e' ? '\033' : next;
    }
    return out;
}
// PBKDF2 with SHA-1, as WPA2 has it. Empty when it cannot be made.
std::string keyOf(const std::string& name, const std::string& password) {
    AVHMAC* hmac = av_hmac_alloc(AV_HMAC_SHA1);
    if (!hmac) return {};
    std::string key;
    for (unsigned char block = 1; block <= 2; ++block) {
        std::array<std::uint8_t, 20> part{}, sum{};
        const std::string first = name + std::string{0, 0, 0, static_cast<char>(block)};
        const auto once = [&](const void* data, std::size_t size) {
            av_hmac_calc(hmac, static_cast<const std::uint8_t*>(data), static_cast<unsigned>(size),
                         reinterpret_cast<const std::uint8_t*>(password.data()), static_cast<unsigned>(password.size()), part.data(), part.size());
        };
        once(first.data(), first.size());
        sum = part;
        for (int i = 1; i < 4096; ++i) {
            const auto before = part;
            once(before.data(), before.size());
            for (std::size_t b = 0; b < sum.size(); ++b) sum[b] ^= part[b];
        }
        key.append(reinterpret_cast<const char*>(sum.data()), sum.size());
    }
    av_hmac_free(hmac);
    key.resize(32);
    return hex(key);
}
}

class Wifi::Link {
public:
    ~Link() { close(); }
    bool open() {
        close();
        fd_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        if (fd_ < 0) return false;
        unlink(ours);
        const auto address = [](const char* path) {
            sockaddr_un a{};
            a.sun_family = AF_UNIX;
            std::strncpy(a.sun_path, path, sizeof a.sun_path - 1);
            return a;
        };
        const auto here = address(ours), there = address(theirs);
        return bind(fd_, reinterpret_cast<const sockaddr*>(&here), sizeof here) == 0 &&
               connect(fd_, reinterpret_cast<const sockaddr*>(&there), sizeof there) == 0 && ask("PING") == "PONG\n";
    }
    std::string ask(const std::string& what) {
        char old[16];
        while (recv(fd_, old, sizeof old, MSG_DONTWAIT) >= 0) {}  // An answer that came too late.
        if (send(fd_, what.data(), what.size(), 0) < 0) return {};
        pollfd waits{fd_, POLLIN, 0};
        if (poll(&waits, 1, 5000) <= 0) return {};
        std::string answer(32768, 0);
        const auto got = recv(fd_, answer.data(), answer.size(), 0);
        answer.resize(static_cast<std::size_t>(std::max<ssize_t>(0, got)));
        return answer;
    }
    bool order(const std::string& what) { return ask(what) == "OK\n"; }
    std::vector<WifiNetwork> found() {
        std::map<std::string, WifiNetwork> all;
        std::istringstream rows(ask("SCAN_RESULTS"));
        std::string row;
        std::getline(rows, row);
        while (std::getline(rows, row)) {
            std::istringstream parts(row);
            std::string address, frequency, signal, flags, name;
            if (!std::getline(parts, address, '\t') || !std::getline(parts, frequency, '\t') || !std::getline(parts, signal, '\t') ||
                !std::getline(parts, flags, '\t') || !std::getline(parts, name)) continue;
            WifiNetwork one;
            one.name = plain(name);
            if (one.name.empty() || one.name.find_first_not_of('\0') == one.name.npos) continue;  // Hidden.
            one.signal = std::atoi(signal.c_str());
            const auto has = [&](const char* word) { return flags.find(word) != flags.npos; };
            one.open = !has("WPA") && !has("WEP") && !has("RSN") && !has("OWE");
            one.usable = one.open || has("PSK");
            auto& best = all[one.name];
            if (best.name.empty() || one.signal > best.signal) best = one;
        }
        std::vector<WifiNetwork> list;
        for (auto& [name, one] : all) list.push_back(std::move(one));
        std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.signal > b.signal; });
        if (list.size() > 40) list.resize(40);
        return list;
    }
    bool begin(const std::string& name, const std::string& key) {
        ask("REMOVE_NETWORK all");
        auto id = ask("ADD_NETWORK");
        while (!id.empty() && id.back() == '\n') id.pop_back();
        if (id.empty() || id.find_first_not_of("0123456789") != id.npos) return false;
        const auto set = [&](const std::string& what) { return order("SET_NETWORK " + id + " " + what); };
        return set("ssid " + hex(name)) && (key == "open" ? set("key_mgmt NONE") : set("key_mgmt WPA-PSK") && set("psk " + key)) &&
               order("SELECT_NETWORK " + id);
    }
    bool connected() { return ask("STATUS").find("wpa_state=COMPLETED\n") != std::string::npos; }
    // What happens after a password that was not the right one.
    bool refused() { return ask("LIST_NETWORKS").find("TEMP-DISABLED") != std::string::npos; }

private:
    void close() {
        if (fd_ < 0) return;
        ::close(fd_);
        unlink(ours);
        fd_ = -1;
    }
    int fd_ = -1;
};

Wifi::Wifi(std::string file) : file_(std::move(file)), thread_(&Wifi::run, this) {}
Wifi::~Wifi() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ending_ = true;
    }
    wake_.notify_all();
    thread_.join();
}
void Wifi::start() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (on_) return;
        on_ = true;
        idle_ = false;
        orders_.clear();
        state_ = {};
        state_.stage = WifiState::Stage::Starting;
        ++revision_;
    }
    wake_.notify_all();
}
void Wifi::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        on_ = false;
        state_ = {};
        ++revision_;
    }
    wake_.notify_all();
}
void Wifi::wait(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    wake_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return idle_; });
}
void Wifi::push(Order order) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (on_ && orders_.size() < 8) orders_.push_back(std::move(order));
    }
    wake_.notify_all();
}
void Wifi::join(const std::string& name, const std::string& password) { push({Order::What::Join, name, password}); }
void Wifi::forget(const std::string& name) { push({Order::What::Forget, name, {}}); }
void Wifi::leave() { push({Order::What::Leave, {}, {}}); }
void Wifi::setClock() { push({Order::What::Clock, {}, {}}); }
bool Wifi::read(unsigned& revision, WifiState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    state = state_;
    return true;
}
void Wifi::tell(const WifiState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on_ || state == state_) return;
    // The log is on the music card, so it does not tell the names.
    using Stage = WifiState::Stage;
    if (state.stage != state_.stage)
        std::printf("Wi-Fi: %s\n", state.stage == Stage::Searching ? "searching" : state.stage == Stage::Choosing ? "waits for a choice" :
                    state.stage == Stage::Connecting ? "connecting" : state.stage == Stage::Connected ? "connected" : "cannot be used");
    state_ = state;
    ++revision_;
}
void Wifi::load() {
    known_.clear();
    last_.clear();
    std::ifstream file(file_);
    for (std::string name, key; file >> name >> key;)
        if (name == "last") last_ = unhex(key);  // No name in hexadecimal digits.
        else known_[unhex(name)] = key;
}
// Nobody else may read it.
void Wifi::save() {
    std::string text;
    for (const auto& [name, key] : known_) text += hex(name) + " " + key + "\n";
    if (known_.count(last_)) text += "last " + hex(last_) + "\n";
    const std::string fresh = file_ + ".new";
    unlink(fresh.c_str());
    const int fd = ::open(fresh.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return;
    const bool good = ::write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size()) && fsync(fd) == 0;
    ::close(fd);
    if (!good || rename(fresh.c_str(), file_.c_str()) != 0) unlink(fresh.c_str());
}
void Wifi::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        idle_ = true;
        wake_.notify_all();
        wake_.wait(lock, [this] { return on_ || ending_; });
        if (ending_) return;
        idle_ = false;
        lock.unlock();
        {
            Link link;
            if (runScript(program, "start", [this] { return wanted(); }) && link.open()) {
                load();
                work(link);
            }
            if (wanted()) {
                WifiState state;
                state.stage = WifiState::Stage::Failed;
                tell(state);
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
// Until it is not wanted any more, or wpa_supplicant has gone.
void Wifi::work(Link& link) {
    using Stage = WifiState::Stage;
    WifiState state;
    state.stage = Stage::Searching;
    tell(state);
    std::string key;  // Of the network that is being tried.
    bool byItself = true, wantsClock = false;
    Clock::time_point begun = Clock::now(), searched{}, answered = Clock::now();
    const auto begin = [&](const std::string& name, const std::string& with) {
        state.name = name;
        state.error.clear();
        key = with;
        begun = Clock::now();
        state.stage = Stage::Connecting;
        if (key.empty() || !link.begin(name, key)) {
            state.stage = Stage::Choosing;
            state.error = "このWi-Fiにつなげませんでした";
        }
    };
    const auto mark = [&] { for (auto& one : state.networks) one.known = known_.count(one.name) != 0; };
    while (wanted()) {
        std::deque<Order> orders;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait_for(lock, state.stage == Stage::Connected ? 1000ms : 300ms, [this] { return !on_ || ending_ || !orders_.empty(); });
            orders.swap(orders_);
        }
        for (const auto& order : orders) {
            const auto saved = known_.find(order.name);
            switch (order.what) {
            case Order::What::Join:
                byItself = false;
                begin(order.name, !order.password.empty() ? keyOf(order.name, order.password) : saved != known_.end() ? saved->second : "open");
                break;
            case Order::What::Forget:
                if (saved != known_.end()) { known_.erase(saved); save(); }
                mark();
                break;
            case Order::What::Leave:
                byItself = false;
                link.ask("REMOVE_NETWORK all");
                state.stage = Stage::Choosing;
                state.clock = WifiState::Clock::Idle;
                state.error.clear();
                break;
            case Order::What::Clock: wantsClock = true; break;
            }
        }
        const auto now = Clock::now();
        if (link.ask("PING") == "PONG\n") answered = now;
        else if (now - answered > 5s) return;
        if (state.stage == Stage::Searching || state.stage == Stage::Choosing) {
            if (now - searched > (state.stage == Stage::Searching ? 3s : 10s)) {
                searched = now;
                link.ask("SCAN");
            }
            if (auto list = link.found(); !list.empty()) state.networks = std::move(list);
            mark();
            // The one that was used last. After some seconds without it the nearest that is known, or else the user chooses.
            const auto last = std::find_if(state.networks.begin(), state.networks.end(), [&](const auto& one) { return one.known && one.usable && one.name == last_; });
            const auto here = last != state.networks.end() ? last :
                std::find_if(state.networks.begin(), state.networks.end(), [](const auto& one) { return one.known && one.usable; });
            const bool settled = last != state.networks.end() || !known_.count(last_) || now - begun > 4s;
            if (byItself && settled && here != state.networks.end()) { byItself = false; begin(here->name, known_[here->name]); }
            else if (state.stage == Stage::Searching && now - begun > (state.networks.empty() ? 12s : 4s)) { byItself = false; state.stage = Stage::Choosing; }
        } else if (state.stage == Stage::Connecting) {
            const bool refused = key != "open" && link.refused();
            if (link.connected()) {
                if (runScript(program, "address", [this] { return wanted(); })) {
                    state.stage = Stage::Connected;
                    known_[state.name] = key;
                    last_ = state.name;
                    save();
                } else {
                    state.error = "Wi-Fiからアドレスをもらえませんでした";
                }
            } else if (refused) state.error = "パスワードが違うようです";
            else if (now - begun > 25s) state.error = "このWi-Fiにつなげませんでした";
            if (!state.error.empty()) {
                link.ask("REMOVE_NETWORK all");
                state.stage = Stage::Choosing;
            }
        } else if (wantsClock) {
            wantsClock = false;
            state.clock = WifiState::Clock::Asking;
            tell(state);
            const bool good = runScript(program, "clock", [this] { return undisturbed(); });
            if (!good && !undisturbed()) state.clock = WifiState::Clock::Idle;  // Another network is wanted.
            else {
                state.clock = good ? WifiState::Clock::Set : WifiState::Clock::Failed;
                std::printf("Clock: %s\n", good ? "set" : "no answer from the servers");
            }
        }
        tell(state);
    }
}
