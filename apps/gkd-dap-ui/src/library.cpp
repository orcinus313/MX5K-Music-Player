#include "library.hpp"
#include "storage.hpp"

#include <mpd/client.h>
#include <poll.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <set>
#include <tuple>

using namespace std::chrono_literals;
namespace {
using Connection = std::unique_ptr<mpd_connection, decltype(&mpd_connection_free)>;
std::string dirname(const std::string& uri) {
    const auto at = uri.rfind('/');
    return at == std::string::npos ? "" : uri.substr(0, at);
}
std::string tag(const mpd_song* song, mpd_tag_type key) {
    const char* text = mpd_song_get_tag(song, key, 0);
    return text ? text : "";
}
std::string hex(const std::string& data) {
    static constexpr char alphabet[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : data) {
        out += alphabet[c >> 4];
        out += alphabet[c & 15];
    }
    return out.empty() ? "-" : out;
}
bool unhex(const std::string& in, std::string& out) {
    if (in == "-") return true;
    if (in.size() % 2) return false;
    for (std::size_t i = 0; i < in.size(); i += 2) {
        const auto a = std::string("0123456789abcdef").find(in[i]);
        const auto b = std::string("0123456789abcdef").find(in[i + 1]);
        if (a > 15 || b > 15) return false;
        out += static_cast<char>(a * 16 + b);
    }
    return true;
}
constexpr std::size_t limit = 50000;
bool scan(mpd_connection* c, Catalog& result, const std::atomic<bool>& stopping) {
    if (!mpd_search_db_songs(c, true) ||
        !mpd_search_add_expression(c, "(file != '')") || !mpd_search_commit(c)) return false;
    while (!stopping) {
        std::unique_ptr<mpd_song, decltype(&mpd_song_free)> song(mpd_recv_song(c), mpd_song_free);
        if (!song) break;
        if (result.tracks.size() == limit) {
            result.limited = true;
            continue;
        }
        Track t;
        t.uri = mpd_song_get_uri(song.get());
        t.title = tag(song.get(), MPD_TAG_TITLE);
        if (t.title.empty()) t.title = t.uri.substr(t.uri.find_last_of('/') + 1);
        t.artist = tag(song.get(), MPD_TAG_ARTIST);
        t.album = tag(song.get(), MPD_TAG_ALBUM);
        t.albumArtist = tag(song.get(), MPD_TAG_ALBUM_ARTIST);
        t.genre = tag(song.get(), MPD_TAG_GENRE);
        t.releaseId = tag(song.get(), MPD_TAG_MUSICBRAINZ_ALBUMID);
        t.trackId = tag(song.get(), MPD_TAG_MUSICBRAINZ_RELEASETRACKID);
        if (t.trackId.empty()) t.trackId = tag(song.get(), MPD_TAG_MUSICBRAINZ_TRACKID);
        t.disc = static_cast<unsigned>(std::strtoul(tag(song.get(), MPD_TAG_DISC).c_str(), nullptr, 10));
        t.number = static_cast<unsigned>(std::strtoul(tag(song.get(), MPD_TAG_TRACK).c_str(), nullptr, 10));
        t.serverAdded = mpd_song_get_added(song.get());
        result.tracks.push_back(std::move(t));
    }
    return !stopping && mpd_response_finish(c);
}
}

History::History(std::string path) : path_(std::move(path)) {
    std::ifstream file(path_);
    if (!file) return;
    std::string line;
    if (!std::getline(file, line) || line != "GKD-ADDED-1") {
        writable_ = false;
        return;
    }
    decltype(records_) loaded;
    while (std::getline(file, line)) {
        std::istringstream row(line);
        std::string uri, id, encodedUri, encodedId, extra;
        std::time_t added = 0;
        int present = -1;
        if (!(row >> encodedUri >> encodedId >> added >> present) || row >> extra ||
            added < 0 || (present != 0 && present != 1) ||
            !unhex(encodedUri, uri) || uri.empty() || !unhex(encodedId, id) ||
            !loaded.emplace(uri, Entry{id, added, present != 0}).second ||
            loaded.size() > limit * 2) {
            writable_ = false;
            return;
        }
    }
    records_ = std::move(loaded);
    initialized_ = true;
}

bool History::observe(std::vector<Track>& tracks, std::time_t now) {
    const auto initial = !initialized_;
    std::unordered_map<std::string, Entry> next;
    bool changed = initial;
    for (auto& t : tracks) {
        const auto old = records_.find(t.uri);
        if (old != records_.end()) {
            t.added = old->second.added;
            changed = changed || !old->second.present || old->second.trackId != t.trackId;
        } else {
            if (t.serverAdded > 0 && t.serverAdded <= now) t.added = t.serverAdded;
            else if (!initial && writable_ && !path_.empty()) t.added = now;
            changed = true;
        }
        next.emplace(t.uri, Entry{t.trackId, t.added, true});
    }
    for (const auto& [uri, record] : records_) {
        if (next.count(uri)) continue;
        if (next.size() >= limit * 2) continue;
        changed = changed || record.present;
        next.emplace(uri, Entry{record.trackId, record.added, false});
    }
    if (!writable_ || path_.empty()) return false;
    if (!changed) return true;
    std::ostringstream output;
    output << "GKD-ADDED-1\n";
    for (const auto& [uri, entry] : next)
        output << hex(uri) << ' ' << hex(entry.trackId) << ' ' << entry.added << ' ' << entry.present << '\n';
    if (!replaceFile(path_, output.str())) return false;
    records_ = std::move(next);
    initialized_ = true;
    return true;
}

void indexCatalog(Catalog& catalog) {
    using Index = std::map<std::string, Group>;
    std::array<Index, CategoryCount> groups;
    auto add = [&](Category category, const std::string& key, const std::string& title,
                   const std::string& detail, std::size_t i) {
        auto& group = groups[category][key];
        const auto& t = catalog.tracks[i];
        if (group.tracks.empty()) {
            group.title = title;
            group.detail = detail;
            group.cover = t.uri;
        }
        group.tracks.push_back(i);
        group.added = std::max(group.added, t.added);
    };
    std::sort(catalog.tracks.begin(), catalog.tracks.end(), [](const Track& a, const Track& b) {
        return std::tie(a.title, a.artist, a.uri) < std::tie(b.title, b.artist, b.uri);
    });
    std::map<std::string, std::set<std::string>> folderTitles;
    for (const auto& t : catalog.tracks)
        if (!t.album.empty()) folderTitles[dirname(t.uri)].insert(t.album);
    const std::string sep(1, '\0');
    for (std::size_t i = 0; i < catalog.tracks.size(); ++i) {
        const auto& t = catalog.tracks[i];
        const auto folder = dirname(t.uri);
        const auto& titles = folderTitles[folder];
        const auto name = t.album.empty() && titles.size() == 1 ? *titles.begin() : t.album;
        const auto artist = t.artist.empty() ? "アーティスト不明" : t.artist;
        const auto albumArtist = t.albumArtist.empty() ? artist : t.albumArtist;
        const auto genre = t.genre.empty() ? "ジャンル不明" : t.genre;
        // A conflicting nonempty album title is the only subdivision within a folder.
        const auto key = folder + sep + name;
        add(Albums, key, name.empty() ? "アルバム不明" : name, albumArtist, i);
        groups[Albums][key].folder = folder.empty() ? "/" : folder;
        add(Artists, artist, artist, {}, i);
        add(AlbumArtists, albumArtist, albumArtist, {}, i);
        add(Genres, genre, genre, {}, i);
        add(Folders, folder, folder.empty() ? "ルート" : folder, {}, i);
    }
    std::vector<std::size_t> trackAlbum(catalog.tracks.size());
    for (auto& [key, group] : groups[Albums]) {
        (void)key;
        std::sort(group.tracks.begin(), group.tracks.end(), [&](auto a, auto b) {
            const auto& x = catalog.tracks[a];
            const auto& y = catalog.tracks[b];
            return std::tie(x.disc, x.number, x.title, x.uri) <
                   std::tie(y.disc, y.number, y.title, y.uri);
        });
        group.cover = catalog.tracks[group.tracks.front()].uri;
        for (auto track : group.tracks) trackAlbum[track] = catalog.groups[Albums].size();
        catalog.groups[Albums].push_back(std::move(group));
    }
    for (int category = Artists; category <= Folders; ++category)
        for (auto& [key, group] : groups[category]) {
            (void)key;
            if (category == Artists || category == AlbumArtists) {
                std::set<std::size_t> albums;
                for (auto index : group.tracks) albums.insert(trackAlbum[index]);
                group.albums.assign(albums.begin(), albums.end());
            }
            catalog.groups[category].push_back(std::move(group));
        }
    std::vector<const Group*> ordered;
    for (const auto& g : catalog.groups[Albums]) ordered.push_back(&g);
    const auto count = std::min<std::size_t>(50, ordered.size());
    std::partial_sort(ordered.begin(), ordered.begin() + count, ordered.end(),
                      [](const Group* a, const Group* b) {
        if (a->added != b->added) return a->added > b->added;
        return std::tie(a->title, a->detail, a->cover) < std::tie(b->title, b->detail, b->cover);
    });
    for (std::size_t i = 0; i < count; ++i) catalog.groups[Recent].push_back(*ordered[i]);
}

std::string dateLabel(std::time_t added) {
    if (added <= 0) return "追加日不明";
    std::tm then{}, today{};
    const auto now = std::time(nullptr);
    if (!localtime_r(&added, &then) || !localtime_r(&now, &today)) return "追加日不明";
    if (then.tm_year == today.tm_year && then.tm_yday == today.tm_yday) return "今日";
    --today.tm_mday;
    if (mktime(&today) != -1 && then.tm_year == today.tm_year && then.tm_yday == today.tm_yday) return "昨日";
    char date[32]{};
    return std::strftime(date, sizeof(date), "%Y/%m/%d", &then) ? date : "追加日不明";
}

Library::Library(std::string socket, std::string history)
    : thread_(&Library::run, this, std::move(socket), std::move(history)) {}
Library::~Library() {
    stop_ = true;
    thread_.join();
}
void Library::publish(LibraryState s) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = std::move(s);
    ++revision_;
}
bool Library::read(unsigned& revision, LibraryState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    state = state_;
    return true;
}
void Library::run(std::string socket, std::string path) {
    History history(std::move(path));
    LibraryState last;
    auto status = [&](const std::string& label) {
        if (last.status != label) {
            last.status = label;
            publish(last);
        }
    };
    Connection connection(nullptr, mpd_connection_free);
    bool scanNeeded = true;
    bool idle = false;
    while (!stop_) {
        if (!connection) {
            connection.reset(mpd_connection_new(socket.c_str(), 0, 2000));
            if (!connection || mpd_connection_get_error(connection.get()) != MPD_ERROR_SUCCESS) {
                status("ライブラリ未接続");
                connection.reset();
                std::this_thread::sleep_for(350ms);
                continue;
            }
            scanNeeded = true;
            idle = false;
        }
        auto* c = connection.get();
        if (scanNeeded) {
            std::unique_ptr<mpd_status, decltype(&mpd_status_free)> s(mpd_run_status(c), mpd_status_free);
            if (!s) { connection.reset(); continue; }
            if (mpd_status_get_update_id(s.get())) {
                status("データベース更新中");
                std::this_thread::sleep_for(250ms);
                continue;
            }
            status("ライブラリ読み込み中");
            const auto begin = std::chrono::steady_clock::now();
            auto data = std::make_shared<Catalog>();
            if (!scan(c, *data, stop_)) {
                connection.reset();
                status("ライブラリ再接続中");
                std::this_thread::sleep_for(350ms);
                continue;
            }
            // An active update delays the history snapshot until the next scan.
            s.reset(mpd_run_status(c));
            if (!s) { connection.reset(); continue; }
            if (mpd_status_get_update_id(s.get())) continue;
            const bool saved = data->limited || history.observe(data->tracks, std::time(nullptr));
            indexCatalog(*data);
            auto notice = data->limited ? "先頭50,000曲・追加履歴を保留" : "";
            if (!saved) notice = "追加履歴を保存できません";
            last = {data, notice,
                    std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - begin).count()};
            publish(last);
            scanNeeded = false;
        }
        if (!idle) {
            if (!mpd_send_idle_mask(c, static_cast<mpd_idle>(MPD_IDLE_DATABASE | MPD_IDLE_UPDATE))) {
                connection.reset(); continue;
            }
            idle = true;
        }
        pollfd fd{mpd_connection_get_fd(c), POLLIN, 0};
        const int ready = poll(&fd, 1, 250);
        if (ready < 0 || (ready && (fd.revents & (POLLERR | POLLHUP | POLLNVAL)))) {
            connection.reset(); continue;
        }
        if (ready && (fd.revents & POLLIN)) {
            const auto event = mpd_recv_idle(c, false);
            idle = false;
            if (mpd_connection_get_error(c) != MPD_ERROR_SUCCESS) connection.reset();
            else if (event) scanNeeded = true;
        }
    }
}

