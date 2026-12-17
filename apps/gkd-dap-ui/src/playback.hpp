#pragma once

#include <string>
#include <vector>

struct Song {
    int id = -1;
    std::string title, artist, album, uri;
    bool operator==(const Song& other) const {
        return id == other.id && title == other.title && artist == other.artist &&
               album == other.album && uri == other.uri;
    }
};

struct Playback {
    bool connected = false, playing = false, paused = false;
    bool shuffle = false, repeat = false;
    Song song;
    unsigned elapsed = 0, duration = 0;
    std::string sourceFormat, sourceBits, sourceRate, decoded, notice, replayGain;
    std::vector<Song> queue, playlistSongs;
    std::vector<std::string> playlists;
    std::string openPlaylist, storedNotice;
    unsigned queueVersion = 0;
};
