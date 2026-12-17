#pragma once

#include "input.hpp"
#include "view.hpp"

#include <filesystem>
#include <string>
#include <vector>
#include <sys/types.h>

class ReplayGain {
public:
    ReplayGain(std::string worker, std::string root, std::string state, std::string socket, bool trace);
    ~ReplayGain();
    bool enabled() const { return !worker_.empty(); }
    void open(Overlay&, const std::string&, const std::vector<std::string>&, bool group);
    bool input(Overlay&, Action);
    bool poll(Overlay&, std::string& notice);

private:
    enum class Stage { Closed, Confirm, Scanning, Preview, ConfirmSave, Saving, Result };
    struct Row { std::string uri, trackGain, trackPeak, albumGain, albumPeak, existing, problem; };

    void spawn(const char* verb);
    void redraw(Overlay&);
    void message(const std::string&);
    void discardJob();
    void close(Overlay&);

    std::string worker_, root_, state_, socket_, title_, status_, summary_, buffer_;
    std::filesystem::path job_;
    std::vector<std::string> selection_, errors_;
    std::vector<Row> rows_;
    Stage stage_ = Stage::Closed;
    pid_t pid_ = -1;
    int pipe_ = -1, nice_ = 10, focus_ = 0;
    unsigned eligible_ = 0;
    bool group_ = false, trace_ = false, recovering_ = false, complete_ = false;
};
