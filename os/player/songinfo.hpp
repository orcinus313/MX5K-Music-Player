#pragma once
// What the screen about one song tells: the rows of its first two pages.
#include "library.hpp"
#include "playback.hpp"
#include "text.hpp"

#include <strings.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <vector>

struct InfoRow { std::string label, value; };

struct SongInfo {
    Song song;
    int page = 0, artist = -1;  // The artist's place among the groups of the Library.
    std::vector<InfoRow> rows[2];
    mutable int limit = 0;  // How far the page can be scrolled, known when it is drawn.
};

namespace songinfo {
inline std::string clock(unsigned seconds) {
    char value[32];
    if (seconds >= 3600) std::snprintf(value, sizeof value, "%u:%02u:%02u", seconds / 3600, seconds / 60 % 60, seconds % 60);
    else std::snprintf(value, sizeof value, "%u:%02u", seconds / 60, seconds % 60);
    return value;
}
inline std::string sizeText(std::uintmax_t bytes) {
    std::string all = std::to_string(bytes);
    for (int at = static_cast<int>(all.size()) - 3; at > 0; at -= 3) all.insert(static_cast<std::size_t>(at), ",");
    char value[32];
    std::snprintf(value, sizeof value, "%.1f MB", bytes / 1e6);
    return std::string(value) + " (" + all + either(" バイト)", " bytes)");
}
// The bytes of the sound without the tags and pictures beside it, for the average bit rate.
inline std::uintmax_t soundBytes(const std::string& path, std::uintmax_t size) {
    std::ifstream file(path, std::ios::binary);
    unsigned char h[8]{};
    const auto at = [&](std::uintmax_t from, int count) {
        file.clear();
        file.seekg(static_cast<std::streamoff>(from));
        return static_cast<bool>(file.read(reinterpret_cast<char*>(h), count));
    };
    const auto big = [&](int from, int count) {
        std::uintmax_t value = 0;
        for (int i = from; i < from + count; ++i) value = value << 8 | h[i];
        return value;
    };
    const auto is = [&](int from, const char* name) { return std::memcmp(h + from, name, std::strlen(name)) == 0; };
    std::uintmax_t start = 0;
    if (at(0, 8) && is(0, "ID3")) {
        const bool more = at(6, 4);
        start = more ? 10 + ((h[0] & 127u) << 21 | (h[1] & 127u) << 14 | (h[2] & 127u) << 7 | (h[3] & 127u)) : 0;
    }
    if (at(start, 4) && is(0, "fLaC")) {
        start += 4;
        for (int i = 0; i < 1000 && at(start, 4); ++i) {
            start += 4 + big(1, 3);
            if (h[0] & 128) break;
        }
    } else if (at(0, 8) && (is(0, "RIFF") || is(0, "FORM"))) {
        const bool riff = is(0, "RIFF");
        std::uintmax_t from = 12;
        for (int i = 0; i < 1000 && at(from, 8); ++i) {
            const std::uintmax_t length = riff ? std::uintmax_t(h[7]) << 24 | h[6] << 16 | h[5] << 8 | h[4] : big(4, 4);
            from += 8;
            if (is(0, riff ? "data" : "SSND")) return from < size ? std::min(length, size - from) : size;
            from += length + length % 2;
        }
    } else if (at(0, 8) && is(4, "ftyp")) {
        std::uintmax_t from = 0, sound = 0;
        for (int i = 0; i < 1000 && from < size && at(from, 8); ++i) {
            const bool data = is(4, "mdat");
            std::uintmax_t length = big(0, 4);
            if (length == 0) length = size - from;
            else if (length == 1) length = at(from + 8, 8) ? big(0, 8) : 0;
            if (length < 8 || length > size - from) break;
            if (data) sound += length - 8;
            from += length;
        }
        return sound ? sound : size;
    }
    return start < size ? size - start : size;
}
// The tag as it stands in the file, the first of these names that has a value.
inline std::string comment(const SongDetails& details, std::initializer_list<const char*> names) {
    for (const char* name : names)
        for (const auto& [key, value] : details.comments)
            if (strcasecmp(key.c_str(), name) == 0 && !value.empty()) return value;
    return {};
}
// "3/25". The second number is only there when the file has it.
inline std::string numbered(unsigned number, const std::string& written, const std::string& total) {
    if (!number) number = static_cast<unsigned>(std::strtoul(written.c_str(), nullptr, 10));
    if (!number) return "—";
    const auto slash = written.find('/');
    auto all = std::strtoul(total.c_str(), nullptr, 10);
    if (!all && slash != std::string::npos) all = std::strtoul(written.c_str() + slash + 1, nullptr, 10);
    return std::to_string(number) + (all ? "/" + std::to_string(all) : "");
}
// R128 values are 1/256 dB and 5 dB below the level of ReplayGain,.
inline std::string gain(const std::string& value, const std::string& r128) {
    char* end = nullptr;
    const auto& from = value.empty() ? r128 : value;
    double level = std::strtod(from.c_str(), &end);
    if (from.empty() || end == from.c_str()) return {};
    if (value.empty()) level = level / 256 + 5;
    char text[32];
    std::snprintf(text, sizeof text, "%+.2f dB", level);
    return text;
}
inline std::string extension(const std::string& uri) {
    const auto dot = uri.find_last_of("./");
    if (dot == std::string::npos || uri[dot] != '.') return {};
    auto name = uri.substr(dot + 1);
    for (char& c : name) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return name;
}
// The bits are only told where the file has a fixed number of them.
inline std::string format(const std::string& uri, const Track* track) {
    const auto name = extension(uri);
    if (name.empty()) return "—";
    if (!track || !track->rate) return name;
    if (name == "M4A" || name == "MP4") return name + (track->bits ? " (ALAC)" : " (AAC)");
    const bool fixed = name == "FLAC" || name == "WAV" || name == "AIFF" || name == "AIF";
    return name + (fixed && track->bits ? " · " + std::to_string(track->bits) + "-bit" : "");
}
inline std::string rate(const Track* track) {
    if (!track || !track->rate) return "—";
    char value[32];
    std::snprintf(value, sizeof value, "%.4f", track->rate / 1000.0);
    std::string text = value;
    while (text.back() == '0') text.pop_back();
    if (text.back() == '.') text.pop_back();
    return text + " kHz";
}

// track is null for a song that the Library does not have; loaded tells that the tags were read.
inline void fill(SongInfo& info, const std::string& path, const Track* track, const SongDetails& details, bool loaded) {
    const auto shown = [](const std::string& value) { return value.empty() ? std::string("—") : value; };
    const auto& uri = info.song.uri;
    std::error_code error;
    const auto size = path.empty() ? 0 : std::filesystem::file_size(path, error);
    const bool there = !path.empty() && !error;
    const unsigned ms = track ? track->ms : 0;
    info.rows[0] = {
        {either("ファイル名", "File name"), uri.substr(uri.find_last_of('/') + 1)},
        {either("ファイルパス", "File path"), path.empty() ? uri : path},
        {either("ファイルサイズ", "File size"), there ? sizeText(size) : "—"},
        {either("再生時間", "Length"), ms ? clock((ms + 500) / 1000) : "—"},
    };
    std::string bitrate = "—";
    if (there && ms >= 100) bitrate = std::to_string(static_cast<long>(soundBytes(path, size) * 8.0 / ms + 0.5)) + either(" kbps (平均)", " kbps (average)");
    const auto song = gain(comment(details, {"replaygain_track_gain", "Volume Level (ReplayGain)"}), comment(details, {"R128_TRACK_GAIN"}));
    const auto album = gain(comment(details, {"replaygain_album_gain"}), comment(details, {"R128_ALBUM_GAIN"}));
    std::string level = song.empty() ? "" : either("曲 ", "Song ") + song;
    if (!album.empty()) level += (level.empty() ? "" : " / ") + either("アルバム ", "Album ") + album;
    else if (loaded && track && !std::isnan(track->albumGain)) {
        char text[32];
        std::snprintf(text, sizeof text, "%+.2f dB", track->albumGain);
        level += (level.empty() ? "" : " / ") + either("アルバム ", "Album ") + text + either("（補った値）", " (filled in)");
    }
    if (level.empty()) level = loaded ? either("なし", "None") : "…";
    std::string year = track ? track->date : "";
    if (year.size() > 4 && std::all_of(year.begin(), year.begin() + 4, [](char c) { return c >= '0' && c <= '9'; })) year.resize(4);
    info.rows[1] = {
        {either("タイトル", "Title"), shown(track ? track->title : info.song.title)},
        {either("アーティスト", "Artist"), shown(track ? track->artist : info.song.artist)},
        {either("アルバム", "Album"), shown(track ? track->album : info.song.album)},
        {either("アルバムアーティスト", "Album artist"), shown(track ? track->albumArtist : "")},
        {either("ジャンル", "Genre"), shown(track ? track->genre : "")},
        {either("年", "Year"), shown(year)},
        {either("トラックナンバー", "Track number"),
         numbered(track ? track->number : 0, comment(details, {"TRACKNUMBER", "TRACK"}), comment(details, {"TRACKTOTAL", "TOTALTRACKS"}))},
        {either("ディスクナンバー", "Disc number"),
         numbered(track ? track->disc : 0, comment(details, {"DISCNUMBER", "DISC"}), comment(details, {"DISCTOTAL", "TOTALDISCS"}))},
        {either("ファイル形式", "File format"), format(uri, track)},
        {either("ビットレート", "Bit rate"), bitrate},
        {either("サンプリングレート", "Sample rate"), rate(track)},
        {either("音量レベル (ReplayGain)", "ReplayGain"), level},
    };
}
}
