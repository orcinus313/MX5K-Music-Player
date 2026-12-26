#pragma once

#include <atomic>
#include <chrono>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// What the transfer screen shows.
struct TransferState {
    bool known = false;    // A browser has given the number.
    bool blocked = false;  // Too many wrong numbers.
    bool active = false;
    std::string error, pin, name;
    std::vector<std::string> addresses;
    int index = 0, total = 0, percent = 0, saved = 0;
};

// Takes songs and covers from a browser in the same network, for as long as its screen is open.
// It only adds files to the music folder: it never replaces, deletes or sends any.
class Transfer {
public:
    Transfer() = default;
    ~Transfer() { stop(); }
    Transfer(const Transfer&) = delete;
    Transfer& operator=(const Transfer&) = delete;

    void start(const std::string& root);
    void stop();
    bool running() const { return running_; }
    bool read(unsigned& revision, TransferState& state);
    // True once after files were saved and no more are coming, when the library should be read again.
    bool takeUpdate();
    // Something has arrived within the last minute.
    bool busy();

private:
    using Clock = std::chrono::steady_clock;
    struct Link {
        int fd;
        std::atomic<bool> done{false};
        std::thread thread;
    };
    struct Request {
        std::string method, path, query, token;
        long long length = -1;
        bool expects = false;
    };
    void serve();
    void answer(int fd);
    bool readHead(int fd, Request& request, std::string& rest);
    std::string login(const std::string& number);
    std::string check(const std::string& list);
    std::string receive(int fd, const Request& request, std::string rest);
    std::string store(int fd, const Request& request, const std::string& rest, const std::string& path);
    bool allowed(const std::string& token);
    long long room() const;
    template <class Change> void change(Change&& what) {
        const std::lock_guard<std::mutex> lock(mutex_);
        what(state_);
        ++revision_;
    }

    std::string root_, token_;
    int listener_ = -1, wrong_ = 0;
    bool running_ = false, unread_ = false;
    std::atomic<bool> stop_{false};
    std::mutex mutex_, upload_;  // The second is held by the one file that is being received.
    TransferState state_;
    unsigned revision_ = 0;
    Clock::time_point moved_{};
    std::list<Link> links_;
    std::thread thread_;
};
