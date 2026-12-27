#include "transfer.hpp"
#include "transfer_page.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <random>
#include <sstream>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace {
constexpr int firstPort = 8080, ports = 10;
constexpr int wrongNumbers = 10;
constexpr std::size_t maxLinks = 16;
constexpr long long reserve = 32LL << 20;  // Left free on the card for everything else.
// Files arrive in a folder of their own, so that a song is never seen before it is complete.
const char* const staging = "/.mx5kplayer-transfer";

std::string randomHex(int words) {
    std::random_device source;
    std::string text;
    char part[9];
    for (int i = 0; i < words; ++i) {
        std::snprintf(part, sizeof part, "%08x", static_cast<unsigned>(source()));
        text += part;
    }
    return text;
}
std::string randomPin() {
    std::random_device source;
    char text[8];
    std::snprintf(text, sizeof text, "%04d", std::uniform_int_distribution<int>(0, 9999)(source));
    return text;
}
// "1234@192.168.1.23" stands in for the number and the network where there is none.
std::string testSetting(bool address) {
    const char* value = std::getenv("MX5KPLAYER_TRANSFER_TEST");
    if (!value) return {};
    const std::string text = value;
    const auto at = text.find('@');
    return address ? (at == text.npos ? "" : text.substr(at + 1)) : text.substr(0, at);
}
std::vector<std::string> addresses() {
    if (const auto fixed = testSetting(true); !fixed.empty()) return {fixed};
    std::vector<std::string> wireless, others;
    ifaddrs* all = nullptr;
    if (getifaddrs(&all) != 0) return {};
    for (auto* one = all; one; one = one->ifa_next) {
        if (!one->ifa_addr || one->ifa_addr->sa_family != AF_INET) continue;
        // Tunnels are point to point, and nobody reaches the device there by accident.
        if (!(one->ifa_flags & IFF_UP) || !(one->ifa_flags & IFF_RUNNING) || (one->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT))) continue;
        char text[INET_ADDRSTRLEN];
        if (!inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(one->ifa_addr)->sin_addr, text, sizeof text)) continue;
        (std::strncmp(one->ifa_name, "wl", 2) == 0 ? wireless : others).push_back(text);
    }
    freeifaddrs(all);
    wireless.insert(wireless.end(), others.begin(), others.end());
    if (wireless.size() > 2) wireless.resize(2);
    return wireless;
}
bool validUtf8(const std::string& text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const int more = c < 0x80 ? 0 : c >= 0xc2 && c < 0xe0 ? 1 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xf0 && c < 0xf5 ? 3 : -1;
        if (more < 0 || i + more >= text.size()) return false;
        unsigned value = more ? c & (0x3f >> more) : c;
        for (int k = 1; k <= more; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xc0) != 0x80) return false;
            value = value << 6 | (next & 0x3f);
        }
        if ((more == 2 && value < 0x800) || (more == 3 && (value < 0x10000 || value > 0x10ffff)) ||
            (value >= 0xd800 && value < 0xe000) || value < 0x20 || (value >= 0x7f && value < 0xa0)) return false;
        i += more + 1;
    }
    return true;
}
std::string decoded(const std::string& text) {
    std::string out;
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && digit(text[i + 1]) >= 0 && digit(text[i + 2]) >= 0) {
            out += static_cast<char>(digit(text[i + 1]) * 16 + digit(text[i + 2]));
            i += 2;
        } else out += text[i];
    }
    return out;
}
std::string field(const std::string& query, const std::string& name) {
    std::istringstream parts(query);
    for (std::string part; std::getline(parts, part, '&');)
        if (part.compare(0, name.size() + 1, name + "=") == 0) return decoded(part.substr(name.size() + 1));
    return {};
}
// The path below the music folder, or the reason why there is none: "name" or "type".
std::string cleanPath(const std::string& raw, std::string& path) {
    path.clear();
    if (raw.empty() || raw.size() > 2000 || raw.front() == '/' || raw.back() == '/' || !validUtf8(raw)) return "name";
    std::istringstream parts(raw);
    int depth = 0;
    for (std::string part; std::getline(parts, part, '/');) {
        // A card has FAT or exFAT, which take neither these characters nor a dot or space at the end.
        for (auto& c : part) if (std::strchr("<>:\"\\|?*", c)) c = '_';
        while (!part.empty() && (part.back() == ' ' || part.back() == '.')) part.pop_back();
        // Names with a dot in front are hidden, among them what a Mac adds to each file.
        if (part.empty() || part.front() == '.' || ++depth > 12) return "name";
        path += "/" + part;
    }
    const auto dot = path.rfind('.');
    if (dot == path.npos || path.find('/', dot) != path.npos) return "type";
    std::string suffix = path.substr(dot + 1);
    for (auto& c : suffix) if (c >= 'A' && c <= 'Z') c |= 32;
    for (const char* known : {"flac", "mp3", "m4a", "aac", "ogg", "opus", "wav", "aif", "aiff", "jpg", "jpeg", "png"})
        if (suffix == known) return {};
    return "type";
}
// Empty where a file of this name can be added.
std::string taken(const std::string& file) {
    struct stat info{};
    if (lstat(file.c_str(), &info) == 0) return "exists";
    return errno == ENOENT ? "" : "name";
}
bool sendAll(int fd, const char* data, std::size_t size) {
    while (size) {
        const auto done = send(fd, data, size, MSG_NOSIGNAL);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) return false;
        data += done;
        size -= static_cast<std::size_t>(done);
    }
    return true;
}
void reply(int fd, const std::string& status, const std::string& type, const std::string& body) {
    const std::string head = "HTTP/1.1 " + status + "\r\nContent-Type: " + type + "; charset=utf-8\r\nContent-Length: " +
        std::to_string(body.size()) + "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
        "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\nContent-Security-Policy: default-src 'none'; "
        "style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; img-src data:; frame-ancestors 'none'\r\n\r\n";
    if (sendAll(fd, head.data(), head.size())) sendAll(fd, body.data(), body.size());
}
void receiveTimeout(int fd, int seconds) {
    const timeval limit{seconds, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
}
bool readBody(int fd, long long length, std::string& body) {
    char part[4096];
    while (static_cast<long long>(body.size()) < length) {
        const auto got = recv(fd, part, sizeof part, 0);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        body.append(part, static_cast<std::size_t>(got));
    }
    body.resize(static_cast<std::size_t>(length));
    return true;
}
}

void Transfer::start(const std::string& root) {
    stop();
    root_ = root;
    token_ = randomHex(4);
    wrong_ = 0;
    stop_ = false;
    running_ = true;
    TransferState fresh;
    fresh.pin = testSetting(false);
    if (fresh.pin.empty()) fresh.pin = randomPin();
    struct stat info{};
    if (root_.empty() || stat(root_.c_str(), &info) != 0 || !S_ISDIR(info.st_mode)) fresh.error = "音楽フォルダが見つかりません";
    else {
        const std::string folder = root_ + staging;
        // What a crash or an empty battery has left there.
        unlink((folder + "/part").c_str());
        rmdir(folder.c_str());
        if (mkdir(folder.c_str(), 0755) != 0) fresh.error = "音楽フォルダに書き込めません";
    }
    if (fresh.error.empty()) {
        listener_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        const int on = 1;
        if (listener_ >= 0) setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
        int port = firstPort;
        for (; listener_ >= 0 && port < firstPort + ports; ++port) {
            sockaddr_in here{};
            here.sin_family = AF_INET;
            here.sin_addr.s_addr = htonl(INADDR_ANY);
            here.sin_port = htons(static_cast<std::uint16_t>(port));
            if (bind(listener_, reinterpret_cast<sockaddr*>(&here), sizeof here) == 0 && listen(listener_, 16) == 0) break;
        }
        if (listener_ < 0 || port == firstPort + ports) {
            fresh.error = "転送を始められません";
            if (listener_ >= 0) close(listener_);
            listener_ = -1;
        } else {
            for (const auto& address : addresses()) fresh.addresses.push_back("http://" + address + ":" + std::to_string(port));
            std::printf("Transfer: waiting on port %d\n", port);
        }
    }
    if (!fresh.error.empty()) std::fprintf(stderr, "Transfer: cannot start (%s)\n", std::strerror(errno));
    change([&](TransferState& state) { state = fresh; });
    if (listener_ >= 0) thread_ = std::thread(&Transfer::serve, this);
}

void Transfer::stop() {
    if (!running_) return;
    stop_ = true;
    if (thread_.joinable()) thread_.join();  // It ends the connections too.
    if (listener_ >= 0) {
        close(listener_);
        rmdir((root_ + staging).c_str());
        std::printf("Transfer: closed, %d files saved\n", state_.saved);
    }
    listener_ = -1;
    running_ = false;
}

bool Transfer::read(unsigned& revision, TransferState& state) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    state = state_;
    return true;
}
bool Transfer::takeUpdate() {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!unread_ || (running_ && (state_.active || Clock::now() - moved_ < std::chrono::seconds(3)))) return false;
    unread_ = false;
    return true;
}
bool Transfer::busy() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return running_ && moved_ != Clock::time_point{} && Clock::now() - moved_ < std::chrono::minutes(1);
}

void Transfer::serve() {
    auto look = Clock::now();
    sockaddr_in here{};
    socklen_t size = sizeof here;
    getsockname(listener_, reinterpret_cast<sockaddr*>(&here), &size);
    const std::string port = std::to_string(ntohs(here.sin_port));
    while (!stop_) {
        pollfd waiting{listener_, POLLIN, 0};
        if (poll(&waiting, 1, 200) > 0) {
            const int fd = accept4(listener_, nullptr, nullptr, SOCK_CLOEXEC);
            if (fd >= 0 && links_.size() >= maxLinks) close(fd);
            else if (fd >= 0) {
                auto& link = links_.emplace_back();
                link.fd = fd;
                link.thread = std::thread([this, &link] {
                    answer(link.fd);
                    link.done = true;
                });
            }
        }
        for (auto link = links_.begin(); link != links_.end();) {
            if (!link->done) { ++link; continue; }
            link->thread.join();
            close(link->fd);
            link = links_.erase(link);
        }
        // The network may come, go or change while the screen is open.
        if (Clock::now() - look > std::chrono::seconds(2)) {
            look = Clock::now();
            std::vector<std::string> now;
            for (const auto& address : addresses()) now.push_back("http://" + address + ":" + port);
            bool same;
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                same = now == state_.addresses;
            }
            if (!same) change([&](TransferState& state) { state.addresses = now; });
        }
    }
    for (auto& link : links_) shutdown(link.fd, SHUT_RDWR);
    for (auto& link : links_) {
        link.thread.join();
        close(link.fd);
    }
    links_.clear();
}

bool Transfer::readHead(int fd, Request& request, std::string& rest) {
    std::string head;
    const auto until = Clock::now() + std::chrono::seconds(15);
    std::size_t end;
    char part[4096];
    while ((end = head.find("\r\n\r\n")) == head.npos) {
        if (head.size() > 16384 || Clock::now() > until || stop_) return false;
        const auto got = recv(fd, part, sizeof part, 0);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        head.append(part, static_cast<std::size_t>(got));
    }
    rest = head.substr(end + 4);
    head.resize(end);
    std::istringstream lines(head);
    std::string line, target;
    std::getline(lines, line);
    std::istringstream(line) >> request.method >> target;
    const auto mark = target.find('?');
    request.path = target.substr(0, mark);
    if (mark != target.npos) request.query = target.substr(mark + 1);
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto colon = line.find(':');
        if (colon == line.npos) continue;
        std::string name = line.substr(0, colon), value = line.substr(colon + 1);
        for (auto& c : name) if (c >= 'A' && c <= 'Z') c |= 32;
        value.erase(0, value.find_first_not_of(' '));
        if (name == "x-token") request.token = value;
        if (name == "expect") request.expects = true;
        if (name == "content-length") {
            if (value.empty() || value.size() > 15 || value.find_first_not_of("0123456789") != value.npos) return false;
            request.length = std::atoll(value.c_str());
        }
    }
    return true;
}

void Transfer::answer(int fd) {
    receiveTimeout(fd, 15);
    Request request;
    std::string rest;
    if (!readHead(fd, request, rest)) return;
    const std::string text = "text/plain";
    if (request.method == "GET" && request.path == "/") reply(fd, "200 OK", "text/html", transferPage);
    else if (request.method == "POST" && request.path == "/login" && request.length >= 0 && request.length <= 16) {
        if (!readBody(fd, request.length, rest)) return;
        const auto token = login(rest);
        reply(fd, token.size() > 8 ? "200 OK" : "403 Forbidden", text, token);
    } else if (request.method == "POST" && request.path == "/check" && request.length >= 0 && request.length <= 1 << 20) {
        if (!allowed(request.token)) reply(fd, "403 Forbidden", text, "login");
        else if (readBody(fd, request.length, rest)) reply(fd, "200 OK", text, check(rest));
    } else if (request.method == "PUT" && request.path == "/upload") {
        const auto result = allowed(request.token) ? receive(fd, request, std::move(rest)) : "login";
        if (result.empty()) return;  // The connection is gone.
        reply(fd, result == "saved" ? "200 OK" : result == "login" ? "403 Forbidden" : "409 Conflict", text, result);
    } else reply(fd, "404 Not Found", text, "");
    // A browser that is still sending would lose the answer when the connection is cut.
    shutdown(fd, SHUT_WR);
    receiveTimeout(fd, 1);
    char part[16384];
    const auto until = Clock::now() + std::chrono::seconds(2);
    while (!stop_ && Clock::now() < until && recv(fd, part, sizeof part, 0) > 0) {}
}

// The token, or the reason for none.
std::string Transfer::login(const std::string& number) {
    bool good, blocked;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        blocked = wrong_ >= wrongNumbers;
        good = !blocked && number == state_.pin;
        if (!good && !blocked && ++wrong_ >= wrongNumbers) {
            blocked = state_.blocked = true;
            ++revision_;
        }
    }
    if (good) {
        change([](TransferState& state) { state.known = true; });
        return token_;
    }
    return blocked ? "blocked" : "wrong";
}
bool Transfer::allowed(const std::string& token) {
    if (token.size() != token_.size()) return false;
    unsigned char differs = 0;
    for (std::size_t i = 0; i < token.size(); ++i) differs |= static_cast<unsigned char>(token[i] ^ token_[i]);
    return !differs;
}
long long Transfer::room() const {
    struct statvfs info{};
    if (statvfs(root_.c_str(), &info) != 0) return 0;
    return std::max(0LL, static_cast<long long>(info.f_bavail) * static_cast<long long>(info.f_frsize) - reserve);
}
// Takes one path in each line. Answers with the free room, and for each path "new" or why not.
std::string Transfer::check(const std::string& list) {
    std::string result = std::to_string(room()) + "\n", path;
    std::istringstream lines(list);
    for (std::string raw; std::getline(lines, raw);) {
        auto reason = cleanPath(raw, path);
        if (reason.empty()) reason = taken(root_ + path);
        result += (reason.empty() ? "new" : reason) + "\n";
    }
    return result;
}

std::string Transfer::receive(int fd, const Request& request, std::string rest) {
    std::string path;
    if (const auto reason = cleanPath(field(request.query, "path"), path); !reason.empty()) return reason;
    if (request.length <= 0) return "empty";
    const std::unique_lock<std::mutex> one(upload_, std::try_to_lock);
    if (!one) return "busy";
    if (const auto reason = taken(root_ + path); !reason.empty()) return reason;
    if (request.length > room()) return "space";
    if (request.expects) {
        static const std::string go = "HTTP/1.1 100 Continue\r\n\r\n";
        if (!sendAll(fd, go.data(), go.size())) return {};
    }
    change([&](TransferState& state) {
        state.active = true;
        state.name = path.substr(path.rfind('/') + 1);
        state.index = std::clamp(std::atoi(field(request.query, "n").c_str()), 0, 999999);
        state.total = std::clamp(std::atoi(field(request.query, "of").c_str()), 0, 999999);
        state.percent = 0;
        moved_ = Clock::now();
    });
    const auto result = store(fd, request, rest, path);
    change([&](TransferState& state) {
        state.active = false;
        moved_ = Clock::now();
        if (result == "saved") {
            ++state.saved;
            unread_ = true;
        }
    });
    return result;
}

std::string Transfer::store(int fd, const Request& request, const std::string& rest, const std::string& path) {
    const std::string part = root_ + staging + "/part";
    const int file = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (file < 0) return "write";
    std::string failure;
    const auto write = [&](const char* data, std::size_t size) {
        while (size) {
            const auto done = ::write(file, data, size);
            if (done < 0 && errno == EINTR) continue;
            if (done <= 0) {
                failure = errno == ENOSPC ? "space" : errno == EFBIG ? "size" : "write";
                return false;
            }
            data += done;
            size -= static_cast<std::size_t>(done);
        }
        return true;
    };
    receiveTimeout(fd, 30);
    long long have = std::min<long long>(static_cast<long long>(rest.size()), request.length), synced = 0;
    bool good = write(rest.data(), static_cast<std::size_t>(have)), cut = false;
    std::vector<char> buffer(256 * 1024);
    Clock::time_point shown{};
    while (good && have < request.length) {
        const auto want = std::min<long long>(static_cast<long long>(buffer.size()), request.length - have);
        const auto got = stop_ ? 0 : recv(fd, buffer.data(), static_cast<std::size_t>(want), 0);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) { cut = true; break; }
        good = write(buffer.data(), static_cast<std::size_t>(got));
        have += got;
        // In steps, so that the progress is that of the card and closing never waits for long.
        if (good && have - synced >= 8 << 20) {
            synced = have;
            good = fdatasync(file) == 0;
        }
        if (Clock::now() - shown > std::chrono::milliseconds(300)) {
            shown = Clock::now();
            change([&](TransferState& state) {
                state.percent = static_cast<int>(have * 100 / request.length);
                moved_ = shown;
            });
        }
    }
    if (good && !cut) good = fsync(file) == 0;
    if (close(file) != 0) good = false;
    if (!good || cut) {
        unlink(part.c_str());
        return cut ? "" : failure.empty() ? "write" : failure;
    }
    // Folders only now, so that a transfer that was cut leaves none behind.
    for (auto slash = path.find('/', 1); slash != path.npos; slash = path.find('/', slash + 1))
        if (mkdir((root_ + path.substr(0, slash)).c_str(), 0755) != 0 && errno != EEXIST) failure = errno == ENOSPC ? "space" : "name";
    if (failure.empty()) failure = taken(root_ + path);
    if (failure.empty() && rename(part.c_str(), (root_ + path).c_str()) != 0) failure = "name";
    if (failure.empty()) return "saved";
    unlink(part.c_str());
    return failure;
}
