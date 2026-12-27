#pragma once
// The screen of the device without any window system: a picture in memory that is lying, as the player
// draws it, and two buffers of the kernel that are standing, as the panel is built in.
#include <SDL.h>
#include <drm_fourcc.h>
#include <drm_mode.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

class Display {
public:
    Display() {
        // The driver of the panel may come a moment later than the player.
        for (int i = 0; i < 50 && !open(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (fd_ < 0) {
            // Only for tests, which look at the pictures that SELECT and R1 keep.
            const char* size = std::getenv("MX5K_SCREEN");
            if (!size || std::sscanf(size, "%dx%d", &width_, &height_) != 2) throw std::runtime_error("There is no screen");
        }
        picture_ = SDL_CreateRGBSurfaceWithFormat(0, width_, height_, 32, SDL_PIXELFORMAT_XRGB8888);
        if (!picture_) throw std::runtime_error(SDL_GetError());
        std::printf("Screen: %s, %dx%d, turned %d\n", fd_ < 0 ? "none" : mode_.name, width_, height_, turned_);
    }
    ~Display() {
        SDL_FreeSurface(picture_);
        close();
    }
    Display(const Display&) = delete;
    Display& operator=(const Display&) = delete;

    SDL_Surface* picture() const { return picture_; }
    void show() {
        if (fd_ < 0) return;
        const int next = 1 - front_;
        copy(buffers_[next].pixels, buffers_[next].pitch / 4);
        front_ = next;
        if (!lit_ || drmModePageFlip(fd_, crtc_, buffers_[next].id, DRM_MODE_PAGE_FLIP_EVENT, nullptr) != 0) {
            // The first picture, and whenever the kernel has forgotten the last one.
            lit_ = drmModeSetCrtc(fd_, crtc_, buffers_[next].id, 0, 0, &connector_, 1, &mode_) == 0;
            if (!lit_ && !told_) std::printf("Screen: %s\n", std::strerror(errno));
            told_ = !lit_;
            return;
        }
        // The other buffer is free only when the new picture is seen.
        pollfd in{fd_, POLLIN, 0};
        if (poll(&in, 1, 200) > 0) {
            drmEventContext events{};
            events.version = 2;
            events.page_flip_handler = [](int, unsigned, unsigned, unsigned, void*) {};
            drmHandleEvent(fd_, &events);
        } else {
            lit_ = false;
        }
    }

private:
    struct Buffer { std::uint32_t id = 0, handle = 0, pitch = 0; std::size_t size = 0; std::uint32_t* pixels = nullptr; };

    bool open() {
        for (int card = 0; card < 4; ++card) {
            fd_ = ::open(("/dev/dri/card" + std::to_string(card)).c_str(), O_RDWR | O_CLOEXEC);
            if (fd_ < 0) continue;
            if (find() && make()) return true;
            close();
        }
        return false;
    }
    void close() {
        if (fd_ < 0) return;
        for (auto& buffer : buffers_) {
            if (buffer.pixels) munmap(buffer.pixels, buffer.size);
            if (buffer.id) drmModeRmFB(fd_, buffer.id);
            if (buffer.handle) drmModeDestroyDumbBuffer(fd_, buffer.handle);
            buffer = {};
        }
        ::close(fd_);
        fd_ = -1;
    }
    bool find() {
        const std::unique_ptr<drmModeRes, decltype(&drmModeFreeResources)> all(drmModeGetResources(fd_), drmModeFreeResources);
        for (int i = 0; all && i < all->count_connectors; ++i) {
            const std::unique_ptr<drmModeConnector, decltype(&drmModeFreeConnector)> it(drmModeGetConnector(fd_, all->connectors[i]), drmModeFreeConnector);
            if (!it || it->connection != DRM_MODE_CONNECTED || !it->count_modes) continue;
            mode_ = it->modes[0];
            for (int m = it->count_modes - 1; m >= 0; --m) if (it->modes[m].type & DRM_MODE_TYPE_PREFERRED) mode_ = it->modes[m];
            crtc_ = 0;
            for (int e = 0; e < it->count_encoders && !crtc_; ++e) {
                const std::unique_ptr<drmModeEncoder, decltype(&drmModeFreeEncoder)> encoder(drmModeGetEncoder(fd_, it->encoders[e]), drmModeFreeEncoder);
                if (!encoder) continue;
                crtc_ = encoder->crtc_id;
                for (int c = 0; c < all->count_crtcs && !crtc_; ++c) if (encoder->possible_crtcs >> c & 1) crtc_ = all->crtcs[c];
            }
            if (!crtc_) continue;
            connector_ = it->connector_id;
            turned_ = turn(*it);
            const bool standing = turned_ % 180 != 0;
            width_ = standing ? mode_.vdisplay : mode_.hdisplay;
            height_ = standing ? mode_.hdisplay : mode_.vdisplay;
            return true;
        }
        return false;
    }
    // How far the picture has to be turned to the left, from how the panel is built in.
    int turn(const drmModeConnector& connector) const {
        for (int i = 0; i < connector.count_props; ++i) {
            const std::unique_ptr<drmModePropertyRes, decltype(&drmModeFreeProperty)> it(drmModeGetProperty(fd_, connector.props[i]), drmModeFreeProperty);
            if (!it || std::string(it->name) != "panel orientation") continue;
            for (int e = 0; e < it->count_enums; ++e) {
                if (it->enums[e].value != connector.prop_values[i]) continue;
                const std::string name = it->enums[e].name;
                return name == "Left Side Up" ? 90 : name == "Upside Down" ? 180 : name == "Right Side Up" ? 270 : 0;
            }
        }
        return mode_.vdisplay > mode_.hdisplay ? 90 : 0;
    }
    bool make() {
        for (auto& buffer : buffers_) {
            std::uint64_t size = 0, offset = 0;
            if (drmModeCreateDumbBuffer(fd_, mode_.hdisplay, mode_.vdisplay, 32, 0, &buffer.handle, &buffer.pitch, &size) != 0) return false;
            const std::uint32_t handles[4]{buffer.handle}, pitches[4]{buffer.pitch}, offsets[4]{};
            if (drmModeAddFB2(fd_, mode_.hdisplay, mode_.vdisplay, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &buffer.id, 0) != 0 ||
                drmModeMapDumbBuffer(fd_, buffer.handle, &offset) != 0) return false;
            void* at = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, static_cast<off_t>(offset));
            if (at == MAP_FAILED) return false;
            buffer.size = size;
            buffer.pixels = static_cast<std::uint32_t*>(at);
        }
        return true;
    }
    // In small squares, for going down a whole column of the picture would miss the cache at each point.
    void copy(std::uint32_t* to, std::uint32_t pitch) const {
        const auto* from = static_cast<const std::uint32_t*>(picture_->pixels);
        const int stride = picture_->pitch / 4, wide = mode_.hdisplay, high = mode_.vdisplay;
        if (turned_ == 0) {
            for (int y = 0; y < high; ++y) std::memcpy(to + static_cast<std::size_t>(y) * pitch, from + static_cast<std::size_t>(y) * stride, static_cast<std::size_t>(wide) * 4);
            return;
        }
        constexpr int square = 16;
        for (int top = 0; top < high; top += square)
            for (int left = 0; left < wide; left += square)
                for (int y = top; y < std::min(top + square, high); ++y) {
                    auto* out = to + static_cast<std::size_t>(y) * pitch + left;
                    for (int x = left; x < std::min(left + square, wide); ++x)
                        *out++ = turned_ == 90 ? from[static_cast<std::size_t>(x) * stride + (high - 1 - y)] :
                                 turned_ == 270 ? from[static_cast<std::size_t>(wide - 1 - x) * stride + y] :
                                                  from[static_cast<std::size_t>(high - 1 - y) * stride + (wide - 1 - x)];
                }
    }

    int fd_ = -1, width_ = 0, height_ = 0, turned_ = 0, front_ = 0;
    bool lit_ = false, told_ = false;
    std::uint32_t connector_ = 0, crtc_ = 0;
    drmModeModeInfo mode_{};
    std::array<Buffer, 2> buffers_{};
    SDL_Surface* picture_ = nullptr;
};
