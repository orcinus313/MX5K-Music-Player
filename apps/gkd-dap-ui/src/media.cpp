#include "media.hpp"
#include "init_trace.hpp"

#include <SDL_image.h>
#include <mpd/client.h>
#include <charconv>
#include <cstring>

#include <algorithm>
#include <chrono>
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
    result.status = "画像を読み込みました";
    return result;
}
constexpr std::size_t maxArtBytes = 12 * 1024 * 1024;
Art loadArt(const std::string& path, int edge) {
    if (path.empty()) return decode(path, {}, edge);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size <= 0 || size > static_cast<std::streamoff>(maxArtBytes))
        return Art{path, "画像を読み込めません", {}, 0, 0};
    std::vector<unsigned char> bytes(static_cast<std::size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
        return Art{path, "画像を読み込めません", {}, 0, 0};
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
        if (result.surface) { result.path = uri; result.status = "フォルダ画像"; return result; }
    }
    return {};
}
std::size_t responseSize(mpd_connection* connection, const char* field) {
    auto* pair = mpd_recv_pair_named(connection, field);
    if (!pair) return 0;
    std::size_t result = 0;
    const char* end = pair->value + std::strlen(pair->value);
    const auto parsed = std::from_chars(pair->value, end, result);
    const bool valid = parsed.ec == std::errc{} && parsed.ptr == end;
    mpd_return_pair(connection, pair);
    return valid ? result : 0;
}
std::vector<unsigned char> fetchArt(const std::string& uri, const std::string& socket,
                                    decltype(&mpd_send_albumart) send) {
    std::unique_ptr<mpd_connection, decltype(&mpd_connection_free)> connection(
        mpd_connection_new(socket.c_str(), 0, 2000), mpd_connection_free);
    if (!connection || mpd_connection_get_error(connection.get()) != MPD_ERROR_SUCCESS) return {};
    std::vector<unsigned char> result;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    for (;;) {
        if (std::chrono::steady_clock::now() > deadline ||
            !send(connection.get(), uri.c_str(), static_cast<unsigned>(result.size())))
            return {};
        const auto total = responseSize(connection.get(), "size");
        if (total > maxArtBytes || total <= result.size()) return {};
        const auto count = responseSize(connection.get(), "binary");
        const auto offset = result.size();
        if (!count || count > total - offset) return {};
        result.resize(offset + count);
        if (!mpd_recv_binary(connection.get(), result.data() + offset, count) ||
            !mpd_response_finish(connection.get()))
            return {};
        if (result.size() == total) return result;
    }
}
}

std::string validText(const std::string& text, TTF_Font* font) {
    std::string result;
    for (std::size_t at = 0; at < text.size();) {
        const auto rune = next(text, at);
        const bool layoutControl = rune.value == 0x200d ||
                                   (rune.value >= 0xfe00 && rune.value <= 0xfe0f);
        if (rune.value == 0xfffd || (font && !layoutControl && !TTF_GlyphIsProvided32(font, rune.value)))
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
Artwork::Artwork(int edge, std::string musicRoot)
    : edge_(edge), musicRoot_(std::move(musicRoot)), thread_(initStep("artwork-worker", [&] { return std::thread(&Artwork::run, this); })) {}
Artwork::~Artwork() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    thread_.join();
}
void Artwork::request(std::string path, std::string socket) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        request_ = std::move(path);
        socket_ = std::move(socket);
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
    for (;;) {
        std::string path, socket;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || requested_; });
            if (stopping_) return;
            path = request_;
            socket = socket_;
            requested_ = false;
        }
        const auto begin = std::chrono::steady_clock::now();
        const auto found = std::find_if(cache.begin(), cache.end(),
                                       [&path](const Art& art) { return art.path == path; });
        Art result;
        if (found == cache.end()) {
            if (socket.empty() || path.empty()) result = loadArt(path, edge_);
            else {
                auto bytes = fetchArt(path, socket, mpd_send_albumart);
                result = decode(path, bytes, edge_);
                if (result.surface) result.status = "MPD albumart";
                else {
                    auto folder = folderArt(musicRoot_, path, edge_);
                    if (folder.surface) result = std::move(folder);
                    else {
                        auto embedded = decode(path, fetchArt(path, socket, mpd_send_readpicture), edge_);
                        if (embedded.surface) { embedded.status = "MPD readpicture"; result = std::move(embedded); }
                    }
                }
            }
        }
        else {
            result = *found;
            cache.erase(found);
            result.status = "キャッシュから取得";
        }
        if (result.surface) {
            cache.push_front(result);
            if (cache.size() > 3) cache.pop_back();
        }
        result.cacheBytes = 0;
        for (const auto& art : cache)
            result.cacheBytes += static_cast<std::size_t>(art.surface->pitch) * art.surface->h;
        result.millis = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - begin).count();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!requested_ || request_ == path) {
                result_ = std::move(result);
                ready_ = true;
            }
        }
    }
}

