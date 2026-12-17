#include "storage.hpp"

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <unistd.h>

bool replaceFile(const std::string& path, const std::string& contents) {
    if (path.empty()) return false;
    std::string tmp = path + ".XXXXXX";
    const int fd = mkstemp(tmp.data());
    if (fd < 0) return false;
    std::size_t offset = 0;
    while (offset < contents.size()) {
        const auto written = write(fd, contents.data() + offset, contents.size() - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) break;
        offset += static_cast<std::size_t>(written);
    }
    const bool written = offset == contents.size() && fsync(fd) == 0;
    const bool closed = close(fd) == 0;
    if (written && closed && rename(tmp.c_str(), path.c_str()) == 0) return true;
    unlink(tmp.c_str());
    return false;
}
bool loadTopLayout(const std::string& path, bool fallback) {
    std::ifstream file(path);
    char buffer[64]{};
    file.getline(buffer, sizeof(buffer));
    if (!file || file.peek() != std::char_traits<char>::eof()) return fallback;
    const std::string row(buffer);
    return row == "layout=top" ? true : row == "layout=left" ? false : fallback;
}

