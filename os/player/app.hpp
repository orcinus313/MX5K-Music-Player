#pragma once
// What the buttons do, and what is on the screen because of it.
#include "battery.hpp"
#include "collections.hpp"
#include "device.hpp"
#include "input.hpp"
#include "media.hpp"
#include "player.hpp"
#include "receiver.hpp"
#include "replaygain.hpp"
#include "search.hpp"
#include "storage.hpp"
#include "text.hpp"
#include "usbdac.hpp"
#include "view.hpp"
#include "wifi.hpp"

#include <SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

struct Options {
    std::string font, data, music, pictures;
    bool trace = false;
};

class App {
    using Clock = std::chrono::steady_clock;
public:
    explicit App(const Options& options)
        : opts(options), music(options.music), player(music, options.data), library(music, options.data), artwork(640, music),
          thumbnails(112, music, options.data + "/thumbnails"), favorites(options.data + "/favorites"), gains(music, options.data),
          wifi(options.data + "/wifi") {
        loadChoices();
        player.send({Operation::Output, device.state() == 1});
        // The button to play is what one wants first.
        screen.focus = focus[static_cast<int>(Page::Playing)] = 2;
    }
    // The keys at the side, on every page and in the dark.
    void changeVolume(int step) {
        send(Operation::VolumeStep, step);
        volumeAt = Clock::now();
        showVolume();
    }
    // Before the device sleeps.
    void pauseNow() {
        send(Operation::Pause);
        send(Operation::Save);
        if (receiving()) { closeReceiver(); receiver.wait(8000); }
        if (screen.overlay.kind == OverlayKind::Dac) { closeDac(); usbDac.wait(8000); }
        if (online()) { closeWifi(); wifi.wait(8000); }
    }
    // The radio is on, or about to be.
    bool online() const { return screen.overlay.kind == OverlayKind::Wifi || screen.overlay.kind == OverlayKind::Transfer || screen.overlay.password; }
    // One of the pages that do something for another device. The power button only darkens the screen there.
    bool serving() const { return receiving() || online() || screen.overlay.kind == OverlayKind::Dac; }
    bool receiving() const { return screen.overlay.kind == OverlayKind::Receiver; }
    // Files are being changed or another device plays, and this one must not sleep.
    bool busy() {
        return screen.gain.active || (receiving() && screen.receiver.sounds) || screen.dac.sounds || transfer.busy();
    }
    // Another song, whatever page or question the screen shows.
    void control(Action action) {
        if (receiving()) {
            screen.overlay.warning.clear();
            if (action == Action::NextSong) receiver.order(Receiver::Order::Next);
            if (action == Action::PreviousSong) receiver.order(Receiver::Order::Previous);
            return;
        }
        if (screen.overlay.kind == OverlayKind::Dac) return;  // The chip is taken.
        if (action == Action::NextSong) send(Operation::Next);
        if (action == Action::PreviousSong) send(Operation::PreviousOrRestart);
    }
    // What the last picture told must not be seen in the next one.
    void beforePicture() {
        if (!pictureWords.empty() && screen.notice == pictureWords) screen.notice.clear();
    }
    void pictureTaken(bool good) {
        screen.notice = pictureWords = good ? "画面を画像として保存しました" : "画面を画像として保存できません";
        pictureAt = Clock::now();
    }
    bool event(const SDL_Event& e) {
        if (e.type == SDL_CONTROLLERBUTTONUP && e.cbutton.button == SDL_CONTROLLER_BUTTON_BACK)
            selectHeld = false;
        if (e.type == SDL_CONTROLLERBUTTONDOWN && !screen.active) return false;
        // It was seen. The last warning stays.
        if (e.type == SDL_CONTROLLERBUTTONDOWN && screen.charge == Charge::Soon &&
            (screen.overlay.kind == OverlayKind::None || receiving())) {
            screen.charge = Charge::Fine;
            chargeSeen = true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button == SDL_CONTROLLER_BUTTON_BACK) {
            selectHeld = true;
            send(Operation::Save);  // START may follow, and then there is no time for it.
        }
        // Holding SELECT and pressing START leaves the app from any page.
        if (e.type == SDL_CONTROLLERBUTTONDOWN && selectHeld &&
            e.cbutton.button == SDL_CONTROLLER_BUTTON_START) {
            quitting = true;
            return false;
        }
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
        const Action action = inputAction(e);
        if (action == Action::Quit) quitting = true;
        if (action == Action::None || action == Action::Quit) return false;
        return act(action);
    }
    bool poll() {
        bool change = headphonesChanged();
        change = std::exchange(chargeSeen, false) || change;
        if (!pictureWords.empty() && Clock::now() - pictureAt > std::chrono::seconds(3)) {
            beforePicture();
            pictureWords.clear();
            change = true;
        }
        const auto previousCatalog = screen.library.catalog;
        if (library.read(libraryRevision, screen.library)) {
            if (previousCatalog != screen.library.catalog) {
                player.library(screen.library.catalog);
                keepPlace(previousCatalog.get());
                refreshFavorites();
                screen.covers.clear();
                searchMatches();
                clampFocus();
                if (screen.overlay.kind == OverlayKind::Info) fillInfo();
            }
            change = true;
        }
        if (Clock::now() >= nextBattery) {
            nextBattery = Clock::now() + std::chrono::seconds(10);
            change = batteryChanged() || change;
        }
        if (!volumeShown.empty() && Clock::now() - volumeAt > std::chrono::seconds(2)) {
            if (screen.notice == volumeShown) screen.notice.clear();
            volumeShown.clear();
            change = true;
        }
        if (gains.read(gainRevision, screen.gain)) {
            if (std::exchange(screen.gain.finished, false)) {
                const auto& done = screen.gain;
                screen.notice = either("ReplayGain：", "ReplayGain: ") + std::to_string(done.written) + either("曲に書き込みました", " written") +
                                (done.failed ? either("・失敗 ", ", failed ") + std::to_string(done.failed) + "  " + done.error : "") +
                                (done.skipped ? either("・書き込み済み ", ", had tags ") + std::to_string(done.skipped) : "");
                library.update();
            }
            change = true;
        }
        if (transfer.read(transferRevision, screen.transfer)) {
            if (!screen.transfer.active && screen.overlay.kind == OverlayKind::Transfer) screen.overlay.warning.clear();
            change = true;
        }
        if (transfer.takeUpdate()) library.update();
        if (receiver.read(receiverRevision, screen.receiver)) {
            if (screen.receiver.stage != ReceiverState::Stage::Connected) screen.overlay.warning.clear();
            change = change || receiving();
        }
        if (usbDac.read(dacRevision, screen.dac)) change = true;
        if (wifi.read(wifiRevision, screen.wifi)) {
            wifiChanged();
            change = true;
        }
        if (Clock::now() >= nextClock) {
            nextClock = Clock::now() + std::chrono::seconds(1);
            change = clockChanged() || change;
        }
        Art thumb;
        if (thumbnails.read(thumb)) {
            thumbActive.clear();
            // About 50 KB each.
            if (screen.covers.size() >= 300) screen.covers.clear();
            const bool decoded = static_cast<bool>(thumb.surface);
            screen.covers[thumb.path] = std::move(thumb.surface);
            const int count = coverRows(), first = rowStart(coverFocus(), count);
            if (decoded)
                for (int i = first; i < std::min(first + 8, count) && !change; ++i) {
                    const auto* group = coverRow(i);
                    change = group && group->cover == thumb.path;
                }
        }
        if (const int count = coverRows(); count && thumbActive.empty()) {
            // The chosen row first, then its neighbours, so that scrolling finds them ready.
            for (int step = 0; step <= 48 && thumbActive.empty(); ++step) {
                const int i = coverFocus() + (step % 2 ? (step + 1) / 2 : -step / 2);
                if (i < 0 || i >= count) continue;
                const auto* group = coverRow(i);
                if (group && !group->folder.empty() && !screen.covers.count(group->cover)) {
                    thumbActive = group->cover;
                    thumbnails.request(thumbActive);
                }
            }
        }
        const auto previousUri = playback.song.uri;
        const auto oldPlaylist = playback.openPlaylist;
        if (moved.sent && Clock::now() - moved.since > std::chrono::seconds(3)) {
            moved = {};
            revision = 0;  // Not confirmed: show again what the player has.
        }
        if (player.read(revision, playback)) {
            if (!volumeShown.empty()) showVolume();
            receiver.output(!playback.dac.empty(), playback.volume);
            if (playback.dac.empty()) usbDac.volume(playback.volume);
            // The phone must not go on in the loudspeaker.
            if (receiving() && !dacBefore.empty() && playback.dac.empty()) receiver.mute(true);
            dacBefore = playback.dac;
            external = !playback.dac.empty();
            keepMove();
            if (screen.overlay.kind == OverlayKind::Info && !infoLoaded && playback.details.uri == screen.info.song.uri) {
                infoLoaded = true;
                fillInfo();
            }
            if (!screen.playlist.empty() && oldPlaylist == screen.playlist &&
                playback.openPlaylist != oldPlaylist && !playback.openPlaylist.empty())
                screen.playlist = playback.openPlaylist;
            if (!screen.playlist.empty() &&
                std::find(playback.playlists.begin(), playback.playlists.end(), screen.playlist) == playback.playlists.end())
                screen.playlist.clear();
            if (previousUri != playback.song.uri) {
                screen.seekPreview = -1;
                art = {};
                artwork.request(playback.song.uri);
            }
            clampFocus();
            if (opts.trace)
                std::printf("STATE %s song=%zu/%zu ms=%u000 shuffle=%d repeat=%d volume=%d uri=%s\n",
                            playback.playing ? "play" : playback.paused ? "pause" : "stop",
                            static_cast<std::size_t>(std::find_if(playback.queue.begin(), playback.queue.end(), [&](const Song& song) {
                                return song.id == playback.song.id; }) - playback.queue.begin()) + 1, playback.queue.size(),
                            playback.elapsed, playback.shuffle, playback.repeat + playback.repeatOne, playback.volume, playback.song.uri.c_str());
            change = true;
        }
        Art prepared;
        if (artwork.read(prepared) && prepared.path == playback.song.uri) {
            art = std::move(prepared);
            change = true;
        }
        return change;
    }

    // From anywhere, leaving whatever is open as "cancel" would.
    void showPage(Page page) {
        if (serving()) return;
        closeOverlay();
        screen.seekPreview = -1;
        if (std::exchange(screen.chooseReplayGain, false)) screen.focus = GainRow;
        if (screen.page == page) return;
        focus[static_cast<int>(screen.page)] = screen.focus;
        screen.page = page;
        screen.focus = focus[static_cast<int>(page)];
        clampFocus();
    }
    void showPlaying() { showPage(Page::Playing); }
    // Songs of the queue or of an open playlist are moved on the screen first. The player is told
    // once, when the button is let go, so that fast steps cannot take hold of another song.
    std::vector<Song>* movable() {
        if (screen.overlay.kind != OverlayKind::None) return nullptr;
        auto* songs = screen.page == Page::Queue ? &playback.queue :
                      screen.page == Page::Library && screen.category == Playlists && !screen.playlist.empty() &&
                      screen.playlist == playback.openPlaylist ? &playback.playlistSongs : nullptr;
        return songs && !songs->empty() ? songs : nullptr;
    }
    bool moving() const { return moved.active && !moved.sent; }
    bool moveSong(int step) {
        auto* songs = movable();
        const int to = screen.focus + step;
        if (!songs || moved.sent || to < 0 || to >= static_cast<int>(songs->size())) return false;
        if (!moved.active) {
            const auto& song = (*songs)[screen.focus];
            moved = {};
            moved.active = true;
            moved.queue = screen.page == Page::Queue;
            moved.from = screen.focus;
            moved.id = song.id;
            moved.uri = song.uri;
            moved.list = screen.playlist;
        }
        std::swap((*songs)[screen.focus], (*songs)[to]);
        screen.focus = moved.to = to;
        screen.notice.clear();
        return true;
    }
    void finishMove() {
        if (!moving()) return;
        if (moved.to == moved.from) { moved = {}; return; }
        Command cmd{moved.queue ? Operation::Move : Operation::MovePlaylistSong, moved.queue ? moved.id : moved.from, moved.uri};
        cmd.delta = moved.to - moved.from;
        if (!moved.queue) cmd.name = moved.list;
        moved.expected = moved.queue ? playback.queue : playback.playlistSongs;
        moved.sent = true;
        moved.since = Clock::now();
        request(std::move(cmd));
    }
    // The player's list is the one from before the move until it has carried it out.
    void keepMove() {
        if (!moved.active) return;
        auto& songs = moved.queue ? playback.queue : playback.playlistSongs;
        if (moved.sent && (songs == moved.expected || !playback.notice.empty())) { moved = {}; return; }
        const int size = static_cast<int>(songs.size());
        int from = moved.from;
        if (moved.queue)
            from = static_cast<int>(std::find_if(songs.begin(), songs.end(),
                       [&](const Song& song) { return song.id == moved.id; }) - songs.begin());
        const bool there = from < size && songs[from].uri == moved.uri && (moved.queue || playback.openPlaylist == moved.list);
        if (!there || (moved.sent && from == moved.to)) { moved = {}; return; }
        moved.from = from;
        moved.to = std::min(moved.to, size - 1);
        const auto first = songs.begin();
        if (from < moved.to) std::rotate(first + from, first + from + 1, first + moved.to + 1);
        else std::rotate(first + moved.to, first + from, first + from + 1);
        if (!moved.sent) screen.focus = moved.to;
    }
    // The confirmation tells the file, and "cancel" is chosen first.
    bool askDelete() {
        const auto song = cursorSong();
        if (song.uri.empty()) return false;
        openMenu(tr("このファイルを削除しますか？"));
        screen.overlay.value = song.uri;
        menuUris = {song.uri};
        option(Choice::Cancel, tr("取り消す"));
        option(Choice::DeleteFile, tr("ファイルを削除する（元に戻せません）"));
        return true;
    }
    bool onPlaying() const { return screen.page == Page::Playing && screen.overlay.kind == OverlayKind::None; }
    // The mark beside the position tells the result.
    void togglePlayingFavorite() {
        const auto& uri = playback.song.uri;
        if (uri.empty()) return;
        std::string trackId;
        if (screen.library.catalog)
            for (const auto& track : screen.library.catalog->tracks)
                if (track.uri == uri) { trackId = track.trackId; break; }
        if (favorites.toggle(uri, trackId)) {
            screen.notice.clear();
            refreshFavorites();
        } else screen.notice = tr("お気に入りを保存できません");
    }
    Screen screen;
    Playback playback;
    Art art;
    bool quitting = false;
    bool powerOff = false;  // Together with quitting.
    const Options& opts;
    const std::string music;
    // The address and the number have to be read while nobody presses a button.
    bool showsAddress() const {
        return screen.overlay.kind == OverlayKind::Transfer && !screen.transfer.known &&
               Clock::now() - transferOpened < std::chrono::minutes(5);
    }

private:
    enum class Choice {
        Cancel, Send, Play, Append, Next, AddToList, AddAlbum, AddAlbumToList, Favorite,
        Remove, Up, Down, Clear, Save, Create, Rename, PickList, PlayArtist, PlayWhole, NewSearch, ShuffleList, DeleteFile, SongGain, AlbumGain, WriteGain, StopGain
    };
    std::vector<Choice> choices;
    std::vector<std::string> menuUris, menuAlbum;
    std::string menuTitle, menuTrackId, menuPlaylist;
    int menuPosition = -1, menuQueueId = -1;
    std::vector<std::string> menuWhole;
    int playingButton = 2;  // Where down goes back to on Now Playing.
    Command pending{Operation::Stop};

    // The song that the information and deleting are about: the chosen one of a list, or the
    // current one on Now Playing.
    Song cursorSong() const {
        if (screen.overlay.kind == OverlayKind::Info) return screen.info.song;
        if (screen.overlay.kind != OverlayKind::None) return {};
        if (screen.page == Page::Playing) return playback.song;
        const auto at = [&](const std::vector<Song>& songs) {
            return screen.focus >= 0 && screen.focus < static_cast<int>(songs.size()) ? songs[screen.focus] : Song{};
        };
        if (screen.page == Page::Queue) return at(playback.queue);
        if (screen.page != Page::Library) return {};
        if (screen.category == Playlists)
            return !screen.playlist.empty() && screen.playlist == playback.openPlaylist ? at(playback.playlistSongs) : Song{};
        const auto* track = libraryTrack(screen, screen.focus);
        return track ? Song{-1, track->title, track->artist, track->album, track->uri} : Song{};
    }
    // Empty for anything that is not a path inside the music folder.
    std::string musicFile(const std::string& uri) const {
        const std::filesystem::path inside(uri);
        if (uri.empty() || inside.is_absolute() ||
            std::find(inside.begin(), inside.end(), "..") != inside.end()) return {};
        return (std::filesystem::path(music) / inside).string();
    }
    bool openInfo() {
        const auto song = cursorSong();
        if (song.uri.empty()) return false;
        closeOverlay();
        screen.info = {};
        screen.info.song = song;
        screen.overlay.kind = OverlayKind::Info;
        infoLoaded = false;
        player.send({Operation::Details, 0, song.uri});
        fillInfo();
        return true;
    }
    void fillInfo() {
        auto& info = screen.info;
        const Track* track = nullptr;
        info.artist = -1;
        if (const auto* catalog = screen.library.catalog.get()) {
            for (const auto& item : catalog->tracks) if (item.uri == info.song.uri) { track = &item; break; }
            const auto& artist = track ? track->artist : info.song.artist;
            const std::string name = artist.empty() ? "アーティスト不明" : artist;
            const auto& groups = catalog->groups[Artists];
            for (std::size_t i = 0; i < groups.size(); ++i) if (groups[i].title == name) info.artist = static_cast<int>(i);
        }
        songinfo::fill(info, musicFile(info.song.uri), track, infoLoaded ? playback.details : SongDetails{}, infoLoaded);
        if (info.page == 2) {
            const auto* artist = infoArtist(screen);
            screen.overlay.focus = std::clamp(screen.overlay.focus, 0, artist ? static_cast<int>(artist->albums.size()) - 1 : 0);
        }
    }
    bool infoInput(Action action) {
        auto& info = screen.info;
        auto& at = screen.overlay.focus;
        const auto* artist = infoArtist(screen);
        if (action == Action::Back || action == Action::X) { closeOverlay(); return true; }
        if (action == Action::Transport) { send(Operation::Toggle); return true; }
        const bool forward = action == Action::Right || action == Action::TabRight;
        if (forward || action == Action::Left || action == Action::TabLeft) {
            info.page = (info.page + (forward ? 1 : 2)) % 3;
            at = 0;
            return true;
        }
        if (action == Action::Up || action == Action::Down) {
            const int last = info.page < 2 ? info.limit : artist ? static_cast<int>(artist->albums.size()) - 1 : 0;
            at = std::clamp(at + (action == Action::Down ? 1 : -1), 0, last);
            return true;
        }
        if (action != Action::Confirm || info.page != 2 || !infoAlbum(screen, at)) return false;
        // On to the album in the Library, as if the artist had been chosen there.
        const int group = info.artist, album = at;
        closeOverlay();
        if (!screen.playlist.empty()) {
            screen.playlist.clear();
            request({Operation::OpenPlaylist});
        }
        if (screen.page != Page::Library) focus[static_cast<int>(screen.page)] = screen.focus;
        screen.page = Page::Library;
        screen.category = Artists;
        screen.query.clear();
        screen.seekPreview = -1;
        screen.group = screen.groupFocus = group;
        screen.album = screen.albumFocus = album;
        screen.focus = 0;
        return true;
    }
    void deleteFile(const std::string& uri) {
        const auto file = musicFile(uri);
        std::error_code error;
        if (file.empty() || !std::filesystem::is_regular_file(file, error)) {
            screen.notice = "ファイルを削除できません";
            return;
        }
        if (!std::filesystem::remove(file, error) || error) {
            screen.notice = "ファイルを削除できません";
            return;
        }
        std::printf("Deleted: %s\n", uri.c_str());
        // The update takes the song out of the library and the queue, except while it is the current one.
        if (playback.song.uri == uri) request({Operation::Remove, playback.song.id});
        library.update();
        screen.notice = "ファイルを削除しました";
    }
    // The rows with pictures: groups in the Library, or the albums on the last page about a song.
    bool infoCovers() const { return screen.overlay.kind == OverlayKind::Info && screen.info.page == 2; }
    int coverRows() const {
        const auto* artist = infoArtist(screen);
        if (infoCovers()) return artist ? static_cast<int>(artist->albums.size()) : 0;
        return screen.page == Page::Library && !currentGroup(screen) ? itemCount(screen, playback) : 0;
    }
    int coverFocus() const { return infoCovers() ? screen.overlay.focus : screen.focus; }
    const Group* coverRow(int row) const { return infoCovers() ? infoAlbum(screen, row) : groupAt(screen, row); }
    // What is open in the Library stays open when it was read again. Numbers may have changed.
    void keepPlace(const Catalog* old) {
        const int category = screen.category, group = screen.group, album = screen.album;
        auto& row = screen.page == Page::Library ? screen.focus : focus[static_cast<int>(Page::Library)];
        screen.group = screen.album = -1;
        if (!old || !screen.library.catalog || category < 0 || category == All || category >= Search ||
            group < 0 || group >= static_cast<int>(old->groups[category].size())) return;
        const auto same = [](const Group& a, const Group& b) { return a.title == b.title && a.folder == b.folder; };
        const auto& was = old->groups[category][group];
        const auto& groups = screen.library.catalog->groups[category];
        const auto now = std::find_if(groups.begin(), groups.end(), [&](const Group& item) { return same(item, was); });
        if (now == groups.end()) { row = screen.groupFocus; return; }
        screen.group = screen.groupFocus = static_cast<int>(now - groups.begin());
        if (album < 0 || album >= static_cast<int>(was.albums.size())) return;
        const auto& open = old->groups[Albums][was.albums[album]];
        for (std::size_t i = 0; i < now->albums.size(); ++i)
            if (same(screen.library.catalog->groups[Albums][now->albums[i]], open)) {
                screen.album = screen.albumFocus = static_cast<int>(i);
                return;
            }
        row = screen.albumFocus;
    }

    void refreshFavorites() {
        screen.favorites.clear();
        screen.favoriteUris.clear();
        if (!screen.library.catalog) return;
        const auto& tracks = screen.library.catalog->tracks;
        for (std::size_t i = 0; i < tracks.size(); ++i)
            if (favorites.contains(tracks[i].uri, tracks[i].trackId)) {
                screen.favorites.push_back(i);
                screen.favoriteUris.insert(tracks[i].uri);
            }
    }
    void closeOverlay() {
        if (screen.overlay.kind == OverlayKind::Name) SDL_StopTextInput();
        screen.overlay = {};
        choices.clear();
    }
    // Without anything to look for there is no list to go back to.
    void cancelOverlay() {
        if (screen.overlay.password) { openNetworks(); return; }
        const bool leave = screen.overlay.search && screen.query.empty();
        closeOverlay();
        if (!leave) return;
        screen.category = -1;
        screen.focus = Search;
    }
    void openSearch() {
        closeOverlay();
        screen.overlay.kind = OverlayKind::Name;
        screen.overlay.search = true;
        screen.overlay.title = tr("検索する文字");
        screen.overlay.value = screen.query;
        screen.overlay.keyboard = 2;  // Letters first, in both languages.
        SDL_StartTextInput();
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
        player.send(std::move(command));
    }
    void confirm(Command command, const std::string& title) {
        pending = std::move(command);
        openMenu(title);
        option(Choice::Cancel, tr("取り消す"));
        option(Choice::Send, tr("実行する"));
    }
    void openName(Operation operation, const std::string& name = {}) {
        closeOverlay();
        pending = {operation};
        pending.name = name;
        screen.overlay.kind = OverlayKind::Name;
        screen.overlay.title = operation == Operation::RenamePlaylist ? tr("プレイリスト名を変更") :
                               operation == Operation::SaveQueue ? tr("キューを保存する名前") :
                               tr("新しいプレイリストの名前");
        screen.overlay.value = name;
        if (englishText) screen.overlay.keyboard = 2;  // Letters first.
        SDL_StartTextInput();
    }
    void appendName(const std::string& chars) {
        auto& editor = screen.overlay;
        if (editor.password && editor.value.size() + chars.size() > 63) editor.warning = tr("パスワードは8〜63文字です");
        else if (editor.value.size() + chars.size() <= 180) editor.value += chars;
        else {
            editor.limitReached = true;
            editor.warning = tr("名前は180バイトまでです");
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
        if (editor.password) {
            if (editor.value.size() < 8) { editor.warning = tr("パスワードは8〜63文字です"); return; }
            const auto password = editor.value;
            openNetworks();
            wifi.join(wifiName, password);
            return;
        }
        if (editor.search) {
            screen.query = searchWords(editor.value).empty() ? "" : editor.value;
            cancelOverlay();
            searchMatches();
            if (screen.category == Search) screen.focus = 0;
            return;
        }
        if (!validPlaylistName(editor.value)) {
            editor.warning = tr("名前が空、または使用できない文字があります");
            return;
        }
        if (std::find(playback.playlists.begin(), playback.playlists.end(), editor.value) != playback.playlists.end()) {
            if (pending.operation == Operation::RenamePlaylist && pending.name == editor.value) closeOverlay();
            else editor.warning = tr("同名のプレイリストがあります");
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
        if (playback.playlists.empty()) option(Choice::Cancel, tr("先にプレイリストを作成してください"));
    }
    // Files are changed only after this question.
    void askGain(std::vector<GainWriter::Album> albums, bool whole, bool missing) {
        if (screen.gain.active) {
            openMenu(tr("ReplayGainを書き込み中です"));
            option(Choice::Cancel, tr("続ける"));
            option(Choice::StopGain, tr("中止する"));
            return;
        }
        std::size_t songs = 0;
        for (const auto& album : albums) songs += album.size();
        if (!songs) return;
        gainAlbums = std::move(albums);
        gainWhole = whole;
        gainMissing = missing;
        openMenu(tr("ReplayGainを曲のファイルに書き込みますか？"));
        screen.overlay.value = counted(songs, Counted::Songs) + tr("。音の部分は変えず、書き込んだ後に元のファイルと比べて確かめます。");
        if (missing) screen.overlay.value += tr("タグがそろっているアルバムは飛ばします。");
        option(Choice::Cancel, tr("取り消す"));
        option(Choice::WriteGain, tr("計算して書き込む"));
    }
    void askAllGains() {
        std::vector<GainWriter::Album> albums;
        if (const auto* catalog = screen.library.catalog.get())
            for (const auto& group : catalog->groups[Albums]) {
                albums.emplace_back();
                for (const auto index : group.tracks) albums.back().push_back(catalog->tracks[index].uri);
            }
        askGain(std::move(albums), true, true);
    }
    void collectionMenu() {
        menuUris.clear(); menuAlbum.clear(); menuTrackId.clear(); menuPlaylist.clear();
        menuPosition = -1; menuQueueId = -1;
        if (screen.page == Page::Queue) {
            openMenu(tr("キューの操作"));
            if (!playback.queue.empty()) {
                menuQueueId = playback.queue[screen.focus].id;
                option(Choice::Play, tr("選択した曲から再生"));
                if (screen.focus > 0) option(Choice::Up, tr("曲を1つ上へ"));
                if (screen.focus + 1 < static_cast<int>(playback.queue.size())) option(Choice::Down, tr("曲を1つ下へ"));
                option(Choice::Remove, tr("選択した曲を削除"));
                option(Choice::Clear, tr("キューを全消去"));
            }
            option(Choice::Save, tr("キューをプレイリストに保存"));
            return;
        }
        if (screen.category == Playlists) {
            openMenu(tr("プレイリストの操作"));
            if (screen.playlist.empty()) {
                option(Choice::Create, tr("新規プレイリスト"));
                if (!playback.playlists.empty()) {
                    menuPlaylist = playback.playlists[screen.focus];
                    option(Choice::Rename, tr("名前を変更"));
                    option(Choice::Remove, tr("プレイリストを削除"));
                }
                return;
            }
            menuPlaylist = screen.playlist;
            if (screen.playlist != playback.openPlaylist || playback.playlistSongs.empty()) {
                option(Choice::Rename, tr("名前を変更"));
                option(Choice::Remove, tr("プレイリストを削除"));
                return;
            }
            menuPosition = screen.focus;
            menuUris = {playback.playlistSongs[screen.focus].uri};
            option(Choice::Play, tr("選択した曲から再生"));
            option(Choice::Append, tr("キュー末尾に追加"));
            option(Choice::Next, tr("次に再生"));
            if (screen.focus > 0) option(Choice::Up, tr("曲を1つ上へ"));
            if (screen.focus + 1 < static_cast<int>(playback.playlistSongs.size())) option(Choice::Down, tr("曲を1つ下へ"));
            option(Choice::Remove, tr("選択した曲を削除"));
            option(Choice::Rename, tr("プレイリスト名を変更"));
            return;
        }
        const auto* track = libraryTrack(screen, screen.focus);
        if (screen.group < 0 && (screen.category == Artists || screen.category == AlbumArtists)) {
            const auto* artist = groupAt(screen, screen.focus);
            if (!artist) return;
            // In the order of the albums, without the songs of others on them.
            const std::set<std::size_t> own(artist->tracks.begin(), artist->tracks.end());
            for (auto index : artist->albums)
                for (auto song : screen.library.catalog->groups[Albums][index].tracks)
                    if (own.count(song)) menuUris.push_back(screen.library.catalog->tracks[song].uri);
            openMenu(groupName(artist->title, false));
            option(Choice::PlayArtist, tr("アーティストの全曲を再生"));
            return;
        }
        const auto* album = currentGroup(screen);
        if (!album) album = groupAt(screen, screen.focus);
        if (album && wholeGroup(*album))
            for (auto index : album->tracks) menuAlbum.push_back(screen.library.catalog->tracks[index].uri);
        if (!track && menuAlbum.empty() && screen.category != Search) return;
        menuTitle = track ? track->title : album ? groupName(album->title, screen.category == Folders) : tr("検索");
        openMenu(menuTitle);
        if (track) {
            menuUris = {track->uri};
            menuTrackId = track->trackId;
            option(Choice::Play, tr("曲を再生"));
            if (screen.category == All) option(Choice::ShuffleList, tr("全曲をシャッフル再生"));
            if (screen.category == Favorites) option(Choice::ShuffleList, tr("お気に入りをシャッフル再生"));
            if (screen.category == Search) {
                menuWhole.clear();
                const auto chosen = screen.matches[screen.focus];
                for (const auto& group : screen.library.catalog->groups[Albums])
                    if (std::find(group.tracks.begin(), group.tracks.end(), chosen) != group.tracks.end())
                        for (auto song : group.tracks) menuWhole.push_back(screen.library.catalog->tracks[song].uri);
                option(Choice::PlayWhole, tr("この曲を含むアルバムを再生"));
            }
            option(Choice::Append, tr("曲をキュー末尾に追加"));
            option(Choice::Next, tr("曲を次に再生"));
            option(Choice::AddToList, tr("曲をプレイリストに追加"));
            option(Choice::SongGain, tr("曲のReplayGainを計算して書き込む"));
            option(Choice::Favorite, favorites.contains(track->uri, track->trackId) ?
                   tr("お気に入りを解除") : tr("お気に入りに登録"));
        }
        if (!menuAlbum.empty()) {
            const bool folder = screen.category == Folders, genre = screen.category == Genres;
            option(Choice::AddAlbum, folder ? tr("フォルダ全曲をキュー末尾に追加") : genre ? tr("ジャンル全曲をキュー末尾に追加") :
                                              tr("アルバム全曲をキュー末尾に追加"));
            option(Choice::AddAlbumToList, folder ? tr("フォルダ全曲をプレイリストに追加") : genre ? tr("ジャンル全曲をプレイリストに追加") :
                                                    tr("アルバム全曲をプレイリストに追加"));
        }
        if (album && !album->folder.empty() && !menuAlbum.empty()) option(Choice::AlbumGain, tr("アルバムのReplayGainを計算して書き込む"));
        if (screen.category == Search) option(Choice::NewSearch, tr("検索する文字を変更"));
    }
    bool wholeGroup(const Group& group) const {
        return !group.folder.empty() || screen.category == Folders || screen.category == Genres;
    }
    // Inside an album, a folder or a genre, playback goes on to its last song. Elsewhere only
    // the song itself is played. Either way these songs become the whole queue, except that a
    // song from the list of all songs joins the queue at its end.
    void playTrack(const std::string& uri) {
        if (screen.category == All) { request({Operation::PlayUri, 0, uri}); return; }
        Command cmd{Operation::PlayAlbum};
        if (const auto* album = currentGroup(screen); album && wholeGroup(*album)) {
            for (const auto index : album->tracks) {
                const auto& item = screen.library.catalog->tracks[index].uri;
                if (item == uri) cmd.value = static_cast<int>(cmd.uris.size());
                cmd.uris.push_back(item);
            }
        } else cmd.uris = {uri};
        request(std::move(cmd));
    }
    // The whole list of all songs or of the favorites becomes the queue, beginning with this song.
    void shuffleList(const std::string& uri) {
        Command cmd{Operation::PlayAlbum, -1};
        cmd.shuffle = true;
        const int count = itemCount(screen, playback);
        for (int row = 0; row < count; ++row) {
            const auto* track = libraryTrack(screen, row);
            if (!track) continue;
            if (cmd.value < 0 && track->uri == uri) cmd.value = static_cast<int>(cmd.uris.size());
            cmd.uris.push_back(track->uri);
        }
        request(std::move(cmd));
        showPlaying();
    }
    void choose(Choice choice, std::string selected) {
        closeOverlay();
        Command cmd{Operation::Stop};
        cmd.value = menuPosition >= 0 ? menuPosition : menuQueueId;
        cmd.name = menuPlaylist;
        if (!menuUris.empty()) cmd.uri = menuUris.front();
        switch (choice) {
        case Choice::Cancel: return;
        case Choice::NewSearch: openSearch(); return;
        case Choice::DeleteFile: deleteFile(cmd.uri); return;
        case Choice::ShuffleList: shuffleList(cmd.uri); return;
        case Choice::SongGain: askGain({menuUris}, false, false); return;
        case Choice::AlbumGain: askGain({menuAlbum}, true, false); return;
        case Choice::WriteGain: gains.start(std::move(gainAlbums), gainWhole, gainMissing); return;
        case Choice::StopGain: gains.cancel(); return;
        case Choice::PlayArtist: case Choice::PlayWhole:
            cmd.operation = Operation::PlayAlbum;
            cmd.value = 0;
            cmd.uris = choice == Choice::PlayArtist ? menuUris : menuWhole;
            break;
        case Choice::Send: request(std::move(pending)); return;
        case Choice::Play:
            if (menuQueueId < 0 && menuPosition < 0) { playTrack(cmd.uri); return; }
            cmd.operation = menuQueueId >= 0 ? Operation::PlayId :
                            menuPosition >= 0 ? Operation::PlayPlaylist : Operation::PlayUri;
            break;
        case Choice::Append: case Choice::Next: case Choice::AddAlbum:
            cmd.operation = choice == Choice::Next ? Operation::PlayNext : Operation::Append;
            cmd.uris = choice == Choice::AddAlbum ? menuAlbum : menuUris;
            break;
        case Choice::AddToList: case Choice::AddAlbumToList:
            addListChoices(tr("追加先のプレイリスト"), choice == Choice::AddAlbumToList ? menuAlbum : menuUris);
            return;
        case Choice::Favorite:
            if (favorites.toggle(cmd.uri, menuTrackId)) {
                screen.notice = favorites.contains(cmd.uri, menuTrackId) ? tr("お気に入りに登録しました") : tr("お気に入りを解除しました");
                refreshFavorites();
                clampFocus();
            } else screen.notice = tr("お気に入りを保存できません");
            return;
        case Choice::Remove:
            cmd.operation = menuQueueId >= 0 ? Operation::Remove :
                            menuPosition >= 0 ? Operation::RemoveFromPlaylist : Operation::DeletePlaylist;
            confirm(std::move(cmd), menuPlaylist.empty() || menuPosition >= 0 ?
                    tr("選択した曲を削除しますか？") : tr("削除しますか？  ") + menuPlaylist);
            return;
        case Choice::Up: case Choice::Down:
            cmd.delta = choice == Choice::Up ? -1 : 1;
            cmd.operation = menuPosition >= 0 ? Operation::MovePlaylistSong : Operation::Move;
            break;
        case Choice::Clear:
            cmd.operation = Operation::Clear;
            cmd.version = playback.queueVersion;
            confirm(std::move(cmd), tr("キューを全消去しますか？"));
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
    std::string pictureWords;
    Clock::time_point pictureAt{};
    // The player has paused already. The message has done its work when the music goes on.
    bool headphonesChanged() {
        bool change = device.state() != screen.headphones;
        screen.headphones = device.state();
        const std::string words = "ヘッドホンが外れたため一時停止しました";
        if (pulled.exchange(false)) {
            screen.notice = words;
            pulledAt = Clock::now();
            change = true;
        }
        if (screen.notice == words && playback.playing && Clock::now() - pulledAt > std::chrono::seconds(1)) {
            screen.notice.clear();
            change = true;
        }
        return change;
    }
    // Warns once, and ends all in good order before the battery does it in the middle of a write. One wrong
    // number of the gauge is not enough for that.
    bool batteryChanged() {
        const auto now = readBattery();
        const auto before = std::tuple(screen.battery, screen.powered, screen.charge);
        const bool known = now.percent >= 0 && !now.powered;
        const auto tell = [&](const char* what) {
            std::printf("Battery: %d %%,%s%s\n", now.percent, now.words.c_str(), what);
        };
        if (now.powered != screen.powered && screen.battery >= 0) tell(now.powered ? ", charger in" : ", charger out");
        if (now.powered || now.percent > BatteryCharge) warned = false;
        emptyTimes = known && now.percent <= BatteryEmpty ? emptyTimes + 1 : 0;
        if (emptyTimes) {
            screen.charge = Charge::Now;
            tell(emptyTimes < 3 ? ", nearly empty" : ", power off");
            if (emptyTimes >= 3) powerOff = quitting = true;
        } else if (known && now.percent <= BatteryCharge) {
            if (!std::exchange(warned, true)) {
                screen.charge = Charge::Soon;
                tell(", low");
            } else if (screen.charge == Charge::Now) screen.charge = Charge::Fine;
        } else screen.charge = Charge::Fine;
        screen.battery = now.percent;
        screen.powered = now.powered;
        return before != std::tuple(screen.battery, screen.powered, screen.charge);
    }
    // Wi-Fi is on only while it is used: for songs, or to set the clock.
    void openWifi(bool forClock) {
        wifiForClock = forClock;
        clockAsked = changingWifi = false;
        screen.notice.clear();
        openNetworks();
        wifi.start();
    }
    // From the network that is used back to the list of all.
    void changeWifi() {
        transfer.stop();
        wifiName = screen.wifi.name;
        clockAsked = false;
        changingWifi = true;
        wifi.leave();
        openNetworks();
        screen.wifi.stage = WifiState::Stage::Searching;
    }
    void openNetworks() {
        closeOverlay();
        screen.overlay.kind = OverlayKind::Wifi;
        screen.overlay.title = wifiForClock ? tr("時計") : tr("Wi-Fiで曲を転送");
    }
    void closeWifi() {
        transfer.stop();
        wifi.stop();
        closeOverlay();
    }
    void wifiChanged() {
        using Stage = WifiState::Stage;
        const auto& now = screen.wifi;
        // It may tell of the old connection until it has read the order.
        if (changingWifi && now.stage == Stage::Connected) { screen.wifi.stage = Stage::Searching; return; }
        changingWifi = false;
        if (now.stage == Stage::Connected && !std::exchange(clockAsked, true)) wifi.setClock();  // Costs nothing, whatever it is on for.
        if (screen.overlay.kind != OverlayKind::Wifi) return;
        // The list changes under the cursor, which stays with its network.
        const auto at = std::find_if(now.networks.begin(), now.networks.end(), [&](const auto& one) { return one.name == wifiName; });
        if (at != now.networks.end()) screen.overlay.focus = static_cast<int>(at - now.networks.begin());
        else wifiAt();
        if (now.stage != Stage::Connected) return;
        if (!wifiForClock) openTransfer();
        else if (now.clock == WifiState::Clock::Set) {
            closeWifi();
            nextClock = {};
            screen.notice = "時計を合わせました";
        }
    }
    const WifiNetwork* wifiAt() {
        const auto& all = screen.wifi.networks;
        screen.overlay.focus = std::clamp(screen.overlay.focus, 0, std::max(0, static_cast<int>(all.size()) - 1));
        if (all.empty()) return nullptr;
        wifiName = all[screen.overlay.focus].name;
        return &all[screen.overlay.focus];
    }
    bool wifiInput(Action action) {
        using Stage = WifiState::Stage;
        const auto& now = screen.wifi;
        if (action == Action::Back && now.stage == Stage::Connecting) { wifi.leave(); return true; }
        if (action == Action::Back) { closeWifi(); return true; }
        if (action == Action::Y && now.stage == Stage::Connected && now.clock == WifiState::Clock::Failed) { changeWifi(); return true; }
        if (now.stage != Stage::Choosing) return false;
        if (action == Action::Up || action == Action::Down) {
            screen.overlay.focus += action == Action::Down ? 1 : -1;
            wifiAt();
            return true;
        }
        const auto* one = wifiAt();
        if (!one) return false;
        if (action == Action::Y && one->known) { wifi.forget(one->name); return true; }
        if (action != Action::Confirm || !one->usable) return false;
        // The password that is known was refused: it is asked for again.
        const bool again = now.name == one->name && now.error == "パスワードが違うようです";
        if (one->open || (one->known && !again)) { wifi.join(one->name, {}); return true; }
        closeOverlay();
        screen.overlay.kind = OverlayKind::Name;
        screen.overlay.password = true;
        screen.overlay.title = wifiName + tr(" のパスワード");
        screen.overlay.keyboard = 2;
        SDL_StartTextInput();
        return true;
    }
    // The minute on the screen. A clock that has never been set shows none.
    bool clockChanged() {
        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        char clock[8] = "", date[16] = "";
        if (local.tm_year >= 125) {
            std::strftime(clock, sizeof clock, "%H:%M", &local);
            std::strftime(date, sizeof date, "%Y-%m-%d", &local);
        }
        const bool change = screen.clock != clock || screen.date != date;
        screen.clock = clock;
        screen.date = date;
        return change;
    }
    // The music here stops, for there is one chip.
    void openDac() {
        if (!playback.dac.empty()) { screen.notice = "USB DACを外してから選んでください"; return; }
        closeOverlay();
        screen.notice.clear();
        send(Operation::Pause);
        send(Operation::Save);
        usbDac.volume(playback.volume);
        usbDac.start();
        screen.overlay.kind = OverlayKind::Dac;
    }
    void closeDac() {
        usbDac.stop();
        closeOverlay();
    }
    bool dacInput(Action action) {
        if (action == Action::Back) { closeDac(); return true; }
        if (action != Action::Confirm && action != Action::Transport) return false;
        usbDac.mute(false);
        return true;
    }
    void openTransfer() {
        closeOverlay();
        screen.notice.clear();
        transfer.start(music);
        transferOpened = Clock::now();
        screen.overlay.kind = OverlayKind::Transfer;
    }
    bool transferInput(Action action) {
        if (action == Action::Transport) { send(Operation::Toggle); return true; }
        if (action == Action::Y) {
            if (screen.transfer.active) screen.overlay.warning = tr("受信中です。終わってから選んでください");
            else changeWifi();
            return true;
        }
        if (action != Action::Back) return false;
        if (const auto words = tr("受信中です。もう一度押すと中止して閉じます"); screen.transfer.active && screen.overlay.warning != words) {
            screen.overlay.warning = words;
            return true;
        }
        closeWifi();
        return true;
    }
    // The music here stops, for there is one chip.
    void openReceiver() {
        closeOverlay();
        screen.notice.clear();
        send(Operation::Pause);
        send(Operation::Save);
        receiver.output(!playback.dac.empty(), playback.volume);
        receiver.start();
        screen.overlay.kind = OverlayKind::Receiver;
    }
    void closeReceiver() {
        receiver.stop();
        closeOverlay();
    }
    bool receiverInput(Action action) {
        using Stage = ReceiverState::Stage;
        const auto stage = screen.receiver.stage;
        auto& warning = screen.overlay.warning;
        if (action == Action::Back && stage == Stage::Asking) { receiver.order(Receiver::Order::Refuse); return true; }
        if (action == Action::Back) {
            if (stage == Stage::Connected && warning.empty()) warning = "もう一度押すと、接続を切って閉じます";
            else closeReceiver();
            return true;
        }
        const bool told = !std::exchange(warning, {}).empty();
        if (action == Action::Confirm && stage == Stage::Asking) receiver.order(Receiver::Order::Allow);
        else if ((action == Action::Confirm || action == Action::Transport) && stage == Stage::Connected) receiver.order(Receiver::Order::Toggle);
        return told;
    }
    bool overlayInput(Action action) {
        if (receiving()) return receiverInput(action);
        if (screen.overlay.kind == OverlayKind::Transfer) return transferInput(action);
        if (screen.overlay.kind == OverlayKind::Wifi) return wifiInput(action);
        if (screen.overlay.kind == OverlayKind::Dac) return dacInput(action);
        if (screen.overlay.kind == OverlayKind::Info) return infoInput(action);
        auto& editor = screen.overlay;
        if (action == Action::Back) { cancelOverlay(); return true; }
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
        if (action == Action::Transport) { finishName(); return true; }
        if (action == Action::Y) {
            editor.keyboard = (editor.keyboard + 1) % 4;
            if (editor.search && editor.keyboard == 1) ++editor.keyboard;  // Hiragana finds katakana.
            if (editor.password && editor.keyboard < 2) editor.keyboard = 2;
            editor.focus = 0;
            return true;
        }
        const auto keys = keyboardKeys(editor.keyboard, editor.search, editor.password);
        if (action == Action::Confirm) {
            const auto& key = keys[editor.focus];
            if (key == "決定") finishName();
            else if (key == "取消") cancelOverlay();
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
        const auto words = searchWords(screen.query);
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            const auto& t = tracks[i];
            // Without the extension, or short words would find every .flac.
            const auto text = words.empty() ? std::u32string() :
                foldText(t.title + '\n' + t.artist + '\n' + t.albumArtist + '\n' + t.album + '\n' +
                         t.uri.substr(0, t.uri.rfind('.')));
            if (std::all_of(words.begin(), words.end(), [&](const auto& word) { return text.find(word) != text.npos; }))
                screen.matches.push_back(i);
        }
    }
    // Buttons, language and what else Settings keeps.
    std::string choicesFile() const { return opts.data + "/settings"; }
    void loadChoices() {
        std::ifstream file(choicesFile());
        for (std::string row; std::getline(file, row);) {
            if (row == "swap-ab=1") screen.swapAB = true;
            if (row == "language=en") englishText = true;
            if (row == "language=ja") englishText = false;
            for (int i = 0; i < ThemeCount; ++i) if (row == std::string("theme=") + themeKeys[i]) screen.theme = i;
            if (row.rfind("brightness=", 0) == 0) screen.brightness = std::clamp(std::atoi(row.c_str() + 11), 1, 10);
            if (row.rfind("screen-off=", 0) == 0) screen.screenOff = std::max(0, std::atoi(row.c_str() + 11));
        }
    }
    void saveChoices() {
        const std::string text = std::string("swap-ab=") + (screen.swapAB ? "1" : "0") +
                                 "\nlanguage=" + (englishText ? "en" : "ja") +
                                 "\ntheme=" + themeKeys[screen.theme] +
                                 "\nbrightness=" + std::to_string(screen.brightness) +
                                 "\nscreen-off=" + std::to_string(screen.screenOff) + "\n";
        screen.settingsNotice = replaceFile(choicesFile(), text, false) ? "" : "設定を保存できません";
    }
    void clampFocus() {
        screen.focus = std::clamp(screen.focus, 0, std::max(0, itemCount(screen, playback) - 1));
    }
    void showVolume() {
        const auto words = tr("音量 ") + std::to_string(playback.volume) + " dB";
        if (screen.notice.empty() || screen.notice == volumeShown) screen.notice = volumeShown = words;
    }
    void send(Operation operation, int value = 0) { player.send({operation, value, {}}); }
    bool act(Action a) {
        if (a == Action::PreviousSong || a == Action::NextSong) {
            control(a);
            return true;
        }
        if (a == Action::Home || a == Action::Menu) {
            showPage(a == Action::Home ? Page::Playing : Page::Settings);
            return true;
        }
        if (screen.overlay.kind != OverlayKind::None) return overlayInput(a);
        if (a == Action::X) return openInfo();
        if (a == Action::Y && (screen.page == Page::Queue ||
                              (screen.page == Page::Library && screen.category >= 0))) {
            collectionMenu();
            return screen.overlay.kind != OverlayKind::None;
        }
        if (a == Action::TabLeft || a == Action::TabRight) {
            const auto page = static_cast<int>(screen.page);
            focus[page] = screen.focus;
            screen.seekPreview = -1;
            const int next = (page + (a == Action::TabRight ? 1 : 3)) % 4;
            screen.page = static_cast<Page>(next);
            screen.focus = focus[next];
            clampFocus();
            return true;
        }
        if (a == Action::Transport) { send(Operation::Toggle); return true; }
        if (a == Action::Up || a == Action::Down) {
            screen.seekPreview = -1;
            // On Now Playing up and down only go between the position and the buttons.
            if (screen.page == Page::Playing) {
                if (a == Action::Up && screen.focus > 0) {
                    playingButton = screen.focus;
                    screen.focus = 0;
                } else if (a == Action::Down && screen.focus == 0) screen.focus = playingButton;
                return true;
            }
            screen.focus += a == Action::Down ? 1 : -1;
            clampFocus();
            return true;
        }
        if (screen.page == Page::Playing) {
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
                if (a == Action::Confirm) {
                    Command change{Operation::ReplayGain};
                    change.name = gainModes.at(screen.focus);
                    request(std::move(change));
                }
                screen.chooseReplayGain = false;
                screen.focus = GainRow;
                return true;
            }
            if ((a == Action::Left || a == Action::Right) && screen.focus == BrightnessRow && !screen.chooseReplayGain) {
                screen.brightness = std::clamp(screen.brightness + (a == Action::Right ? 1 : -1), 1, 10);
                saveChoices();
                return true;
            }
            if (a != Action::Confirm) return false;
            screen.notice.clear();
            switch (screen.focus) {
            case GainRow: {
                screen.chooseReplayGain = true;
                const auto mode = std::find(gainModes.begin(), gainModes.end(), playback.replayGain);
                screen.focus = mode == gainModes.end() ? 0 : static_cast<int>(mode - gainModes.begin());
                break;
            }
            case SwapRow: screen.swapAB = !screen.swapAB; saveChoices(); break;
            case LanguageRow: englishText = !englishText; saveChoices(); break;
            case ThemeRow: screen.theme = (screen.theme + 1) % ThemeCount; saveChoices(); break;
            case PowerRow: {
                static const std::array<int, 5> waits{30, 60, 180, 300, 0};
                const auto at = std::find(waits.begin(), waits.end(), screen.screenOff);
                screen.screenOff = at == waits.end() || at + 1 == waits.end() ? waits[0] : *(at + 1);
                saveChoices();
                break;
            }
            case UpdateRow: library.update(); break;
            case WriteGainRow: askAllGains(); break;
            case TransferRow: openWifi(false); break;
            case ClockRow: openWifi(true); break;
            case DacRow: openDac(); break;
            case ReceiverRow: openReceiver(); break;
            case QuitRow: powerOff = quitting = true; break;
            default: return false;
            }
            return true;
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
                    openSearch();
                }
                return true;
            }
            if (a == Action::Confirm) {
                if (screen.category == Search && screen.matches.empty()) { openSearch(); return true; }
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
                        showPlaying();
                    }
                    return true;
                }
                if (groupAt(screen, screen.focus)) {
                    if (screen.group < 0) screen.group = screen.groupFocus = screen.focus;
                    else screen.album = screen.albumFocus = screen.focus;
                    screen.focus = 0;
                    return true;
                }
                // Played from its menu instead, a song leaves the list open.
                if (const auto* track = libraryTrack(screen, screen.focus)) {
                    playTrack(track->uri);
                    showPlaying();
                }
                return true;
            }
        }
        if (screen.page == Page::Queue && !playback.queue.empty()) {
            const int id = playback.queue[screen.focus].id;
            if (a != Action::Confirm) return false;
            send(Operation::PlayId, id);
            return true;
        }
        return false;
    }

    Player player;
    Library library;
    Artwork artwork, thumbnails;
    FavoriteStore favorites;
    std::string thumbActive;
    GainWriter gains;
    unsigned gainRevision = 0;
    std::vector<GainWriter::Album> gainAlbums;
    bool gainWhole = false, gainMissing = false;
    Clock::time_point volumeAt{};
    std::string volumeShown;
    std::atomic<bool> pulled{false}, external{false};
    Clock::time_point pulledAt{}, nextBattery{};
    bool warned = false, chargeSeen = false;
    int emptyTimes = 0;  // One after the other.
    struct Moved {
        bool active = false, queue = false, sent = false;
        int from = 0, to = 0, id = -1;
        std::string uri, list;
        std::vector<Song> expected;
        Clock::time_point since{};
    } moved;
    Transfer transfer;
    unsigned transferRevision = 0;
    Receiver receiver;
    unsigned receiverRevision = 0;
    UsbDac usbDac;
    unsigned dacRevision = 0;
    std::string dacBefore;  // The USB DAC that played until now.
    Wifi wifi;
    unsigned wifiRevision = 0;
    bool wifiForClock = false, clockAsked = false, changingWifi = false;
    std::string wifiName;  // Where the cursor is.
    Clock::time_point transferOpened{}, nextClock{};
    bool infoLoaded = false;  // The tags of the song in screen.info were read.
    unsigned libraryRevision = 0;
    bool selectHeld = false;
    std::array<int, 4> focus{};
    unsigned revision = 0;

public:
    // The last one, for its thread uses the others.
    Device device{[this](bool in) {
        player.send({Operation::Output, in});
        if (external) return;  // Nothing changes for the USB DAC that plays.
        player.send({in ? Operation::Hush : Operation::Pause});
        receiver.mute(!in);
        usbDac.mute(!in);
        if (!in) pulled = true;
    }};
};
