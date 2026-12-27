#include "collections.hpp"
#include "media.hpp"
#include "storage.hpp"

#include <algorithm>
#include <cerrno>
#include <sys/stat.h>
#include <fstream>
#include <sstream>
#include <utility>

namespace {
std::string hex(const std::string& value) {
    static constexpr char digits[] = "0123456789abcdef";
    if (value.empty()) return "-";
    std::string result;
    for (unsigned char c : value) {
        result += digits[c >> 4];
        result += digits[c & 15];
    }
    return result;
}
bool decode(const std::string& input, std::string& result) {
    if (input == "-") return true;
    const std::string digits = "0123456789abcdef";
    if (input.size() % 2 || input.size() > 32768) return false;
    for (std::size_t i = 0; i < input.size(); i += 2) {
        const auto hi = digits.find(input[i]), lo = digits.find(input[i + 1]);
        if (hi > 15 || lo > 15 || (hi == 0 && lo == 0)) return false;
        result += static_cast<char>(hi * 16 + lo);
    }
    return true;
}
}
bool validPlaylistName(const std::string& name) {
    return !name.empty() && name.size() <= 180 && name.find_first_not_of(" 　") != std::string::npos &&
           name.front() != '.' && name.front() != ' ' && name.back() != ' ' &&
           name.find_first_of("/\\:*?\"<>|") == std::string::npos &&
           std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }) &&
           validText(name) == name;
}
FavoriteStore::FavoriteStore(std::string path) : path_(std::move(path)) {
    if (path_.empty()) { writable_ = false; return; }
    struct stat state{};
    if (lstat(path_.c_str(), &state) != 0) {
        writable_ = errno == ENOENT;
        return;
    }
    if (!S_ISREG(state.st_mode)) { writable_ = false; return; }
    std::ifstream file(path_);
    if (!file) { writable_ = false; return; }
    std::string line;
    std::map<std::string, std::string> loaded;
    if (!std::getline(file, line) || line != "MX5K-FAVORITES-1") { writable_ = false; return; }
    while (std::getline(file, line)) {
        std::istringstream row(line);
        std::string uri, trackId, a, b, extra;
        if (!(row >> a >> b) || row >> extra || !decode(a, uri) || uri.empty() || !decode(b, trackId) ||
            !loaded.emplace(uri, trackId).second || loaded.size() > 50000) {
            writable_ = false;
            return;
        }
    }
    values_ = std::move(loaded);
}
bool FavoriteStore::contains(const std::string& uri, const std::string& trackId) const {
    const auto item = values_.find(uri);
    return item != values_.end() &&
           (item->second.empty() || trackId.empty() || item->second == trackId);
}
bool FavoriteStore::toggle(const std::string& uri, const std::string& trackId) {
    if (!writable_ || uri.empty() || uri.size() > 16384 || trackId.size() > 16384) return false;
    const bool remove = contains(uri, trackId);
    if (!remove && values_.size() >= 50000 && !values_.count(uri)) return false;
    std::string output = "MX5K-FAVORITES-1\n";
    for (const auto& [key, id] : values_)
        if (key != uri) output += hex(key) + ' ' + hex(id) + '\n';
    if (!remove) output += hex(uri) + ' ' + hex(trackId) + '\n';
    if (!replaceFile(path_, output)) return false;
    if (remove) values_.erase(uri);
    else values_[uri] = trackId;
    return true;
}

