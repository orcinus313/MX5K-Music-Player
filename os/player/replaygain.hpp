#pragma once
// Measures how loud songs are and writes it into their files as ReplayGain tags. The sound of a file is
// never touched: a copy gets the tags, is read back from the card and compared with the original sample by
// sample, and only then takes its place.
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct GainState {
    bool active = false;
    int album = 0, albums = 0;         // The one in work, and all of them.
    int written = 0, failed = 0, skipped = 0;  // Songs.
    std::string name;                  // The file in work.
    std::string error;                 // The first song that failed, and why.
    bool finished = false;             // Set once, when the work has ended.
};

class GainWriter {
public:
    using Album = std::vector<std::string>;  // Paths inside the music folder.
    // data is for a note about the file in work, by which an interrupted change is cleared up.
    GainWriter(std::string music, std::string data);
    ~GainWriter();
    GainWriter(const GainWriter&) = delete;
    GainWriter& operator=(const GainWriter&) = delete;
    // With whole, the songs of each entry are one album and get its gain too. With missing, albums whose
    // songs all have their tags are left out.
    void start(std::vector<Album> albums, bool whole, bool missing);
    void cancel();
    bool read(unsigned& revision, GainState& state);

private:
    struct Song;
    void run();
    void work(const Album& album, bool whole);
    bool measure(const std::string& path, Song& song);
    std::string write(const std::string& path, const Song& song, const Song* album);
    bool tagged(const Album& album, bool whole) const;
    void clearUp();
    template <class Change> void tell(Change change) {
        std::lock_guard<std::mutex> lock(mutex_);
        change(state_);
        ++revision_;
    }

    const std::string music_, note_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<Album> wanted_;
    bool whole_ = false, missing_ = false;
    std::atomic<bool> stop_{false}, cancel_{false};
    GainState state_;
    unsigned revision_ = 0;
    std::thread thread_;
};
