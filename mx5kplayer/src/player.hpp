#pragma once

#include "library.hpp"
#include "playback.hpp"

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum class Operation { Toggle, Stop, Previous, Next, Seek, Shuffle, Repeat, PlayId, PlayUri, Remove, Move,
    Append, PlayNext, Clear, ReplayGain, PlayAlbum, PreviousOrRestart, Pause, Volume, Details, OpenPlaylist, NewPlaylist, SaveQueue, RenamePlaylist,
    DeletePlaylist, AddToPlaylist, RemoveFromPlaylist, MovePlaylistSong, PlayPlaylist, Save,
    Hush,  // Silence for a moment, while the system changes to the headphones and their volume.
    Output };  // Whether the headphones are in, for they have a volume of the player of their own.
struct Command {
    Operation operation;
    int value = 0;
    std::string uri = {}, name = {}, newName = {};
    std::vector<std::string> uris = {};
    unsigned version = 0;
    int delta = 0;
    bool shuffle = false;  // PlayAlbum: turn shuffle on as well.
};

// The queue, the playlists and what plays. All work is done in a thread of its own, so that a slow
// card never holds up the screen.
class Player {
public:
    // data is the folder for the state and the playlists.
    Player(std::string music, std::string data);
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;
    void send(Command command);
    // The songs that there are: their titles go to the queue, and what is gone leaves it.
    void library(std::shared_ptr<const Catalog> catalog);
    bool read(unsigned& revision, Playback& playback);

private:
    void run();

    std::string music_, data_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Command> pending_;
    std::shared_ptr<const Catalog> catalog_;
    bool freshCatalog_ = false;
    Playback snapshot_;
    unsigned revision_ = 0;
    bool stopping_ = false;
    std::thread thread_;
};
