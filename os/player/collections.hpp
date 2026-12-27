#pragma once

#include "playback.hpp"

#include <map>

bool validPlaylistName(const std::string& name);

class FavoriteStore {
public:
    explicit FavoriteStore(std::string path);
    bool contains(const std::string& uri, const std::string& trackId) const;
    bool toggle(const std::string& uri, const std::string& trackId);
    bool writable() const { return writable_; }

private:
    std::string path_;
    std::map<std::string, std::string> values_;
    bool writable_ = true;
};

