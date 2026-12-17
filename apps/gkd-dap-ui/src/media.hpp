#pragma once

#include <SDL.h>
#include <SDL_ttf.h>

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using Surface = std::shared_ptr<SDL_Surface>;

std::string validText(const std::string& text, TTF_Font* font = nullptr);
std::vector<std::size_t> textEnds(const std::string& text);
void removeLast(std::string& text);
SDL_Rect contain(int width, int height, SDL_Rect box);

struct Art {
    std::string path, status;
    Surface surface;
    double millis = 0;
    std::size_t cacheBytes = 0;
};
class Artwork {
public:
    explicit Artwork(int edge = 640, std::string musicRoot = {});
    ~Artwork();
    void request(std::string path, std::string socket = {});
    bool read(Art& result);
private:
    void run();
    bool stopping_ = false, requested_ = false, ready_ = false;
    std::string request_, socket_;
    Art result_;
    std::mutex mutex_;
    std::condition_variable wake_;
    int edge_;
    std::string musicRoot_;
    std::thread thread_;
};

