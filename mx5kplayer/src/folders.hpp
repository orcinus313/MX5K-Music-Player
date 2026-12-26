#pragma once
#include <string>
#include <vector>

// Where Settings lets the user look for music: the folder of the games, and every card that is mounted.
// With all also the folders of a card that the system shows at a second place.
std::vector<std::string> musicPlaces(const std::string& games, const std::string& root = "", bool all = false);
// The folder chosen in Settings, or the first of the usual ones that has songs. automatic tells which.
std::string findMusicFolder(const std::string& data, const std::string& games, bool& automatic);
// An empty path goes back to looking for it.
bool keepMusicFolder(const std::string& data, const std::string& path);
