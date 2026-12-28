#pragma once
// Wi-Fi, for as long as it is needed: finds networks, connects to one, and sets the clock when asked. The radio is
// off at any other time. Networks that have worked are kept in the settings, never on the music card, with the key
// that is made from the password and not with the password itself.
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct WifiNetwork {
    std::string name;  // The bytes that it sends out.
    int signal = -100;
    bool open = false, known = false;
    bool usable = true;  // Not one for companies, and not one with WPA3 only.
    bool operator==(const WifiNetwork& o) const {
        return name == o.name && signal == o.signal && open == o.open && known == o.known && usable == o.usable;
    }
};
struct WifiState {
    enum class Stage { Off, Starting, Searching, Choosing, Connecting, Connected, Failed } stage = Stage::Off;
    enum class Clock { Idle, Asking, Set, Failed } clock = Clock::Idle;
    std::string name, error;  // Of the network that is meant.
    std::vector<WifiNetwork> networks;
    bool operator==(const WifiState& o) const {
        return stage == o.stage && clock == o.clock && name == o.name && error == o.error && networks == o.networks;
    }
};

class Wifi {
public:
    explicit Wifi(std::string file);
    ~Wifi();
    Wifi(const Wifi&) = delete;
    Wifi& operator=(const Wifi&) = delete;
    void start();
    void stop();
    // Until the radio is off, after stop().
    void wait(int ms);
    // With an empty password: an open network, or one that is known.
    void join(const std::string& name, const std::string& password);
    void forget(const std::string& name);
    // Back to the list.
    void leave();
    // Asks a server for the time, as soon as there is a network.
    void setClock();
    bool read(unsigned& revision, WifiState& state);

private:
    class Link;  // The talk with wpa_supplicant.
    struct Order { enum class What { Join, Forget, Leave, Clock } what; std::string name, password; };

    void run();
    void work(Link& link);
    void push(Order order);
    void tell(const WifiState& state);
    void load();
    void save();
    bool wanted() { std::lock_guard<std::mutex> lock(mutex_); return on_ && !ending_; }
    bool undisturbed() { std::lock_guard<std::mutex> lock(mutex_); return on_ && !ending_ && orders_.empty(); }

    const std::string file_;
    std::map<std::string, std::string> known_;  // The key by the name; "open" without one. Used by the thread only.
    std::string last_;  // The one that was used last. It is taken again before any other.
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Order> orders_;
    WifiState state_;
    unsigned revision_ = 0;
    bool on_ = false, ending_ = false, idle_ = true;
    std::thread thread_;
};
