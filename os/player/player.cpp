#include "player.hpp"
#include "collections.hpp"
#include "engine.hpp"
#include "output.hpp"
#include "storage.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <unordered_map>
#include <utility>

using namespace std::chrono_literals;

namespace {
constexpr int quietest = -80;  // Decibels of the chip.
constexpr int firstVolume = -40;  // Of headphones and USB DACs. Low, for the ears.
constexpr std::size_t longestQueue = 100000;

class Deck {
public:
    Deck(std::string music, const std::string& data)
        : music_(std::move(music)), stateFile_(data + "/state"), lists_(data + "/playlists") {
        std::error_code error;
        std::filesystem::create_directories(lists_, error);
        dac_ = Output::dac();
        load();
        if (dac_.card >= 0) tellDac();
        engine_.route(dac_.card >= 0, volume());
        readLists();
    }
    ~Deck() { save(); }

    // The lists may be thousands of songs long, so they are only copied when they may have changed.
    Playback view(bool lists) {
        Playback now;
        now.playing = state_ == State::Playing;
        now.paused = state_ == State::Paused;
        now.shuffle = shuffle_;
        now.repeat = repeat_;
        now.repeatOne = repeat_ && one_;
        now.queueVersion = version_;
        now.notice = message_;
        now.details = details_;
        now.openPlaylist = open_;
        if (lists) {
            now.queue = queue_;
            now.playlists = names_;
            for (const auto& uri : openSongs_) now.playlistSongs.push_back(song(uri, -1));
        }
        now.replayGain = gainName_;
        now.volume = volume();
        now.dac = dac_.name;
        now.outputRate = static_cast<unsigned>(heard_.rate);
        now.outputBits = static_cast<unsigned>(heard_.bits);
        now.exact = heard_.exact;
        if (const auto* current = find(current_)) {
            now.song = *current;
            now.single = single_;
            now.codec = heard_.tags.codec;
            now.bits = heard_.tags.bits;
            now.rate = heard_.tags.rate;
            now.duration = heard_.tags.ms / 1000;
            now.elapsed = (loaded_ ? heard_.ms : resumeAt_) / 1000;
            // Before the song has been opened, the library knows about it.
            if (const auto* track = known(current->uri); track && !now.rate) {
                now.bits = track->bits;
                now.rate = track->rate;
            }
            if (const auto* track = known(current->uri); track && !now.duration) now.duration = track->ms / 1000;
        }
        return now;
    }

    void library(std::shared_ptr<const Catalog> catalog) {
        catalog_ = std::move(catalog);
        tracks_.clear();
        if (!catalog_ || catalog_->tracks.empty()) return;  // A card that is not there empties nothing.
        for (std::size_t i = 0; i < catalog_->tracks.size(); ++i) tracks_.emplace(catalog_->tracks[i].uri, i);
        bool changed = false;
        for (auto& item : queue_) {
            auto fresh = song(item.uri, item.id);
            changed = changed || !(fresh == item);
            item = std::move(fresh);
        }
        if (catalog_->complete && !catalog_->limited) {
            std::vector<int> gone;
            for (const auto& item : queue_) if (item.id != current_ && !tracks_.count(item.uri)) gone.push_back(item.id);
            if (!gone.empty()) {
                const std::set<int> out(gone.begin(), gone.end());
                const auto lost = [&](int id) { return out.count(id) != 0; };
                queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const Song& s) { return lost(s.id); }), queue_.end());
                order_.erase(std::remove_if(order_.begin(), order_.end(), lost), order_.end());
                changed = true;
            }
        }
        if (changed) touch();
    }

    void apply(const Command& c) {
        if (c.operation == Operation::Save) { save(); return; }
        if (c.operation == Operation::Details) {
            Tags tags;
            details_ = {c.uri, {}};
            if (readTags(path(c.uri), tags)) details_.comments = std::move(tags.comments);
            return;
        }
        if (c.operation == Operation::Output) {
            headphones_ = c.value;
            loudness();
            return;
        }
        message_.clear();
        failures_ = 0;
        switch (c.operation) {
        case Operation::Toggle: toggle(); break;
        case Operation::Stop: halt(); break;
        case Operation::Pause: if (state_ == State::Playing) toggle(); break;
        case Operation::Hush: engine_.hush(); break;
        case Operation::Next: if (state_ != State::Stopped) step(1, true); break;
        case Operation::Previous: if (state_ != State::Stopped) step(-1, true); break;
        case Operation::PreviousOrRestart:
            // Within the first three seconds go back a song, later start this one again.
            if (state_ == State::Stopped) break;
            if (position() < 3000) step(-1, true);
            else start(current_);
            break;
        case Operation::Seek: seek(static_cast<unsigned>(std::max(0, c.value)) * 1000); break;
        case Operation::Shuffle: shuffle_ = !shuffle_; arrange(current_); break;
        case Operation::Repeat:  // Off, the queue, the song, and off again.
            if (repeat_ && !one_) one_ = true;
            else { repeat_ = !repeat_; one_ = false; }
            break;
        // From the keys, which may come faster than the screen is drawn.
        case Operation::VolumeStep: volume() = std::clamp(volume() + c.value, quietest, 0); loudness(); break;
        case Operation::ReplayGain: gainName_ = c.name; break;
        case Operation::PlayId: single_ = false; choose(c.value); break;
        case Operation::PlayUri: {
            const auto at = std::find_if(queue_.begin(), queue_.end(), [&](const Song& s) { return s.uri == c.uri; });
            int id = at == queue_.end() ? -1 : at->id;
            if (id < 0) { add({c.uri}, queue_.size()); id = queue_.empty() ? -1 : queue_.back().id; }
            choose(id);
            single_ = true;
            break;
        }
        case Operation::PlayAlbum: replaceQueue(c); break;
        case Operation::Append: add(c.uris, queue_.size()); break;
        case Operation::PlayNext:
            if (shuffle_) message_ = "次の曲を指定するにはシャッフルを解除してください";
            else add(c.uris, current_ < 0 ? 0 : index(current_) + 1);
            break;
        case Operation::Clear: if (c.version == version_) { halt(); queue_.clear(); order_.clear(); current_ = -1; touch(); } break;
        case Operation::Remove: remove(c.value); break;
        case Operation::Move: {
            const auto from = index(c.value), to = from + static_cast<std::size_t>(c.delta);
            if (from >= queue_.size() || to >= queue_.size()) break;
            shift(queue_, from, to);
            if (!shuffle_) arrange(current_);
            touch();
            break;
        }
        default: playlist(c);
        }
        dirty_ = true;
        follow();
    }

    // Looks at what is heard. True when something on the screen may have changed.
    void tick() {
        if (std::chrono::steady_clock::now() >= lookAt_) {
            lookAt_ = std::chrono::steady_clock::now() + 500ms;
            if (const auto dac = Output::dac(); dac.card != dac_.card || dac.name != dac_.name || dac.id != dac_.id) route(dac);
        }
        if (loaded_) {
            auto fresh = engine_.state();
            // While a song is opened again for a jump, what is known about it stays on the screen.
            if (!fresh.tags.rate && tagged_ == current_) fresh.tags = std::move(heard_.tags);
            heard_ = std::move(fresh);
            const auto at = tokens_.find(heard_.token);
            if (at != tokens_.end() && at->second != current_ && find(at->second)) {
                current_ = at->second;
                single_ = false;
                dirty_ = true;
            }
            if (heard_.token && heard_.tags.rate) {
                tagged_ = current_;
                if (!heard_.failed) failures_ = 0;
            }
            if (heard_.token == nextToken_ && nextToken_) nextToken_ = nextId_ = 0;
            if (heard_.noOutput && state_ == State::Playing) message_ = noOutput;
            else if (message_ == noOutput) message_.clear();
            if (heard_.failed && heard_.failed != reported_) {
                reported_ = heard_.failed;
                message_ = "再生できない曲を飛ばしました";
                const auto bad = tokens_.find(heard_.failed);
                if (heard_.finished) {
                    if (bad != tokens_.end() && find(bad->second)) current_ = bad->second;
                    ++failures_;
                }
            }
            if (heard_.finished && state_ == State::Playing) {
                if (failures_ && failures_ >= std::min(20, static_cast<int>(queue_.size()))) {
                    message_ = "曲を再生できません。ライブラリを更新してください";
                    halt();
                } else step(1, false);
            }
            follow();
        }
        // Not at every turn, for it is written to the card.
        if (std::chrono::steady_clock::now() - saved_ > (dirty_ ? 3s : state_ == State::Playing ? 60s : 24h)) save();
    }

private:
    enum class State { Stopped, Playing, Paused };
    static constexpr const char* noOutput = "音声出力を開けません";

    // A USB DAC has come or gone. The song goes on there, but it never goes on by itself in a loudspeaker.
    void route(const Output::Dac& dac) {
        const unsigned at = position();
        if (dac.card < 0 && state_ == State::Playing) {
            state_ = State::Paused;
            message_ = "USB DACが外れたため一時停止しました";
        } else if (dac.card >= 0) message_.clear();
        dac_ = dac;
        tellDac();
        engine_.route(dac_.card >= 0, volume());
        if (!loaded_) return;
        const bool paused = state_ == State::Paused;
        start(current_, at);
        if (paused) { engine_.pause(true); state_ = State::Paused; }
    }
    void tellDac() {
        if (dac_.card < 0) std::printf("USB DAC: gone\n");
        else std::printf("USB DAC: connected, %s, %d dB\n", dac_.id.c_str(), volume());
    }
    std::string path(const std::string& uri) const { return music_ + "/" + uri; }
    const Track* known(const std::string& uri) const {
        const auto at = tracks_.find(uri);
        return at == tracks_.end() ? nullptr : &catalog_->tracks[at->second];
    }
    double albumGain(const std::string& uri) const { const auto* track = known(uri); return track ? track->albumGain : NAN; }
    Song song(const std::string& uri, int id) const {
        if (const auto* track = known(uri)) return {id, track->title, track->artist, track->album, uri};
        return {id, uri.substr(uri.find_last_of('/') + 1), "", "", uri};
    }
    std::size_t index(int id) const {
        return static_cast<std::size_t>(std::find_if(queue_.begin(), queue_.end(), [&](const Song& s) { return s.id == id; }) - queue_.begin());
    }
    const Song* find(int id) const {
        const auto at = index(id);
        return at < queue_.size() ? &queue_[at] : nullptr;
    }
    unsigned position() { return loaded_ ? engine_.state().ms : resumeAt_; }
    void touch() { ++version_; dirty_ = true; }
    template <class T> static void shift(std::vector<T>& list, std::size_t from, std::size_t to) {
        const auto first = list.begin();
        if (from < to) std::rotate(first + from, first + from + 1, first + to + 1);
        else std::rotate(first + to, first + from, first + from + 1);
    }

    // The order of playing. With shuffle the given song is the first and the others come at random.
    void arrange(int first) {
        order_.clear();
        for (const auto& item : queue_) order_.push_back(item.id);
        if (!shuffle_) return;
        std::shuffle(order_.begin(), order_.end(), random_);
        const auto at = std::find(order_.begin(), order_.end(), first);
        if (at != order_.end()) std::iter_swap(order_.begin(), at);
    }
    // The song that comes after the current one by itself, or -1.
    int upcoming(int way) const {
        const auto at = std::find(order_.begin(), order_.end(), current_);
        if (at == order_.end()) return order_.empty() ? -1 : order_.front();
        const auto place = at - order_.begin() + way;
        if (place >= 0 && place < static_cast<long>(order_.size())) return order_[place];
        return -1;
    }
    void start(int id, unsigned ms = 0) {
        const auto* item = find(id);
        if (!item) { halt(); return; }
        current_ = id;
        tokens_.clear();
        nextToken_ = nextId_ = 0;
        tokens_[++token_] = id;
        engine_.gain(mode());
        engine_.play(token_, path(item->uri), ms, albumGain(item->uri));
        if (tagged_ != id) heard_.tags = {};
        heard_.ms = ms;
        heard_.finished = false;
        loaded_ = true;
        state_ = State::Playing;
    }
    void halt() {
        engine_.stop();
        loaded_ = false;
        resumeAt_ = 0;
        heard_.ms = 0;
        state_ = State::Stopped;
    }
    // A song that the user has chosen. In a shuffled order it takes the next place, so that the songs
    // before it do not come again.
    void choose(int id) {
        if (!find(id)) return;
        if (shuffle_) {
            if (state_ == State::Stopped) arrange(id);
            else if (id != current_) {
                order_.erase(std::remove(order_.begin(), order_.end(), id), order_.end());
                const auto at = std::find(order_.begin(), order_.end(), current_);
                order_.insert(at == order_.end() ? at : at + 1, id);
            }
        }
        start(id);
    }
    void step(int way, bool asked) {
        const bool wasPaused = state_ == State::Paused;
        if (!asked && repeat_ && one_) { start(current_); return; }
        int to = upcoming(way);
        if (to < 0 && way < 0) to = repeat_ && !order_.empty() ? order_.back() : current_;
        if (to < 0) {
            if (!repeat_ || order_.empty()) {
                // The end: the next start begins with the first song again.
                halt();
                if (shuffle_) arrange(-1);
                current_ = -1;
                single_ = false;
                return;
            }
            if (shuffle_) arrange(-1);
            to = order_.front();
        }
        single_ = false;
        start(to);
        if (wasPaused && asked) { engine_.pause(true); state_ = State::Paused; }
    }
    void toggle() {
        if (state_ == State::Playing) {
            engine_.pause(true);
            state_ = State::Paused;
        } else if (state_ == State::Paused && loaded_) {
            engine_.pause(false);
            state_ = State::Playing;
        } else if (state_ == State::Paused && find(current_)) start(current_, resumeAt_);
        else if (find(current_)) start(current_);
        else if (!order_.empty()) start(order_.front());
    }
    void seek(unsigned ms) {
        if (!find(current_)) return;
        if (!loaded_) { resumeAt_ = ms; return; }
        const bool paused = state_ == State::Paused;
        start(current_, ms);
        if (paused) { engine_.pause(true); state_ = State::Paused; }
    }
    GainMode mode() const {
        // "auto" is by album, or by song while the order is a random one.
        return gainName_ == "track" || (gainName_ == "auto" && shuffle_) ? GainMode::Track :
               gainName_ == "album" || gainName_ == "auto" ? GainMode::Album : GainMode::Off;
    }
    // Tells the engine what comes next, so that there is no gap.
    void follow() {
        engine_.gain(mode());
        if (!loaded_) return;
        const int id = repeat_ && one_ ? current_ : upcoming(1) >= 0 ? upcoming(1) :
                       repeat_ && !shuffle_ && !order_.empty() ? order_.front() : 0;
        const auto* item = id ? find(id) : nullptr;
        if (!item) {
            if (nextToken_) engine_.follow(0, {}, NAN);
            nextToken_ = nextId_ = 0;
            return;
        }
        if (nextToken_ && nextId_ == id) return;
        // At its end the engine has failed or stopped already; step() goes on from there.
        if (heard_.finished) return;
        nextToken_ = ++token_;
        nextId_ = id;
        tokens_[nextToken_] = id;
        engine_.follow(nextToken_, path(item->uri), albumGain(item->uri));
    }
    void add(const std::vector<std::string>& uris, std::size_t at) {
        if (queue_.size() + uris.size() > longestQueue) { message_ = "キューがいっぱいです"; return; }
        std::vector<Song> fresh;
        for (const auto& uri : uris) fresh.push_back(song(uri, ++lastId_));
        at = std::min(at, queue_.size());
        queue_.insert(queue_.begin() + static_cast<long>(at), fresh.begin(), fresh.end());
        if (!shuffle_) arrange(current_);
        else for (const auto& item : fresh) {
            // Somewhere among the songs that are still to come.
            const auto now = std::find(order_.begin(), order_.end(), current_);
            const auto from = now == order_.end() ? 0 : now - order_.begin() + 1;
            const auto place = std::uniform_int_distribution<long>(from, static_cast<long>(order_.size()))(random_);
            order_.insert(order_.begin() + place, item.id);
        }
        touch();
    }
    // Makes the album the whole queue and starts at the chosen song, so that playback runs to the end.
    void replaceQueue(const Command& c) {
        if (c.value < 0 || c.value >= static_cast<int>(c.uris.size()) || c.uris.size() > longestQueue) return;
        const bool same = std::equal(queue_.begin(), queue_.end(), c.uris.begin(), c.uris.end(),
                                     [](const Song& s, const std::string& uri) { return s.uri == uri; });
        if (!same) {
            queue_.clear();
            for (const auto& uri : c.uris) queue_.push_back(song(uri, ++lastId_));
            touch();
        }
        shuffle_ = shuffle_ || c.shuffle;
        const int id = queue_[static_cast<std::size_t>(c.value)].id;
        arrange(id);
        single_ = false;
        start(id);
    }
    void remove(int id) {
        const auto at = index(id);
        if (at >= queue_.size()) return;
        const bool current = id == current_, paused = state_ == State::Paused;
        const int after = current ? upcoming(1) : -1;
        queue_.erase(queue_.begin() + static_cast<long>(at));
        order_.erase(std::remove(order_.begin(), order_.end(), id), order_.end());
        touch();
        if (!current) return;
        if (state_ == State::Stopped || after < 0) { halt(); current_ = -1; return; }
        start(after);
        if (paused) { engine_.pause(true); state_ = State::Paused; }
    }

    // Playlists are .m3u files with one path of the music folder in each row.
    std::string listFile(const std::string& name) const { return lists_ + "/" + name + ".m3u"; }
    std::vector<std::string> readList(const std::string& name) const {
        std::vector<std::string> uris;
        std::ifstream file(listFile(name));
        for (std::string row; std::getline(file, row) && uris.size() < longestQueue;) {
            if (!row.empty() && row.back() == '\r') row.pop_back();
            if (!row.empty() && row[0] != '#') uris.push_back(row);
        }
        return uris;
    }
    bool writeList(const std::string& name, const std::vector<std::string>& uris) {
        std::string text;
        for (const auto& uri : uris) text += uri + "\n";
        if (replaceFile(listFile(name), text)) return true;
        message_ = "プレイリストを保存できません";
        return false;
    }
    void readLists() {
        names_.clear();
        std::error_code error;
        for (std::filesystem::directory_iterator it(lists_, error), end; !error && it != end; it.increment(error))
            if (it->path().extension() == ".m3u" && validPlaylistName(it->path().stem().string()))
                names_.push_back(it->path().stem().string());
        std::sort(names_.begin(), names_.end());
        if (!std::binary_search(names_.begin(), names_.end(), open_)) open_.clear();
        openSongs_ = open_.empty() ? std::vector<std::string>() : readList(open_);
    }
    void playlist(const Command& c) {
        const bool exists = std::binary_search(names_.begin(), names_.end(), c.name);
        const auto taken = [&](const std::string& name) {
            if (!validPlaylistName(name)) message_ = "名前を確認してください";
            else if (std::binary_search(names_.begin(), names_.end(), name)) message_ = "同名のプレイリストがあります";
            return !message_.empty();
        };
        std::error_code error;
        switch (c.operation) {
        case Operation::OpenPlaylist: open_ = c.name; break;
        case Operation::NewPlaylist: if (!taken(c.name)) writeList(c.name, {}); break;
        case Operation::SaveQueue: {
            if (taken(c.name)) break;
            std::vector<std::string> uris;
            for (const auto& item : queue_) uris.push_back(item.uri);
            writeList(c.name, uris);
            break;
        }
        case Operation::RenamePlaylist:
            if (!exists || taken(c.newName)) break;
            std::filesystem::rename(listFile(c.name), listFile(c.newName), error);
            if (error) message_ = "プレイリストを保存できません";
            else if (open_ == c.name) open_ = c.newName;
            break;
        case Operation::DeletePlaylist: if (exists) std::filesystem::remove(listFile(c.name), error); break;
        case Operation::AddToPlaylist:
            if (exists) {
                auto uris = readList(c.name);
                uris.insert(uris.end(), c.uris.begin(), c.uris.end());
                writeList(c.name, uris);
            }
            break;
        case Operation::RemoveFromPlaylist: case Operation::MovePlaylistSong: case Operation::PlayPlaylist: {
            auto uris = exists ? readList(c.name) : std::vector<std::string>();
            const auto at = static_cast<std::size_t>(c.value), to = at + static_cast<std::size_t>(c.delta);
            if (at >= uris.size() || uris[at] != c.uri) {
                message_ = "プレイリストが更新されました。もう一度選択してください";
                break;
            }
            if (c.operation == Operation::RemoveFromPlaylist) {
                uris.erase(uris.begin() + c.value);
                writeList(c.name, uris);
            } else if (c.operation == Operation::MovePlaylistSong) {
                if (to < uris.size()) { shift(uris, at, to); writeList(c.name, uris); }
            } else {
                // All its songs join the queue, except those whose files are gone.
                std::vector<std::string> there;
                std::size_t play = 0;
                for (std::size_t i = 0; i < uris.size(); ++i) {
                    if (i == at) play = there.size();
                    if (i == at || known(uris[i]) || std::filesystem::exists(path(uris[i]), error)) there.push_back(uris[i]);
                }
                const auto before = queue_.size();
                add(there, before);
                if (queue_.size() > before + play) { single_ = false; choose(queue_[before + play].id); }
            }
            break;
        }
        default: return;
        }
        readLists();
    }

    // What is to be there at the next start, as rows of a name and a value.
    void save() {
        if (!dirty_ && !loaded_) return;
        std::ostringstream text;
        text << "shuffle " << shuffle_ << "\nrepeat " << repeat_ << "\none " << one_ << "\nvolume " << volumes_[0] << "\nheadphones " << volumes_[1]
             << "\ngain " << gainName_ << "\nsingle " << single_ << "\n";
        for (const auto& [id, level] : dacs_) text << "usbdac " << id << " " << level << "\n";
        const auto at = index(current_);
        if (at < queue_.size()) text << "current " << at << "\nms " << position() << "\n";
        for (const auto& item : queue_) if (item.uri.find('\n') == item.uri.npos) text << "song " << item.uri << "\n";
        replaceFile(stateFile_, text.str(), false);
        dirty_ = false;
        saved_ = std::chrono::steady_clock::now();
    }
    void load() {
        std::ifstream file(stateFile_);
        std::size_t current = longestQueue;
        for (std::string row; std::getline(file, row);) {
            const auto gap = row.find(' ');
            if (gap == row.npos) continue;
            const auto name = row.substr(0, gap), value = row.substr(gap + 1);
            const int number = std::atoi(value.c_str());
            if (name == "shuffle") shuffle_ = number;
            else if (name == "repeat") repeat_ = number;
            else if (name == "one") one_ = number;
            else if (name == "volume") volumes_[0] = volumes_[1] = std::clamp(number, quietest, 0);
            else if (name == "headphones") volumes_[1] = std::clamp(number, quietest, 0);
            else if (name == "usbdac") {  // "dac" was one volume for all of them.
                std::istringstream part(value);
                std::string id;
                if (int level = 0; part >> id >> level) dacs_[id] = std::clamp(level, quietest, 0);
            }
            else if (name == "gain" && (value == "track" || value == "album" || value == "auto")) gainName_ = value;
            else if (name == "single") single_ = number;
            else if (name == "current") current = static_cast<std::size_t>(std::max(0, number));
            else if (name == "ms") resumeAt_ = static_cast<unsigned>(std::max(0, number));
            else if (name == "song" && queue_.size() < longestQueue) queue_.push_back(song(value, ++lastId_));
        }
        if (current < queue_.size()) {
            current_ = queue_[current].id;
            state_ = State::Paused;
        }
        arrange(current_);
        loudness();
    }
    int& volume() { return dac_.card >= 0 ? dacs_.try_emplace(dac_.id, firstVolume).first->second : volumes_[headphones_]; }
    void loudness() {
        engine_.volume(volume());
    }

    std::string music_, stateFile_, lists_;
    Engine engine_;
    Engine::State heard_;
    std::shared_ptr<const Catalog> catalog_;
    std::unordered_map<std::string, std::size_t> tracks_;
    std::vector<Song> queue_;
    std::vector<int> order_;
    std::map<int, int> tokens_;  // Which song of the queue the engine means.
    std::vector<std::string> names_, openSongs_;
    std::string open_, message_, gainName_ = "off";
    SongDetails details_;
    std::mt19937 random_{std::random_device{}()};
    State state_ = State::Stopped;
    int current_ = -1, lastId_ = 0, token_ = 0, nextToken_ = 0, nextId_ = 0, tagged_ = -1, reported_ = 0, failures_ = 0;
    std::array<int, 2> volumes_{-20, firstVolume};  // Of the speaker and the headphones.
    std::map<std::string, int> dacs_;               // Of each model of USB DAC that was ever connected.
    Output::Dac dac_;
    std::chrono::steady_clock::time_point lookAt_{};
    unsigned version_ = 1, resumeAt_ = 0;
    bool shuffle_ = false, repeat_ = false, one_ = false, single_ = false, headphones_ = false;
    bool loaded_ = false;  // The engine has the current song.
    bool dirty_ = false;
    std::chrono::steady_clock::time_point saved_{};
};

// All but the lists.
bool same(const Playback& a, const Playback& b) {
    return a.playing == b.playing && a.paused == b.paused && a.shuffle == b.shuffle && a.repeat == b.repeat &&
           a.repeatOne == b.repeatOne && a.single == b.single && a.song == b.song && a.elapsed == b.elapsed &&
           a.duration == b.duration && a.codec == b.codec && a.bits == b.bits && a.rate == b.rate &&
           a.outputRate == b.outputRate && a.outputBits == b.outputBits && a.exact == b.exact && a.volume == b.volume && a.dac == b.dac && a.notice == b.notice && a.replayGain == b.replayGain &&
           a.queueVersion == b.queueVersion;
}
}

Player::Player(std::string music, std::string data)
    : music_(std::move(music)), data_(std::move(data)), thread_(&Player::run, this) {}
Player::~Player() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    thread_.join();
}
void Player::send(Command command) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_.size() < 32) pending_.push_back(std::move(command));
    }
    wake_.notify_one();
}
void Player::library(std::shared_ptr<const Catalog> catalog) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        catalog_ = std::move(catalog);
        freshCatalog_ = true;
    }
    wake_.notify_one();
}
bool Player::read(unsigned& revision, Playback& playback) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    playback = snapshot_;
    return true;
}
void Player::run() {
    Deck deck(music_, data_);
    Playback last;
    bool first = true;
    for (;;) {
        std::deque<Command> commands;
        std::shared_ptr<const Catalog> catalog;
        bool fresh = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (!first) wake_.wait_for(lock, 100ms, [this] { return stopping_ || freshCatalog_ || !pending_.empty(); });
            if (stopping_) return;
            commands.swap(pending_);
            std::swap(fresh, freshCatalog_);
            if (fresh) catalog = catalog_;
        }
        if (fresh) deck.library(std::move(catalog));
        for (const auto& command : commands) deck.apply(command);
        deck.tick();
        const bool lists = first || fresh || !commands.empty();
        first = false;
        auto now = deck.view(lists);
        if (!lists) {
            now.queue.swap(last.queue);
            now.playlists.swap(last.playlists);
            now.playlistSongs.swap(last.playlistSongs);
        }
        const bool changed = lists || !same(now, last);
        last = std::move(now);
        if (!changed) continue;
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_ = last;
        ++revision_;
    }
}
