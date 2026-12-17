#include "view.hpp"

#include <SDL_image.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <stdexcept>

namespace {
constexpr SDL_Color background{12, 17, 24, 255}, panel{22, 31, 43, 255},
                    rowColor{26, 37, 51, 255}, textColor{236, 243, 250, 255},
                    muted{171, 190, 208, 255}, accent{107, 219, 195, 255},
                    focusedColor{36, 73, 78, 255}, lineColor{51, 71, 89, 255};
const std::array<std::string, 4> tabs{"Now Playing", "Library", "Queue", "Settings"};
const std::array<std::string, 7> settings{"音声出力", "再生設定", "音量設定", "画面設定",
                                          "電源管理", "ライブラリ更新", "システム情報"};
const std::array<std::string, CategoryCount> categories{"最近追加した項目", "全曲", "アルバム", "アーティスト",
    "アルバムアーティスト", "ジャンル", "フォルダ", "検索", "プレイリスト", "お気に入り"};
const std::array<Song, 4> libraryDemo{{
    {31, "ひらがなとカタカナ　Blue Hour", "小さな音楽室", "夜明けの記録", ""},
    {32, "風の記憶 — とても長い曲名の表示確認　ＪＰ ｶﾀｶﾅ / English", "試聴用アーティスト",
         "長いアルバム名の折り返しと省略の例", ""},
    {33, "ミックス　１ｓｔ／half-width 123", "GKD-DAP", "合成音の試作", ""},
    {34, "「雨のあと」〜青空へ〜", "ピアノとことば", "秋・冬", ""}
}};
std::string clockText(unsigned seconds) {
    char value[24];
    std::snprintf(value, sizeof(value), "%u:%02u", seconds / 60, seconds % 60);
    return value;
}
std::string orDash(const std::string& value) { return value.empty() ? "—" : value; }
std::string sourceText(const Playback& p) {
    auto bits = p.sourceBits;
    const auto suffix = bits.find(" bit");
    if (suffix != std::string::npos) bits.replace(suffix, 4, "-bit");
    auto rate = p.sourceRate;
    if (!rate.empty()) {
        char* end = nullptr;
        const unsigned long hz = std::strtoul(rate.c_str(), &end, 10);
        if (hz && end && std::string(end) == " Hz") {
            char value[32];
            std::snprintf(value, sizeof value, "%.3f", hz / 1000.0);
            rate = value;
            while (rate.back() == '0') rate.pop_back();
            if (rate.back() == '.') rate.pop_back();
            rate += " kHz";
        }
    }
    return orDash(p.sourceFormat) + " · " + orDash(bits) + " / " + orDash(rate);
}

}
const std::array<std::string, CategoryCount>& libraryCategories() { return categories; }

std::vector<Song> libraryResults(const Screen& screen, const Playback& playback) {
    std::vector<Song> items;
    if (screen.simulated) items.assign(libraryDemo.begin(), libraryDemo.end());
    else items = playback.queue;
    if (!screen.query.empty()) {
        items.erase(std::remove_if(items.begin(), items.end(), [&](const Song& song) {
            return (song.title + "\n" + song.artist + "\n" + song.album + "\n" + song.uri)
                       .find(screen.query) == std::string::npos;
        }), items.end());
    }
    return items;
}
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
        if (screen.simulated) return static_cast<int>(libraryResults(screen, playback).size());
        if (const auto* group = currentGroup(screen)) return static_cast<int>(group->tracks.size());
        if (const auto* group = facet(screen); group && screen.album < 0 && !group->albums.empty())
            return static_cast<int>(group->albums.size());
        if (const auto* groups = libraryGroups(screen)) return static_cast<int>(groups->size());
        if (screen.category == Search) return static_cast<int>(screen.matches.size());
        return screen.library.catalog && screen.category == All ?
            static_cast<int>(screen.library.catalog->tracks.size()) : 0;
    case Page::Queue: return static_cast<int>(playback.queue.size());
    case Page::Settings: return screen.chooseReplayGain ? 4 : screen.chooseLayout ? 2 : static_cast<int>(settings.size());
    }
    return 0;
}

View::View(SDL_Renderer* renderer, const std::string& font)
    : renderer_(renderer),
      fonts_{{Font(TTF_OpenFont(font.c_str(), 26), TTF_CloseFont),
              Font(TTF_OpenFont(font.c_str(), 36), TTF_CloseFont),
              Font(TTF_OpenFont(font.c_str(), 44), TTF_CloseFont),
              Font(TTF_OpenFont(font.c_str(), 62), TTF_CloseFont)}} {
    for (const auto& handle : fonts_)
        if (!handle) throw std::runtime_error(TTF_GetError());
}
void View::box(SDL_Rect r, SDL_Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(renderer_, &r);
}
void View::outline(SDL_Rect r, SDL_Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int i = 0; i < 4; ++i) {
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
        auto line = fit(remaining, style, width, i + 1 == lines);
        Surface surface(TTF_RenderUTF8_Blended(font, line.part.c_str(), color), SDL_FreeSurface);
        if (surface) {
            Texture tex(SDL_CreateTextureFromSurface(renderer_, surface.get()), SDL_DestroyTexture);
            const SDL_Rect dst{x, y, surface->w, surface->h};
            if (tex) SDL_RenderCopy(renderer_, tex.get(), nullptr, &dst);
        }
        remaining = std::move(line.rest);
        y += TTF_FontLineSkip(font);
    }
}
void View::button(SDL_Rect r, const std::string& label, bool focus, bool active, int glyph) {
    const bool primary = glyph == 1 || glyph == 5;
    const auto ink = primary && active ? background : active ? textColor : muted;
    box(r, primary && active ? accent : focus ? focusedColor : rowColor);
    if (focus) outline(r, primary && active ? textColor : accent);
    const int x = r.x + 18, y = r.y + (r.h - 24) / 2;
    const auto line = [&](int x0, int y0, int x1, int y1) {
        SDL_SetRenderDrawColor(renderer_, ink.r, ink.g, ink.b, ink.a);
        SDL_RenderDrawLine(renderer_, x + x0, y + y0, x + x1, y + y1);
    };
    if (glyph <= 2) {
        for (int i = 0; i < 10; ++i) {
            const int col = glyph == 0 ? 21 - i : 5 + i;
            line(col, i + 2, col, 21 - i);
        }
        if (glyph == 0) box({x + 7, y + 2, 3, 20}, ink);
        if (glyph == 2) box({x + 18, y + 2, 3, 20}, ink);
    } else if (glyph == 3) {
        line(2, 5, 21, 18); line(2, 18, 21, 5);
        line(16, 3, 21, 5); line(16, 20, 21, 18);
    } else if (glyph == 4) {
        line(4, 8, 20, 8); line(20, 8, 16, 4);
        line(4, 16, 20, 16); line(4, 16, 8, 20);
    } else {
        box({x + 5, y + 3, 5, 18}, ink);
        box({x + 14, y + 3, 5, 18}, ink);
    }
    text(label, r.x + 54, r.y + 22, r.w - 65, Tiny, ink);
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
    for (int radius : {110, 84, 58, 32}) {
        for (int i = 0; i < 360; i += 2) {
            const double angle = i * 0.0174532925199433;
            SDL_SetRenderDrawColor(renderer_, 66, 116, 123, 255);
            SDL_RenderDrawPoint(renderer_, x + static_cast<int>(radius * SDL_cos(angle)),
                                           y + static_cast<int>(radius * SDL_sin(angle)));
        }
    }
    box({x - 8, y - 8, 16, 16}, accent);
    text(art.status.empty() ? "アートなし" : art.status, area.x + 30, area.y + area.h - 60,
         area.w - 60, Tiny, muted);
}
void View::playing(const Screen& s, const Playback& p, const Art& art) {
    const SDL_Rect region = s.topArt ? SDL_Rect{504, 206, 592, 592} : SDL_Rect{62, 205, 678, 678};
    artwork(region, art);
    const int x = s.topArt ? 62 : 805, y = s.topArt ? 816 : 240;
    const int w = s.topArt ? 1476 : 725;
    text(p.song.title.empty() ? "再生キューを選択" : p.song.title, x, y, w, Title, textColor,
         s.topArt ? 1 : 2);
    text(orDash(p.song.artist), x, y + (s.topArt ? 80 : 166), w, Label, accent);
    text(orDash(p.song.album), x, y + (s.topArt ? 138 : 232), w, Body, muted);
    if (!s.topArt) {
        text("音源  " + sourceText(p), x, 610, w, Tiny, textColor);
        text("MPD内部  " + orDash(p.decoded), x, 670, w, Tiny, muted);
        text("出力レート（sink） " + orDash(s.output.rate), x, 730, w, Tiny, muted);
    } else {
        text("音源 " + sourceText(p) + "    MPD内部 " + orDash(p.decoded) + "    出力レート（sink） " + orDash(s.output.rate),
             x, 1012, w, Tiny, muted);
    }
    const int railY = s.topArt ? 1130 : 1006;
    const int controlsY = s.topArt ? 1192 : 1076;
    if (!s.topArt) box({62, 928, 1476, 278}, panel);
    const SDL_Rect rail{86, railY, 1428, 12};
    box(rail, lineColor);
    const unsigned shownTime = s.seekPreview >= 0 ? static_cast<unsigned>(s.seekPreview) : p.elapsed;
    const double position = p.duration ? std::min(1.0, static_cast<double>(shownTime) / p.duration) : 0;
    box({rail.x, rail.y, static_cast<int>(rail.w * position), rail.h}, accent);
    if (s.focus == 0) outline({rail.x - 8, rail.y - 10, rail.w + 16, rail.h + 20}, accent);
    text(clockText(shownTime) + (s.seekPreview >= 0 ?
         (s.nativeLegends ? "　B 確定 / A 取消" : "　A 確定 / B 取消") : ""),
         86, railY - 52, 800, Tiny, textColor);
    text(p.duration ? clockText(p.duration) : "—", 1400, railY - 52, 110, Tiny, muted);
    const std::array<std::string, 5> controls{"前曲", p.playing ? "一時停止" : "再生",
        "次曲", p.shuffle ? "シャッフル ON" : "シャッフル OFF",
        p.repeat ? "リピート ON" : "リピート OFF"};
    for (int i = 0; i < static_cast<int>(controls.size()); ++i)
        button({86 + i * 287, controlsY, 270, 82}, controls[i], s.focus == i + 1,
               s.simulated || p.connected, i == 1 && p.playing ? 5 : i);
}
void View::rows(const Screen& s, const Playback& p) {
    const int count = itemCount(s, p);
    std::string header, detail;
    const auto* selected = currentGroup(s);
    const auto* groups = selected ? nullptr : libraryGroups(s);
    std::vector<Song> demo;
    if (s.page == Page::Library) {
        header = s.category < 0 ? "音楽ライブラリ" : categories[s.category];
        if (selected) header = selected->title;
        if (!selected && s.group >= 0 && facet(s)) header = facet(s)->title;
        detail = s.simulated ? "試作用データ" : s.library.status;
        if (!s.simulated && detail.empty() && s.library.catalog) {
            if (selected) {
                detail = std::to_string(selected->tracks.size()) + " 曲";
                if (!selected->folder.empty()) detail += "  ·  保存先 " + selected->folder;
            }
            else if (s.category == Recent && groups) detail = std::to_string(groups->size()) + " アルバム";
            else detail = std::to_string(s.library.catalog->tracks.size()) + " 曲";
        }
        if (s.category == Favorites) detail = std::to_string(s.favorites.size()) + " 曲";
        if (s.category == Playlists) {
            if (!s.playlist.empty()) header = s.playlist;
            detail = p.storedNotice.empty() ? std::to_string(count) +
                (s.playlist.empty() ? " プレイリスト" : " 曲") : p.storedNotice;
        }
        if (s.category == Search)
            detail = "検索  " + (s.query.empty() ? "文字を入力" : s.query) + s.composition +
                     (s.library.status.empty() ? "" : "　" + s.library.status);
        if (s.simulated && s.category >= 0) demo = libraryResults(s, p);
    } else if (s.page == Page::Queue) {
        header = "再生キュー";
        detail = std::to_string(p.queue.size()) + " 曲";
    } else {
        header = s.chooseReplayGain ? "ReplayGain" : s.chooseLayout ? "Now Playing の配置" : "設定";
        detail = s.settingsNotice;
    }
    text(header, 62, 172, 1450, Title, textColor);
    text(detail, 62, 265, 1450, Body, muted);
    if (!count) text("項目がありません", 62, 402, 1450, Label, muted);
    const int first = rowStart(s.focus, count);
    for (int i = first; i < std::min(first + 8, count); ++i) {
        const SDL_Rect r{62, 358 + (i - first) * 113, 1476, 97};
        box(r, s.focus == i ? focusedColor : rowColor);
        if (s.focus == i) outline(r, accent);
        int x = r.x + 39;
        int width = 1370;
        std::string label, note;
        if (s.page == Page::Settings) {
            if (s.chooseReplayGain) {
                const std::array<std::string, 4> modes{"off", "track", "album", "auto"};
                label = modes[i];
                if (p.replayGain == label) note = "MPD 適用中";
            } else if (s.chooseLayout) {
                label = i == 0 ? "左配置" : "上配置";
                if (s.topArt == (i == 1)) note = "選択済み";
            } else {
                label = settings[i];
                const std::array<std::string, 7> notes{orDash(s.output.name), "ReplayGain · " + orDash(p.replayGain),
                   "読み取り専用", s.topArt ? "上配置" : "左配置", "未実装", "MPD側で更新", "SDL2"};
                note = notes[i];
            }
        } else if (s.page == Page::Queue) {
            const auto& song = p.queue[i];
            label = song.title;
            note = song.artist;
            if (song.id == p.song.id) {
                box({r.x + 16, r.y + 26, 8, 46}, accent);
                text("現在曲", 1350, r.y + 22, 130, Tiny, accent);
                width = 1200;
            }
        } else if (s.category < 0) label = categories[i];
        else if (s.category == Playlists) {
            if (s.playlist.empty()) label = p.playlists[i];
            else { label = p.playlistSongs[i].title; note = orDash(p.playlistSongs[i].artist) + " · " + p.playlistSongs[i].uri; }
        }
        else if (s.simulated) {
            label = demo[i].title;
            note = demo[i].artist;
        } else if (const auto* rowGroup = groupAt(s, i)) {
            const auto& group = *rowGroup;
            label = group.title;
            note = group.detail.empty() ? std::to_string(group.tracks.size()) + " 曲" :
                   group.detail + " · " + std::to_string(group.tracks.size()) + " 曲";
            if (!group.folder.empty()) note += " · 保存先 " + group.folder;
            if (!group.folder.empty()) {
                const SDL_Rect image{r.x + 15, r.y + 10, 76, 76};
                box(image, panel);
                const auto found = s.covers.find(group.cover);
                if (found != s.covers.end() && found->second) {
                    Texture tex(SDL_CreateTextureFromSurface(renderer_, found->second.get()), SDL_DestroyTexture);
                    const auto dest = contain(found->second->w, found->second->h, image);
                    if (tex) SDL_RenderCopy(renderer_, tex.get(), nullptr, &dest);
                } else {
                    outline({image.x + 22, image.y + 22, 32, 32}, lineColor);
                    box({image.x + 35, image.y + 35, 6, 6}, accent);
                }
                x = r.x + 114;
                width = 1030;
                if (s.category == Recent) text(dateLabel(group.added), 1220, r.y + 26, 280, Tiny, accent);
            }
        } else if (const auto* track = libraryTrack(s, i)) {
            label = track->title;
            note = orDash(track->artist) + " · " + track->uri;
        }
        text(label, x, r.y + 8, width, Body, textColor);
        text(note, x, r.y + 58, width, Tiny, muted);
    }
}
void View::draw(const Screen& s, const Playback& p, const Art& art) {
    box({0, 0, 1600, 1440}, background);
    for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
        const SDL_Rect rect{62 + i * 375, 44, 350, 88};
        box(rect, i == static_cast<int>(s.page) ? focusedColor : panel);
        if (i == static_cast<int>(s.page)) box({rect.x, rect.y + 83, rect.w, 5}, accent);
        text(tabs[i], rect.x + 22, rect.y + 16, rect.w - 44, Body, textColor);
    }
    if (s.page == Page::Playing) {
        text("出力先 " + orDash(s.output.name) + "    音量 " + orDash(s.output.volume) +
             "    ミュート " + orDash(s.output.mute) + "    バッテリー " + orDash(s.output.battery),
             62, 153, 1450, Tiny, muted);
        playing(s, p, art);
    }
    else rows(s, p);
    box({62, 1316, 1476, 2}, lineColor);
    std::string footer = s.simulated ? "デモ" : (p.connected ? "MPD 接続済み" : "MPD 未接続");
    if (!s.simulated && !p.notice.empty() && p.connected) footer = p.notice;
    if (!s.notice.empty()) footer = s.notice;
    else if (s.page == Page::Playing && !s.output.streamGain.empty() && s.output.streamGain != "100%")
        footer += "   MPDストリーム " + s.output.streamGain;
    text(footer, 62, 1338, 1450, Tiny, muted);
    const std::string confirm = s.nativeLegends ? "B" : "A";
    const std::string back = s.nativeLegends ? "A" : "B";
    std::string hint;
    if (s.page == Page::Playing)
        hint = confirm + " 決定   L/R 画面" + (s.simulated ? "" : "   X 停止") + "   Y レイアウト";
    else if (s.page == Page::Queue)
        hint = confirm + " 再生   Y 操作メニュー   ← 上へ   → 下へ   X 停止";
    else hint = confirm + " 決定   " + back + " 戻る   L/R 画面" +
                (s.page == Page::Library ? "   Y 操作メニュー" : "");
    text(hint, 62, 1382, 1450, Tiny, muted);
    if (s.overlay.kind != OverlayKind::None) overlay(s);
}
bool View::capture(const std::string& path) {
    int w = 0, h = 0;
    if (SDL_GetRendererOutputSize(renderer_, &w, &h) != 0) return false;
    Surface surface(SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32),
                    SDL_FreeSurface);
    return surface && SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_RGBA32,
                                           surface->pixels, surface->pitch) == 0 &&
           IMG_SavePNG(surface.get(), path.c_str()) == 0;
}
void View::present() { SDL_RenderPresent(renderer_); }
bool View::textSelfTest() {
    auto* font = fonts_[Body].get();
    const std::string mixed = "ひらがなカタカナ漢字　全角ＡＢＣ ｶﾀｶﾅ 123 Blue";
    if (validText(mixed, font) != mixed || validText("\xf4\x8f\xbf\xbf", font) != "□") return false;
    const auto split = fit(mixed, Body, 300, false);
    const auto clip = fit(mixed, Body, 300, true);
    if (split.part.empty() || split.rest.empty() || split.part + split.rest != mixed ||
        validText(clip.part, font) != clip.part || clip.part.find("…") == std::string::npos)
        return false;
    std::string combining = "Aか\u3099";
    removeLast(combining);
    return combining == "A";
}


std::vector<std::string> keyboardKeys(int mode) {
    static const std::array<const char*, 4> pages{
        "あ い う え お か き く け こ さ し す せ そ た ち つ て と な に ぬ ね の は ひ ふ へ ほ ま み む め も や ゆ よ ら り る れ ろ わ を ん が ぎ ぐ げ ご ざ じ ず ぜ ぞ だ ぢ づ で ど ば び ぶ べ ぼ ぱ ぴ ぷ ぺ ぽ ぁ ぃ ぅ ぇ ぉ ゃ ゅ ょ っ ー",
        "ア イ ウ エ オ カ キ ク ケ コ サ シ ス セ ソ タ チ ツ テ ト ナ ニ ヌ ネ ノ ハ ヒ フ ヘ ホ マ ミ ム メ モ ヤ ユ ヨ ラ リ ル レ ロ ワ ヲ ン ガ ギ グ ゲ ゴ ザ ジ ズ ゼ ゾ ダ ヂ ヅ デ ド バ ビ ブ ベ ボ パ ピ プ ペ ポ ァ ィ ゥ ェ ォ ャ ュ ョ ッ ヴ ー",
        "A B C D E F G H I J K L M N O P Q R S T U V W X Y Z a b c d e f g h i j k l m n o p q r s t u v w x y z 0 1 2 3 4 5 6 7 8 9",
        "! # $ % & ' ( ) + , - . ; = @ [ ] ^ _ ` { } ~ ・ ！ ？ 「 」 （ ） ＋ 〜 ＆ ％ #"};
    std::istringstream chars(pages[mode]);
    std::vector<std::string> keys;
    for (std::string item; chars >> item;) keys.push_back(std::move(item));
    keys.resize((keys.size() + keyboardColumns - 1) / keyboardColumns * keyboardColumns);
    for (const auto* control : {"空白", "削除", "決定", "取消"}) keys.emplace_back(control);
    return keys;
}

void View::overlay(const Screen& s) {
    const auto& o = s.overlay;
    const std::string confirm = s.nativeLegends ? "B" : "A";
    const std::string back = s.nativeLegends ? "A" : "B";
    box({122, 150, 1356, 1120}, background);
    outline({122, 150, 1356, 1120}, accent);
    text(o.title, 174, 194, 1242, Title, textColor);
    if (o.kind == OverlayKind::Menu) {
        const int count = static_cast<int>(o.items.size());
        const int first = rowStart(o.focus, count);
        for (int i = first; i < std::min(first + 8, count); ++i)
            button({174, 309 + (i - first) * 101, 1242, 82},
                   o.items[i], i == o.focus, true, -1);
        text(confirm + " 決定   " + back + " 戻る", 174, 1194, 1190, Tiny, muted);
        return;
    }
    if (o.kind == OverlayKind::ReplayGain) {
        text(o.warning, 174, 294, 1242, Body, accent);
        const int count = static_cast<int>(o.items.size());
        const int first = std::clamp(o.focus - 4, 0, std::max(0, count - 6));
        for (int i = first; i < std::min(first + 6, count); ++i)
            button({174, 371 + (i - first) * 88, 1242, 72}, o.items[i], i == o.focus, true, -1);
        text(o.value, 174, 925, 1242, Tiny, accent);
        text(o.composition, 174, 983, 1242, Tiny, textColor, 3);
        text(confirm + " 決定   " + back + " 戻る", 174, 1194, 1190, Tiny, muted);
        return;
    }
    static const std::array<const char*, 4> modes{"ひらがな", "カタカナ", "英数字", "記号"};
    box({174, 304, 1242, 94}, rowColor);
    text(o.value + o.composition + "│", 196, 320, 1198, Body, textColor);
    text(o.warning, 174, 407, 1242, Tiny, accent);
    text(modes[o.keyboard], 174, 447, 1242, Tiny, muted);
    const auto keys = keyboardKeys(o.keyboard);
    for (int i = 0; i < static_cast<int>(keys.size()); ++i) {
        if (keys[i].empty()) continue;
        const SDL_Rect key{174 + i % keyboardColumns * 104, 500 + i / keyboardColumns * 76, 96, 67};
        box(key, o.focus == i ? focusedColor : rowColor);
        if (o.focus == i) outline(key, accent);
        text(keys[i], key.x + 14, key.y + 15, 78, Tiny, textColor);
    }
    text(confirm + " 入力   " + back + " 取消   Y 文字種", 174, 1194, 1190, Tiny, muted);
}
