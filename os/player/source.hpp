#pragma once
// One music file, read with FFmpeg: its tags, its cover and its sound.
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct Tags {
    std::string title, artist, album, albumArtist, genre, date, releaseId, trackId;
    std::string codec;  // "FLAC", "AAC" and so on.
    unsigned disc = 0, number = 0;
    unsigned ms = 0, rate = 0, bits = 0;  // No bits where the format has no fixed number.
    std::vector<std::pair<std::string, std::string>> comments;  // Every tag as it is written.
};

enum class GainMode { Off, Track, Album };
// The decibels that the tags have, or no number where they have none. The peak is 0 when it is not known.
struct GainTags { double track = NAN, trackPeak = 0, album = NAN, albumPeak = 0; };
GainTags gainTags(const Tags& tags);
// What the ReplayGain tags ask for, as a factor that never clips a song whose peak is known. The album may have a
// value that its songs do not have in their tags.
double gainFactor(const Tags& tags, GainMode mode, double albumGain = NAN);

bool isMusicFile(const std::string& name);
bool readTags(const std::string& path, Tags& tags);
// The picture inside the file, as JPEG or PNG. Empty if there is none.
std::vector<unsigned char> readPicture(const std::string& path);

// Stereo sound with the rate and the samples of the file. They fill 32 bits from the top.
class Source {
public:
    enum class Result { Sound, End, Error };
    Source();
    ~Source();
    // rateFor tells which rate the output has for a song of this one. It is the same one whenever possible.
    bool open(const std::string& path, std::function<int(int)> rateFor, unsigned startMs);
    // Appends some frames of left and right.
    Result read(std::vector<std::int32_t>& out);
    int rate() const { return rate_; }
    // Each sample comes out as it is in the file.
    bool exact() const { return exact_; }
    const Tags& tags() const { return tags_; }

private:
    struct Parts;
    Result decode(std::vector<std::int32_t>& out);
    void convert(std::vector<std::int32_t>& out);
    void twoSided(std::vector<std::int32_t>& out, std::size_t before, int made) const;
    std::unique_ptr<Parts> parts_;
    Tags tags_;
    std::function<int(int)> rateFor_;
    std::vector<std::int32_t> first_;  // Read already, for the rate of some files is only known with their sound.
    int rate_ = 0, errors_ = 0;
    double skipTo_ = 0;  // Seconds. A seek lands before the wanted place.
    bool draining_ = false, flushed_ = false, exact_ = false;
};
