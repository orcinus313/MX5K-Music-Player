#include "view.hpp"
#include "battery.hpp"
#include "text.hpp"

#include <SDL_image.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <stdexcept>

namespace {
// In the order of Themes. The words are easy to read on each ground: a contrast of 4.5 at least.
struct Theme { SDL_Color background, panel, row, text, muted, accent, focused, line, ring, heart, shade, title, bar; };
constexpr Theme themes[]{
    {{12, 17, 24, 255}, {22, 31, 43, 255}, {26, 37, 51, 255}, {236, 243, 250, 255}, {171, 190, 208, 255}, {107, 219, 195, 255}, {36, 73, 78, 255}, {51, 71, 89, 255}, {66, 116, 123, 255}, {244, 112, 136, 255}, {6, 9, 14, 232}, {12, 17, 24, 255}, {107, 219, 195, 255}},
    {{0, 0, 0, 255}, {24, 11, 12, 255}, {34, 16, 18, 255}, {255, 255, 255, 255}, {190, 174, 174, 255}, {255, 64, 60, 255}, {96, 0, 2, 255}, {74, 58, 59, 255}, {150, 32, 34, 255}, {255, 160, 182, 255}, {0, 0, 0, 232}, {255, 255, 255, 255}, {168, 16, 20, 255}},
    {{254, 248, 250, 255}, {250, 231, 237, 255}, {252, 238, 242, 255}, {64, 40, 48, 255}, {110, 78, 89, 255}, {186, 54, 98, 255}, {248, 203, 217, 255}, {233, 199, 210, 255}, {224, 146, 170, 255}, {222, 62, 108, 255}, {254, 248, 250, 238}, {254, 248, 250, 255}, {186, 54, 98, 255}},
    {{12, 17, 24, 255}, {22, 31, 43, 255}, {26, 37, 51, 255}, {236, 243, 250, 255}, {171, 190, 208, 255}, {104, 178, 255, 255}, {32, 64, 108, 255}, {51, 71, 89, 255}, {62, 104, 160, 255}, {244, 112, 136, 255}, {6, 9, 14, 232}, {12, 17, 24, 255}, {104, 178, 255, 255}}};
static_assert(sizeof themes / sizeof *themes == ThemeCount, "a theme is missing");
SDL_Color background, panel, rowColor, textColor, muted, accent, focusedColor, lineColor, ringColor, heartColor, shadeColor, titleColor, barColor, lowColor;
void useTheme(int number) {
    const auto& t = themes[number];
    background = t.background; panel = t.panel; rowColor = t.row; textColor = t.text; muted = t.muted; accent = t.accent;
    focusedColor = t.focused; lineColor = t.line; ringColor = t.ring; heartColor = t.heart; shadeColor = t.shade; titleColor = t.title; barColor = t.bar;
    lowColor = background.r > 128 ? SDL_Color{196, 24, 24, 255} : SDL_Color{255, 104, 92, 255};
}
const std::array<const char*, ThemeCount> themeNames{"標準", "黒と赤", "さくら", "青"};
const std::array<std::string, 4> tabs{"Now Playing", "Library", "Queue", "Settings"};
const std::array<std::string, SettingRows> settings{"音声出力", "再生設定", "画面の明るさ", "A/B・X/Yボタンの入れ替え", "言語 / Language",
    "テーマ", "電源管理", "ライブラリ更新", "ReplayGainを全アルバムに書き込む", "Bluetoothレシーバー", "PC・スマホのUSB DACになる", "Wi-Fiで曲を転送", "時計", "電源を切る"};
const std::array<std::string, CategoryCount> categories{"最近追加した項目", "全曲", "アルバム", "アーティスト",
    "アルバムアーティスト", "ジャンル", "フォルダ", "検索", "プレイリスト", "お気に入り"};
// The hints name X and Y as they are without the swap.
std::string named(const Screen& s, std::string hint) {
    if (s.swapAB) for (char& c : hint) c = c == 'X' ? 'Y' : c == 'Y' ? 'X' : c;
    return hint;
}
std::string clockText(unsigned seconds) {
    char value[24];
    std::snprintf(value, sizeof(value), "%u:%02u", seconds / 60, seconds % 60);
    return value;
}
std::string orDash(const std::string& value) { return value.empty() ? "—" : value; }
// How long the screen stays lit without a button.
std::string screenOffText(int seconds) {
    if (seconds <= 0) return tr("自動消灯しない（決定で変更）");
    return tr("自動消灯 ") + (seconds % 60 ? std::to_string(seconds) + tr("秒") : std::to_string(seconds / 60) + tr("分")) +
           tr("（決定で変更）");
}
std::string rateText(unsigned hz) {
    if (!hz) return "—";
    char value[32];
    std::snprintf(value, sizeof value, "%.3f", hz / 1000.0);
    std::string rate = value;
    while (rate.back() == '0') rate.pop_back();
    if (rate.back() == '.') rate.pop_back();
    return rate + " kHz";
}
std::string sourceText(const Playback& p) {
    return orDash(p.codec) + (p.bits ? " · " + std::to_string(p.bits) + "-bit" : "") + " / " + rateText(p.rate);
}
std::string volumeText(const Playback& p) { return p.volume ? std::to_string(p.volume) + " dB" : "0 dB"; }
std::string deviceVolumeText(const Playback& p) {
    return tr("音量 ") + volumeText(p) + "   ";
}
bool gainOn(const Playback& p) { return !p.replayGain.empty() && p.replayGain != "off"; }
// What the chip really gets. The volume is set behind that point, or "exact" is false. With ReplayGain nothing is said of
// "unchanged" either, as the user wants it.
std::string outputRateText(const Playback& p) {
    if (!p.outputRate) return "—";
    return rateText(p.outputRate) + (p.exact && !gainOn(p) ? tr(" · ビットパーフェクト") : "");
}
std::string gainText(const GainState& g) {
    if (!g.active) return tr("決定で、タグのない曲を計算して書き込む");
    return tr("書き込み中 ") + std::to_string(g.album) + " / " + std::to_string(g.albums) + "  ·  " + g.name;
}
std::string batteryText(const Screen& s) { return tr("バッテリー ") + (s.battery < 0 ? "—" : std::to_string(s.battery) + "%"); }
bool batteryLow(const Screen& s) { return s.battery >= 0 && s.battery <= BatteryLow && !s.powered; }
std::string chargeText(const Screen& s) {
    return s.charge == Charge::Now ? tr("バッテリーがありません。充電しないと、まもなく電源を切ります") :
           s.charge == Charge::Soon ? tr("バッテリーが残りわずかです。充電してください") : "";
}
std::string outputText(const Screen& s, const Playback& p) {
    return !p.dac.empty() ? "USB DAC · " + p.dac : tr(s.headphones < 0 ? "本体の設定に従う" : s.headphones ? "有線ヘッドホン" : "本体スピーカー");
}
constexpr int HeartIcon = 6, RepeatOneIcon = 7;
std::string repeatText(const Playback& p) {
    return p.repeatOne ? tr("リピート 1曲") : p.repeat ? tr("リピート ON") : tr("リピート OFF");
}
// The place of the current song in the queue, and the number of songs there. Nothing for a song
// chosen from the list of all songs.
std::string placeText(const Playback& p) {
    if (p.single) return {};
    const auto found = std::find_if(p.queue.begin(), p.queue.end(), [&](const Song& song) { return song.id == p.song.id; });
    return tr("トラック  ") + (found == p.queue.end() ? "—" : std::to_string(found - p.queue.begin() + 1)) +
           " / " + std::to_string(p.queue.size());
}
}

const std::array<std::string, CategoryCount>& libraryCategories() { return categories; }

const std::vector<Group>* libraryGroups(const Screen& s) {
    if (!s.library.catalog || s.category < 0 || s.category == All || s.category >= Search) return nullptr;
    return &s.library.catalog->groups[s.category];
}
const Group* facet(const Screen& s) {
    const auto* groups = libraryGroups(s);
    if (!groups || s.group < 0 || s.group >= static_cast<int>(groups->size())) return nullptr;
    return &(*groups)[s.group];
}
const Group* currentGroup(const Screen& s) {
    const auto* group = facet(s);
    if (!group || group->albums.empty()) return group;
    if (s.album < 0 || s.album >= static_cast<int>(group->albums.size())) return nullptr;
    return &s.library.catalog->groups[Albums][group->albums[s.album]];
}
const Group* groupAt(const Screen& s, int row) {
    if (row < 0 || s.album >= 0) return nullptr;
    if (s.group >= 0) {
        const auto* group = facet(s);
        if (group && row < static_cast<int>(group->albums.size()))
            return &s.library.catalog->groups[Albums][group->albums[row]];
        return nullptr;
    }
    const auto* groups = libraryGroups(s);
    return groups && row < static_cast<int>(groups->size()) ? &(*groups)[row] : nullptr;
}
const Group* infoArtist(const Screen& s) {
    if (!s.library.catalog || s.info.artist < 0) return nullptr;
    const auto& artists = s.library.catalog->groups[Artists];
    return s.info.artist < static_cast<int>(artists.size()) ? &artists[s.info.artist] : nullptr;
}
const Group* infoAlbum(const Screen& s, int row) {
    const auto* artist = infoArtist(s);
    if (!artist || row < 0 || row >= static_cast<int>(artist->albums.size())) return nullptr;
    return &s.library.catalog->groups[Albums][artist->albums[row]];
}
const Track* libraryTrack(const Screen& s, int row) {
    if (!s.library.catalog || row < 0) return nullptr;
    const auto& tracks = s.library.catalog->tracks;
    const auto* group = currentGroup(s);
    if (group && row < static_cast<int>(group->tracks.size())) return &tracks[group->tracks[row]];
    if (s.category == Search && row < static_cast<int>(s.matches.size())) return &tracks[s.matches[row]];
    if (s.category == Favorites && row < static_cast<int>(s.favorites.size())) return &tracks[s.favorites[row]];
    if (s.category == All && row < static_cast<int>(tracks.size())) return &tracks[row];
    return nullptr;
}
int rowStart(int focus, int size) {
    return std::clamp(focus - 5, 0, std::max(0, size - 8));
}
int itemCount(const Screen& screen, const Playback& playback) {
    switch (screen.page) {
    case Page::Playing: return 6;
    case Page::Library:
        if (screen.category < 0) return static_cast<int>(categories.size());
        if (screen.category == Playlists) {
            if (screen.playlist.empty()) return static_cast<int>(playback.playlists.size());
            return screen.playlist == playback.openPlaylist ? static_cast<int>(playback.playlistSongs.size()) : 0;
        }
        if (screen.category == Favorites) return static_cast<int>(screen.favorites.size());
        if (const auto* group = currentGroup(screen)) return static_cast<int>(group->tracks.size());
        if (const auto* group = facet(screen); group && screen.album < 0 && !group->albums.empty())
            return static_cast<int>(group->albums.size());
        if (const auto* groups = libraryGroups(screen)) return static_cast<int>(groups->size());
        if (screen.category == Search) return static_cast<int>(screen.matches.size());
        return screen.library.catalog && screen.category == All ?
            static_cast<int>(screen.library.catalog->tracks.size()) : 0;
    case Page::Queue: return static_cast<int>(playback.queue.size());
    case Page::Settings: return screen.chooseReplayGain ? 4 : SettingRows;
    }
    return 0;
}

View::View(SDL_Renderer* renderer, const std::string& font)
    : renderer_(renderer), fontPath_(font) {
    fitScreen();
}
// The canvas is at least 640x480 and has the shape of the screen. Large wide screens get one that is
// 540 high, on which the controls find room beside the cover.
void View::fitScreen() {
    int w = 0, h = 0;
    if (SDL_GetRendererOutputSize(renderer_, &w, &h) != 0 || w <= 0 || h <= 0) {
        if (fonts_[Tiny]) return;
        w = 640;
        h = 480;
    }
    if (w == outputWidth_ && h == outputHeight_) return;
    if (outputWidth_) std::printf("Screen: now %dx%d\n", w, h);
    outputWidth_ = w;
    outputHeight_ = h;
    wide_ = h >= 864 && w >= h * 1.5;
    density_ = wide_ ? h / 540.0 : std::min(w / 640.0, h / 480.0);
    width_ = static_cast<int>(std::lround(w / density_));
    height_ = static_cast<int>(std::lround(h / density_));
    SDL_RenderSetLogicalSize(renderer_, width_, height_);
    constexpr std::array<int, 4> sizes{18, 24, 22, 30};
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        fonts_[i].reset(TTF_OpenFont(fontPath_.c_str(), static_cast<int>(std::lround(sizes[i] * density_))));
        if (!fonts_[i]) throw std::runtime_error(TTF_GetError());
    }
}
int View::measure(const std::string& value, Style style) {
    int pixels = 0;
    TTF_SizeUTF8(fonts_[style].get(), value.c_str(), &pixels, nullptr);
    return static_cast<int>(std::lround(pixels / density_));
}
void View::box(SDL_Rect r, SDL_Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(renderer_, &r);
}
void View::outline(SDL_Rect r, SDL_Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int i = 0; i < 2; ++i) {
        SDL_RenderDrawRect(renderer_, &r);
        ++r.x; ++r.y; r.w -= 2; r.h -= 2;
    }
}
View::TextLine View::fit(const std::string& value, Style style, int width, bool ellipsis) {
    auto* font = fonts_[style].get();
    int pixels = 0;
    if (TTF_SizeUTF8(font, value.c_str(), &pixels, nullptr) == 0 && pixels <= width)
        return {value, {}};
    const std::string suffix = ellipsis ? "…" : "";
    const auto ends = textEnds(value);
    auto fits = [&](std::size_t at) {
        const auto line = value.substr(0, at) + suffix;
        return TTF_SizeUTF8(font, line.c_str(), &pixels, nullptr) == 0 && pixels <= width;
    };
    std::size_t low = 0, high = ends.size();
    while (low < high) {
        const auto mid = low + (high - low) / 2;
        if (fits(ends[mid])) low = mid + 1;
        else high = mid;
    }
    auto cut = low ? ends[low - 1] : 0;
    const auto asciiWord = [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (!ellipsis && cut > 0 && cut < value.size() && asciiWord(value[cut - 1]) &&
        asciiWord(value[cut])) {
        auto word = cut;
        while (word && asciiWord(value[word - 1])) --word;
        if (word > 0 && cut - word < 20) cut = word;
    }
    return {cut || ellipsis ? value.substr(0, cut) + suffix : std::string{},
            cut ? value.substr(cut) : std::string{}};
}
void View::text(const std::string& value, int x, int y, int width, Style style,
                SDL_Color color, unsigned lines) {
    auto* font = fonts_[style].get();
    auto remaining = validText(value, font);
    for (unsigned i = 0; i < lines && !remaining.empty(); ++i) {
        auto line = fit(remaining, style, static_cast<int>(width * density_), i + 1 == lines);
        Surface surface(TTF_RenderUTF8_Blended(font, line.part.c_str(), color), SDL_FreeSurface);
        if (surface) {
            Texture tex(SDL_CreateTextureFromSurface(renderer_, surface.get()), SDL_DestroyTexture);
            const SDL_Rect dst{x, y, static_cast<int>(std::lround(surface->w / density_)),
                               static_cast<int>(std::lround(surface->h / density_))};
            if (tex) SDL_RenderCopy(renderer_, tex.get(), nullptr, &dst);
        }
        remaining = std::move(line.rest);
        y += static_cast<int>(std::lround(TTF_FontLineSkip(font) / density_));
    }
}
// Drawn in the pixels of the screen. Lines of the canvas would leave gaps between them where the
// canvas is enlarged.
void View::icon(int glyph, int x, int y, SDL_Color ink) {
    constexpr double size = 24;
    float scale = 1;
    SDL_RenderGetScale(renderer_, &scale, nullptr);
    const int pixels = std::max(1, static_cast<int>(size * scale));
    Surface surface(SDL_CreateRGBSurfaceWithFormat(0, pixels, pixels, 32, SDL_PIXELFORMAT_RGBA32), SDL_FreeSurface);
    if (!surface) return;
    const auto bar = [](double u, double v, double left, double top, double w, double h) {
        return u >= left && u < left + w && v >= top && v < top + h;
    };
    const auto line = [](double u, double v, double x0, double y0, double x1, double y1) {
        const double dx = x1 - x0, dy = y1 - y0;
        const double along = std::clamp(((u - x0) * dx + (v - y0) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
        return std::hypot(u - x0 - along * dx, v - y0 - along * dy) <= 1;
    };
    const auto inside = [&](double u, double v) {
        // Triangles ten wide and twenty high, pointing right from 5 or left from 22.
        if (glyph == 0) return bar(u, v, 7, 2, 3, 20) || (u < 22 && std::abs(v - 12) < u - 12);
        if (glyph <= 2) return (u >= 5 && std::abs(v - 12) < 15 - u) || (glyph == 2 && bar(u, v, 18, 2, 3, 20));
        if (glyph == 3) return line(u, v, 2, 5, 21, 18) || line(u, v, 2, 18, 21, 5) ||
                               line(u, v, 16, 3, 21, 5) || line(u, v, 16, 20, 21, 18);
        if (glyph == 4) return line(u, v, 4, 8, 20, 8) || line(u, v, 20, 8, 16, 4) ||
                               line(u, v, 4, 16, 20, 16) || line(u, v, 4, 16, 8, 20);
        if (glyph == RepeatOneIcon)  // The arrows further apart, with a 1 between them.
            return line(u, v, 3, 5, 21, 5) || line(u, v, 21, 5, 17, 1) ||
                   line(u, v, 3, 19, 21, 19) || line(u, v, 3, 19, 7, 23) ||
                   bar(u, v, 11, 8, 2, 8) || line(u, v, 9.5, 10, 12, 8.7);
        if (glyph == HeartIcon) {
            const double x = (u - 12) / 8.5, y = (12.5 - v) / 8.5, round = x * x + y * y - 1;
            return round * round * round <= x * x * y * y * y;
        }
        return bar(u, v, 5, 3, 5, 18) || bar(u, v, 14, 3, 5, 18);
    };
    constexpr int samples = 4;
    for (int row = 0; row < pixels; ++row)
        for (int column = 0; column < pixels; ++column) {
            int hits = 0;
            for (int i = 0; i < samples * samples; ++i)
                hits += inside((column + (i % samples + 0.5) / samples) * size / pixels,
                               (row + (i / samples + 0.5) / samples) * size / pixels);
            auto* pixel = static_cast<Uint8*>(surface->pixels) + row * surface->pitch + column * 4;
            pixel[0] = ink.r;
            pixel[1] = ink.g;
            pixel[2] = ink.b;
            pixel[3] = static_cast<Uint8>(ink.a * hits / (samples * samples));
        }
    Texture texture(SDL_CreateTextureFromSurface(renderer_, surface.get()), SDL_DestroyTexture);
    const SDL_Rect place{x, y, static_cast<int>(size), static_cast<int>(size)};
    if (texture) SDL_RenderCopy(renderer_, texture.get(), nullptr, &place);
}
void View::button(SDL_Rect r, const std::string& label, bool focus, bool active, int glyph) {
    const bool primary = glyph == 1 || glyph == 5;
    const auto ink = primary && active ? background : active ? textColor : muted;
    box(r, primary && active ? accent : focus ? focusedColor : rowColor);
    if (focus) outline(r, primary && active ? textColor : accent);
    const auto gap = label.rfind(' ');
    const std::string name = label.substr(0, gap);
    const std::string state = gap == std::string::npos ? "" : label.substr(gap + 1);
    const int x = r.x + (r.w - 24) / 2 - (state.empty() ? 0 : 22), y = r.y + 7;
    icon(glyph, x, y, ink);
    text(state, x + 30, y - 1, r.w, Tiny, ink);
    text(name, r.x + std::max(2, (r.w - measure(name, Tiny)) / 2), r.y + 34, r.w - 4, Tiny, ink);
}
void View::artwork(SDL_Rect area, const Art& art) {
    box(area, panel);
    if (shownArt_ != art.surface) {
        shownArt_ = art.surface;
        cover_.reset(art.surface ? SDL_CreateTextureFromSurface(renderer_, art.surface.get()) : nullptr);
    }
    if (cover_ && shownArt_) {
        const auto fit = contain(shownArt_->w, shownArt_->h, area);
        SDL_RenderCopy(renderer_, cover_.get(), nullptr, &fit);
        return;
    }
    const int x = area.x + area.w / 2, y = area.y + area.h / 2;
    for (double radius : {110, 84, 58, 32}) {
        radius *= std::min(1.0, area.h / 330.0);
        for (int i = 0; i < 360; i += 2) {
            const double angle = i * 0.0174532925199433;
            SDL_SetRenderDrawColor(renderer_, ringColor.r, ringColor.g, ringColor.b, 255);
            SDL_RenderDrawPoint(renderer_, x + static_cast<int>(radius * SDL_cos(angle)),
                                           y + static_cast<int>(radius * SDL_sin(angle)));
        }
    }
    box({x - 8, y - 8, 16, 16}, accent);
    text(art.status.empty() ? tr("アートなし") : tr(art.status), area.x + 8, area.y + area.h - 28, area.w - 16, Tiny, muted);
}
void View::playing(const Screen& s, const Playback& p, const Art& art) {
    constexpr int top = 78;
    int left = 12, span = width_ - 24;
    // Where the controls fit beside the cover, it gets the whole height.
    const int tall = height_ - top - 40;
    const bool beside = wide_ && span - tall - 14 >= 480;
    const int controlsY = height_ - 100, railY = controlsY - 18, timeY = railY - 34;
    const std::string title = p.song.title.empty() ? tr("再生キューを選択") : p.song.title;
    const int size = beside ? tall : std::min(timeY - top - 8, width_ * 42 / 100);
    artwork({left, top, size, size}, art);
    const int x = left + size + 14, w = width_ - left - x;
    text(title, x, top - 4, w, Title, textColor, 2);
    text(orDash(p.song.artist), x, top + 84, w, Label, accent);
    text(orDash(p.song.album), x, top + 116, w, Label, muted);
    text(tr("音源  ") + sourceText(p), x, top + 158, w, Tiny, textColor);
    text(tr("出力  ") + outputRateText(p) + (p.outputRate && gainOn(p) ? " · ReplayGain" : ""), x, top + 184, w, Tiny, muted);
    if (beside) {
        left = x;
        span = w;
    }
    const unsigned shown = s.seekPreview >= 0 ? static_cast<unsigned>(s.seekPreview) : p.elapsed;
    const double position = p.duration ? std::min(1.0, static_cast<double>(shown) / p.duration) : 0;
    const std::string total = p.duration ? clockText(p.duration) : "—";
    text(clockText(shown) + (s.seekPreview >= 0 ?
         "  " + confirmButton(s) + tr(" 確定 / ") + backButton(s) + tr(" 取消") : ""), left + 6, timeY, span - 100, Tiny, textColor);
    text(total, left + span - 6 - measure(total, Tiny), timeY, 100, Tiny, muted);
    // While a position is chosen, the hint beside the time needs the room.
    if (s.seekPreview < 0) {
        const std::string place = placeText(p);
        const int placeX = left + (span - measure(place, Tiny)) / 2;
        if (!place.empty()) text(place, placeX, timeY, span / 2, Tiny, muted);
        if (s.favoriteUris.count(p.song.uri)) icon(HeartIcon, place.empty() ? placeX - 12 : placeX - 32, timeY + 1, heartColor);
    }
    const SDL_Rect rail{left + 6, railY, span - 12, 8};
    box(rail, lineColor);
    box({rail.x, rail.y, static_cast<int>(rail.w * position), rail.h}, accent);
    if (s.focus == 0) outline({rail.x - 5, rail.y - 5, rail.w + 10, rail.h + 10}, accent);
    const std::array<std::string, 5> controls{tr("前曲"), p.playing ? tr("一時停止") : tr("再生"), tr("次曲"),
        p.shuffle ? tr("シャッフル ON") : tr("シャッフル OFF"), repeatText(p)};
    const int pitch = (span + 8) / 5;
    for (int i = 0; i < 5; ++i)
        button({left + i * pitch, controlsY, pitch - (beside ? 4 : 8), 64}, controls[i], s.focus == i + 1,
               true, i == 1 && p.playing ? 5 : i == 4 && p.repeatOne ? RepeatOneIcon : i);
}
void View::albumCover(const Screen& s, const Group& group, SDL_Rect image) {
    box(image, panel);
    const auto found = s.covers.find(group.cover);
    if (found != s.covers.end() && found->second) {
        Texture tex(SDL_CreateTextureFromSurface(renderer_, found->second.get()), SDL_DestroyTexture);
        const auto dest = contain(found->second->w, found->second->h, image);
        if (tex) SDL_RenderCopy(renderer_, tex.get(), nullptr, &dest);
    } else {
        const int inset = 12, dot = 4;
        outline({image.x + inset, image.y + inset, image.w - 2 * inset, image.h - 2 * inset}, lineColor);
        box({image.x + (image.w - dot) / 2, image.y + (image.h - dot) / 2, dot, dot}, accent);
    }
}
void View::rows(const Screen& s, const Playback& p) {
    const int count = itemCount(s, p);
    std::string header, detail;
    const auto* selected = currentGroup(s);
    const auto* groups = selected ? nullptr : libraryGroups(s);
    if (s.page == Page::Library) {
        header = s.category < 0 ? tr("音楽ライブラリ") : tr(categories[s.category]);
        if (selected) header = groupName(selected->title, s.category == Folders);
        if (!selected && s.group >= 0 && facet(s)) header = groupName(facet(s)->title, s.category == Folders);
        detail = tr(s.library.status) + (s.library.count ? "  " + std::to_string(s.library.count) : "");
        if (detail.empty() && s.library.catalog) {
            if (selected) {
                detail = counted(selected->tracks.size(), Counted::Songs);
                if (!selected->folder.empty()) detail += tr("  ·  保存先 ") + selected->folder;
            }
            else if (s.category == Recent && groups) detail = counted(groups->size(), Counted::Albums);
            else detail = counted(s.library.catalog->tracks.size(), Counted::Songs);
        }
        if (s.category == Favorites) detail = counted(s.favorites.size(), Counted::Songs);
        if (s.category == Playlists) {
            if (!s.playlist.empty()) header = s.playlist;
            detail = counted(count, s.playlist.empty() ? Counted::Playlists : Counted::Songs);
        }
        if (s.category == Search)
            detail = tr("検索  ") + (s.query.empty() ? tr("文字を入力") : s.query) +
                     (s.query.empty() ? "" : "  ·  " + counted(s.matches.size(), Counted::Songs)) +
                     (s.library.status.empty() ? "" : "  " + tr(s.library.status));
    } else if (s.page == Page::Queue) {
        header = tr("再生キュー");
        detail = counted(p.queue.size(), Counted::Songs);
    } else {
        header = s.chooseReplayGain ? "ReplayGain" : tr("設定");
        detail = tr(s.settingsNotice);
    }
    const int span = width_ - 24;
    // Never more rows than rowStart() covers, for which the thumbnails are loaded.
    const int visible = std::clamp((height_ - 146) / 64, 3, 8);
    const int first = std::clamp(s.focus - (visible - 3), 0, std::max(0, count - visible));
    const std::string place = count > visible ? std::to_string(s.focus + 1) + " / " + std::to_string(count) : "";
    const int placeWidth = place.empty() ? 0 : measure(place, Tiny) + 16;
    const int clockWidth = measure(s.clock, Tiny);
    text(header, 12, 47, span - clockWidth - 16, Title, textColor);
    text(s.clock, 12 + span - clockWidth, 54, clockWidth + 8, Tiny, muted);
    text(detail, 12, 88, span - placeWidth, Tiny, muted);
    if (!place.empty()) text(place, 12 + span - placeWidth + 16, 88, placeWidth, Tiny, accent);
    if (!count) text(tr("項目がありません"), 12, 136, span, Label, muted);
    for (int i = first; i < std::min(first + visible, count); ++i) {
        const SDL_Rect r{12, 116 + (i - first) * 64, span, 60};
        box(r, s.focus == i ? focusedColor : rowColor);
        if (s.focus == i) outline(r, accent);
        int x = r.x + 16;
        int width = span - 28;
        std::string label, note, uri;
        if (s.page == Page::Settings) {
            if (s.chooseReplayGain) {
                const std::array<std::string, 4> modes{"off", "track", "album", "auto"};
                label = modes[i];
                if (p.replayGain == label) note = tr("使用中");
            } else {
                label = tr(settings[i]);
                const std::array<std::string, SettingRows> notes{outputText(s, p) + "  ·  " + outputRateText(p), "ReplayGain · " + orDash(p.replayGain),
                    "←  " + std::to_string(s.brightness) + " / 10  →", confirmButton(s) + tr(" 決定   ") + backButton(s) + tr(" 戻る") + named(s, tr("   Y 操作メニュー")),
                    englishText ? "English" : "日本語", tr(themeNames[s.theme]) + tr("（決定で変更）"), screenOffText(s.screenOff),
                    s.library.status.empty() ? tr("決定で音楽フォルダを読み直す") : tr(s.library.status) + (s.library.count ? "  " + std::to_string(s.library.count) : ""),
                    gainText(s.gain), tr("決定で、スマホの音をこの機器で鳴らす"),
                    tr("決定で、USBでつないだ機器の音をこの機器で鳴らす"), tr("PCやスマホのブラウザーから送る"),
                    (s.date.empty() ? "" : s.date + " " + s.clock + "   ") + tr("決定で、Wi-Fiにつないで合わせる"), tr("電源ボタンの長押しでも切れます")};
                note = notes[i];
            }
        } else if (s.page == Page::Queue) {
            const auto& song = p.queue[i];
            label = song.title;
            note = song.artist;
            uri = song.uri;
            if (song.id == p.song.id) {
                box({r.x + 6, r.y + 12, 4, 36}, accent);
                text(tr("現在曲"), r.x + span - 66, r.y + 17, 60, Tiny, accent);
                width = span - 92;
            }
        } else if (s.category < 0) label = tr(categories[i]);
        else if (s.category == Playlists) {
            if (s.playlist.empty()) label = p.playlists[i];
            else { uri = p.playlistSongs[i].uri; label = p.playlistSongs[i].title; note = orDash(p.playlistSongs[i].artist) + " · " + p.playlistSongs[i].uri; }
        }
        else if (const auto* rowGroup = groupAt(s, i)) {
            const auto& group = *rowGroup;
            label = groupName(group.title, s.category == Folders);
            note = (group.detail.empty() ? "" : groupName(group.detail, false) + " · ") +
                   counted(group.tracks.size(), Counted::Songs);
            if (!group.folder.empty()) note += tr(" · 保存先 ") + group.folder;
            if (!group.folder.empty()) {
                albumCover(s, group, {r.x + 6, r.y + 6, 48, 48});
                x = r.x + 64;
                width = span - 74;
                if (s.category == Recent) note = tr(dateLabel(group.added)) + " · " + note;
            }
        } else if (const auto* track = libraryTrack(s, i)) {
            label = track->title;
            if (s.category != Favorites) uri = track->uri;
            note = orDash(track->artist) + " · " + track->uri;
        }
        if (!uri.empty() && s.favoriteUris.count(uri)) {
            // In the queue the word for the current song is at the right end.
            const int end = x + width + (width < span - 28 ? 0 : 12);
            icon(HeartIcon, end - 30, r.y + (r.h - 24) / 2, heartColor);
            width = end - 38 - x;
        }
        text(label, x, r.y + (note.empty() ? 12 : 0), width, Body, textColor);
        text(note, x, r.y + 32, width, Tiny, muted);
    }
}
void View::draw(const Screen& s, const Playback& p, const Art& art) {
    fitScreen();
    useTheme(s.theme);
    box({0, 0, width_, height_}, background);
    for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
        const int pitch = (width_ - 18) / 4;
        const SDL_Rect tab{12 + i * pitch, 6, pitch - 6, 38};
        const bool current = i == static_cast<int>(s.page);
        box(tab, current ? focusedColor : panel);
        if (current) box({tab.x, tab.y + 35, tab.w, 3}, accent);
        text(tabs[i], tab.x + std::max(4, (tab.w - measure(tabs[i], Label)) / 2), tab.y + 2, tab.w - 8, Label, textColor);
    }
    if (s.page == Page::Playing) {
        int x = 12;
        const int end = width_ - 12 - measure(s.clock, Tiny);
        text(s.clock, end, 48, width_ - end, Tiny, muted);
        const auto part = [&](const std::string& words, SDL_Color color) {
            text(words, x, 48, end - 12 - x, Tiny, color);
            x += measure(words, Tiny);
        };
        part(deviceVolumeText(p), muted);
        part(batteryText(s), batteryLow(s) ? lowColor : muted);
        if (s.headphones >= 0 || !p.dac.empty()) part("   " + outputText(s, p), muted);
        playing(s, p, art);
    } else rows(s, p);
    const std::string charge = chargeText(s);
    const std::string told = !charge.empty() ? charge : tr(!s.notice.empty() ? s.notice : p.notice);
    const std::string confirm = confirmButton(s), back = backButton(s);
    std::string hint;
    if (s.page == Page::Playing)
        hint = confirm + tr(" 決定   L/R 画面") + tr("   L2/R2 曲送り   X 曲の情報") + tr("   Y長押し お気に入り");
    else if (s.page == Page::Queue)
        hint = confirm + tr(" 再生   Y 操作メニュー   Y+上下 曲順   X 曲の情報");
    else hint = confirm + tr(" 決定   ") + back + tr(" 戻る   L/R 画面") +
                (s.page == Page::Library ? tr("   Y 操作メニュー") : "") +
                (s.page == Page::Library && s.category == Playlists && !s.playlist.empty() ? tr("   Y+上下 曲順") : "") +
                (s.page == Page::Library && (libraryTrack(s, s.focus) || (s.category == Playlists && !s.playlist.empty() && itemCount(s, p))) ?
                 tr("   X 曲の情報") : "");
    hint = named(s, hint);
    // One line has to do: anything worth telling takes the place of the button hints.
    text(told.empty() ? hint : told, 12, height_ - 30, width_ - 24, Tiny, told.empty() ? muted : charge.empty() ? accent : lowColor);
    if (s.overlay.kind == OverlayKind::None) return;
    if (s.overlay.kind == OverlayKind::Info) { songInfo(s); return; }
    overlay(s, p);
}
void View::present() { SDL_RenderPresent(renderer_); }

std::vector<std::string> keyboardKeys(int mode, bool search, bool password) {
    static const std::array<const char*, 4> pages{
        "あ い う え お か き く け こ さ し す せ そ た ち つ て と な に ぬ ね の は ひ ふ へ ほ ま み む め も や ゆ よ ら り る れ ろ わ を ん が ぎ ぐ げ ご ざ じ ず ぜ ぞ だ ぢ づ で ど ば び ぶ べ ぼ ぱ ぴ ぷ ぺ ぽ ぁ ぃ ぅ ぇ ぉ ゃ ゅ ょ っ ー",
        "ア イ ウ エ オ カ キ ク ケ コ サ シ ス セ ソ タ チ ツ テ ト ナ ニ ヌ ネ ノ ハ ヒ フ ヘ ホ マ ミ ム メ モ ヤ ユ ヨ ラ リ ル レ ロ ワ ヲ ン ガ ギ グ ゲ ゴ ザ ジ ズ ゼ ゾ ダ ヂ ヅ デ ド バ ビ ブ ベ ボ パ ピ プ ペ ポ ァ ィ ゥ ェ ォ ャ ュ ョ ッ ヴ ー",
        "A B C D E F G H I J K L M N O P Q R S T U V W X Y Z a b c d e f g h i j k l m n o p q r s t u v w x y z 0 1 2 3 4 5 6 7 8 9",
        "! # $ % & ' ( ) + , - . ; = @ [ ] ^ _ ` { } ~ ・ ！ ？ 「 」 （ ） ＋ 〜 ＆ ％ #"};
    std::istringstream chars(password && mode == 3 ? "! \" # $ % & ' ( ) * + , - . / : ; < = > ? @ [ \\ ] ^ _ ` { | } ~" : !search ? pages[mode] : mode == 0 ? std::string(pages[0]) + " ゔ" :
        mode == 2 ? "A B C D E F G H I J K L M N O P Q R S T U V W X Y Z 0 1 2 3 4 5 6 7 8 9" : pages[mode]);
    std::vector<std::string> keys;
    for (std::string item; chars >> item;) keys.push_back(std::move(item));
    keys.resize((keys.size() + keyboardColumns - 1) / keyboardColumns * keyboardColumns);
    for (const auto* control : {"空白", "削除", "決定", "取消"}) keys.emplace_back(control);
    return keys;
}

// The title of a page that covers everything, the time and the battery.
void View::head(const Screen& s, const std::string& title) {
    const int x = 20, w = width_ - 40;
    const std::string battery = batteryText(s), clock = s.clock.empty() ? "" : s.clock + "   ";
    const int batteryWidth = measure(battery, Tiny), clockWidth = measure(clock, Tiny);
    text(title, x, 10, w - batteryWidth - clockWidth - 16, Body, textColor);
    text(clock, x + w - batteryWidth - clockWidth, 14, clockWidth + 8, Tiny, muted);
    text(battery, x + w - batteryWidth, 14, batteryWidth + 8, Tiny, batteryLow(s) ? lowColor : muted);
}
// The device as the USB DAC of a computer.
void View::usbDac(const Screen& s, const Playback& p) {
    using Stage = UsbDacState::Stage;
    const auto& d = s.dac;
    const int x = 20, w = width_ - 40, hintY = height_ - 38;
    head(s, tr("PC・スマホのUSB DACになる"));
    std::string hint = backButton(s) + tr(" 閉じる");
    if (d.stage == Stage::Starting || d.stage == Stage::Off) text(tr("USBを準備しています"), x, 90, w, Label, muted);
    else if (d.stage == Stage::Failed) text(tr("USB DACとして使えません。閉じてから、もう一度開いてください"), x, 90, w, Label, accent, 2);
    else if (d.stage == Stage::Waiting) {
        text(tr("USB-CのケーブルでPCやスマホにつなぎ、音声の出力先で次の名前を選んでください"), x, 70, w, Label, muted, 3);
        text("MX5K", x, 170, w, Title, accent);
    } else {
        text(tr("PCやスマホにつながっています"), x, 70, w, Label, accent);
        text(d.rate ? rateText(static_cast<unsigned>(d.rate)) : tr("音を待っています"), x, 120, w, Title, textColor);
        text(d.muted ? tr("ヘッドホンが外れたため消音しました") : d.sounds ? tr("届いた音をそのままDACチップへ送っています") : tr("停止中"), x, 178, w, Tiny, d.muted ? accent : muted, 2);
        if (d.muted) hint = confirmButton(s) + tr(" 消音を解除   ") + hint;
    }
    if (const auto charge = chargeText(s); !charge.empty()) text(charge, x, hintY - 66, w, Tiny, lowColor);
    text(deviceVolumeText(p) + outputText(s, p), x, hintY - 34, w, Tiny, muted);
    text(hint, x, hintY, w, Tiny, muted);
}
// The networks to choose from, and how the connection goes.
void View::wifi(const Screen& s) {
    using Stage = WifiState::Stage;
    const auto& f = s.wifi;
    const int x = 20, w = width_ - 40, hintY = height_ - 38;
    head(s, s.overlay.title);
    std::string hint = backButton(s) + tr(" 閉じる");
    const auto told = [&](const std::string& words, SDL_Color color) { text(words, x, 90, w, Label, color, 3); };
    if (f.stage == Stage::Off || f.stage == Stage::Starting) told(tr("Wi-Fiを準備しています"), muted);
    else if (f.stage == Stage::Failed) told(tr("Wi-Fiを使えません。閉じてから、もう一度開いてください"), accent);
    else if (f.stage == Stage::Searching) told(tr("Wi-Fiを探しています"), muted);
    else if (f.stage == Stage::Connecting) {
        told(tr("つないでいます"), muted);
        text(f.name, x, 130, w, Title, accent, 2);
        hint = backButton(s) + tr(" ほかのWi-Fiを選ぶ");
    } else if (f.stage == Stage::Connected) told(f.clock == WifiState::Clock::Failed ? tr("時刻のサーバーから返事がありませんでした") : tr("時計を合わせています"), f.clock == WifiState::Clock::Failed ? accent : muted);
    else {
        text(f.error.empty() ? f.networks.empty() ? tr("Wi-Fiが見つかりません") : tr("つなぐWi-Fiを選んでください") : tr(f.error), x, 52, w, Tiny, f.error.empty() ? muted : accent);
        const int top = 84, pitch = 52, count = static_cast<int>(f.networks.size()), visible = std::max(1, (hintY - 6 - top) / pitch);
        const int first = std::clamp(s.overlay.focus - visible / 2, 0, std::max(0, count - visible));
        for (int i = first; i < std::min(first + visible, count); ++i) {
            const auto& one = f.networks[i];
            const SDL_Rect r{x, top + (i - first) * pitch, w, 47};
            box(r, i == s.overlay.focus ? focusedColor : rowColor);
            if (i == s.overlay.focus) outline(r, accent);
            // Four bars, as everywhere.
            const int bars = one.signal > -55 ? 4 : one.signal > -65 ? 3 : one.signal > -75 ? 2 : 1;
            for (int b = 0; b < 4; ++b) box({r.x + r.w - 40 + b * 7, r.y + 28 - b * 5, 5, 8 + b * 5}, b < bars ? accent : lineColor);
            const std::string note = !one.usable ? tr("使えない方式") : one.known ? tr("登録済み") : one.open ? tr("暗号化なし") : "";
            const int noteWidth = note.empty() ? 0 : measure(note, Tiny) + 16;
            text(one.name, r.x + 14, r.y + 7, r.w - 70 - noteWidth, Label, one.usable ? textColor : muted);
            text(note, r.x + r.w - 40 - noteWidth, r.y + 10, noteWidth, Tiny, one.known ? accent : muted);
        }
        if (count) hint = confirmButton(s) + tr(" つなぐ   ") + (f.networks[std::clamp(s.overlay.focus, 0, count - 1)].known ? named(s, tr("Y 登録を消す   ")) : "") + hint;
    }
    if (f.stage == Stage::Connected && f.clock == WifiState::Clock::Failed) hint = named(s, tr("Y ほかのWi-Fiを選ぶ   ")) + hint;
    text(hint, x, hintY, w, Tiny, muted);
}
// Where to go with the browser, the number to enter there, and what is arriving.
void View::transfer(const Screen& s) {
    const auto& t = s.transfer;
    const int x = 20, w = width_ - 40;
    const std::string hint = (t.active ? "" : named(s, tr("Y ほかのWi-Fiを選ぶ   "))) + backButton(s) + tr(" 転送を終える");
    head(s, tr("Wi-Fiで曲を転送"));
    if (!t.error.empty() || t.blocked) {
        text(tr(t.blocked ? "番号の間違いが続いたため止めました" : t.error), x, 90, w, Label, accent, 2);
        if (t.blocked) text(tr("閉じてから、もう一度開いてください"), x, 130, w, Tiny, muted);
        text(hint, x, height_ - 38, w, Tiny, muted);
        return;
    }
    text(tr("1. 同じWi-FiのPCやスマホのブラウザーで、次のアドレスを開く"), x, 88, w, Tiny, muted);
    if (t.addresses.empty()) text(tr("Wi-Fiにつながっていません"), x, 118, w, Label, accent);
    else {
        text(tr("接続中のWi-Fi  ") + s.wifi.name, x, 52, w, Label, textColor);
        text(t.addresses[0], x, 112, w, Title, accent);
    }
    if (t.addresses.size() > 1) text(tr("または ") + t.addresses[1], x, 154, w, Tiny, muted);
    text(tr("2. この番号を入れて、送る曲を選ぶ"), x, 186, w, Tiny, muted);
    std::string pin;
    for (char digit : t.pin) pin += std::string(pin.empty() ? "" : " ") + digit;
    text(pin, x, 210, w, Title, textColor);

    const SDL_Rect area{x, 268, w, 112};
    box(area, panel);
    const int inset = 12, ix = x + inset, iw = w - 2 * inset;
    std::string state = t.active ? tr("受信中 ") + std::to_string(t.index) + " / " + std::to_string(t.total) + "   " + std::to_string(t.percent) + "%" :
                        t.known ? tr("つながりました。ブラウザーで曲を選んでください") : tr("接続を待っています");
    text(state, ix, area.y + 8, iw, t.active ? Label : Tiny, textColor);
    if (t.active) {
        text(t.name, ix, area.y + 42, iw, Tiny, muted);
        const SDL_Rect rail{ix, area.y + 72, iw, 6};
        box(rail, lineColor);
        box({rail.x, rail.y, rail.w * t.percent / 100, rail.h}, accent);
    }
    if (t.saved) text(tr("保存したファイル  ") + std::to_string(t.saved), ix, area.y + 82, iw, Tiny, accent);
    text(s.overlay.warning.empty() ? tr("閉じると転送は止まります。信頼できるWi-Fiで使ってください") : s.overlay.warning,
         x, 390, w, Tiny, s.overlay.warning.empty() ? muted : accent, 2);
    text(hint, x, height_ - 38, w, Tiny, muted);
}
// The device as a loudspeaker of a phone.
void View::receiver(const Screen& s, const Playback& p) {
    using Stage = ReceiverState::Stage;
    const auto& r = s.receiver;
    const int x = 20, w = width_ - 40, hintY = height_ - 38;
    const std::string confirm = confirmButton(s), back = backButton(s);
    head(s, tr("Bluetoothレシーバー"));
    std::string hint = back + tr(" 閉じる");
    if (r.stage == Stage::Starting || r.stage == Stage::Off) text(tr("Bluetoothを準備しています"), x, 90, w, Label, muted);
    else if (r.stage == Stage::Failed) text(tr("Bluetoothを使えません。閉じてから、もう一度開いてください"), x, 90, w, Label, accent, 2);
    else if (r.stage == Stage::Waiting) {
        text(tr("スマホなどのBluetoothの画面で、次の名前を選んでください"), x, 70, w, Label, muted, 2);
        text("MX5K", x, 144, w, Title, accent);
        text(tr("一度つないだ機器は、許可なしでつながります"), x, 200, w, Tiny, muted, 2);
    } else if (r.stage == Stage::Asking) {
        text(r.device, x, 70, w, Title, textColor, 2);
        text(tr("この機器とつなぎますか？"), x, 160, w, Label, accent);
        if (!r.code.empty()) {
            std::string code;
            for (char digit : r.code) code += std::string(code.empty() ? "" : " ") + digit;
            text(code, x, 200, w, Title, textColor);
            text(tr("同じ番号が相手の画面にも出ていることを確かめてください"), x, 246, w, Tiny, muted, 2);
        }
        hint = confirm + tr(" つなぐ   ") + back + tr(" 断る");
    } else {
        text(tr("接続中  ") + r.device, x, 54, w, Label, accent);
        text(r.title.empty() ? tr(r.sounds ? "再生中" : "スマホで曲を再生してください") : r.title, x, 98, w, Title, textColor, 2);
        text(r.artist, x, 190, w, Label, accent);
        text(r.album, x, 222, w, Label, muted);
        icon(r.sounds ? 5 : 1, x, 270, r.sounds ? accent : muted);
        text(tr(r.sounds ? "再生中" : "停止中") + "   " + r.codec + (r.rate ? " · " + rateText(r.rate) : ""), x + 36, 268, w - 36, Tiny, muted);
        hint = confirm + tr(" 再生/停止   L2/R2 曲送り   ") + back + tr(" 切断して閉じる");
    }
    if (!s.overlay.warning.empty()) text(tr(s.overlay.warning), x, hintY - 72, w, Label, accent);
    else if (const auto charge = chargeText(s); !charge.empty()) text(charge, x, hintY - 66, w, Tiny, lowColor);
    text(deviceVolumeText(p) + outputText(s, p), x, hintY - 34, w, Tiny, muted);
    text(hint, x, hintY, w, Tiny, muted);
}
// Three pages over the page below, which stays faintly visible: the file, its tags, and the
// albums of its artist.
void View::songInfo(const Screen& s) {
    const auto& info = s.info;
    const int left = 12, span = width_ - 2 * left;
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    box({0, 0, width_, height_}, shadeColor);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
    const SDL_Rect bar{left, 8, span, 40};
    box(bar, barColor);
    const std::string names[]{either("ファイル", "File"), either("データ", "Data"), either("アーティスト", "Artist")};
    const auto title = names[info.page] + "  " + std::to_string(info.page + 1) + " / 3";
    const int barText = bar.y + 3;
    text("<", bar.x + 14, barText, 60, Label, titleColor);
    text(title, bar.x + (span - measure(title, Label)) / 2, barText, span, Label, titleColor);
    text(">", bar.x + span - 14 - measure(">", Label), barText, 60, Label, titleColor);
    const int hintY = height_ - 30;
    box({0, hintY - 4, width_, height_}, background);
    const auto hint = [&](const std::string& words) { text(named(s, words), left, hintY, span, Tiny, muted); };

    if (info.page == 2) {
        hint(confirmButton(s) + tr(" 決定   ") + backButton(s) + tr(" 戻る   ←/→ L1/R1 ページ   X長押し ファイル削除"));
        const auto* artist = infoArtist(s);
        const int headY = bar.y + bar.h + 6, top = headY + 34;
        if (!artist) { text(tr("項目がありません"), left, headY, span, Label, muted); return; }
        const int count = static_cast<int>(artist->albums.size()), pitch = 64;
        const auto many = counted(artist->albums.size(), Counted::Albums);
        const int manyWidth = measure(many, Tiny);
        text(groupName(artist->title, false), left, headY, span - manyWidth - 12, Label, textColor);
        text(many, left + span - manyWidth, headY + 4, manyWidth + 8, Tiny, muted);
        const int visible = std::max(1, (hintY - 4 - top) / pitch);
        const int first = std::clamp(s.overlay.focus - visible / 2, 0, std::max(0, count - visible));
        for (int i = first; i < std::min(first + visible, count); ++i) {
            const auto& album = *infoAlbum(s, i);
            const SDL_Rect r{left, top + (i - first) * pitch, span, 60};
            box(r, s.overlay.focus == i ? focusedColor : rowColor);
            if (s.overlay.focus == i) outline(r, accent);
            albumCover(s, album, {r.x + 6, r.y + 6, 48, 48});
            const int x = r.x + 64, width = span - 74;
            text(groupName(album.title, false), x, r.y, width, Body, textColor);
            text(groupName(album.detail, false) + " · " + counted(album.tracks.size(), Counted::Songs), x, r.y + 32, width, Tiny, muted);
        }
        return;
    }

    hint(backButton(s) + tr(" 戻る   ←/→ L1/R1 ページ   ↑/↓ スクロール   X長押し ファイル削除"));
    // A value that does not fit beside its name goes on below it.
    struct Line { std::string label, value; bool below; };
    std::vector<Line> lines;
    const int inset = 8, room = span - 2 * inset - 8, gap = 16;
    for (const auto& row : info.rows[info.page]) {
        if (measure(row.label, Label) + gap + measure(row.value, Label) <= room) {
            lines.push_back({row.label, row.value, false});
            continue;
        }
        lines.push_back({row.label, "", false});
        auto rest = validText(row.value, fonts_[Label].get());
        for (int i = 0; i < 20 && !rest.empty(); ++i) {
            auto line = fit(rest, Label, static_cast<int>((room - gap) * density_), false);
            if (line.part.empty()) break;
            lines.push_back({"", line.part, true});
            rest = std::move(line.rest);
        }
    }
    const int top = bar.y + bar.h + 8, pitch = 36, count = static_cast<int>(lines.size());
    const int visible = std::max(1, (hintY - 4 - top) / pitch);
    info.limit = std::max(0, count - visible);
    const int first = std::clamp(s.overlay.focus, 0, info.limit);
    for (int i = first; i < std::min(first + visible, count); ++i) {
        const auto& line = lines[i];
        const int y = top + (i - first) * pitch;
        text(line.label, left + inset, y, room, Label, accent);
        text(line.value, line.below ? left + inset + gap : left + inset + room - measure(line.value, Label), y, room, Label, textColor);
    }
    if (info.limit) {
        const SDL_Rect rail{left + span - 4, top, 4, visible * pitch};
        box(rail, lineColor);
        const int length = std::max(20, rail.h * visible / count);
        box({rail.x, rail.y + (rail.h - length) * first / info.limit, rail.w, length}, accent);
    }
}
void View::overlay(const Screen& s, const Playback& p) {
    const auto& o = s.overlay;
    const std::string confirm = confirmButton(s), back = backButton(s);
    const int left = 20, span = width_ - 40, hintY = height_ - 38;
    box({0, 0, width_, height_}, background);
    outline({6, 6, width_ - 12, height_ - 12}, accent);
    if (o.kind == OverlayKind::Transfer) { transfer(s); return; }
    if (o.kind == OverlayKind::Receiver) { receiver(s, p); return; }
    if (o.kind == OverlayKind::Dac) { usbDac(s, p); return; }
    if (o.kind == OverlayKind::Wifi) { wifi(s); return; }
    text(o.title, left, 10, span, Body, textColor);
    const auto list = [&](int top, int bottom) {
        const int count = static_cast<int>(o.items.size()), visible = std::max(1, (bottom - top) / 48);
        const int first = std::clamp(o.focus - visible / 2, 0, std::max(0, count - visible));
        for (int i = first; i < std::min(first + visible, count); ++i) {
            const SDL_Rect r{left, top + (i - first) * 48, span, 43};
            box(r, i == o.focus ? focusedColor : rowColor);
            if (i == o.focus) outline(r, accent);
            text(o.items[i], r.x + 14, r.y + 5, r.w - 28, Label, textColor);
        }
    };
    if (o.kind == OverlayKind::Menu) {
        text(o.value, left, 50, span, Label, accent, 4);
        list(o.value.empty() ? 52 : 190, hintY - 4);
        text(confirm + tr(" 決定   ") + back + tr(" 戻る"), left, hintY, span, Tiny, muted);
        return;
    }
    static const std::array<const char*, 4> modes{"ひらがな", "カタカナ", "英数字", "記号"};
    box({left, 46, span, 38}, rowColor);
    text(o.value + o.composition + "│", left + 10, 47, span - 20, Body, textColor);
    text(tr(o.warning.empty() ? modes[o.keyboard] : o.warning), left, 86, span, Tiny, o.warning.empty() ? muted : accent);
    const auto keys = keyboardKeys(o.keyboard, o.search, o.password);
    const int lines = std::max(1, (static_cast<int>(keys.size()) + keyboardColumns - 1) / keyboardColumns);
    const int pitchX = span / keyboardColumns, pitchY = std::min(44, (hintY - 4 - 114) / lines);
    for (int i = 0; i < static_cast<int>(keys.size()); ++i) {
        if (keys[i].empty()) continue;
        const SDL_Rect key{left + i % keyboardColumns * pitchX, 114 + i / keyboardColumns * pitchY, pitchX - 4, pitchY - 4};
        box(key, o.focus == i ? focusedColor : rowColor);
        if (o.focus == i) outline(key, accent);
        const auto name = tr(keys[i]);
        text(name, key.x + std::max(2, (key.w - measure(name, Tiny)) / 2), key.y + (key.h - 26) / 2,
             key.w, Tiny, textColor);
    }
    text(confirm + tr(" 入力   ") + back + named(s, tr(" 取消   Y 文字種   START 決定")), left, hintY, span, Tiny, muted);
}
