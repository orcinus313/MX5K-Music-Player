#include "library.hpp"
#include "encoding.hpp"
#include "search.hpp"
#include "source.hpp"
#include "storage.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <tuple>
#include <utility>

using namespace std::chrono_literals;
namespace {
constexpr std::size_t limit = 50000;
const char* const heading = "MX5K-LIBRARY-1";

std::string dirname(const std::string& uri) {
    const auto at = uri.rfind('/');
    return at == std::string::npos ? "" : uri.substr(0, at);
}
// The library is kept as a table: one song in each row, with tabs between the values.
std::string cell(const std::string& value) {
    std::string out;
    for (char c : value) {
        if (c == '\\') out += "\\\\";
        else if (c == '\t') out += "\\t";
        else if (c == '\n') out += "\\n";
        else out += c;
    }
    return out;
}
std::vector<std::string> cells(const std::string& row) {
    std::vector<std::string> out(1);
    for (std::size_t i = 0; i < row.size(); ++i) {
        if (row[i] == '\t') out.emplace_back();
        else if (row[i] == '\\' && i + 1 < row.size()) {
            const char c = row[++i];
            out.back() += c == 't' ? '\t' : c == 'n' ? '\n' : c;
        } else out.back() += row[i];
    }
    return out;
}
std::vector<Track> readTable(const std::string& path, bool& there) {
    std::vector<Track> tracks;
    std::ifstream file(path);
    std::string row;
    there = std::getline(file, row) && row == heading;
    while (there && std::getline(file, row)) {
        auto c = cells(row);
        if (c.size() != 17) continue;
        Track t;
        std::size_t at = 0;
        for (auto* text : {&t.uri, &t.title, &t.artist, &t.album, &t.albumArtist, &t.genre, &t.releaseId, &t.trackId, &t.date})
            *text = std::move(c[at++]);
        for (auto* number : {&t.disc, &t.number, &t.ms, &t.rate, &t.bits})
            *number = static_cast<unsigned>(std::strtoul(c[at++].c_str(), nullptr, 10));
        t.changed = std::strtoll(c[at].c_str(), nullptr, 10);
        t.size = std::strtoll(c[at + 1].c_str(), nullptr, 10);
        // The gains stand behind the date in the same cell, where earlier versions do not mind them.
        char* rest = nullptr;
        t.added = static_cast<std::time_t>(std::strtoll(c[at + 2].c_str(), &rest, 10));
        if (!*rest) t.changed = -1;  // Written by such a version: the song is read again.
        for (auto* value : {&t.gain.track, &t.gain.trackPeak, &t.gain.album, &t.gain.albumPeak}) *value = std::strtod(rest, &rest);
        // An earlier version kept some titles in the encoding of the file. Those songs are read again.
        for (const auto* text : {&t.title, &t.artist, &t.album, &t.albumArtist, &t.genre, &t.date})
            if (readable(*text) != *text) t.changed = -1;
        tracks.push_back(std::move(t));
    }
    return tracks;
}
bool writeTable(const std::string& path, const std::vector<Track>& tracks) {
    std::string out = std::string(heading) + '\n';
    for (const auto& t : tracks) {
        for (const auto* text : {&t.uri, &t.title, &t.artist, &t.album, &t.albumArtist, &t.genre, &t.releaseId, &t.trackId, &t.date})
            out += cell(*text) + '\t';
        for (const auto number : {t.disc, t.number, t.ms, t.rate, t.bits}) out += std::to_string(number) + '\t';
        out += std::to_string(t.changed) + '\t' + std::to_string(t.size) + '\t' + std::to_string(t.added);
        for (const double value : {t.gain.track, t.gain.trackPeak, t.gain.album, t.gain.albumPeak}) {
            char text[32];
            std::snprintf(text, sizeof text, " %.6g", value);  // "nan" is read as such.
            out += text;
        }
        out += '\n';
    }
    return replaceFile(path, out);
}
// The value of an album for those of its songs whose tags have none. It is that of the other songs, or else that of
// the loudest song, so that all of them are changed by the same and the quiet ones stay quiet.
void fillGain(std::vector<Track>& tracks, const std::vector<std::size_t>& album) {
    if (std::all_of(album.begin(), album.end(), [&](auto i) { return tracks[i].album.empty(); })) return;  // Songs without an album.
    double tagged = NAN, loudest = NAN, peak = 0;
    for (const auto i : album) {
        const auto& gain = tracks[i].gain;
        tagged = std::fmin(tagged, gain.album);  // Of a number and no number this is the number.
        loudest = std::fmin(loudest, gain.track);
        peak = std::max({peak, gain.trackPeak, gain.albumPeak});
    }
    double level = std::isnan(tagged) ? loudest : tagged;
    if (level > 0 && peak > 0) level = std::min(level, std::max(0.0, -20 * std::log10(peak)));
    for (const auto i : album) if (std::isnan(tracks[i].gain.album)) tracks[i].albumGain = level;
}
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
            if (x.disc != y.disc) return x.disc < y.disc;
            return x.number != y.number ? x.number < y.number : fileNameBefore(x.uri, y.uri);
        });
        group.cover = catalog.tracks[group.tracks.front()].uri;
        fillGain(catalog.tracks, group.tracks);
        for (auto track : group.tracks) trackAlbum[track] = catalog.groups[Albums].size();
        catalog.groups[Albums].push_back(std::move(group));
    }
    // A folder goes by track number if every song has one of its own, otherwise by file name.
    for (auto& [key, group] : groups[Folders]) {
        (void)key;
        std::set<std::pair<unsigned, unsigned>> numbers;
        for (auto i : group.tracks)
            if (catalog.tracks[i].number) numbers.emplace(catalog.tracks[i].disc, catalog.tracks[i].number);
        const bool numbered = numbers.size() == group.tracks.size();
        std::sort(group.tracks.begin(), group.tracks.end(), [&](auto a, auto b) {
            const auto& x = catalog.tracks[a];
            const auto& y = catalog.tracks[b];
            return numbered ? std::tie(x.disc, x.number) < std::tie(y.disc, y.number) : fileNameBefore(x.uri, y.uri);
        });
    }
    // A genre goes album by album.
    std::vector<std::size_t> place(catalog.tracks.size());
    std::size_t next = 0;
    for (const auto& album : catalog.groups[Albums]) for (auto i : album.tracks) place[i] = next++;
    for (auto& [key, group] : groups[Genres]) {
        (void)key;
        std::sort(group.tracks.begin(), group.tracks.end(), [&](auto a, auto b) { return place[a] < place[b]; });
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

Library::Library(std::string music, std::string data)
    : thread_(&Library::run, this, std::move(music), std::move(data)) {}
Library::~Library() {
    stop_ = true;
    wake_.notify_one();
    thread_.join();
}
void Library::update() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        wanted_ = true;
    }
    wake_.notify_one();
}
void Library::publish() {
    std::lock_guard<std::mutex> lock(mutex_);
    shared_ = state_;
    ++revision_;
}
bool Library::read(unsigned& revision, LibraryState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    state = shared_;
    return true;
}
void Library::run(std::string music, std::string data) {
    const auto table = data + "/library.tsv";
    bool known = false;
    auto tracks = readTable(table, known);
    if (known) {
        // What was there last time is shown at once, while the folder is looked through.
        auto catalog = std::make_shared<Catalog>();
        catalog->tracks = tracks;
        indexCatalog(*catalog);
        state_.catalog = std::move(catalog);
    }
    for (;;) {
        scan(music, table, tracks, known);
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait(lock, [this] { return stop_ || wanted_; });
        if (stop_) return;
        wanted_ = false;
    }
}
void Library::scan(const std::string& music, const std::string& table, std::vector<Track>& tracks, bool& known) {
    namespace fs = std::filesystem;
    state_.status = "ライブラリ読み込み中";
    state_.count = 0;
    publish();
    std::unordered_map<std::string, const Track*> before;
    for (const auto& track : tracks) before.emplace(track.uri, &track);
    std::vector<Track> found;
    bool limited = false, changed = !known;
    const auto now = std::time(nullptr);
    auto shown = std::chrono::steady_clock::now();
    std::error_code error;
    fs::recursive_directory_iterator it(music, fs::directory_options::follow_directory_symlink | fs::directory_options::skip_permission_denied, error), end;
    if (error) {
        // The card may be missing. The library stays for when it is back.
        state_.status = "音楽フォルダが見つかりません";
        publish();
        return;
    }
    for (; !stop_ && it != end; it.increment(error)) {
        if (error) break;
        const auto name = it->path().filename().string();
        std::error_code kind;
        if (it->is_directory(kind)) {
            // Folders such as .Trash, and links that lead round in a circle.
            if (name[0] == '.' || it.depth() > 14) it.disable_recursion_pending();
            continue;
        }
        if (!isMusicFile(name)) continue;
        if (found.size() == limit) { limited = true; break; }
        const auto path = it->path().string();
        struct stat info{};
        if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) continue;
        Track track;
        track.uri = path.substr(music.size() + 1);
        const auto old = before.find(track.uri);
        if (old != before.end() && old->second->changed == info.st_mtime && old->second->size == info.st_size) track = *old->second;
        else {
            changed = true;
            Tags tags;
            const bool good = readTags(path, tags);
            if (!good) std::printf("Not a song that can be read: %s\n", track.uri.c_str());
            track.title = tags.title.empty() ? readable(name) : tags.title;
            track.artist = tags.artist;
            track.album = tags.album;
            track.albumArtist = tags.albumArtist;
            track.genre = tags.genre;
            track.releaseId = tags.releaseId;
            track.trackId = tags.trackId;
            track.date = tags.date;
            track.disc = tags.disc;
            track.number = tags.number;
            track.ms = tags.ms;
            track.rate = tags.rate;
            track.bits = tags.bits;
            track.gain = gainTags(tags);
            track.changed = info.st_mtime;
            track.size = info.st_size;
            // At the very first look the dates of the files are all there is to go by.
            track.added = old != before.end() ? old->second->added : known ? now : std::min<std::time_t>(now, info.st_mtime);
        }
        found.push_back(std::move(track));
        if (std::chrono::steady_clock::now() - shown > 500ms) {
            shown = std::chrono::steady_clock::now();
            state_.count = found.size();
            publish();
        }
    }
    if (stop_) return;
    if (error) {
        state_.status = "音楽フォルダを最後まで読めませんでした";
        publish();
        return;
    }
    changed = changed || found.size() != tracks.size();
    const bool saved = !changed || writeTable(table, found);
    tracks = found;
    known = true;
    auto catalog = std::make_shared<Catalog>();
    catalog->tracks = std::move(found);
    catalog->limited = limited;
    catalog->complete = true;
    indexCatalog(*catalog);
    state_.catalog = std::move(catalog);
    state_.count = 0;
    state_.status = limited ? "先頭50,000曲だけを表示しています" : saved ? "" : "ライブラリを保存できません";
    std::printf("Library: %zu songs\n", tracks.size());
    publish();
}
