#include "player.hpp"
#include "init_trace.hpp"
#include "storage.hpp"
#include "collections.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <mpd/client.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>
#include <sstream>
#include <utility>

using namespace std::chrono_literals;

namespace {
using Connection = std::unique_ptr<mpd_connection, decltype(&mpd_connection_free)>;
using Status = std::unique_ptr<mpd_status, decltype(&mpd_status_free)>;
using MpdSong = std::unique_ptr<mpd_song, decltype(&mpd_song_free)>;

std::string tag(const mpd_song* song, mpd_tag_type name) {
    const char* value = mpd_song_get_tag(song, name, 0);
    return value ? value : "";
}
Song info(const mpd_song* song) {
    Song result;
    result.id = static_cast<int>(mpd_song_get_id(song));
    if (const char* uri = mpd_song_get_uri(song)) result.uri = uri;
    result.title = tag(song, MPD_TAG_TITLE);
    if (result.title.empty()) result.title = result.uri.substr(result.uri.find_last_of('/') + 1);
    result.artist = tag(song, MPD_TAG_ARTIST);
    result.album = tag(song, MPD_TAG_ALBUM);
    return result;
}
bool readSongs(mpd_connection* c, std::vector<Song>& songs) {
    songs.clear();
    while (MpdSong song{mpd_recv_song(c), mpd_song_free}) songs.push_back(info(song.get()));
    return mpd_response_finish(c);
}
bool readPlaylists(mpd_connection* c, std::vector<std::string>& names) {
    if (!mpd_send_list_playlists(c)) return false;
    names.clear();
    while (std::unique_ptr<mpd_playlist, decltype(&mpd_playlist_free)> list{
               mpd_recv_playlist(c), mpd_playlist_free})
        names.emplace_back(mpd_playlist_get_path(list.get()));
    std::sort(names.begin(), names.end());
    return mpd_response_finish(c);
}
bool createEmpty(const std::string& directory, const std::string& name) {
    if (directory.empty()) return false;
    const int base = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (base < 0) return false;
    const int file = openat(base, (name + ".m3u").c_str(),
                            O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    bool ok = file >= 0;
    if (ok) {
        ok = fsync(file) == 0;
        ok = close(file) == 0 && ok;
        ok = fsync(base) == 0 && ok;
    }
    close(base);
    return ok;
}
bool appendSongs(mpd_connection* c, const std::vector<std::string>& uris,
                 const mpd_status* status, bool next) {
    if (uris.empty()) return false;
    if (!next) {
        for (const auto& uri : uris) if (mpd_run_add_id(c, uri.c_str()) < 0) return false;
        return true;
    }
    for (auto i = uris.rbegin(); i != uris.rend(); ++i) {
        const int id = mpd_status_get_song_pos(status) >= 0 ?
            mpd_run_add_id_whence(c, i->c_str(), 0, MPD_POSITION_AFTER_CURRENT) :
            mpd_run_add_id_to(c, i->c_str(), 0);
        if (id < 0) return false;
    }
    return true;
}
bool applyStored(mpd_connection* c, const Command& cmd, const std::string& directory,
                 std::string& selected, std::string& message) {
    const auto* name = cmd.name.c_str();
    switch (cmd.operation) {
    case Operation::OpenPlaylist:
        selected = cmd.name;
        return true;
    case Operation::NewPlaylist:
    case Operation::SaveQueue:
    case Operation::RenamePlaylist: {
        const bool rename = cmd.operation == Operation::RenamePlaylist;
        const auto& target = rename ? cmd.newName : cmd.name;
        if (!validPlaylistName(target)) { message = "名前を確認してください"; return false; }
        std::vector<std::string> names;
        if (!readPlaylists(c, names)) return false;
        if (std::binary_search(names.begin(), names.end(), target)) {
            message = "同名のプレイリストがあります";
            return false;
        }
        if (cmd.operation == Operation::NewPlaylist) {
            if (!createEmpty(directory, target)) { message = "空のプレイリストを作成できません"; return false; }
            return true;
        }
        if (!rename) return mpd_run_save(c, target.c_str());
        if (!mpd_run_rename(c, name, target.c_str())) return false;
        if (selected == cmd.name) selected = target;
        return true;
    }
    case Operation::DeletePlaylist:
        if (!mpd_run_rm(c, name)) return false;
        if (selected == cmd.name) selected.clear();
        return true;
    case Operation::AddToPlaylist: {
        std::vector<std::string> names;
        if (cmd.uris.empty() || !readPlaylists(c, names) ||
            !std::binary_search(names.begin(), names.end(), cmd.name)) return false;
        for (const auto& uri : cmd.uris)
            if (!mpd_run_playlist_add(c, name, uri.c_str())) return false;
        return true;
    }
    case Operation::RemoveFromPlaylist:
    case Operation::MovePlaylistSong:
    case Operation::PlayPlaylist: {
        std::vector<Song> songs;
        if (!mpd_send_list_playlist_meta(c, name) || !readSongs(c, songs)) return false;
        const auto position = static_cast<std::size_t>(cmd.value);
        if (position >= songs.size() || songs[position].uri != cmd.uri) {
            message = "プレイリストが更新されました。もう一度選択してください";
            return false;
        }
        if (cmd.operation == Operation::RemoveFromPlaylist)
            return mpd_run_playlist_delete(c, name, position);
        if (cmd.operation == Operation::MovePlaylistSong) {
            const auto target = cmd.value + cmd.delta;
            return target >= 0 && static_cast<std::size_t>(target) < songs.size() &&
                   mpd_run_playlist_move(c, name, position, target);
        }
        int play = -1;
        for (std::size_t i = 0; i < songs.size(); ++i) {
            const int id = mpd_run_add_id(c, songs[i].uri.c_str());
            if (id < 0) return false;
            if (i == position) play = id;
        }
        return play >= 0 && mpd_run_play_id(c, play);
    }
    default: return false;
    }
}
bool apply(mpd_connection* c, const Command& cmd, const mpd_status* status,
           const std::vector<Song>& queue) {
    switch (cmd.operation) {
    case Operation::Toggle:
        if (mpd_status_get_state(status) == MPD_STATE_STOP) return mpd_run_play(c);
        return mpd_run_pause(c, mpd_status_get_state(status) == MPD_STATE_PLAY);
    case Operation::Stop: return mpd_run_stop(c);
    case Operation::Previous: return mpd_run_previous(c);
    case Operation::Next: return mpd_run_next(c);
    case Operation::Seek:
        return mpd_status_get_song_id(status) >= 0 &&
               mpd_run_seek_id(c, mpd_status_get_song_id(status), std::max(0, cmd.value));
    case Operation::Shuffle: return mpd_run_random(c, !mpd_status_get_random(status));
    case Operation::ReplayGain: {
        const auto mode = mpd_parse_replay_gain_name(cmd.name.c_str());
        return mode != MPD_REPLAY_UNKNOWN && mpd_run_replay_gain_mode(c, mode) &&
               mpd_run_replay_gain_status(c) == mode;
    }
    case Operation::Repeat: return mpd_run_repeat(c, !mpd_status_get_repeat(status));
    case Operation::PlayId: return mpd_run_play_id(c, cmd.value);
    case Operation::PlayUri: {
        const auto inQueue = std::find_if(queue.begin(), queue.end(),
            [&cmd](const Song& song) { return song.uri == cmd.uri; });
        if (inQueue != queue.end()) return mpd_run_play_id(c, inQueue->id);
        const int id = mpd_run_add_id(c, cmd.uri.c_str());
        return id >= 0 && mpd_run_play_id(c, id);
    }
    case Operation::Append: return appendSongs(c, cmd.uris, status, false);
    case Operation::PlayNext: return appendSongs(c, cmd.uris, status, true);
    case Operation::Clear:
        return cmd.version == mpd_status_get_queue_version(status) && mpd_run_clear(c);
    case Operation::Remove: return mpd_run_delete_id(c, cmd.value);
    case Operation::Up:
    case Operation::Down: {
        const auto song = std::find_if(queue.begin(), queue.end(),
                                       [&](const Song& item) { return item.id == cmd.value; });
        if (song == queue.end()) return false;
        const auto destination = (song - queue.begin()) + (cmd.operation == Operation::Up ? -1 : 1);
        return destination >= 0 && destination < static_cast<int>(queue.size()) &&
               mpd_run_move_id(c, cmd.value, static_cast<unsigned>(destination));
    }
    default: return false;
    }
}
std::string decodedFormat(const mpd_audio_format* f) {
    if (!f || !f->sample_rate) return {};
    const std::string bits = f->bits == MPD_SAMPLE_FORMAT_FLOAT ? "float" :
                             f->bits == MPD_SAMPLE_FORMAT_DSD ? "DSD" :
                             std::to_string(f->bits) + " bit";
    return std::to_string(f->sample_rate) + " Hz / " + bits + " / " +
           std::to_string(f->channels) + " ch";
}
}

Player::Player(std::string socket, std::string playlistDir, std::string replayGainFile)
    : socket_(std::move(socket)), playlistDir_(std::move(playlistDir)),
      replayGainFile_(std::move(replayGainFile)), thread_(&Player::run, this) {}

Player::~Player() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

void Player::send(Command command) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_.size() < 32) pending_.push_back(std::move(command));
    }
    wake_.notify_one();
}

bool Player::read(unsigned& revision, Playback& playback) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    playback = snapshot_;
    return true;
}

void Player::publish(Playback playback) {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_ = std::move(playback);
    ++revision_;
}

void Player::run() {
    Connection connection(nullptr, mpd_connection_free);
    Playback last;
    unsigned queueVersion = 0;
    std::string selected;
    std::string message;
    auto nextPlaylistPoll = std::chrono::steady_clock::time_point{};
    bool freshQueue = true;
    auto delay = 250ms;
    for (;;) {
        std::deque<Command> commands;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait_for(lock, delay, [this] { return stopping_ || !pending_.empty(); });
            if (stopping_) return;
            commands.swap(pending_);
        }
        const bool reconnecting = !connection;
        if (reconnecting) {
            InitStage stage("mpd-connect");
            connection.reset(mpd_connection_new(socket_.c_str(), 0, 1600));
            if (connection && mpd_connection_get_error(connection.get()) == MPD_ERROR_SUCCESS)
                stage.finish();
            freshQueue = true;
            commands.clear();
            nextPlaylistPoll = {};
        }
        auto disconnected = [&] {
            connection.reset();
            if (last.connected || last.notice.empty()) {
                last = {};
                last.notice = "MPD 未接続";
                publish(last);
            }
            delay = std::min(delay * 2, 1500ms);
        };
        if (!connection || mpd_connection_get_error(connection.get()) != MPD_ERROR_SUCCESS) {
            disconnected();
            continue;
        }
        auto* c = connection.get();
        if (reconnecting && !replayGainFile_.empty()) {
            std::ifstream saved(replayGainFile_);
            std::string name;
            if (std::getline(saved, name) && name.size() <= 5) {
                const auto mode = mpd_parse_replay_gain_name(name.c_str());
                if (mode != MPD_REPLAY_UNKNOWN && !mpd_run_replay_gain_mode(c, mode)) {
                    message = "ReplayGain 設定を復元できません";
                    if (!mpd_connection_clear_error(c)) { disconnected(); continue; }
                }
            }
        }
        Status status(mpd_run_status(c), mpd_status_free);
        std::vector<Song> queue = last.queue;
        auto refreshQueue = [&] {
            if (!status) return false;
            if (!freshQueue && queueVersion == mpd_status_get_queue_version(status.get())) return true;
            if (!mpd_send_list_queue_meta(c) || !readSongs(c, queue)) return false;
            queueVersion = mpd_status_get_queue_version(status.get());
            freshQueue = false;
            return true;
        };
        if (!refreshQueue()) { disconnected(); continue; }
        for (const auto& command : commands) {
            message.clear();
            const bool stored = command.operation >= Operation::OpenPlaylist;
            if (command.operation == Operation::PlayNext && mpd_status_get_random(status.get())) {
                message = "次の曲を指定するにはシャッフルを解除してください";
                continue;
            }
            const bool success = stored ? applyStored(c, command, playlistDir_, selected, message) :
                                          apply(c, command, status.get(), queue);
            if (!success) {
                if (message.empty()) {
                    message = (command.uris.size() > 1 || command.operation == Operation::PlayPlaylist) ?
                        "一部だけ反映された可能性があります。一覧を確認してください" :
                        "MPD 操作を完了できませんでした";
                }
                if (mpd_connection_get_error(c) != MPD_ERROR_SUCCESS && !mpd_connection_clear_error(c)) {
                    status.reset();
                    break;
                }
            }
            if (success && command.operation == Operation::ReplayGain && !replayGainFile_.empty() &&
                !replaceFile(replayGainFile_, command.name + "\n"))
                message = "ReplayGain 設定を保存できません";
            status.reset(mpd_run_status(c));
            if (!refreshQueue()) { status.reset(); break; }
            if (stored) nextPlaylistPoll = {};
        }
        if (!status || mpd_connection_get_error(c) != MPD_ERROR_SUCCESS) {
            disconnected();
            continue;
        }
        Playback current;
        current.connected = true;
        const auto gain = mpd_run_replay_gain_status(c);
        if (const char* name = mpd_lookup_replay_gain_mode(gain)) current.replayGain = name;
        if (mpd_connection_get_error(c) != MPD_ERROR_SUCCESS && !mpd_connection_clear_error(c)) {
            disconnected();
            continue;
        }
        current.notice = message;
        current.queue = std::move(queue);
        current.queueVersion = queueVersion;
        current.playlists = last.playlists;
        current.playlistSongs = last.playlistSongs;
        current.openPlaylist = selected;
        current.storedNotice = last.storedNotice;
        if (std::chrono::steady_clock::now() >= nextPlaylistPoll) {
            if (!readPlaylists(c, current.playlists)) {
                if (!mpd_connection_clear_error(c)) { disconnected(); continue; }
                current.storedNotice = "プレイリストを読み込めません";
                current.playlists.clear();
            } else current.storedNotice.clear();
            current.playlistSongs.clear();
            if (!selected.empty() && std::binary_search(current.playlists.begin(), current.playlists.end(), selected)) {
                if (!mpd_send_list_playlist_meta(c, selected.c_str()) || !readSongs(c, current.playlistSongs)) {
                    if (!mpd_connection_clear_error(c)) { disconnected(); continue; }
                    current.storedNotice = "曲一覧を読み込めません";
                    current.playlistSongs.clear();
                }
            }
            nextPlaylistPoll = std::chrono::steady_clock::now() + 1s;
        }
        current.playing = mpd_status_get_state(status.get()) == MPD_STATE_PLAY;
        current.paused = mpd_status_get_state(status.get()) == MPD_STATE_PAUSE;
        current.shuffle = mpd_status_get_random(status.get());
        current.repeat = mpd_status_get_repeat(status.get());
        current.elapsed = mpd_status_get_elapsed_time(status.get());
        current.duration = mpd_status_get_total_time(status.get());
        current.decoded = decodedFormat(mpd_status_get_audio_format(status.get()));
        const int id = mpd_status_get_song_id(status.get());
        if (id >= 0) {
            MpdSong song(mpd_run_current_song(c), mpd_song_free);
            if (song) {
                current.song = info(song.get());
                const auto dot = current.song.uri.find_last_of('.');
                if (dot != std::string::npos && current.song.uri.size() - dot <= 8)
                    current.sourceFormat = current.song.uri.substr(dot) + " (拡張子)";
                if (const auto* format = mpd_song_get_audio_format(song.get())) {
                    if (format->sample_rate) current.sourceRate = std::to_string(format->sample_rate) + " Hz";
                    if ((current.sourceFormat.find(".wav ") == 0 ||
                         current.sourceFormat.find(".flac ") == 0) &&
                        format->bits && format->bits < 65) {
                        current.sourceFormat = current.sourceFormat.find(".flac ") == 0 ? "FLAC" : "WAV";
                        current.sourceBits = std::to_string(format->bits) + " bit";
                    }
                }
            }
        }
        if (mpd_connection_get_error(c) != MPD_ERROR_SUCCESS) {
            disconnected();
            continue;
        }
        if (!last.connected || last.playing != current.playing || last.paused != current.paused ||
            last.replayGain != current.replayGain || last.shuffle != current.shuffle || last.repeat != current.repeat || last.elapsed != current.elapsed ||
            last.duration != current.duration || last.song.id != current.song.id ||
            last.song.uri != current.song.uri || last.song.title != current.song.title ||
            last.song.artist != current.song.artist || last.song.album != current.song.album ||
            last.sourceRate != current.sourceRate || last.sourceBits != current.sourceBits ||
            last.decoded != current.decoded ||
            last.notice != current.notice || !commands.empty() ||
            last.queueVersion != current.queueVersion || last.queue != current.queue ||
            last.playlists != current.playlists || last.playlistSongs != current.playlistSongs ||
            last.openPlaylist != current.openPlaylist || last.storedNotice != current.storedNotice) {
            last = current;
            publish(std::move(current));
        }
        delay = 250ms;
    }
}

