#include "media.hpp"
#include "source.hpp"

#include <SDL_image.h>
#include <dlfcn.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <filesystem>
#include <utility>

namespace {
struct Rune { std::uint32_t value; std::size_t size; };
Rune next(const std::string& text, std::size_t at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    if (lead < 128) return {lead, 1};
    std::size_t count = lead >= 0xf0 && lead <= 0xf4 ? 4 :
                        lead >= 0xe0 && lead <= 0xef ? 3 :
                        lead >= 0xc2 && lead <= 0xdf ? 2 : 0;
    if (!count || at + count > text.size()) return {0xfffd, 1};
    std::uint32_t value = lead & (0x7f >> count);
    for (std::size_t i = 1; i < count; ++i) {
        const auto part = static_cast<unsigned char>(text[at + i]);
        if ((part & 0xc0) != 0x80) return {0xfffd, 1};
        value = (value << 6) | (part & 0x3f);
    }
    if ((count == 3 && value < 0x800) || (count == 4 && value < 0x10000) ||
        (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff) return {0xfffd, 1};
    return {value, count};
}
bool joins(std::uint32_t value) {
    return (value >= 0x300 && value <= 0x36f) || value == 0x3099 || value == 0x309a ||
           (value >= 0xfe00 && value <= 0xfe0f) || value == 0x200d ||
           (value >= 0x1f3fb && value <= 0x1f3ff);
}
std::uint32_t number(const std::vector<unsigned char>& data, std::size_t offset, int length) {
    std::uint32_t value = 0;
    for (int i = 0; i < length; ++i) value = (value << 8) | data[offset + i];
    return value;
}
std::pair<unsigned, unsigned> dimensions(const std::vector<unsigned char>& data) {
    if (data.size() >= 24 && number(data, 0, 4) == 0x89504e47 &&
        number(data, 4, 4) == 0x0d0a1a0a && number(data, 12, 4) == 0x49484452) {
        return {number(data, 16, 4), number(data, 20, 4)};
    }
    if (data.size() < 4 || number(data, 0, 2) != 0xffd8) return {};
    for (std::size_t at = 2; at + 4 <= data.size();) {
        if (data[at++] != 0xff) break;
        while (at < data.size() && data[at] == 0xff) ++at;
        if (at + 3 > data.size()) break;
        const auto marker = data[at++];
        if (marker == 0xda || marker == 0xd9) break;
        const auto length = number(data, at, 2);
        if (length < 2 || at + length > data.size()) break;
        if ((marker >= 0xc0 && marker <= 0xc3) || (marker >= 0xc5 && marker <= 0xc7) ||
            (marker >= 0xc9 && marker <= 0xcb) || (marker >= 0xcd && marker <= 0xcf)) {
            if (length < 7) break;
            return {number(data, at + 5, 2), number(data, at + 3, 2)};
        }
        at += length;
    }
    return {};
}
Art decode(const std::string& key, const std::vector<unsigned char>& bytes, int edge) {
    Art result;
    result.path = key;
    result.status = bytes.empty() ? "アートなし" : "画像を読み込めません";
    const auto [w, h] = dimensions(bytes);
    if (!w || !h || w > 4096 || h > 4096 || w * h > 12 * 1024 * 1024) return result;
    auto* input = SDL_RWFromConstMem(bytes.data(), static_cast<int>(bytes.size()));
    if (!input) return result;
    Surface decoded(IMG_Load_RW(input, 1), SDL_FreeSurface);
    if (!decoded) return result;
    const SDL_Rect fit = contain(decoded->w, decoded->h, {0, 0, edge, edge});
    Surface scaled(SDL_CreateRGBSurfaceWithFormat(0, fit.w, fit.h, 32, SDL_PIXELFORMAT_RGBA32),
                   SDL_FreeSurface);
    SDL_Rect dst{0, 0, fit.w, fit.h};
    if (!scaled || SDL_SetSurfaceBlendMode(decoded.get(), SDL_BLENDMODE_NONE) != 0 ||
        SDL_BlitScaled(decoded.get(), nullptr, scaled.get(), &dst) != 0) return result;
    result.surface = std::move(scaled);
    result.status.clear();
    return result;
}
constexpr std::size_t maxArtBytes = 12 * 1024 * 1024;
Art loadArt(const std::string& path, int edge) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size <= 0 || size > static_cast<std::streamoff>(maxArtBytes)) return {};
    std::vector<unsigned char> bytes(static_cast<std::size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size)) return {};
    return decode(path, bytes, edge);
}
Art folderArt(const std::string& root, const std::string& uri, int edge) {
    if (root.empty() || std::filesystem::path(uri).is_absolute()) return {};
    std::error_code error;
    const auto base = std::filesystem::canonical(root, error);
    if (error) return {};
    const auto parent = std::filesystem::path(uri).parent_path();
    for (const char* leaf : {"cover.jpg", "folder.jpg", "cover.png", "folder.png"}) {
        auto path = std::filesystem::canonical(base / parent / leaf, error);
        if (error) continue;
        auto relative = path.lexically_relative(base);
        if (relative.empty() || *relative.begin() == ".." || !std::filesystem::is_regular_file(path, error))
            continue;
        auto result = loadArt(path.string(), edge);
        if (result.surface) { result.path = uri; return result; }
    }
    return {};
}
std::uint64_t mix(std::uint64_t hash, const void* data, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) hash = (hash ^ static_cast<const unsigned char*>(data)[i]) * 1099511628211u;
    return hash;
}
constexpr std::uint64_t mixStart = 14695981039346656037u;
// Changes when the song or a picture beside it does.
std::uint64_t stampOf(const std::string& root, const std::string& uri) {
    const auto song = std::filesystem::path(root) / uri;
    auto hash = mixStart;
    for (const auto& path : {song, song.parent_path() / "cover.jpg", song.parent_path() / "folder.jpg",
                             song.parent_path() / "cover.png", song.parent_path() / "folder.png"}) {
        struct stat info{};
        std::int64_t seen[2]{};
        if (stat(path.c_str(), &info) == 0) {
            seen[0] = info.st_mtime;
            seen[1] = info.st_size;
        }
        hash = mix(hash, seen, sizeof seen);
    }
    return hash;
}
std::string storePath(const std::string& store, const std::string& uri) {
    char name[24];
    std::snprintf(name, sizeof name, "/%016llx.art", static_cast<unsigned long long>(mix(mixStart, uri.data(), uri.size())));
    return store + name;
}
// A stored picture is its stamp followed by a JPEG.
Art readStore(const std::string& path, const std::string& uri, std::uint64_t stamp, int edge) {
    std::ifstream file(path, std::ios::binary);
    std::uint64_t found = 0;
    if (!file.read(reinterpret_cast<char*>(&found), sizeof found) || found != stamp) return {};
    return decode(uri, {std::istreambuf_iterator<char>(file), {}}, edge);
}
void writeStore(const std::string& path, std::uint64_t stamp, SDL_Surface* picture) {
    const auto fresh = path + ".new";
    auto* file = SDL_RWFromFile(fresh.c_str(), "wb");
    if (!file) return;
    bool good = SDL_RWwrite(file, &stamp, sizeof stamp, 1) == 1 && IMG_SaveJPG_RW(picture, file, 0, 90) == 0;
    good = SDL_RWclose(file) == 0 && good;
    std::error_code error;
    if (good) std::filesystem::rename(fresh, path, error);
    else std::filesystem::remove(fresh, error);
}
}

namespace {
// Only newer versions of SDL2_ttf know the characters above U+FFFF, so it is looked for.
bool hasGlyph(TTF_Font* font, std::uint32_t rune) {
    static const auto wide = reinterpret_cast<int (*)(TTF_Font*, Uint32)>(dlsym(RTLD_DEFAULT, "TTF_GlyphIsProvided32"));
    if (wide) return wide(font, rune) != 0;
    return rune < 0x10000 && TTF_GlyphIsProvided(font, static_cast<Uint16>(rune)) != 0;
}
}

std::string validText(const std::string& text, TTF_Font* font) {
    std::string result;
    for (std::size_t at = 0; at < text.size();) {
        const auto rune = next(text, at);
        const bool layoutControl = rune.value == 0x200d ||
                                   (rune.value >= 0xfe00 && rune.value <= 0xfe0f);
        if (rune.value == 0xfffd || (font && !layoutControl && !hasGlyph(font, rune.value)))
            result += u8"□";
        else if (rune.value < 32) result += ' ';
        else result.append(text, at, rune.size);
        at += rune.size;
    }
    return result;
}
std::vector<std::size_t> textEnds(const std::string& text) {
    std::vector<std::size_t> result;
    std::uint32_t previous = 0;
    for (std::size_t at = 0; at < text.size();) {
        const auto rune = next(text, at);
        at += rune.size;
        if (!result.empty() && (joins(rune.value) || previous == 0x200d)) result.back() = at;
        else result.push_back(at);
        previous = rune.value;
    }
    return result;
}
void removeLast(std::string& text) {
    const auto ends = textEnds(text);
    if (!ends.empty()) text.resize(ends.size() == 1 ? 0 : ends[ends.size() - 2]);
}
SDL_Rect contain(int width, int height, SDL_Rect box) {
    const double scale = std::min(static_cast<double>(box.w) / width,
                                  static_cast<double>(box.h) / height);
    const int w = std::max(1, static_cast<int>(width * scale));
    const int h = std::max(1, static_cast<int>(height * scale));
    return {box.x + (box.w - w) / 2, box.y + (box.h - h) / 2, w, h};
}
Artwork::Artwork(int edge, std::string musicRoot, std::string store)
    : edge_(edge), musicRoot_(std::move(musicRoot)), store_(std::move(store)), thread_(&Artwork::run, this) {}
Artwork::~Artwork() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    thread_.join();
}
void Artwork::request(std::string path) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        request_ = std::move(path);
        requested_ = true;
    }
    wake_.notify_one();
}
bool Artwork::read(Art& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ready_) return false;
    result = std::move(result_);
    ready_ = false;
    return true;
}
void Artwork::run() {
    std::deque<Art> cache;
    if (!store_.empty()) {
        std::error_code error;
        std::filesystem::create_directories(store_, error);
        if (error || musicRoot_.empty()) store_.clear();
    }
    for (;;) {
        std::string path;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || requested_; });
            if (stopping_) return;
            path = request_;
            requested_ = false;
        }
        const auto found = std::find_if(cache.begin(), cache.end(),
                                       [&path](const Art& art) { return art.path == path; });
        Art result;
        if (found == cache.end()) {
            const bool keep = !store_.empty() && !path.empty();
            const auto stamp = keep ? stampOf(musicRoot_, path) : 0;
            if (keep) result = readStore(storePath(store_, path), path, stamp, edge_);
            if (path.empty()) result.status = "アートなし";
            else if (!result.surface) {
                result = folderArt(musicRoot_, path, edge_);
                if (!result.surface) result = decode(path, readPicture(musicRoot_ + "/" + path), edge_);
                if (keep && result.surface) writeStore(storePath(store_, path), stamp, result.surface.get());
            }
        }
        else {
            result = *found;
            cache.erase(found);
        }
        if (result.surface) {
            cache.push_front(result);
            if (cache.size() > 3) cache.pop_back();
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!requested_ || request_ == path) {
                result_ = std::move(result);
                ready_ = true;
            }
        }
        // Wakes the main loop, which would look for it only every 100 ms.
        SDL_Event event{};
        event.type = SDL_USEREVENT;
        SDL_PushEvent(&event);
    }
}

