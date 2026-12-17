#pragma once

#include "playback.hpp"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum class Operation { Toggle, Stop, Previous, Next, Seek, Shuffle, Repeat, PlayId, PlayUri, Remove, Up, Down,
    Append, PlayNext, Clear, ReplayGain, OpenPlaylist, NewPlaylist, SaveQueue, RenamePlaylist,
    DeletePlaylist, AddToPlaylist, RemoveFromPlaylist, MovePlaylistSong, PlayPlaylist };
struct Command {
    Operation operation;
    int value = 0;
    std::string uri = {}, name = {}, newName = {};
    std::vector<std::string> uris = {};
    unsigned version = 0;
    int delta = 0;
};

class Player {
public:
    explicit Player(std::string socket, std::string playlistDir = {}, std::string replayGainFile = {});
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;
    void send(Command command);
    bool read(unsigned& revision, Playback& playback);

private:
    void run();
    void publish(Playback playback);

    std::string socket_, playlistDir_, replayGainFile_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Command> pending_;
    Playback snapshot_;
    unsigned revision_ = 0;
    bool stopping_ = false;
    std::thread thread_;
};

