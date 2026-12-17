#include "player.hpp"

#include <mpd/client.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;

static void expect(Player& player, const std::string& mode) {
    unsigned revision = 0;
    Playback state;
    for (int attempt = 0; attempt < 100; ++attempt) {
        player.read(revision, state);
        if (state.connected && state.replayGain == mode) return;
        std::this_thread::sleep_for(50ms);
    }
    throw std::runtime_error("ReplayGain mode did not synchronize: " + mode);
}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    {
        Player player(argv[1], {}, argv[2]);
        expect(player, "off");
        for (const char* mode : {"track", "auto", "off", "album"}) {
            Command cmd{Operation::ReplayGain};
            cmd.name = mode;
            player.send(cmd);
            expect(player, mode);
        }
        std::ifstream persisted(argv[2]);
        std::string name;
        if (!std::getline(persisted, name) || name != "album")
            throw std::runtime_error("Mode was not persisted");
    }

    auto* socket = mpd_connection_new(argv[1], 0, 2000);
    if (!socket || !mpd_run_replay_gain_mode(socket, MPD_REPLAY_OFF)) return 3;
    {
        Player reopened(argv[1], {}, argv[2]);
        expect(reopened, "album");
        if (!mpd_run_replay_gain_mode(socket, MPD_REPLAY_TRACK)) return 4;
        expect(reopened, "track");
    }
    mpd_connection_free(socket);
    std::cout << "REPLAYGAIN_PLAYER_SYNC_RESTORE_PASS\n";
}
