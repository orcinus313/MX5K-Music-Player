#include "replaygain.hpp"
#include "source.hpp"
#include "storage.hpp"

#include <aifffile.h>
#include <ebur128.h>
#include <fcntl.h>
#include <fileref.h>
#include <flacfile.h>
#include <id3v2header.h>
#include <id3v2tag.h>
#include <mp4file.h>
#include <mpegfile.h>
#include <opusfile.h>
#include <sched.h>
#include <strings.h>
#include <sys/stat.h>
#include <tpropertymap.h>
#include <tvariant.h>
#include <unistd.h>
#include <wavfile.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <utility>

namespace fs = std::filesystem;
namespace {
constexpr double level = -18;  // LUFS, of ReplayGain 2.
const char* const newEnd = ".mx5k-new";
const char* const oldEnd = ".mx5k-old";

struct Close { void operator()(ebur128_state* p) const { ebur128_destroy(&p); } };
using Meter = std::unique_ptr<ebur128_state, Close>;

// Tells whether two files have the same sound.
struct Print {
    std::uint64_t sum = 1469598103934665603u, samples = 0;
    int rate = 0;
    void add(const std::vector<std::int32_t>& piece) {
        for (const auto sample : piece) sum = (sum ^ static_cast<std::uint32_t>(sample)) * 1099511628211u;
        samples += piece.size();
    }
    bool operator==(const Print& other) const { return sum == other.sum && samples == other.samples && rate == other.rate; }
};
const std::vector<const char*> names{"REPLAYGAIN_TRACK_GAIN", "REPLAYGAIN_TRACK_PEAK", "REPLAYGAIN_ALBUM_GAIN", "REPLAYGAIN_ALBUM_PEAK",
                                     "REPLAYGAIN_REFERENCE_LOUDNESS", "R128_TRACK_GAIN", "R128_ALBUM_GAIN"};
bool ours(const TagLib::String& key) {
    const auto text = key.upper();
    return std::any_of(names.begin(), names.end(), [&](const char* name) { return text == name; });
}
// All other tags and the pictures, to be compared.
struct Rest {
    std::vector<std::pair<std::string, std::string>> tags;
    std::vector<unsigned> pictures;
    explicit Rest(const TagLib::File& file) {
        const auto all = file.properties();
        for (const auto& [key, values] : all)
            if (!ours(key)) tags.emplace_back(key.to8Bit(true), values.toString("\n").to8Bit(true));
        std::sort(tags.begin(), tags.end());
        for (const auto& picture : file.complexProperties("PICTURE")) pictures.push_back(picture.value("data").toByteVector().size());
    }
    bool operator==(const Rest& other) const { return tags == other.tags && pictures == other.pictures; }
};
bool sync(const std::string& path, bool folder = false) {
    const int fd = open(path.c_str(), folder ? O_RDONLY | O_DIRECTORY | O_CLOEXEC : O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool good = fsync(fd) == 0;
    // What is compared later has to come from the card, and not from memory.
    if (!folder) posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
    close(fd);
    return good;
}
TagLib::ID3v2::Version version(const TagLib::ID3v2::Tag* tag) {
    return tag && !tag->isEmpty() && tag->header()->majorVersion() == 3 ? TagLib::ID3v2::v3 : TagLib::ID3v2::v4;
}
// Each kind keeps the version of its tags, and gets no other kind of tags beside them.
bool save(TagLib::File& file) {
    if (auto* mpeg = dynamic_cast<TagLib::MPEG::File*>(&file))
        return mpeg->save(TagLib::MPEG::File::ID3v2, TagLib::File::StripNone, version(mpeg->ID3v2Tag()), TagLib::File::DoNotDuplicate);
    if (auto* wav = dynamic_cast<TagLib::RIFF::WAV::File*>(&file))
        return wav->save(TagLib::RIFF::WAV::File::ID3v2, TagLib::File::StripNone, version(wav->ID3v2Tag()));
    if (auto* aiff = dynamic_cast<TagLib::RIFF::AIFF::File*>(&file)) return aiff->save(version(aiff->tag()));
    return file.save();
}
void set(TagLib::File& file, const std::vector<std::pair<std::string, std::string>>& values) {
    if (auto* mp4 = dynamic_cast<TagLib::MP4::File*>(&file)) {
        // The names that other programs write there.
        for (const auto& [key, value] : values) {
            std::string name = key;
            for (char& c : name) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            const auto wanted = TagLib::String("----:com.apple.iTunes:" + name);
            for (const auto& [old, item] : TagLib::MP4::ItemMap(mp4->tag()->itemMap()))
                if (old.upper() == wanted.upper()) mp4->tag()->removeItem(old);
            if (!value.empty()) mp4->tag()->setItem(wanted, TagLib::StringList(TagLib::String(value)));
        }
        return;
    }
    TagLib::PropertyMap all;
    if (auto* mpeg = dynamic_cast<TagLib::MPEG::File*>(&file)) all = mpeg->ID3v2Tag(true)->properties();
    // A WAV file may have tags of another kind only. New ones beside them would hide them, so they come along.
    else all = file.properties();
    for (const auto& [key, value] : values) {
        all.erase(key);
        if (!value.empty()) all.insert(key, TagLib::StringList(TagLib::String(value)));
    }
    if (auto* mpeg = dynamic_cast<TagLib::MPEG::File*>(&file)) mpeg->ID3v2Tag(true)->setProperties(all);
    else if (auto* wav = dynamic_cast<TagLib::RIFF::WAV::File*>(&file)) wav->ID3v2Tag()->setProperties(all);
    else file.setProperties(all);
}
std::string text(const char* format, double value) {
    char out[40];
    std::snprintf(out, sizeof out, format, value);
    return out;
}
}

struct GainWriter::Song {
    Meter meter;
    double loudness = 0, peak = 0;
    Print print;
};

GainWriter::GainWriter(std::string music, std::string data)
    : music_(std::move(music)), note_(data + "/replaygain-file"), thread_(&GainWriter::run, this) {}
GainWriter::~GainWriter() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = cancel_ = true;
    }
    wake_.notify_one();
    thread_.join();
}
void GainWriter::start(std::vector<Album> albums, bool whole, bool missing) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_.active || albums.empty()) return;
        wanted_ = std::move(albums);
        whole_ = whole;
        missing_ = missing;
        cancel_ = false;
        state_ = {};
        state_.active = true;
        state_.albums = static_cast<int>(wanted_.size());
        ++revision_;
    }
    wake_.notify_one();
}
void GainWriter::cancel() { cancel_ = true; }
bool GainWriter::read(unsigned& revision, GainState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    state = state_;
    state_.finished = false;
    return true;
}
void GainWriter::run() {
    // The music and the screen come first.
    sched_param none{};
    sched_setscheduler(0, SCHED_IDLE, &none);
    clearUp();
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || !wanted_.empty(); });
        if (stop_) return;
        const auto albums = std::exchange(wanted_, {});
        const bool whole = whole_, missing = missing_;
        lock.unlock();
        for (std::size_t i = 0; i < albums.size() && !cancel_; ++i) {
            tell([&](GainState& s) { s.album = static_cast<int>(i) + 1; });
            if (missing && tagged(albums[i], whole)) tell([&](GainState& s) { s.skipped += static_cast<int>(albums[i].size()); });
            else work(albums[i], whole);
        }
        tell([](GainState& s) {
            s.active = false;
            s.finished = true;
            std::printf("ReplayGain: %d songs written, %d failed, %d left out%s%s\n", s.written, s.failed, s.skipped, s.error.empty() ? "" : ", first: ", s.error.c_str());
        });
        lock.lock();
    }
}
bool GainWriter::tagged(const Album& album, bool whole) const {
    for (const auto& uri : album) {
        Tags tags;
        if (!readTags(music_ + "/" + uri, tags)) continue;  // It could not be written either.
        const auto has = [&](const char* one, const char* other) {
            return std::any_of(tags.comments.begin(), tags.comments.end(), [&](const auto& item) {
                return !item.second.empty() && (strcasecmp(item.first.c_str(), one) == 0 || strcasecmp(item.first.c_str(), other) == 0);
            });
        };
        if (!has("REPLAYGAIN_TRACK_GAIN", "R128_TRACK_GAIN") || (whole && !has("REPLAYGAIN_ALBUM_GAIN", "R128_ALBUM_GAIN"))) return false;
    }
    return true;
}
void GainWriter::work(const Album& album, bool whole) {
    std::vector<Song> songs(album.size());
    std::vector<ebur128_state*> meters;
    Song all;
    bool complete = true;
    const auto failed = [&](const std::string& uri, const std::string& why) {
        std::printf("ReplayGain: %s: %s\n", uri.c_str(), why.c_str());
        tell([&](GainState& s) {
            ++s.failed;
            if (s.error.empty()) s.error = uri.substr(uri.find_last_of('/') + 1) + ": " + why;
        });
    };
    for (std::size_t i = 0; i < album.size() && !cancel_; ++i) {
        tell([&](GainState& s) { s.name = album[i].substr(album[i].find_last_of('/') + 1); });
        if (!measure(music_ + "/" + album[i], songs[i])) {
            songs[i].meter.reset();
            if (!cancel_) failed(album[i], "cannot be measured");
            complete = false;
            continue;
        }
        meters.push_back(songs[i].meter.get());
        all.peak = std::max(all.peak, songs[i].peak);
    }
    // An album without one of its songs would have a wrong level.
    whole = whole && complete && !meters.empty() && ebur128_loudness_global_multiple(meters.data(), meters.size(), &all.loudness) == EBUR128_SUCCESS &&
            std::isfinite(all.loudness);
    for (std::size_t i = 0; i < album.size() && !cancel_; ++i) {
        if (!songs[i].meter) continue;
        tell([&](GainState& s) { s.name = album[i].substr(album[i].find_last_of('/') + 1); });
        const auto why = write(music_ + "/" + album[i], songs[i], whole ? &all : nullptr);
        if (!why.empty() && cancel_) break;
        if (!why.empty()) failed(album[i], why);
        else tell([](GainState& s) { ++s.written; });
    }
}
bool GainWriter::measure(const std::string& path, Song& song) {
    Source source;
    if (!source.open(path, [](int rate) { return rate; }, 0)) return false;
    song.print.rate = source.rate();
    song.meter.reset(ebur128_init(2, static_cast<unsigned long>(source.rate()), EBUR128_MODE_I | EBUR128_MODE_SAMPLE_PEAK));
    if (!song.meter) return false;
    std::vector<std::int32_t> piece;
    for (;;) {
        if (cancel_) return false;
        piece.clear();
        const auto result = source.read(piece);
        if (result == Source::Result::Error) return false;
        if (result == Source::Result::End) break;
        song.print.add(piece);
        if (ebur128_add_frames_int(song.meter.get(), piece.data(), piece.size() / 2) != EBUR128_SUCCESS) return false;
    }
    double left = 0, right = 0;
    if (ebur128_loudness_global(song.meter.get(), &song.loudness) != EBUR128_SUCCESS || ebur128_sample_peak(song.meter.get(), 0, &left) != EBUR128_SUCCESS ||
        ebur128_sample_peak(song.meter.get(), 1, &right) != EBUR128_SUCCESS) return false;
    song.peak = std::max(left, right);
    // Silence has no level. It stays as it is.
    if (!std::isfinite(song.loudness)) song.loudness = level;
    return true;
}
// Empty when all is well, or else why the file was left as it is.
std::string GainWriter::write(const std::string& path, const Song& song, const Song* album) {
    const auto fresh = path + newEnd, old = path + oldEnd, folder = fs::path(path).parent_path().string();
    struct stat before{};
    if (stat(path.c_str(), &before) != 0) return "the file is gone";
    std::error_code error;
    const auto space = fs::space(folder, error);
    if (error || space.available < static_cast<std::uintmax_t>(before.st_size) + (16u << 20)) return "the card is full";
    if (!replaceFile(note_, path + "\n")) return "the settings cannot be written";
    const auto giveUp = [&](std::string why) {
        unlink(fresh.c_str());
        unlink(note_.c_str());
        return why;
    };
    // TagLib finds out the kind of a file by its name, so the copy keeps the ending for it.
    const auto named = fresh + fs::path(path).extension().string();
    if (!fs::copy_file(path, named, fs::copy_options::overwrite_existing, error) || error) { unlink(named.c_str()); return giveUp("cannot be copied"); }
    std::string why;
    {
        const TagLib::FileRef original(path.c_str(), false);
        TagLib::FileRef copy(named.c_str(), false);
        if (original.isNull() || copy.isNull() || !copy.file()->isValid()) why = "tags cannot be written to this format";
        else {
            std::vector<std::pair<std::string, std::string>> values;
            if (dynamic_cast<TagLib::Ogg::Opus::File*>(copy.file())) {
                const auto r128 = [](double loudness) { return std::to_string(std::clamp(std::lround((-23 - loudness) * 256), -32768L, 32767L)); };
                values = {{"R128_TRACK_GAIN", r128(song.loudness)}, {"REPLAYGAIN_TRACK_GAIN", ""}, {"REPLAYGAIN_TRACK_PEAK", ""}};
                if (album) values.insert(values.end(), {{"R128_ALBUM_GAIN", r128(album->loudness)}, {"REPLAYGAIN_ALBUM_GAIN", ""}, {"REPLAYGAIN_ALBUM_PEAK", ""}});
            } else {
                values = {{"REPLAYGAIN_TRACK_GAIN", text("%.2f dB", level - song.loudness)}, {"REPLAYGAIN_TRACK_PEAK", text("%.6f", song.peak)}};
                if (album) values.insert(values.end(), {{"REPLAYGAIN_ALBUM_GAIN", text("%.2f dB", level - album->loudness)}, {"REPLAYGAIN_ALBUM_PEAK", text("%.6f", album->peak)}});
            }
            set(*copy.file(), values);
            if (!save(*copy.file())) why = "the tags cannot be saved";
        }
    }
    if (why.empty() && !sync(named)) why = "the card cannot be written";
    if (why.empty()) {
        const TagLib::FileRef original(path.c_str(), false), copy(named.c_str(), false);
        if (copy.isNull() || !(Rest(*original.file()) == Rest(*copy.file()))) why = "other tags would change";
    }
    if (why.empty()) {
        Song again;
        if (!measure(named, again) || !(again.print == song.print)) why = "the sound would change";
        // The same way as when it is played, so that the tags are there and are understood.
        Tags tags;
        const double gain = level - (album ? album->loudness : song.loudness);
        const double factor = readTags(named, tags) ? 20 * std::log10(gainFactor(tags, album ? GainMode::Album : GainMode::Track)) : 99;
        const double least = album ? album->peak : song.peak;
        const double shown = gain > 0 && least > 0 ? std::min(gain, std::max(0.0, -20 * std::log10(least))) : gain;
        if (why.empty() && std::abs(factor - shown) > 0.1) why = "the tags are not understood";
    }
    // Somebody may have changed the file meanwhile.
    struct stat now{};
    if (why.empty() && (stat(path.c_str(), &now) != 0 || now.st_size != before.st_size || now.st_mtime != before.st_mtime)) why = "the file has changed";
    if (!why.empty() || cancel_) { unlink(named.c_str()); return giveUp(why.empty() ? "stopped" : why); }
    // The date stays, for the list of what was added last goes by it.
    const timespec times[2]{before.st_atim, before.st_mtim};
    utimensat(AT_FDCWD, named.c_str(), times, 0);
    chmod(named.c_str(), before.st_mode & 07777);
    // At each moment one whole file is there, and the note tells which names it may have.
    if (rename(named.c_str(), fresh.c_str()) != 0 || !sync(fresh) || !sync(folder, true)) return giveUp("the card cannot be written");
    if (rename(path.c_str(), old.c_str()) != 0) return giveUp("the file cannot be replaced");
    if (rename(fresh.c_str(), path.c_str()) != 0) {
        const bool back = rename(old.c_str(), path.c_str()) == 0;
        return back ? giveUp("the file cannot be replaced") : "the file is now called " + old;
    }
    sync(folder, true);
    unlink(old.c_str());
    sync(folder, true);
    unlink(note_.c_str());
    return {};
}
// After the device went out in the middle of it.
void GainWriter::clearUp() {
    std::string path;
    if (!std::getline(std::ifstream(note_), path) || path.empty()) return;
    const auto fresh = path + newEnd, old = path + oldEnd;
    std::error_code error;
    if (!fs::exists(fs::path(path).parent_path(), error)) return;  // Another card.
    if (!fs::exists(path, error) && fs::exists(old, error)) {
        if (rename(old.c_str(), path.c_str()) != 0) return;
        std::printf("ReplayGain: %s was put back after an interruption\n", path.c_str());
    }
    if (fs::exists(path, error)) {
        // The old one goes only when the one in its place can be read to its end.
        Song song;
        if (fs::exists(old, error)) {
            if (measure(path, song)) unlink(old.c_str());
            else if (!cancel_ && rename(old.c_str(), path.c_str()) != 0) return;
        }
        unlink(fresh.c_str());
        unlink((fresh + fs::path(path).extension().string()).c_str());
    }
    if (!cancel_) unlink(note_.c_str());
}
