#pragma once

#include <string>
#include <utility>
#include <vector>

struct Song {
    int id = -1;
    std::string title, artist, album, uri;  // The uri is the path inside the music folder.
    bool operator==(const Song& other) const {
        return id == other.id && title == other.title && artist == other.artist &&
               album == other.album && uri == other.uri;
    }
};

// The tags of one file as they are written there.
struct SongDetails {
    std::string uri;
    std::vector<std::pair<std::string, std::string>> comments;
};

struct Playback {
    bool playing = false, paused = false;
    bool shuffle = false, repeat = false;
    bool repeatOne = false;  // Together with repeat: the current song only.
    bool single = false;  // Chosen from the list of all songs, so its place in the queue means nothing.
    Song song;
    unsigned elapsed = 0, duration = 0;
    std::string codec;
    unsigned bits = 0, rate = 0, outputRate = 0, outputBits = 0;
    bool exact = false;  // The chip gets the samples of the file unchanged.
    int volume = 0;  // Decibels below the full level of the chip.
    std::string dac;  // The name of the USB DAC that plays; empty for the outputs of the device.
    std::string notice, replayGain;
    std::vector<Song> queue, playlistSongs;
    std::vector<std::string> playlists;
    std::string openPlaylist;
    unsigned queueVersion = 0;
    SongDetails details;  // Of the song that was asked for last.
};
