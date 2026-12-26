#pragma once
// One music file, read with FFmpeg: its tags, its cover and its sound.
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
// What the ReplayGain tags ask for, as a factor that never clips a song whose peak is known.
double gainFactor(const Tags& tags, GainMode mode);

bool isMusicFile(const std::string& name);
bool readTags(const std::string& path, Tags& tags);
// The picture inside the file, as JPEG or PNG. Empty if there is none.
std::vector<unsigned char> readPicture(const std::string& path);

// Stereo sound at the rate of the output.
class Source {
public:
    enum class Result { Sound, End, Error };
    Source();
    ~Source();
    bool open(const std::string& path, int rate, unsigned startMs);
    // Appends some frames of left and right.
    Result read(std::vector<float>& out);
    const Tags& tags() const { return tags_; }

private:
    struct Parts;
    void convert(std::vector<float>& out);
    std::unique_ptr<Parts> parts_;
    Tags tags_;
    int rate_ = 0, errors_ = 0;
    double skipTo_ = 0;  // Seconds. A seek lands before the wanted place.
    bool draining_ = false, flushed_ = false;
};
