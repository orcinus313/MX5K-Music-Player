#include "folders.hpp"
#include "source.hpp"
#include "storage.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <utility>

namespace fs = std::filesystem;
namespace {
std::string real(const std::string& path) {
    std::error_code error;
    const auto full = fs::canonical(path, error);
    return error || !fs::is_directory(full, error) ? "" : full.string();
}
// Looks at no more than some thousand files, for the folder may be a large one without any song.
bool hasSongs(const std::string& path) {
    std::error_code error;
    int seen = 0;
    for (fs::recursive_directory_iterator it(path, fs::directory_options::skip_permission_denied, error), end;
         !error && it != end && ++seen < 5000; it.increment(error)) {
        const auto name = it->path().filename().string();
        std::error_code kind;
        if (it->is_directory(kind)) {
            if (name[0] == '.' || it.depth() > 8) it.disable_recursion_pending();
        } else if (isMusicFile(name)) return true;
    }
    return false;
}
// The kernel writes a space in the name of a folder as \040.
std::string unescaped(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 3 < text.size()) {
            out += static_cast<char>(std::strtol(text.substr(i + 1, 3).c_str(), nullptr, 8));
            i += 3;
        } else out += text[i];
    }
    return out;
}
}

std::vector<std::string> musicPlaces(const std::string& games, const std::string& root, bool all) {
    std::vector<std::string> places;
    std::set<std::pair<dev_t, ino_t>> seen;
    const auto add = [&](const std::string& path) {
        const auto place = real(path);
        struct stat info{};
        if (place.empty() || place == "/" || stat(place.c_str(), &info) != 0) return;
        if (seen.emplace(info.st_dev, info.st_ino).second) places.push_back(place);  // One folder may be mounted at two places.
    };
    add(games);
    add(games + "/..");
    static const std::set<std::string> cards{"vfat", "exfat", "ntfs", "ntfs3", "fuseblk", "ext4", "ext3", "f2fs", "btrfs"};
    struct Mount { std::string device, inside, path; };
    std::vector<Mount> mounts;
    std::set<std::string> whole;
    std::ifstream table(root + "/proc/self/mountinfo");
    for (std::string row; std::getline(table, row);) {
        std::istringstream words(row);
        std::string word, kind;
        Mount mount;
        words >> word >> word >> mount.device >> mount.inside >> mount.path;
        while (words >> word && word != "-") {}
        words >> kind;
        if (!cards.count(kind)) continue;
        if (mount.inside == "/") whole.insert(mount.device);
        mount.path = unescaped(mount.path);
        mounts.push_back(std::move(mount));
    }
    for (const auto& [device, inside, path] : mounts) {
        // Parts of the system itself.
        const bool system = path == "/" || path.rfind("/boot", 0) == 0 || path.rfind("/flash", 0) == 0 || path.rfind("/etc", 0) == 0 ||
                            path.rfind("/usr", 0) == 0 || path.rfind("/var", 0) == 0 || path.rfind("/tmp", 0) == 0;
        // A folder that some systems show at a second place, as MustardOS does with dozens of them. It is
        // found inside its card, too.
        const bool again = inside != "/" && whole.count(device);
        if (!system && (all || !again)) add(path);
    }
    return places;
}

std::string findMusicFolder(const std::string& data, const std::string& games, bool& automatic) {
    std::string chosen;
    std::getline(std::ifstream(data + "/music-folder"), chosen);
    automatic = chosen.empty();
    if (!automatic) return chosen;  // Even when its card is missing now.
    const auto places = musicPlaces(games, "", true);
    for (const auto& place : places)
        for (const char* name : {"/music", "/Music", "/MUSIC", "/ROMS/music", "/roms/music"}) {
            const auto folder = real(place + name);
            if (!folder.empty() && hasSongs(folder)) return folder;
        }
    // Nothing yet: a folder beside the games, where songs can be put or sent to.
    const auto folder = (places.empty() ? games : places.front()) + "/music";
    std::error_code error;
    fs::create_directories(folder, error);
    if (error) std::printf("Music folder: %s: %s\n", folder.c_str(), error.message().c_str());
    return folder;
}

bool keepMusicFolder(const std::string& data, const std::string& path) {
    if (!path.empty()) return replaceFile(data + "/music-folder", path + "\n");
    std::error_code error;
    fs::remove(data + "/music-folder", error);
    return !error;
}
