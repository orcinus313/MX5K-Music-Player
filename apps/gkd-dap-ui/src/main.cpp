#include "wake.hpp"
#include <charconv>
#include "collections.hpp"
#include "input.hpp"
#include "init_trace.hpp"
#include "storage.hpp"
#include "media.hpp"
#include "player.hpp"
#include "replaygain.hpp"
#include "view.hpp"

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <csignal>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
volatile std::sig_atomic_t stopRequested = 0;
void stopSignal(int) { stopRequested = 1; }
double millis(Clock::time_point from) {
    return std::chrono::duration<double, std::milli>(Clock::now() - from).count();
}
struct Options {
    std::string font, socket, capture, exercise, settings, history, pulse, battery, music, favoriteFile, playlistDir;
    std::string replaygainWorker, replaygainState, initProbe;
    std::vector<std::string> art;
    int idleGraceMs = 0;
    bool v37BacklightWake = false;
    bool trace = false, fullscreen = false, top = false, software = false;
};
Options options(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        auto value = [&] {
            if (++i == argc) throw std::runtime_error("Missing argument for " + key);
            return std::string(argv[i]);
        };
        if (key == "--font") o.font = value();
        else if (key == "--socket") o.socket = value();
        else if (key == "--art") o.art.push_back(value());
        else if (key == "--settings") o.settings = value();
        else if (key == "--favorites") o.favoriteFile = value();
        else if (key == "--playlist-dir") o.playlistDir = value();
        else if (key == "--v37-backlight-wake") o.v37BacklightWake = true;
        else if (key == "--idle-grace-ms") {
            const auto number = value();
            const auto end = number.data() + number.size();
            const auto result = std::from_chars(number.data(), end, o.idleGraceMs);
            if (result.ec != std::errc{} || result.ptr != end || o.idleGraceMs < 0 || o.idleGraceMs > 120000)
                throw std::runtime_error("Invalid --idle-grace-ms");
        }
        else if (key == "--history") o.history = value();
        else if (key == "--pulse-socket") o.pulse = value();
        else if (key == "--battery") o.battery = value();
        else if (key == "--music-root") o.music = value();
        else if (key == "--probe-init") o.initProbe = value();
        else if (key == "--replaygain-worker") o.replaygainWorker = value();
        else if (key == "--replaygain-state") o.replaygainState = value();
        else if (key == "--capture") o.capture = value();
        else if (key == "--exercise") o.exercise = value();
        else if (key == "--trace") o.trace = true;
        else if (key == "--fullscreen") o.fullscreen = true;
        else if (key == "--top-art") o.top = true;
        else if (key == "--software") o.software = true;
        else throw std::runtime_error("Unknown argument: " + key);
    }
    if (!o.initProbe.empty() && o.initProbe != "video" && o.initProbe != "input" && o.initProbe != "font")
        throw std::runtime_error("Specify --probe-init video, input or font");
    if ((o.font.empty() && (o.initProbe.empty() || o.initProbe == "font")) || (!o.socket.empty() && o.socket.front() != '/') ||
        (!o.pulse.empty() && o.pulse.front() != '/'))
        throw std::runtime_error("Specify --font and, for MPD, an absolute local --socket");
    if (!o.replaygainWorker.empty() &&
        (o.replaygainWorker.front() != '/' || o.replaygainState.empty() || o.replaygainState.front() != '/' ||
         o.music.empty() || o.music.front() != '/' || o.socket.empty()))
        throw std::runtime_error("ReplayGain requires absolute worker, state, music and MPD paths");
    return o;
}
struct Libraries {
    Libraries() {
        initStep("sdl-base", [] {
            if (SDL_Init(0) != 0) throw std::runtime_error(SDL_GetError());
        });
    }
    void video() { subsystem("sdl-video", SDL_INIT_VIDEO); }
    void input() { subsystem("sdl-input", SDL_INIT_GAMECONTROLLER); }
    void fonts() {
        initStep("sdl-ttf", [] {
            if (TTF_Init() != 0) throw std::runtime_error(TTF_GetError());
        });
        ttf = true;
    }
    void images() {
        initStep("sdl-image", [&] {
            const int formats = IMG_INIT_JPG | IMG_INIT_PNG;
            image = true;
            if ((IMG_Init(formats) & formats) != formats) throw std::runtime_error(IMG_GetError());
        });
    }
    ~Libraries() {
        if (image) IMG_Quit();
        if (ttf) TTF_Quit();
        SDL_Quit();
    }

private:
    static void subsystem(const char* stage, unsigned flags) {
        initStep(stage, [&] {
            if (SDL_InitSubSystem(flags) != 0) throw std::runtime_error(SDL_GetError());
        });
    }
    bool ttf = false, image = false;
};
class WaylandGraphics {
public:
    WaylandGraphics() {
        InitStage stage("wayland-egl");
        const char* backend = SDL_GetCurrentVideoDriver();
        if (!backend || std::strcmp(backend, "wayland") != 0) {
            stage.finish("skipped");
            return;
        }
        // SDL2 Wayland uses a GLES-backed window texture even for its software renderer.
        // Check EGL/GLES before creating a window that SDL may have to recreate.
        if (SDL_GL_LoadLibrary(nullptr) != 0)
            throw std::runtime_error(std::string("SDL Wayland EGL/GLES: ") + SDL_GetError());
        loaded_ = true;
        stage.finish();
    }
    ~WaylandGraphics() { if (loaded_) SDL_GL_UnloadLibrary(); }

    WaylandGraphics(const WaylandGraphics&) = delete;
    WaylandGraphics& operator=(const WaylandGraphics&) = delete;

private:
    bool loaded_ = false;
};
Playback demo() {
    Playback p;
    p.song = {1, "ひらがなとカタカナ — Blue Hour", "小さな音楽室", "夜明けの記録",
              "試聴用／夜明け.wav"};
    p.sourceFormat = "デモ WAV"; p.sourceBits = "16 bit"; p.sourceRate = "44100 Hz";
    p.elapsed = 32; p.duration = 158;
    p.queue = {p.song, {2, "風の記憶 — とても長い日本語の曲名と English－全角 ＡＢＣ と半角 ｶﾀｶﾅ",
                         "試作アーティスト", "長いアルバム名の表示", "風.wav"},
               {3, "ミックス 123", "GKD-DAP", "合成音", "ミックス.wav"}};
    return p;
}
class App {
    using Controller = std::unique_ptr<SDL_GameController, decltype(&SDL_GameControllerClose)>;
public:
    explicit App(const Options& options)
        : playback(options.socket.empty() ? demo() : Playback{}), opts(options),
          player(initStep("mpd-client-worker", [&] {
              return options.socket.empty() ? nullptr : std::make_unique<Player>(options.socket, options.playlistDir,
                         options.settings.empty() ? "" : options.settings + ".replaygain");
          })),
          library(options.socket.empty() ? nullptr : std::make_unique<Library>(options.socket, options.history)),
          output(options.pulse.empty() && options.battery.empty() ? nullptr :
                 std::make_unique<OutputReader>(options.pulse, options.battery)),
          artwork(640, options.music), thumbnails(112, options.music), favorites(options.favoriteFile),
          replaygain(options.replaygainWorker, options.music, options.replaygainState, options.socket, options.trace) {
        screen.simulated = !player;
        screen.topArt = initStep("layout-settings", [&] { return loadTopLayout(options.settings, options.top); });
        if (opts.trace) std::cout << "LAYOUT=" << (screen.topArt ? "top" : "left") << '\n';
        initStep("controller-open", [&] {
            for (int i = 0; i < SDL_NumJoysticks(); ++i) open(i);
        });
        if (!opts.art.empty()) artwork.request(opts.art[0]);
    }
    bool event(const SDL_Event& e) {
        if (opts.trace) {
            if (e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP) {
                const char* code = SDL_GameControllerGetStringForButton(
                    static_cast<SDL_GameControllerButton>(e.cbutton.button));
                std::cout << "CONTROL device=" << e.cbutton.which
                          << " code=" << int(e.cbutton.button) << " name=" << (code ? code : "unknown")
                          << " pressed=" << int(e.cbutton.state) << " focused=" << screen.active << '\n';
            }
            if (e.type == SDL_JOYBUTTONDOWN || e.type == SDL_JOYBUTTONUP)
                std::cout << "JOYSTICK device=" << e.jbutton.which << " code=" << int(e.jbutton.button)
                          << " pressed=" << int(e.jbutton.state) << '\n';
            if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP)
                std::cout << "KEY code=" << e.key.keysym.sym
                          << " scan=" << e.key.keysym.scancode << " pressed=" << int(e.key.state)
                          << " repeat=" << int(e.key.repeat) << '\n';
            if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED))
                std::cout << "FOCUS=" << (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) << '\n';
        }
        if (e.type == SDL_CONTROLLERDEVICEADDED) open(e.cdevice.which);
        if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
            const auto missing = e.cdevice.which;
            controllers.erase(std::remove_if(controllers.begin(), controllers.end(),
                [missing](const Controller& c) {
                    return SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c.get())) == missing;
                }), controllers.end());
        }
        if (e.type == SDL_WINDOWEVENT) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) screen.active = false;
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) screen.active = true;
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN && !screen.active) return false;
        if (screen.overlay.kind == OverlayKind::Name) {
            auto& editor = screen.overlay;
            if (e.type == SDL_TEXTINPUT) {
                appendName(validText(e.text.text));
                editor.composition.clear();
                return true;
            }
            if (e.type == SDL_TEXTEDITING) {
                editor.composition = validText(e.edit.text);
                return true;
            }
            if (e.type == SDL_KEYDOWN) {
                if (e.key.keysym.sym == SDLK_F2 && !e.key.repeat) return overlayInput(Action::Confirm);
                if (e.key.keysym.sym == SDLK_F3 && !e.key.repeat) return overlayInput(Action::Y);
                if (e.key.keysym.sym == SDLK_BACKSPACE) { eraseName(); return true; }
                if (e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER) {
                    if (editor.composition.empty()) finishName();
                    return true;
                }
                if (e.key.keysym.sym != SDLK_ESCAPE && e.key.keysym.sym != SDLK_F10 &&
                    e.key.keysym.sym != SDLK_UP && e.key.keysym.sym != SDLK_DOWN &&
                    e.key.keysym.sym != SDLK_LEFT && e.key.keysym.sym != SDLK_RIGHT) return false;
            }
        }
        if (screen.search) {
            if (e.type == SDL_TEXTINPUT) {
                if (screen.query.size() + std::strlen(e.text.text) <= 160)
                    screen.query += validText(e.text.text);
                screen.composition.clear();
                searchMatches();
                screen.focus = 0;
                return true;
            }
            if (e.type == SDL_TEXTEDITING) {
                screen.composition = validText(e.edit.text);
                return true;
            }
            if (e.type == SDL_KEYDOWN) {
                const auto key = e.key.keysym.sym;
                if (key == SDLK_BACKSPACE) {
                    removeLast(screen.query);
                    searchMatches();
                    screen.focus = 0;
                    return true;
                }
                if (key != SDLK_RETURN && key != SDLK_ESCAPE && key != SDLK_UP &&
                    key != SDLK_DOWN && key != SDLK_F10) return false;
            }
        }
        const Action action = inputAction(e);
        if (action == Action::Quit) quitting = true;
        if (action == Action::None || action == Action::Quit) return false;
        const bool accepted = act(action);
        if (opts.trace)
            std::cout << "ACTION=" << static_cast<int>(action) << " accepted=" << accepted
                      << " page=" << static_cast<int>(screen.page) << " focus=" << screen.focus
                      << " category=" << screen.category << " group=" << screen.group
                      << " album_group=" << screen.album << " overlay=" << static_cast<int>(screen.overlay.kind)
                      << " overlay_focus=" << screen.overlay.focus << '\n';
        return accepted;
    }
    bool poll() {
        bool change = replaygain.poll(screen.overlay, screen.notice);
        const auto previousCatalog = screen.library.catalog;
        if (library && library->read(libraryRevision, screen.library)) {
            if (previousCatalog != screen.library.catalog) {
                screen.group = screen.album = -1;
                refreshFavorites();
                screen.covers.clear();
                searchMatches();
                clampFocus();
            }
            if (opts.trace)
                std::cout << "LIBRARY tracks=" << (screen.library.catalog ? screen.library.catalog->tracks.size() : 0)
                          << " ms=" << screen.library.millis << " status=" << screen.library.status << '\n';
            change = true;
        }
        if (output && output->read(outputRevision, screen.output)) {
            if (opts.trace)
                std::cout << "OUTPUT name=" << screen.output.name << " rate=" << screen.output.rate
                          << " volume=" << screen.output.volume << " mute=" << screen.output.mute
                          << " stream_gain=" << screen.output.streamGain
                          << " battery=" << screen.output.battery << '\n';
            change = true;
        }
        Art thumb;
        if (thumbnails.read(thumb)) {
            thumbActive.clear();
            if (screen.covers.size() >= 16) screen.covers.clear();
            if (opts.trace) std::cout << "THUMB " << thumb.status << " path=" << thumb.path
                                     << " cache_bytes=" << thumb.cacheBytes << '\n';
            const bool decoded = static_cast<bool>(thumb.surface);
            screen.covers[thumb.path] = std::move(thumb.surface);
            change = change || (decoded && screen.page == Page::Library);
        }
        if (thumbActive.empty() && screen.page == Page::Library && !currentGroup(screen)) {
            const int count = itemCount(screen, playback);
            const int first = rowStart(screen.focus, count);
            for (int i = first; i < std::min(first + 8, count); ++i) {
                const auto* group = groupAt(screen, i);
                if (group && !group->folder.empty() && !screen.covers.count(group->cover)) {
                    thumbActive = group->cover;
                    thumbnails.request(thumbActive, opts.socket);
                    break;
                }
            }
        }
        const auto previousUri = playback.song.uri;
        const auto oldPlaylist = playback.openPlaylist;
        if (player && player->read(revision, playback)) {
            if (!screen.playlist.empty() && oldPlaylist == screen.playlist && playback.connected &&
                playback.openPlaylist != oldPlaylist && !playback.openPlaylist.empty())
                screen.playlist = playback.openPlaylist;
            if (!screen.playlist.empty() && playback.connected &&
                std::find(playback.playlists.begin(), playback.playlists.end(), screen.playlist) == playback.playlists.end())
                screen.playlist.clear();
            if (previousUri != playback.song.uri) screen.seekPreview = -1;
            if (opts.art.empty() && previousUri != playback.song.uri) {
                art = {};
                artwork.request(playback.song.uri, opts.socket);
            }
            clampFocus();
            if (opts.trace)
                std::cout << "MPD connected=" << playback.connected << " playing=" << playback.playing
                          << " paused=" << playback.paused << " id=" << playback.song.id
                          << " elapsed=" << playback.elapsed << " duration=" << playback.duration
                          << " queue=" << playback.queue.size() << " title=" << playback.song.title
                          << " artist=" << playback.song.artist << " album=" << playback.song.album
                          << " uri=" << playback.song.uri << '\n';
            change = true;
        }
        Art prepared;
        if (artwork.read(prepared) && (!player || !opts.art.empty() || prepared.path == playback.song.uri)) {
            art = std::move(prepared);
            if (opts.trace)
                std::cout << "ART " << art.status << " ms=" << art.millis
                          << " cache_bytes=" << art.cacheBytes << " path=" << art.path << '\n';
            change = true;
        }
        return change;
    }

    Screen screen;
    Playback playback;
    Art art;
    bool quitting = false;
    const Options& opts;
    void requestArt(const std::string& path) { artwork.request(path); }

private:
    enum class Choice {
        Cancel, Send, Play, Append, Next, AddToList, AddAlbum, AddAlbumToList, Favorite,
        Remove, Up, Down, Clear, Save, Create, Rename, PickList, ReplayTrack, ReplayGroup
    };
    std::vector<Choice> choices;
    std::vector<std::string> menuUris, menuAlbum;
    std::string menuTitle, menuTrackId, menuPlaylist;
    int menuPosition = -1, menuQueueId = -1;
    Command pending{Operation::Stop};

    void refreshFavorites() {
        screen.favorites.clear();
        if (!screen.library.catalog) return;
        const auto& tracks = screen.library.catalog->tracks;
        for (std::size_t i = 0; i < tracks.size(); ++i)
            if (favorites.contains(tracks[i].uri, tracks[i].trackId)) screen.favorites.push_back(i);
    }
    void closeOverlay() {
        if (screen.overlay.kind == OverlayKind::Name) SDL_StopTextInput();
        screen.overlay = {};
        choices.clear();
    }
    void openMenu(const std::string& title) {
        closeOverlay();
        screen.overlay.kind = OverlayKind::Menu;
        screen.overlay.title = title;
    }
    void option(Choice operation, const std::string& label) {
        choices.push_back(operation);
        screen.overlay.items.push_back(label);
    }
    void request(Command command) {
        screen.notice.clear();
        if (player && playback.connected) player->send(std::move(command));
        else screen.notice = "MPD 未接続";
    }
    void confirm(Command command, const std::string& title) {
        pending = std::move(command);
        openMenu(title);
        option(Choice::Cancel, "取り消す");
        option(Choice::Send, "実行する");
    }
    void openName(Operation operation, const std::string& name = {}) {
        closeOverlay();
        pending = {operation};
        pending.name = name;
        screen.overlay.kind = OverlayKind::Name;
        screen.overlay.title = operation == Operation::RenamePlaylist ? "プレイリスト名を変更" :
                               operation == Operation::SaveQueue ? "キューを保存する名前" :
                               "新しいプレイリストの名前";
        screen.overlay.value = name;
        SDL_StartTextInput();
    }
    void appendName(const std::string& chars) {
        auto& editor = screen.overlay;
        if (editor.value.size() + chars.size() <= 180) editor.value += chars;
        else {
            editor.limitReached = true;
            editor.warning = "名前は180バイトまでです";
        }
    }
    void eraseName() {
        auto& editor = screen.overlay;
        removeLast(editor.value);
        editor.limitReached = false;
        editor.warning.clear();
    }
    void finishName() {
        auto& editor = screen.overlay;
        if (editor.limitReached) return;
        if (!validPlaylistName(editor.value)) {
            editor.warning = "名前が空、または使用できない文字があります";
            return;
        }
        if (std::find(playback.playlists.begin(), playback.playlists.end(), editor.value) != playback.playlists.end()) {
            if (pending.operation == Operation::RenamePlaylist && pending.name == editor.value) closeOverlay();
            else editor.warning = "同名のプレイリストがあります";
            return;
        }
        if (pending.operation == Operation::RenamePlaylist) pending.newName = editor.value;
        else pending.name = editor.value;
        closeOverlay();
        request(std::move(pending));
    }
    void addListChoices(const std::string& title, const std::vector<std::string>& uris) {
        openMenu(title);
        pending = {Operation::AddToPlaylist};
        pending.uris = uris;
        for (const auto& name : playback.playlists) option(Choice::PickList, name);
        if (playback.playlists.empty()) option(Choice::Cancel, "先にプレイリストを作成してください");
    }
    void collectionMenu() {
        leaveSearch();
        menuUris.clear(); menuAlbum.clear(); menuTrackId.clear(); menuPlaylist.clear();
        menuPosition = -1; menuQueueId = -1;
        if (screen.page == Page::Queue) {
            openMenu("キューの操作");
            if (!playback.queue.empty()) {
                menuQueueId = playback.queue[screen.focus].id;
                option(Choice::Play, "選択した曲から再生");
                if (screen.focus > 0) option(Choice::Up, "曲を1つ上へ");
                if (screen.focus + 1 < static_cast<int>(playback.queue.size())) option(Choice::Down, "曲を1つ下へ");
                option(Choice::Remove, "選択した曲を削除");
                option(Choice::Clear, "キューを全消去");
            }
            option(Choice::Save, "キューをプレイリストに保存");
            return;
        }
        if (screen.category == Playlists) {
            openMenu("プレイリストの操作");
            if (screen.playlist.empty()) {
                option(Choice::Create, "新規プレイリスト");
                if (!playback.playlists.empty()) {
                    menuPlaylist = playback.playlists[screen.focus];
                    option(Choice::Rename, "名前を変更");
                    option(Choice::Remove, "プレイリストを削除");
                }
                return;
            }
            menuPlaylist = screen.playlist;
            if (screen.playlist != playback.openPlaylist || playback.playlistSongs.empty()) {
                option(Choice::Rename, "名前を変更");
                option(Choice::Remove, "プレイリストを削除");
                return;
            }
            menuPosition = screen.focus;
            menuUris = {playback.playlistSongs[screen.focus].uri};
            option(Choice::Play, "選択した曲から再生");
            option(Choice::Append, "キュー末尾に追加");
            option(Choice::Next, "次に再生");
            if (screen.focus > 0) option(Choice::Up, "曲を1つ上へ");
            if (screen.focus + 1 < static_cast<int>(playback.playlistSongs.size())) option(Choice::Down, "曲を1つ下へ");
            option(Choice::Remove, "選択した曲を削除");
            option(Choice::Rename, "プレイリスト名を変更");
            return;
        }
        const auto* track = libraryTrack(screen, screen.focus);
        const auto* album = currentGroup(screen);
        if (!album) album = groupAt(screen, screen.focus);
        if (album && (!album->folder.empty() || screen.category == Folders))
            for (auto index : album->tracks) menuAlbum.push_back(screen.library.catalog->tracks[index].uri);
        if (!track && menuAlbum.empty()) return;
        menuTitle = track ? track->title : album->title;
        openMenu(menuTitle);
        if (track) {
            menuUris = {track->uri};
            menuTrackId = track->trackId;
            option(Choice::Play, "曲を再生");
            option(Choice::Append, "曲をキュー末尾に追加");
            option(Choice::Next, "曲を次に再生");
            option(Choice::AddToList, "曲をプレイリストに追加");
            option(Choice::Favorite, favorites.contains(track->uri, track->trackId) ?
                   "お気に入りを解除" : "お気に入りに登録");
        }
        if (replaygain.enabled()) {
            if (track) option(Choice::ReplayTrack, "ReplayGain解析 (曲)");
            if (!menuAlbum.empty()) option(Choice::ReplayGroup, screen.category == Folders ?
                                          "ReplayGain解析 (フォルダ)" : "ReplayGain解析 (アルバム)");
        }
        if (!menuAlbum.empty()) {
            option(Choice::AddAlbum, "アルバム全曲をキュー末尾に追加");
            option(Choice::AddAlbumToList, "アルバム全曲をプレイリストに追加");
        }
    }
    void choose(Choice choice, std::string selected) {
        closeOverlay();
        Command cmd{Operation::Stop};
        cmd.value = menuPosition >= 0 ? menuPosition : menuQueueId;
        cmd.name = menuPlaylist;
        if (!menuUris.empty()) cmd.uri = menuUris.front();
        switch (choice) {
        case Choice::ReplayTrack: case Choice::ReplayGroup:
            replaygain.open(screen.overlay, menuTitle, choice == Choice::ReplayTrack ? menuUris : menuAlbum,
                            choice == Choice::ReplayGroup);
            return;
        case Choice::Cancel: return;
        case Choice::Send: request(std::move(pending)); return;
        case Choice::Play:
            cmd.operation = menuQueueId >= 0 ? Operation::PlayId :
                            menuPosition >= 0 ? Operation::PlayPlaylist : Operation::PlayUri;
            break;
        case Choice::Append: case Choice::Next: case Choice::AddAlbum:
            cmd.operation = choice == Choice::Next ? Operation::PlayNext : Operation::Append;
            cmd.uris = choice == Choice::AddAlbum ? menuAlbum : menuUris;
            break;
        case Choice::AddToList: case Choice::AddAlbumToList:
            addListChoices("追加先のプレイリスト", choice == Choice::AddAlbumToList ? menuAlbum : menuUris);
            return;
        case Choice::Favorite:
            if (favorites.toggle(cmd.uri, menuTrackId)) {
                screen.notice = favorites.contains(cmd.uri, menuTrackId) ? "お気に入りに登録しました" : "お気に入りを解除しました";
                refreshFavorites();
                clampFocus();
            } else screen.notice = "お気に入りを保存できません";
            return;
        case Choice::Remove:
            cmd.operation = menuQueueId >= 0 ? Operation::Remove :
                            menuPosition >= 0 ? Operation::RemoveFromPlaylist : Operation::DeletePlaylist;
            confirm(std::move(cmd), menuPlaylist.empty() || menuPosition >= 0 ?
                    "選択した曲を削除しますか？" : "削除しますか？  " + menuPlaylist);
            return;
        case Choice::Up: case Choice::Down:
            cmd.delta = choice == Choice::Up ? -1 : 1;
            cmd.operation = menuPosition >= 0 ? Operation::MovePlaylistSong :
                            choice == Choice::Up ? Operation::Up : Operation::Down;
            break;
        case Choice::Clear:
            cmd.operation = Operation::Clear;
            cmd.version = playback.queueVersion;
            confirm(std::move(cmd), "キューを全消去しますか？");
            return;
        case Choice::Save: openName(Operation::SaveQueue); return;
        case Choice::Create: openName(Operation::NewPlaylist); return;
        case Choice::Rename: openName(Operation::RenamePlaylist, menuPlaylist); return;
        case Choice::PickList:
            pending.name = std::move(selected);
            request(std::move(pending));
            return;
        }
        request(std::move(cmd));
    }
    bool overlayInput(Action action) {
        auto& editor = screen.overlay;
        if (action == Action::Back) { closeOverlay(); return true; }
        if (editor.kind == OverlayKind::Menu) {
            if (action == Action::Up || action == Action::Down) {
                editor.focus = std::clamp(editor.focus + (action == Action::Down ? 1 : -1), 0,
                                         static_cast<int>(choices.size()) - 1);
                return true;
            }
            if (action == Action::Confirm && !choices.empty()) {
                choose(choices[editor.focus], editor.items[editor.focus]);
                return true;
            }
            return false;
        }
        if (action == Action::Y) { editor.keyboard = (editor.keyboard + 1) % 4; editor.focus = 0; return true; }
        const auto keys = keyboardKeys(editor.keyboard);
        if (action == Action::Confirm) {
            const auto& key = keys[editor.focus];
            if (key == "決定") finishName();
            else if (key == "取消") closeOverlay();
            else if (key == "削除") eraseName();
            else if (key == "空白") appendName(" ");
            else appendName(key);
            return true;
        }
        if (action == Action::Up || action == Action::Down || action == Action::Left || action == Action::Right) {
            const int delta = action == Action::Up ? -keyboardColumns : action == Action::Down ?
                              keyboardColumns : action == Action::Left ? -1 : 1;
            int target = editor.focus + delta;
            if (action == Action::Down && target >= static_cast<int>(keys.size()) - 4)
                target = std::min(target, static_cast<int>(keys.size()) - 1);
            if (target >= 0 && target < static_cast<int>(keys.size()) && keys[target].empty() && delta > 0)
                while (target < static_cast<int>(keys.size()) && keys[target].empty()) ++target;
            if (target >= 0 && target < static_cast<int>(keys.size()) && keys[target].empty() && delta < 0)
                while (target >= 0 && keys[target].empty()) --target;
            if (target >= 0 && target < static_cast<int>(keys.size())) editor.focus = target;
            return true;
        }
        return false;
    }
    void searchMatches() {
        screen.matches.clear();
        if (!screen.library.catalog || screen.category != Search) return;
        const auto& tracks = screen.library.catalog->tracks;
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            const auto& t = tracks[i];
            if (screen.query.empty() || t.title.find(screen.query) != std::string::npos ||
                t.artist.find(screen.query) != std::string::npos ||
                t.album.find(screen.query) != std::string::npos ||
                t.uri.find(screen.query) != std::string::npos) screen.matches.push_back(i);
        }
    }
    void setLayout(bool top) {
        screen.topArt = top;
        screen.settingsNotice.clear();
        if (!opts.settings.empty() && !replaceFile(opts.settings, top ? "layout=top\n" : "layout=left\n"))
            screen.settingsNotice = "設定を保存できません";
        if (opts.trace) std::cout << "LAYOUT=" << (top ? "top" : "left") << '\n';
    }
    void clampFocus() {
        screen.focus = std::clamp(screen.focus, 0, std::max(0, itemCount(screen, playback) - 1));
    }
    void open(int i) {
        if (!SDL_IsGameController(i)) return;
        const auto instance = SDL_JoystickGetDeviceInstanceID(i);
        for (const auto& controller : controllers)
            if (SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controller.get())) == instance)
                return;
        if (auto* handle = SDL_GameControllerOpen(i)) {
            controllers.emplace_back(handle, SDL_GameControllerClose);
            auto* joystick = SDL_GameControllerGetJoystick(handle);
            const char* name = joystick ? SDL_JoystickName(joystick) : nullptr;
            if (name && std::strcmp(name, "gkd_atom_joypad") == 0 &&
                SDL_JoystickGetVendor(joystick) == 0x0001 && SDL_JoystickGetProduct(joystick) == 0x2103)
                screen.nativeLegends = true;
        }
    }
    void leaveSearch() {
        if (screen.search) SDL_StopTextInput();
        screen.search = false;
        screen.composition.clear();
    }
    void send(Operation operation, int value = 0) {
        if (player) {
            if (playback.connected) player->send({operation, value, {}});
            return;
        }
        switch (operation) {
        case Operation::Toggle: playback.playing = !playback.playing; break;
        case Operation::Shuffle: playback.shuffle = !playback.shuffle; break;
        case Operation::Repeat: playback.repeat = !playback.repeat; break;
        case Operation::Seek: playback.elapsed = value; break;
        case Operation::PlayId:
            for (const auto& song : playback.queue) if (song.id == value) playback.song = song;
            break;
        default: break;
        }
    }
    bool act(Action a) {
        if (screen.overlay.kind == OverlayKind::ReplayGain) return replaygain.input(screen.overlay, a);
        if (a == Action::X && player) {
            send(Operation::Stop);
            return true;
        }
        if (screen.overlay.kind != OverlayKind::None) return overlayInput(a);
        if (a == Action::Y && (screen.page == Page::Queue ||
                              (screen.page == Page::Library && screen.category >= 0))) {
            collectionMenu();
            return screen.overlay.kind != OverlayKind::None;
        }
        if (a == Action::TabLeft || a == Action::TabRight) {
            const auto page = static_cast<int>(screen.page);
            focus[page] = screen.focus;
            screen.seekPreview = -1;
            leaveSearch();
            const int next = (page + (a == Action::TabRight ? 1 : 3)) % 4;
            screen.page = static_cast<Page>(next);
            screen.focus = focus[next];
            clampFocus();
            return true;
        }
        if (a == Action::Transport) { send(Operation::Toggle); return true; }
        if (a == Action::Up || a == Action::Down) {
            screen.seekPreview = -1;
            screen.focus += a == Action::Down ? 1 : -1;
            clampFocus();
            return true;
        }
        if (screen.page == Page::Playing) {
            if (a == Action::Y) { setLayout(!screen.topArt); return true; }
            if (a == Action::X && !opts.art.empty()) {
                artIndex = (artIndex + 1) % (opts.art.size() + 1);
                artwork.request(artIndex < opts.art.size() ? opts.art[artIndex] : std::string{});
                return true;
            }
            if (a == Action::Left || a == Action::Right) {
                if (screen.focus == 0 && playback.duration) {
                    const int position = screen.seekPreview >= 0 ? screen.seekPreview :
                                         static_cast<int>(playback.elapsed);
                    screen.seekPreview = std::clamp(position + (a == Action::Right ? 5 : -5),
                                                    0, static_cast<int>(playback.duration - 1));
                }
                else {
                    screen.focus += a == Action::Right ? 1 : -1;
                    clampFocus();
                }
                return true;
            }
            if (screen.seekPreview >= 0 && (a == Action::Confirm || a == Action::Back)) {
                if (a == Action::Confirm) send(Operation::Seek, screen.seekPreview);
                screen.seekPreview = -1;
                return true;
            }
            if (a == Action::Confirm && screen.focus > 0) {
                const std::array<Operation, 5> actions{Operation::Previous, Operation::Toggle,
                    Operation::Next, Operation::Shuffle, Operation::Repeat};
                send(actions[screen.focus - 1]);
                return true;
            }
        }
        if (screen.page == Page::Settings) {
            static const std::array<std::string, 4> gainModes{"off", "track", "album", "auto"};
            if (screen.chooseReplayGain && (a == Action::Confirm || a == Action::Back)) {
                if (a == Action::Confirm && playback.connected && !playback.replayGain.empty()) {
                    Command change{Operation::ReplayGain};
                    change.name = gainModes.at(screen.focus);
                    request(std::move(change));
                }
                screen.chooseReplayGain = false;
                screen.focus = 1;
                return true;
            }
            if (!screen.chooseLayout && a == Action::Confirm && screen.focus == 1) {
                if (playback.connected && !playback.replayGain.empty()) {
                    screen.chooseReplayGain = true;
                    const auto mode = std::find(gainModes.begin(), gainModes.end(), playback.replayGain);
                    screen.focus = mode == gainModes.end() ? 0 : static_cast<int>(mode - gainModes.begin());
                }
                return true;
            }
            if (screen.chooseLayout && (a == Action::Confirm || a == Action::Back)) {
                if (a == Action::Confirm) setLayout(screen.focus == 1);
                screen.chooseLayout = false;
                screen.focus = 3;
                return true;
            }
            if (a == Action::Confirm && screen.focus == 3) {
                screen.chooseLayout = true;
                screen.focus = screen.topArt ? 1 : 0;
                return true;
            }
        }
        if (screen.page == Page::Library) {
            if (screen.category == Playlists && a == Action::Back && !screen.playlist.empty()) {
                screen.playlist.clear();
                screen.focus = 0;
                request({Operation::OpenPlaylist});
                return true;
            }
            if (a == Action::Back && screen.album >= 0) {
                screen.focus = screen.albumFocus;
                screen.album = -1;
                clampFocus();
                return true;
            }
            if (a == Action::Back && screen.group >= 0) {
                screen.focus = screen.groupFocus;
                screen.group = -1;
                clampFocus();
                return true;
            }
            if (a == Action::Back && screen.category >= 0) {
                leaveSearch();
                screen.focus = screen.category;
                screen.category = -1;
                screen.query.clear();
                return true;
            }
            if (a == Action::Confirm && screen.category < 0) {
                screen.category = screen.focus;
                screen.focus = 0;
                if (screen.category == Search) {
                    searchMatches();
                    screen.search = true;
                    SDL_StartTextInput();
                }
                return true;
            }
            if (a == Action::Confirm && screen.search) {
                leaveSearch();
                return true;
            }
            if (a == Action::Confirm && !screen.simulated) {
                if (screen.category == Playlists) {
                    if (screen.playlist.empty()) {
                        if (playback.playlists.empty()) openName(Operation::NewPlaylist);
                        else {
                            screen.playlist = playback.playlists[screen.focus];
                            Command cmd{Operation::OpenPlaylist};
                            cmd.name = screen.playlist;
                            screen.focus = 0;
                            request(std::move(cmd));
                        }
                    } else if (screen.playlist == playback.openPlaylist && !playback.playlistSongs.empty()) {
                        Command cmd{Operation::PlayPlaylist, screen.focus, playback.playlistSongs[screen.focus].uri};
                        cmd.name = screen.playlist;
                        request(std::move(cmd));
                    }
                    return true;
                }
                if (groupAt(screen, screen.focus)) {
                    if (screen.group < 0) screen.group = screen.groupFocus = screen.focus;
                    else screen.album = screen.albumFocus = screen.focus;
                    screen.focus = 0;
                    return true;
                }
                if (const auto* track = libraryTrack(screen, screen.focus))
                    if (playback.connected) player->send({Operation::PlayUri, 0, track->uri});
                return true;
            }
        }
        if (screen.page == Page::Queue && !playback.queue.empty()) {
            const int id = playback.queue[screen.focus].id;
            if (a == Action::Confirm) send(Operation::PlayId, id);
            else if (a == Action::Left && screen.focus > 0) {
                send(Operation::Up, id);
                --screen.focus;
            } else if (a == Action::Right && screen.focus + 1 < itemCount(screen, playback)) {
                send(Operation::Down, id);
                ++screen.focus;
            } else return false;
            return true;
        }
        return false;
    }

    std::unique_ptr<Player> player;
    std::unique_ptr<Library> library;
    std::unique_ptr<OutputReader> output;
    Artwork artwork, thumbnails;
    FavoriteStore favorites;
    ReplayGain replaygain;
    std::string thumbActive;
    unsigned libraryRevision = 0, outputRevision = 0;
    std::vector<Controller> controllers;
    std::array<int, 4> focus{};
    std::size_t artIndex = 0;
    unsigned revision = 0;
};
SDL_Event key(SDL_Keycode code) {
    SDL_Event event{};
    event.type = SDL_KEYDOWN;
    event.key.keysym.sym = code;
    return event;
}
void exercise(View& view, App& app, const std::string& dir) {
    auto check = [](bool condition) {
        if (!condition) throw std::runtime_error("UI exercise assertion failed");
    };
    auto screenshot = [&](const std::string& name) {
        view.draw(app.screen, app.playback, app.art);
        check(view.capture(dir + "/" + name + ".png"));
        view.present();
    };
    auto artResult = [&](const std::string& path, bool present) {
        app.requestArt(path);
        const auto start = Clock::now();
        while (millis(start) < 4000) {
            if (app.poll() && app.art.path == path) break;
            SDL_Delay(10);
        }
        check(app.art.path == path && static_cast<bool>(app.art.surface) == present);
        check(!present || (app.art.surface->w <= 640 && app.art.surface->h <= 640));
    };
    check(view.textSelfTest());
    if (app.opts.art.size() >= 3) {
        artResult(app.opts.art[0], true);
        const auto surface = app.art.surface;
        check(surface->w > surface->h);
        screenshot("01-now-playing-left");
        app.event(key(SDLK_y));
        screenshot("02-now-playing-top");
        artResult(app.opts.art[1], true);
        check(app.art.surface->w < app.art.surface->h);
        artResult(app.opts.art[2], false);
        screenshot("06-corrupt-art");
        artResult(app.opts.art[0], true);
        check(app.art.surface == surface);
        artResult("", false);
        screenshot("07-missing-art");
    }
    const auto switchStart = Clock::now();
    check(app.event(key(SDLK_e)) && app.screen.page == Page::Library);
    screenshot("03-library");
    std::cout << "TAB_DRAW_AND_CAPTURE_MS=" << millis(switchStart) << '\n';
    for (int i = 0; i < 7; ++i) app.event(key(SDLK_DOWN));
    app.event(key(SDLK_RETURN));
    check(app.screen.search && SDL_IsTextInputActive());
    SDL_Event text{};
    text.type = SDL_TEXTEDITING;
    std::strcpy(text.edit.text, "ひら");
    check(SDL_PushEvent(&text) == 1);
    text = {};
    text.type = SDL_TEXTINPUT;
    std::strcpy(text.text.text, "ひらがな");
    check(SDL_PushEvent(&text) == 1);
    while (SDL_PollEvent(&text)) app.event(text);
    check(app.screen.query == "ひらがな" && app.screen.composition.empty());
    check(libraryResults(app.screen, app.playback).size() == 1);
    screenshot("05-japanese-search");
    app.event(key(SDLK_RETURN));
    check(!SDL_IsTextInputActive());
    app.event(key(SDLK_e));
    check(app.screen.page == Page::Queue);
    screenshot("04-queue");
    app.event(key(SDLK_e));
    check(app.screen.page == Page::Settings);
    screenshot("08-settings");
    std::cout << "UI_EXERCISE_PASS\n";
}
}
int main(int argc, char** argv) {
    initStep("main", [] {});
    const auto startup = Clock::now();
    try {
        // A Unix socket may close while libmpdclient is sending a command.
        std::signal(SIGPIPE, SIG_IGN);
        std::signal(SIGTERM, stopSignal);
        std::signal(SIGINT, stopSignal);
        std::cout << std::unitbuf;
        const auto opts = initStep("options", [&] { return options(argc, argv); });
        SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
        Libraries libraries;
        if (opts.initProbe == "input") {
            libraries.input();
            initStep("controller-enumeration", [] {
                const int count = SDL_NumJoysticks();
                if (count < 0) throw std::runtime_error(SDL_GetError());
                std::cout << "PROBE input devices=" << count << '\n';
            });
            return 0;
        }
        if (opts.initProbe == "font") {
            libraries.fonts();
            initStep("font-open", [&] {
                const std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> font(
                    TTF_OpenFont(opts.font.c_str(), 44), TTF_CloseFont);
                if (!font) throw std::runtime_error(TTF_GetError());
                std::cout << "PROBE font japanese=" << (TTF_GlyphIsProvided(font.get(), 0x3042) != 0) << '\n';
            });
            return 0;
        }
        libraries.video();
        if (opts.initProbe == "video") {
            std::cout << "PROBE video backend=" << SDL_GetCurrentVideoDriver() << '\n';
            return 0;
        }
        libraries.input();
        libraries.fonts();
        libraries.images();
        WaylandGraphics graphics;
        SDL_StopTextInput();
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
        const unsigned flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                               (opts.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        auto window = initStep("window", [&] {
            std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> handle(
                SDL_CreateWindow("GKD-DAP", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                 opts.exercise.empty() && opts.capture.empty() ? 1000 : 1600,
                                 opts.exercise.empty() && opts.capture.empty() ? 900 : 1440, flags),
                SDL_DestroyWindow);
            if (!handle) throw std::runtime_error(SDL_GetError());
            return handle;
        });
        auto renderer = initStep("renderer", [&] {
            std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> handle(
                SDL_CreateRenderer(window.get(), -1, opts.software ? SDL_RENDERER_SOFTWARE : SDL_RENDERER_ACCELERATED),
                SDL_DestroyRenderer);
            if (!handle && !opts.software)
                handle.reset(SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE));
            if (!handle || SDL_RenderSetLogicalSize(handle.get(), 1600, 1440) != 0)
                throw std::runtime_error(SDL_GetError());
            return handle;
        });
        SDL_RendererInfo rendererInfo{};
        SDL_GetRendererInfo(renderer.get(), &rendererInfo);
        if (opts.trace) {
            int ww = 0, wh = 0, dw = 0, dh = 0, lw = 0, lh = 0;
            SDL_GetWindowSize(window.get(), &ww, &wh);
            SDL_GetRendererOutputSize(renderer.get(), &dw, &dh);
            SDL_RenderGetLogicalSize(renderer.get(), &lw, &lh);
            std::cout << "VIDEO window=" << ww << 'x' << wh << " drawable=" << dw << 'x' << dh
                      << " logical=" << lw << 'x' << lh << " flags=" << rendererInfo.flags
                      << " accelerated=" << bool(rendererInfo.flags & SDL_RENDERER_ACCELERATED) << '\n';
            for (int i = 0; i < SDL_NumJoysticks(); ++i) {
                char guid[33]{};
                SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(i), guid, sizeof guid);
                std::cout << "DEVICE index=" << i << " name=" << SDL_JoystickNameForIndex(i)
                          << " guid=" << guid << " vid=" << SDL_JoystickGetDeviceVendor(i)
                          << " pid=" << SDL_JoystickGetDeviceProduct(i)
                          << " gamecontroller=" << SDL_IsGameController(i) << '\n';
            }
        }
        App app(opts);
        auto view = initStep("font-open", [&] { return View(renderer.get(), opts.font); });
        initStep("first-present", [&] {
            view.draw(app.screen, app.playback, app.art);
            view.present();
        });
        int frames = 1;
        if (opts.trace)
            std::cout << "STARTUP_MS=" << millis(startup) << " renderer=" << rendererInfo.name
                      << " backend=" << SDL_GetCurrentVideoDriver() << '\n';
        if (!opts.exercise.empty()) {
            exercise(view, app, opts.exercise);
            return 0;
        }
        bool capture = !opts.capture.empty();
        int lastDrawableWidth = 0, lastDrawableHeight = 0;
        V37Screen panel(opts.v37BacklightWake, opts.trace);
        WakeGate wakeGate;
        auto dispatch = [&](SDL_Event event) {
            if (panel.enabled()) {
                const bool controller = event.type == SDL_CONTROLLERBUTTONDOWN ||
                                        event.type == SDL_CONTROLLERBUTTONUP;
                const bool keyboard = event.type == SDL_KEYDOWN || event.type == SDL_KEYUP;
                if (event.type == SDL_CONTROLLERDEVICEREMOVED) wakeGate.disconnected(event.cdevice.which);
                if (controller || keyboard) {
                    const WakeKey key{controller, controller ? event.cbutton.which : 0,
                                      controller ? static_cast<int>(event.cbutton.button) :
                                                   static_cast<int>(event.key.keysym.scancode)};
                    const bool down = event.type == SDL_KEYDOWN || event.type == SDL_CONTROLLERBUTTONDOWN;
                    if (!down && wakeGate.release(key)) {
                        if (opts.trace) std::cout << "WAKE_KEY_RELEASE code=" << key.code << '\n';
                        return false;
                    }
                    if (down && app.screen.active) {
                        const bool repeats = keyboard && event.key.repeat;
                        auto mapped = event;
                        if (keyboard) mapped.key.repeat = 0;
                        const auto action = inputAction(mapped);
                        const auto symbol = keyboard ? event.key.keysym.sym : SDLK_UNKNOWN;
                        const bool normal = action != Action::None && action != Action::Quit;
                        const bool editing = app.screen.search || app.screen.overlay.kind == OverlayKind::Name;
                        if (normal || (keyboard && editing && symbol >= SDLK_SPACE && symbol <= SDLK_z)) {
                            const auto decision = wakeGate.press(key, repeats, panel.sample());
                            if (decision.request) panel.request();
                            if (decision.consume) {
                                if (opts.trace && !repeats)
                                    std::cout << "WAKE_KEY_CONSUMED code=" << key.code << '\n';
                                return false;
                            }
                        }
                    }
                }
                if ((event.type == SDL_TEXTINPUT || event.type == SDL_TEXTEDITING) &&
                    (wakeGate.blocksText() || panel.sample().power == ScreenPower::BacklightDark)) return false;
            }
            return app.event(event);
        };
        bool deferredFrame = false;
        auto nextPanelSample = Clock::time_point::min();
        ScreenPower paintPower = ScreenPower::Unknown;
        auto lastActivity = Clock::time_point::min();
        bool idleRequested = false;
        auto setInhibit = [&](bool request) {
            if (request == idleRequested) return;
            idleRequested = request;
            if (request) SDL_DisableScreenSaver();
            else SDL_EnableScreenSaver();
            if (opts.trace)
                std::cout << "IDLE_INHIBIT_REQUEST=" << request
                          << " sdl_enabled=" << static_cast<int>(SDL_IsScreenSaverEnabled()) << '\n';
        };
        while (!app.quitting && !stopRequested) {
            SDL_Event e{};
            bool dirty = false;
            const auto page = app.screen.page;
            if (SDL_WaitEventTimeout(&e, 100)) {
                do {
                    dirty = dispatch(e) || dirty;
                    if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
                        lastActivity = Clock::time_point::min();
                    if (app.screen.active && (e.type == SDL_CONTROLLERBUTTONDOWN ||
                        e.type == SDL_KEYDOWN || e.type == SDL_TEXTINPUT)) lastActivity = Clock::now();
                } while (SDL_PollEvent(&e));
            }
            setInhibit(opts.idleGraceMs && app.screen.active && lastActivity != Clock::time_point::min() &&
                       Clock::now() - lastActivity < std::chrono::milliseconds(opts.idleGraceMs));
            dirty = app.poll() || dirty;
            if (panel.poll()) {
                nextPanelSample = Clock::time_point::min();
                dirty = true;
            }
            if (!dirty && !capture && !deferredFrame) continue;
            if (panel.enabled() && Clock::now() >= nextPanelSample) {
                paintPower = panel.sample().power;
                nextPanelSample = Clock::now() + std::chrono::milliseconds(750);
            }
            if (paintPower == ScreenPower::BacklightDark || paintPower == ScreenPower::OutputStopped) {
                deferredFrame = true;
                continue;
            }
            deferredFrame = false;
            const auto start = Clock::now();
            view.draw(app.screen, app.playback, app.art);
            if (capture) {
                if (!view.capture(opts.capture)) throw std::runtime_error(IMG_GetError());
                capture = false;
            }
            view.present();
            if (opts.trace) {
                int w = 0, h = 0;
                if (SDL_GetRendererOutputSize(renderer.get(), &w, &h) == 0 &&
                    (w != lastDrawableWidth || h != lastDrawableHeight)) {
                    std::cout << "DRAWABLE actual=" << w << 'x' << h << '\n';
                    lastDrawableWidth = w;
                    lastDrawableHeight = h;
                }
            }
            ++frames;
            if (opts.trace) std::cout << "FRAME=" << frames << '\n';
            if (opts.trace && page != app.screen.page)
                std::cout << "PAGE=" << static_cast<int>(app.screen.page)
                          << " DRAW_MS=" << millis(start) << '\n';
        }
        setInhibit(false);
        if (opts.trace)
            std::cout << "TOTAL_MS=" << millis(startup) << " FRAMES=" << frames << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

