#pragma once

#include <atomic>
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
    unsigned disc = 0, number = 0;
    std::time_t serverAdded = 0, added = 0;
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
};
struct LibraryState {
    std::shared_ptr<const Catalog> catalog;
    std::string status;
    double millis = 0;
};
class History {
public:
    explicit History(std::string path);
    bool observe(std::vector<Track>& tracks, std::time_t now);
private:
    struct Entry { std::string trackId; std::time_t added; bool present; };
    std::string path_;
    std::unordered_map<std::string, Entry> records_;
    bool initialized_ = false;
    bool writable_ = true;
};
void indexCatalog(Catalog& catalog);
std::string dateLabel(std::time_t added);
class Library {
public:
    Library(std::string socket, std::string history);
    ~Library();
    bool read(unsigned& revision, LibraryState& state);
private:
    void run(std::string socket, std::string history);
    void publish(LibraryState state);
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    unsigned revision_ = 0;
    LibraryState state_;
    std::thread thread_;
};

