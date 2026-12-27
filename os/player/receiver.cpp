#include "receiver.hpp"
#include "output.hpp"
#include "resampler.hpp"

#include <dbus/dbus.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
extern char** environ;

namespace {
constexpr const char* bluez = "org.bluez";
constexpr const char* bluealsa = "org.bluealsa";
constexpr const char* agentPath = "/mx5k/agent";

struct MessageEnd { void operator()(DBusMessage* m) const { dbus_message_unref(m); } };
using Message = std::unique_ptr<DBusMessage, MessageEnd>;

struct Value { std::string text; long long number = 0; };
using Values = std::map<std::string, Value>;
using Objects = std::map<std::string, std::map<std::string, Values>>;  // Path, interface, name.

std::string word(const Values& values, const std::string& name) {
    const auto at = values.find(name);
    return at == values.end() ? "" : at->second.text;
}
long long number(const Values& values, const std::string& name) {
    const auto at = values.find(name);
    return at == values.end() ? 0 : at->second.number;
}
// One value of a dictionary. What is a dictionary itself goes on with a dot.
void readValue(DBusMessageIter* it, const std::string& name, Values& into);
void readDictionary(DBusMessageIter* it, const std::string& before, Values& into) {
    DBusMessageIter entries;
    dbus_message_iter_recurse(it, &entries);
    for (; dbus_message_iter_get_arg_type(&entries) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&entries)) {
        DBusMessageIter entry;
        dbus_message_iter_recurse(&entries, &entry);
        if (dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_STRING) return;
        const char* key = nullptr;
        dbus_message_iter_get_basic(&entry, &key);
        dbus_message_iter_next(&entry);
        readValue(&entry, before + key, into);
    }
}
void readValue(DBusMessageIter* it, const std::string& name, Values& into) {
    const int type = dbus_message_iter_get_arg_type(it);
    if (type == DBUS_TYPE_VARIANT) {
        DBusMessageIter inner;
        dbus_message_iter_recurse(it, &inner);
        readValue(&inner, name, into);
        return;
    }
    if (type == DBUS_TYPE_ARRAY && dbus_message_iter_get_element_type(it) == DBUS_TYPE_DICT_ENTRY) {
        readDictionary(it, name + ".", into);
        return;
    }
    if (!dbus_type_is_basic(type) || type == DBUS_TYPE_UNIX_FD) return;
    DBusBasicValue value{};
    dbus_message_iter_get_basic(it, &value);
    Value out;
    switch (type) {
    case DBUS_TYPE_STRING: case DBUS_TYPE_OBJECT_PATH: case DBUS_TYPE_SIGNATURE: out.text = value.str; break;
    case DBUS_TYPE_BOOLEAN: out.number = value.bool_val != 0; break;
    case DBUS_TYPE_BYTE: out.number = value.byt; break;
    case DBUS_TYPE_INT16: out.number = value.i16; break;
    case DBUS_TYPE_UINT16: out.number = value.u16; break;
    case DBUS_TYPE_INT32: out.number = value.i32; break;
    case DBUS_TYPE_UINT32: out.number = value.u32; break;
    case DBUS_TYPE_INT64: case DBUS_TYPE_UINT64: out.number = value.i64; break;
    default: return;
    }
    into[name] = std::move(out);
}
// The services of Bluetooth that belong to playing sound. Nothing else is let in.
bool soundService(const std::string& uuid) {
    for (const char* id : {"0000110a", "0000110b", "0000110c", "0000110d", "0000110e", "0000110f"}) if (uuid.rfind(id, 0) == 0) return true;
    return false;
}
}

class Receiver::Link {
public:
    explicit Link(Receiver& owner) : owner_(owner) {}
    ~Link() {
        if (!bus_) return;
        refuse();
        if (!adapter_.empty()) set(bluez, adapter_, "org.bluez.Adapter1", "Powered", DBUS_TYPE_BOOLEAN, 0, true);
        dbus_connection_close(bus_);
        dbus_connection_unref(bus_);
    }
    bool open() {
        DBusError error;
        dbus_error_init(&error);
        for (int i = 0; i < 50 && !bus_ && owner_.wanted(); ++i) {
            bus_ = dbus_bus_get_private(DBUS_BUS_SYSTEM, &error);
            dbus_error_free(&error);
            if (!bus_) std::this_thread::sleep_for(100ms);
        }
        if (!bus_) return false;
        dbus_connection_set_exit_on_disconnect(bus_, FALSE);
        static const DBusObjectPathVTable table = [] {
            DBusObjectPathVTable t{};
            t.message_function = [](DBusConnection*, DBusMessage* m, void* self) { return static_cast<Link*>(self)->asked(m); };
            return t;
        }();
        dbus_connection_register_object_path(bus_, agentPath, &table, this);
        dbus_connection_add_filter(bus_, [](DBusConnection*, DBusMessage* m, void* self) {
            if (dbus_message_get_type(m) == DBUS_MESSAGE_TYPE_SIGNAL) static_cast<Link*>(self)->stale_ = true;
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }, this, nullptr);
        for (const char* sender : {bluez, bluealsa})
            dbus_bus_add_match(bus_, (std::string("type='signal',sender='") + sender + "'").c_str(), nullptr);
        dbus_connection_flush(bus_);
        // The chip needs some seconds for its firmware.
        for (int i = 0; i < 150 && owner_.wanted(); ++i) {
            const auto all = objects(bluez, "/");
            for (const auto& [path, interfaces] : all) if (interfaces.count("org.bluez.Adapter1")) { adapter_ = path; break; }
            if (!adapter_.empty()) break;
            std::this_thread::sleep_for(100ms);
        }
        if (adapter_.empty()) return false;
        const auto agent = [&](const char* method, const char* ability) {
            Message m(dbus_message_new_method_call(bluez, "/org/bluez", "org.bluez.AgentManager1", method));
            const char* path = agentPath;
            dbus_message_append_args(m.get(), DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID);
            if (ability) dbus_message_append_args(m.get(), DBUS_TYPE_STRING, &ability, DBUS_TYPE_INVALID);
            return call(m) != nullptr;
        };
        const std::string kind = "org.bluez.Adapter1";
        return agent("RegisterAgent", "DisplayYesNo") && agent("RequestDefaultAgent", nullptr) &&
               set(bluez, adapter_, kind, "Alias", DBUS_TYPE_STRING, 0, true, "MX5K") &&
               set(bluez, adapter_, kind, "Powered", DBUS_TYPE_BOOLEAN, 1, true) &&
               set(bluez, adapter_, kind, "DiscoverableTimeout", DBUS_TYPE_UINT32, 0, true) &&
               set(bluez, adapter_, kind, "PairableTimeout", DBUS_TYPE_UINT32, 0, true);
    }
    // One turn. False when the services are gone.
    bool turn(ReceiverState& state) {
        if (!dbus_connection_read_write(bus_, 100)) return false;
        while (dbus_connection_dispatch(bus_) == DBUS_DISPATCH_DATA_REMAINS) {}
        if (stale_ || Clock::now() >= nextLook_) look(state);
        return dbus_connection_get_is_connected(bus_);
    }
    void order(Order what, const ReceiverState& state) {
        if (what == Order::Allow) allow();
        else if (what == Order::Refuse) refuse();
        else if (!player_.empty()) {
            const char* method = what == Order::Next ? "Next" : what == Order::Previous ? "Previous" :
                                 what == Order::Pause || state.playing ? "Pause" : "Play";
            Message m(dbus_message_new_method_call(bluez, player_.c_str(), "org.bluez.MediaPlayer1", method));
            dbus_message_set_no_reply(m.get(), TRUE);
            dbus_connection_send(bus_, m.get(), nullptr);
        }
        stale_ = true;
    }

private:
    Message call(const Message& m, int ms = 4000) {
        DBusError error;
        dbus_error_init(&error);
        Message answer(dbus_connection_send_with_reply_and_block(bus_, m.get(), ms, &error));
        if (!answer) std::printf("Bluetooth: %s: %s\n", dbus_message_get_member(m.get()), error.message ? error.message : "no answer");
        dbus_error_free(&error);
        return answer;
    }
    bool set(const char* service, const std::string& path, const std::string& interface, const char* name, int type, long long value, bool waits,
             const char* text = nullptr) {
        Message m(dbus_message_new_method_call(service, path.c_str(), "org.freedesktop.DBus.Properties", "Set"));
        const char* of = interface.c_str();
        dbus_message_append_args(m.get(), DBUS_TYPE_STRING, &of, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
        const char signature[] = {static_cast<char>(type), 0};
        DBusMessageIter all, variant;
        dbus_message_iter_init_append(m.get(), &all);
        dbus_message_iter_open_container(&all, DBUS_TYPE_VARIANT, signature, &variant);
        DBusBasicValue basic{};
        if (type == DBUS_TYPE_STRING) basic.str = const_cast<char*>(text);
        else if (type == DBUS_TYPE_BOOLEAN) basic.bool_val = value != 0;
        else basic.u32 = static_cast<dbus_uint32_t>(value);
        dbus_message_iter_append_basic(&variant, type, &basic);
        dbus_message_iter_close_container(&all, &variant);
        if (waits) return call(m) != nullptr;
        dbus_message_set_no_reply(m.get(), TRUE);
        return dbus_connection_send(bus_, m.get(), nullptr);
    }
    Objects objects(const char* service, const char* path) {
        Objects found;
        Message m(dbus_message_new_method_call(service, path, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects"));
        dbus_message_set_auto_start(m.get(), FALSE);
        DBusError error;
        dbus_error_init(&error);
        // Its service may not be there yet, which is no matter for the log.
        const Message answer(dbus_connection_send_with_reply_and_block(bus_, m.get(), 4000, &error));
        dbus_error_free(&error);
        DBusMessageIter top, paths;
        if (!answer || !dbus_message_iter_init(answer.get(), &top) || dbus_message_iter_get_arg_type(&top) != DBUS_TYPE_ARRAY) return found;
        dbus_message_iter_recurse(&top, &paths);
        for (; dbus_message_iter_get_arg_type(&paths) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&paths)) {
            DBusMessageIter entry, interfaces;
            const char* name = nullptr;
            dbus_message_iter_recurse(&paths, &entry);
            dbus_message_iter_get_basic(&entry, &name);
            auto& object = found[name];
            dbus_message_iter_next(&entry);
            dbus_message_iter_recurse(&entry, &interfaces);
            for (; dbus_message_iter_get_arg_type(&interfaces) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&interfaces)) {
                DBusMessageIter one;
                dbus_message_iter_recurse(&interfaces, &one);
                dbus_message_iter_get_basic(&one, &name);
                auto& values = object[name];
                dbus_message_iter_next(&one);
                readDictionary(&one, "", values);
            }
        }
        return found;
    }

    void answer(DBusMessage* to, const char* error = nullptr) {
        Message m(error ? dbus_message_new_error(to, error, "") : dbus_message_new_method_return(to));
        dbus_connection_send(bus_, m.get(), nullptr);
        dbus_connection_flush(bus_);
    }
    void refuse() {
        if (question_) answer(std::exchange(question_, nullptr).get(), "org.bluez.Error.Rejected");
    }
    void allow() {
        if (!question_) return;
        allowed_.insert(asks_);
        answer(std::exchange(question_, nullptr).get());
    }
    // BlueZ wants to know something.
    DBusHandlerResult asked(DBusMessage* m) {
        if (dbus_message_get_type(m) != DBUS_MESSAGE_TYPE_METHOD_CALL || !dbus_message_has_interface(m, "org.bluez.Agent1"))
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        stale_ = true;
        const std::string method = dbus_message_get_member(m);
        if (method == "Release" || method == "Cancel") {
            question_.reset();
            answer(m);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        const char *device = "", *service = "";
        dbus_uint32_t code = 0;
        const bool number = method == "RequestConfirmation";
        const bool good = number ? dbus_message_get_args(m, nullptr, DBUS_TYPE_OBJECT_PATH, &device, DBUS_TYPE_UINT32, &code, DBUS_TYPE_INVALID) :
            method == "AuthorizeService" ? dbus_message_get_args(m, nullptr, DBUS_TYPE_OBJECT_PATH, &device, DBUS_TYPE_STRING, &service, DBUS_TYPE_INVALID) :
            method == "RequestAuthorization" && dbus_message_get_args(m, nullptr, DBUS_TYPE_OBJECT_PATH, &device, DBUS_TYPE_INVALID);
        if (!good || (*service && !soundService(service)) || std::string(device).rfind(adapter_ + "/", 0) != 0) {
            answer(m, "org.bluez.Error.Rejected");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (*service && allowed_.count(device)) { answer(m); return DBUS_HANDLER_RESULT_HANDLED; }
        refuse();  // One at a time.
        question_.reset(dbus_message_ref(m));
        asks_ = device;
        char text[16] = "";
        if (number) std::snprintf(text, sizeof text, "%06u", code);
        code_ = text;
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    // Everything as it is now. There are few objects, so asking for all of them is simplest.
    void look(ReceiverState& state) {
        stale_ = false;
        nextLook_ = Clock::now() + 2s;
        const auto all = objects(bluez, "/");
        const auto adapter = all.find(adapter_);
        ReceiverState now;
        now.stage = ReceiverState::Stage::Waiting;
        player_.clear();
        std::string connected, waitsFor;
        const auto pcms = objects(bluealsa, "/org/bluealsa");
        const Values* pcm = nullptr;
        std::string pcmPath;
        for (const auto& [path, interfaces] : pcms) {
            const auto at = interfaces.find("org.bluealsa.PCM1");
            if (at == interfaces.end() || word(at->second, "Mode") != "source" || word(at->second, "Transport") != "A2DP-sink") continue;
            const auto device = word(at->second, "Device");
            if (device.rfind(adapter_ + "/", 0) != 0) continue;
            // The one that is heard stays, whoever comes later.
            if (pcm && path != pcmPath_) continue;
            pcm = &at->second;
            pcmPath = path;
            connected = device;
        }
        for (const auto& [path, interfaces] : all) {
            const auto at = interfaces.find("org.bluez.Device1");
            if (at == interfaces.end() || path.rfind(adapter_ + "/", 0) != 0) continue;
            if (number(at->second, "Paired") && !number(at->second, "Trusted") && allowed_.count(path))
                set(bluez, path, "org.bluez.Device1", "Trusted", DBUS_TYPE_BOOLEAN, 1, false);  // It may come back by itself.
            if (path == connected) now.device = word(at->second, "Alias");
            if (path == asks_) waitsFor = word(at->second, "Alias");
        }
        if (pcm) {
            now.stage = ReceiverState::Stage::Connected;
            now.codec = word(*pcm, "Codec");
            now.rate = static_cast<unsigned>(number(*pcm, pcm->count("Rate") ? "Rate" : "Sampling"));
            for (const auto& [path, interfaces] : all) {
                const auto at = interfaces.find("org.bluez.MediaPlayer1");
                if (at == interfaces.end() || path.rfind(connected + "/", 0) != 0) continue;
                player_ = path;
                now.playing = word(at->second, "Status") == "playing";
                now.title = word(at->second, "Track.Title");
                now.artist = word(at->second, "Track.Artist");
                now.album = word(at->second, "Track.Album");
            }
        }
        if (question_) {
            now.stage = ReceiverState::Stage::Asking;
            now.device = waitsFor;
            now.code = code_;
        }
        if (adapter != all.end() && adapter->second.count("org.bluez.Adapter1")) {
            const auto& values = adapter->second.at("org.bluez.Adapter1");
            const bool open = !pcm;  // While somebody plays, nobody else has to see this device.
            for (const char* name : {"Pairable", "Discoverable"})
                if ((number(values, name) != 0) != open) set(bluez, adapter_, "org.bluez.Adapter1", name, DBUS_TYPE_BOOLEAN, open, false);
        }
        listen(pcm, pcmPath, now);
        state = std::move(now);
    }
    // Takes the sound from BlueALSA and hands it on.
    void listen(const Values* pcm, const std::string& path, const ReceiverState& now) {
        if (!pcm) {
            if (!pcmPath_.empty()) owner_.hand({});
            pcmPath_.clear();
            return;
        }
        const auto format = static_cast<int>(number(*pcm, "Format")), channels = static_cast<int>(number(*pcm, "Channels"));
        // The phone's own volume, in the upper byte for the left side; its highest bit is silence.
        const int volume = static_cast<int>(number(*pcm, "Volume") >> 8);
        const double part = volume & 0x80 ? 0 : volume / 127.0;
        bool streaming = false;
        {
            std::lock_guard<std::mutex> lock(owner_.mutex_);
            owner_.level_ = part * part;
            streaming = owner_.streaming_;
        }
        if (path == pcmPath_ && streaming && format == format_ && now.rate == rate_ && channels == channels_) return;
        if (Clock::now() < nextOpen_ || !now.rate || !channels) return;
        nextOpen_ = Clock::now() + 500ms;
        if (streaming) { owner_.hand({}); stale_ = true; return; }  // It has changed: opened again at the next look.
        // BlueALSA would change 16 bits. Here it is done with more of them.
        if (number(*pcm, "SoftVolume")) set(bluealsa, path, "org.bluealsa.PCM1", "SoftVolume", DBUS_TYPE_BOOLEAN, 0, true);
        Message m(dbus_message_new_method_call(bluealsa, path.c_str(), "org.bluealsa.PCM1", "Open"));
        const auto got = call(m);
        Stream fresh;
        if (!got || !dbus_message_get_args(got.get(), nullptr, DBUS_TYPE_UNIX_FD, &fresh.sound, DBUS_TYPE_UNIX_FD, &fresh.control, DBUS_TYPE_INVALID)) return;
        fresh.rate = static_cast<int>(now.rate);
        fresh.channels = channels;
        fresh.format = format;
        pcmPath_ = path;
        format_ = format;
        rate_ = now.rate;
        channels_ = channels;
        std::printf("Bluetooth: sound as %s, %u Hz, format %04x, %d channels\n", now.codec.c_str(), now.rate, static_cast<unsigned>(format), channels);
        owner_.hand(fresh);
    }

    Receiver& owner_;
    DBusConnection* bus_ = nullptr;
    std::string adapter_, player_, asks_, code_, pcmPath_;
    std::set<std::string> allowed_;  // By the user, since the receiver was opened.
    Message question_;
    int format_ = 0, channels_ = 0;
    unsigned rate_ = 0;
    bool stale_ = true;
    Clock::time_point nextLook_{}, nextOpen_{};
};

Receiver::Receiver() : control_(&Receiver::run, this), player_(&Receiver::play, this) {}
Receiver::~Receiver() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        on_ = false;
        ending_ = true;
    }
    wake_.notify_all();
    control_.join();
    player_.join();
}
void Receiver::start() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (on_) return;
        on_ = true;
        idle_ = muted_ = false;
        orders_.clear();
        state_ = {};
        state_.stage = ReceiverState::Stage::Starting;
        ++revision_;
    }
    wake_.notify_all();
}
void Receiver::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        on_ = false;
        state_ = {};
        ++revision_;
    }
    wake_.notify_all();
}
void Receiver::wait(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    wake_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return idle_ && !streaming_; });
}
void Receiver::order(Order what) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (what == Order::Toggle) muted_ = false;
    if (orders_.size() < 16) orders_.push_back(what);
}
void Receiver::volume(double decibels) {
    std::lock_guard<std::mutex> lock(mutex_);
    volume_ = std::min(0.0, decibels);
}
void Receiver::mute(bool on) {
    std::lock_guard<std::mutex> lock(mutex_);
    muted_ = on;
    if (on && on_ && orders_.size() < 16) orders_.push_back(Order::Pause);
}
bool Receiver::read(unsigned& revision, ReceiverState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    state = state_;
    return true;
}
void Receiver::tell(const ReceiverState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on_) return;
    auto now = state;
    now.sounds = sounds_;
    // After the phone has stopped, what it plays next is wanted again.
    if (state_.playing && !now.playing) muted_ = false;
    if (now == state_) return;
    if (now.stage != state_.stage)
        std::printf("Bluetooth: %s\n", now.stage == ReceiverState::Stage::Waiting ? "waits for a device" : now.stage == ReceiverState::Stage::Asking ?
                    "a device asks" : now.stage == ReceiverState::Stage::Connected ? "connected" : "cannot be used");
    state_ = std::move(now);
    ++revision_;
}
// The services are started and ended by a script. Starting may be broken off.
bool Receiver::script(const char* what, bool canStop) {
    pid_t child = 0;
    char program[] = "/usr/sbin/mx5k-bluetooth";
    char* const arguments[] = {program, const_cast<char*>(what), nullptr};
    if (posix_spawn(&child, program, nullptr, nullptr, arguments, environ) != 0) return false;
    int status = 0;
    while (waitpid(child, &status, WNOHANG) == 0) {
        if (canStop && !wanted()) { kill(child, SIGTERM); canStop = false; }
        std::this_thread::sleep_for(50ms);
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
void Receiver::run() {
    dbus_threads_init_default();
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        idle_ = true;
        wake_.notify_all();
        wake_.wait(lock, [this] { return on_ || ending_; });
        if (ending_) return;
        idle_ = false;
        lock.unlock();
        ReceiverState state;
        state.stage = ReceiverState::Stage::Failed;
        {
            Link link(*this);
            if (script("start", true) && link.open()) {
                state.stage = ReceiverState::Stage::Waiting;
                while (wanted()) {
                    std::deque<Order> orders;
                    {
                        std::lock_guard<std::mutex> guard(mutex_);
                        orders.swap(orders_);
                    }
                    for (const auto what : orders) link.order(what, state);
                    if (!link.turn(state)) { state = {}; state.stage = ReceiverState::Stage::Failed; break; }
                    tell(state);
                }
            }
            hand({});
        }
        script("stop", false);
        if (state.stage == ReceiverState::Stage::Failed) tell(state);
        lock.lock();
        // Failed: until the user closes the page.
        wake_.wait(lock, [this] { return !on_ || ending_; });
    }
}
void Receiver::hand(const Stream& stream) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (stream_.sound >= 0) { ::close(stream_.sound); ::close(stream_.control); }  // Nobody has taken it.
    stream_ = stream;
    ++streamNumber_;
    streaming_ = streaming_ || stream.sound >= 0;
    lock.unlock();
    wake_.notify_all();
}

void Receiver::play() {
    // As the sound of the songs: before everything else.
    sched_param first{};
    first.sched_priority = 20;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &first);
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return ending_ || stream_.sound >= 0; });
        if (stream_.sound < 0) return;
        const auto mine = std::exchange(stream_, {});
        const auto number = streamNumber_;
        lock.unlock();
        sound(mine, number);
        ::close(mine.sound);
        ::close(mine.control);
        lock.lock();
        sounds_ = false;
        streaming_ = stream_.sound >= 0;
        wake_.notify_all();
    }
}
// The chip sets the pace. How much waits here tells whether the phone's clock is the faster one, and the rate
// follows it so slowly and by so little that it is not heard.
void Receiver::sound(Stream stream, unsigned number) {
    constexpr double enoughToStart = 0.28;  // Seconds that wait here and in the chip together: the radio has gaps.
    double target = enoughToStart, mean = 0;  // What is held from then on is what there is after the first seconds.
    int turns = 0;
    fcntl(stream.sound, F_SETFL, O_NONBLOCK);
    Output output;
    auto resampler = std::make_unique<Resampler>();
    const int width = stream.format >> 8 & 0x3f;  // Bytes of one sample; 1 to 4 of them, the lowest first.
    if (width < 2 || width > 4 || stream.channels < 1) return;
    const std::size_t frameBytes = static_cast<std::size_t>(width * stream.channels);
    const int bits = stream.format & 0xff, shift = 32 - std::clamp(bits, 8, 32);
    std::vector<unsigned char> raw;
    std::vector<float> chunk;
    std::vector<std::int32_t> samples;
    double level = 0, smooth = 0, sum = 0, worst = 0;
    int gaps = 0;
    bool waits = true, gone = false;  // Until enough is there.
    auto heard = Clock::now(), report = heard + 60s;
    while (!gone) {
        double volume = 0, wantedLevel = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (number != streamNumber_ || ending_) break;
            volume = volume_;
            wantedLevel = muted_ ? 0 : level_;
        }
        // Everything that has come.
        pollfd ready{stream.sound, POLLIN, 0};
        poll(&ready, 1, output.isOpen() && !waits ? 0 : output.isOpen() ? 5 : 100);
        auto& input = resampler->input();
        for (;;) {
            const auto had = raw.size();
            raw.resize(had + 8192);
            const auto got = ::read(stream.sound, raw.data() + had, 8192);
            raw.resize(had + static_cast<std::size_t>(std::max<ssize_t>(0, got)));
            if (got == 0) gone = true;
            if (got <= 0) break;
        }
        const auto frames = raw.size() / frameBytes;
        for (std::size_t i = 0; i < frames; ++i)
            for (int side = 0; side < 2; ++side) {
                const auto* from = raw.data() + i * frameBytes + static_cast<std::size_t>(std::min(side, stream.channels - 1) * width);
                std::uint32_t value = 0;
                for (int b = 0; b < width; ++b) value |= static_cast<std::uint32_t>(from[b]) << (8 * b);
                input.push_back(static_cast<float>(static_cast<std::int32_t>(value << shift) / 2147483648.0));
            }
        raw.erase(raw.begin(), raw.begin() + static_cast<long>(frames * frameBytes));

        if (!output.isOpen()) {
            // No more than what is needed waits while the chip is not there.
            const double most = stream.rate * enoughToStart;
            if (resampler->fill() > most) resampler->skip(static_cast<std::size_t>(resampler->fill() - most));
            if (resampler->fill() < stream.rate * (enoughToStart - 0.03)) continue;
            if (!output.find() || !output.open(output.rateFor(stream.rate))) { std::this_thread::sleep_for(200ms); continue; }
            heard = Clock::now();
        }
        const int rate = output.rate(), period = output.period();
        const double base = static_cast<double>(stream.rate) / rate, inChip = static_cast<double>(output.delay()) / rate;
        double fill = resampler->fill() / stream.rate + inChip;
        if (waits && fill >= enoughToStart) { waits = false; level = smooth = mean = 0; turns = 0; }
        // The phone was much too fast, as after a gap that it makes up for.
        if (fill > target + 0.35) {
            resampler->skip(static_cast<std::size_t>((fill - target) * stream.rate));
            fill = target;
            level = smooth = mean = 0;
            turns = 0;
            ++gaps;
        }
        const bool enough = resampler->fill() > period * base * 1.01 + 1;
        if (!waits && !enough && inChip * rate > period * 1.25) {
            poll(&ready, 1, 5);  // The chip has some more. The next piece may come in time.
            if (ready.revents & POLLHUP) gone = true;
            continue;
        }
        chunk.assign(static_cast<std::size_t>(period) * 2, 0.0F);
        if (!waits) {
            const double seconds = static_cast<double>(period) / rate;
            // The first moments come in bursts. To hurry back from them would be heard as a wrong pitch.
            const int measured = static_cast<int>(3 / seconds);
            if (turns < measured) {
                mean += fill / measured;
                if (++turns == measured) target = std::clamp(mean, enoughToStart - 0.04, enoughToStart + 0.2);
            }
            const double error = turns < measured ? 0 : fill - target;
            smooth += (error - smooth) * std::min(1.0, seconds / 2);
            sum = std::clamp(sum + smooth * seconds * 0.0001, -0.001, 0.001);
            const double change = std::clamp(smooth * 0.02 + sum, -0.002, 0.002);
            worst = std::max(worst, std::abs(change));
            if (resampler->take(chunk.data(), period, base * (1 + change)) < period) { waits = true; ++gaps; }
            heard = Clock::now();
        }
        // The volume moves within 20 ms, so that it does not click.
        if (!output.volume(volume)) wantedLevel *= std::pow(10, volume / 20);
        const double step = 1.0 / (rate * 0.02);
        samples.resize(chunk.size());
        for (std::size_t i = 0; i < static_cast<std::size_t>(period); ++i) {
            level = level < wantedLevel ? std::min(wantedLevel, level + step) : std::max(wantedLevel, level - step);
            for (std::size_t side = 0; side < 2; ++side)
                samples[i * 2 + side] = static_cast<std::int32_t>(std::clamp(chunk[i * 2 + side] * level, -1.0, 1.0) * 2147483520.0);
        }
        if (output.write(samples.data(), period) < 0) { output.close(); waits = true; }
        const auto now = Clock::now();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            sounds_ = !waits;
        }
        if (now >= report) {
            std::printf("Bluetooth: rate changed by %.0f ppm at most, now %.0f, %d gaps\n", worst * 1e6, sum * 1e6, gaps);
            worst = gaps = 0;
            report = now + 60s;
        }
        // The phone rests: so do the chip and its amplifier.
        if (waits && now - heard > 3s) { output.close(); resampler->clear(); }
    }
    output.close();
}
