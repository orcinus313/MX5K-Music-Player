#pragma once

#include "media.hpp"
#include "library.hpp"
#include "output.hpp"
#include "playback.hpp"

#include <array>
#include <memory>
#include <string>
#include <vector>

enum class Page { Playing, Library, Queue, Settings };
enum class OverlayKind { None, Menu, Name, ReplayGain };
struct Overlay {
    OverlayKind kind = OverlayKind::None;
    std::string title, value, composition, warning;
    std::vector<std::string> items;
    int focus = 0, keyboard = 0;
    bool limitReached = false;
};
constexpr int keyboardColumns = 12;
std::vector<std::string> keyboardKeys(int mode);


struct Screen {
    Page page = Page::Playing;
    int focus = 0, category = -1, seekPreview = -1;
    bool topArt = false, search = false, active = true, simulated = false, nativeLegends = false;
    bool chooseReplayGain = false;
    std::string query, composition, settingsNotice;
    bool chooseLayout = false;
    int group = -1, groupFocus = 0, album = -1, albumFocus = 0;
    std::string playlist, notice;
    Overlay overlay;
    LibraryState library;
    OutputState output;
    std::vector<std::size_t> matches, favorites;
    std::unordered_map<std::string, Surface> covers;
};

const std::array<std::string, CategoryCount>& libraryCategories();
std::vector<Song> libraryResults(const Screen& screen, const Playback& playback);
const std::vector<Group>* libraryGroups(const Screen& screen);
const Group* currentGroup(const Screen& screen);
const Group* groupAt(const Screen& screen, int row);
const Track* libraryTrack(const Screen& screen, int row);
int rowStart(int focus, int size);
int itemCount(const Screen& screen, const Playback& playback);

class View {
public:
    View(SDL_Renderer* renderer, const std::string& font);
    void draw(const Screen& screen, const Playback& playback, const Art& art);
    bool capture(const std::string& path);
    void present();
    bool textSelfTest();

private:
    using Font = std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)>;
    using Texture = std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>;
    enum Style { Tiny, Body, Label, Title };
    struct TextLine { std::string part, rest; };
    TextLine fit(const std::string& value, Style style, int width, bool ellipsis);
    void text(const std::string& value, int x, int y, int width, Style style,
              SDL_Color color, unsigned lines = 1);
    void box(SDL_Rect rect, SDL_Color color);
    void outline(SDL_Rect rect, SDL_Color color);
    void button(SDL_Rect rect, const std::string& label, bool focused, bool active, int glyph);
    void playing(const Screen&, const Playback&, const Art&);
    void artwork(SDL_Rect, const Art&);
    void rows(const Screen&, const Playback&);
    void overlay(const Screen&);

    SDL_Renderer* renderer_;
    std::array<Font, 4> fonts_;
    Surface shownArt_;
    Texture cover_{nullptr, SDL_DestroyTexture};
};

