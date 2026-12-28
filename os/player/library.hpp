#pragma once

#include "source.hpp"

#include <atomic>
#include <condition_variable>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

enum Category { Recent, All, Albums, Artists, AlbumArtists, Genres, Folders, Search, Playlists, Favorites, CategoryCount };
struct Track {
    std::string uri, title, artist, album, albumArtist, genre, releaseId, trackId;
    std::string date;
    unsigned disc = 0, number = 0;
    unsigned ms = 0, rate = 0, bits = 0;  // No bits where the number is not fixed.
    long long changed = 0, size = 0;  // Of the file, to notice a new one in its place.
    std::time_t added = 0;
    GainTags gain;
    double albumGain = NAN;  // For a song without a value of its album in its tags. The peaks are thought of already.
};
struct Group {
    std::string title, detail, cover;
    std::vector<std::size_t> tracks;
    std::time_t added = 0;
    std::string folder;
    std::vector<std::size_t> albums;
};
struct Catalog {
    std::vector<Track> tracks;
    std::vector<Group> groups[CategoryCount];
    bool limited = false;
    bool complete = false;  // The whole folder was looked through just now.
};
struct LibraryState {
    std::shared_ptr<const Catalog> catalog;
    std::string status;
    std::size_t count = 0;  // Songs seen so far, while the folder is looked through.
};
void indexCatalog(Catalog& catalog);
std::string dateLabel(std::time_t added);
// Looks through the music folder in a thread of its own. Only files that are new or have changed are opened.
class Library {
public:
    Library(std::string music, std::string data);
    ~Library();
    void update();
    bool read(unsigned& revision, LibraryState& state);
private:
    void run(std::string music, std::string data);
    void scan(const std::string& music, const std::string& table, std::vector<Track>& tracks, bool& known);
    void publish();
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::condition_variable wake_;
    bool wanted_ = false;
    unsigned revision_ = 0;
    LibraryState state_, shared_;  // The first is the thread's own.
    std::thread thread_;
};
