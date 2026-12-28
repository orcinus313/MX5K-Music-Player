#pragma once

#include "media.hpp"
#include "library.hpp"
#include "playback.hpp"
#include "receiver.hpp"
#include "replaygain.hpp"
#include "songinfo.hpp"
#include "transfer.hpp"
#include "usbdac.hpp"
#include "wifi.hpp"

#include <array>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

enum class Page { Playing, Library, Queue, Settings };
enum class OverlayKind { None, Menu, Name, Transfer, Info, Receiver, Dac, Wifi };
enum SettingRow { OutputRow, GainRow, BrightnessRow, SwapRow, LanguageRow, ThemeRow, PowerRow, UpdateRow, WriteGainRow, ReceiverRow, DacRow, TransferRow, ClockRow, QuitRow, SettingRows };
// Their names in the file of the settings.
constexpr int ThemeCount = 4;
inline const std::array<const char*, ThemeCount> themeKeys{"standard", "red", "sakura", "blue"};
struct Overlay {
    OverlayKind kind = OverlayKind::None;
    std::string title, value, composition, warning;
    std::vector<std::string> items;
    int focus = 0, keyboard = 0;
    bool limitReached = false, search = false, password = false;
};
constexpr int keyboardColumns = 12;
// The search tells neither case nor hiragana and katakana apart and needs fewer keys.
// A password has only what is on every keyboard.
std::vector<std::string> keyboardKeys(int mode, bool search = false, bool password = false);

// What to say of the battery.
enum class Charge { Fine, Soon, Now };

struct Screen {
    Page page = Page::Playing;
    int focus = 0, category = -1, seekPreview = -1;
    bool active = true, chooseReplayGain = false;
    int theme = 0;
    bool swapAB = false;  // X and Y change places with them.
    int brightness = 6;  // From 1 to 10.
    GainState gain;
    int screenOff = 60;  // Seconds without a button before the screen goes dark; 0 for never.
    int headphones = -1, battery = -1;  // Unknown.
    bool powered = false;
    Charge charge = Charge::Fine;
    std::string query, settingsNotice;
    int group = -1, groupFocus = 0, album = -1, albumFocus = 0;
    std::string playlist, notice;
    Overlay overlay;
    SongInfo info;
    LibraryState library;
    TransferState transfer;
    ReceiverState receiver;
    UsbDacState dac;
    WifiState wifi;
    std::string clock, date;  // Empty while the clock cannot be right.
    std::vector<std::size_t> matches, favorites;
    std::unordered_set<std::string> favoriteUris;  // The same songs, for lists that know only the file.
    std::unordered_map<std::string, Surface> covers;
};

// The letter on the button that confirms, and on the one that goes back.
inline std::string confirmButton(const Screen& s) { return s.swapAB ? "B" : "A"; }
inline std::string backButton(const Screen& s) { return s.swapAB ? "A" : "B"; }
const std::array<std::string, CategoryCount>& libraryCategories();
const std::vector<Group>* libraryGroups(const Screen& screen);
const Group* currentGroup(const Screen& screen);
const Group* groupAt(const Screen& screen, int row);
// The artist of the song whose information is open, and one of the artist's albums.
const Group* infoArtist(const Screen& screen);
const Group* infoAlbum(const Screen& screen, int row);
const Track* libraryTrack(const Screen& screen, int row);
int rowStart(int focus, int size);
int itemCount(const Screen& screen, const Playback& playback);

class View {
public:
    View(SDL_Renderer* renderer, const std::string& font);
    void draw(const Screen& screen, const Playback& playback, const Art& art);
    void present();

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
    void icon(int glyph, int x, int y, SDL_Color ink);
    void playing(const Screen&, const Playback&, const Art&);
    void artwork(SDL_Rect, const Art&);
    void rows(const Screen&, const Playback&);
    void overlay(const Screen&, const Playback&);
    void fitScreen();
    int measure(const std::string& value, Style style);
    void transfer(const Screen&);
    void receiver(const Screen&, const Playback&);
    void usbDac(const Screen&, const Playback&);
    void wifi(const Screen&);
    void head(const Screen&, const std::string& title);
    void songInfo(const Screen&);
    void albumCover(const Screen&, const Group&, SDL_Rect image);

    SDL_Renderer* renderer_;
    std::string fontPath_;
    bool wide_ = false;
    int width_ = 640, height_ = 480, outputWidth_ = 0, outputHeight_ = 0;
    double density_ = 1;  // Font pixels per canvas unit.
    std::array<Font, 4> fonts_{{Font(nullptr, TTF_CloseFont), Font(nullptr, TTF_CloseFont),
                                Font(nullptr, TTF_CloseFont), Font(nullptr, TTF_CloseFont)}};
    Surface shownArt_;
    Texture cover_{nullptr, SDL_DestroyTexture};
};
