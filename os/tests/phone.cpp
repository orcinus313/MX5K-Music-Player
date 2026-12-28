// The phone of the test: the second emulated Bluetooth chip in the virtual machine, used through BlueZ. It looks for
// MX5K, pairs, connects, tells about a song and sends a tone: 1000 Hz on the left side, 1500 on the right one.
// usage: phone <SBC|AAC> [clock in ppm]. Tells what happens in lines.
#include <dbus/dbus.h>
#include <poll.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

using Clock = std::chrono::steady_clock;
static DBusConnection* bus;
static bool playing = true, announce = false;
static int song = 1;

static void fail(const char* what) { std::printf("PHONE failed: %s\n", what); std::exit(1); }
static void text(DBusMessageIter* to, const char* key, const std::string& value) {
    DBusMessageIter entry, variant;
    const char* v = value.c_str();
    dbus_message_iter_open_container(to, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &v);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(to, &entry);
}
static void flag(DBusMessageIter* to, const char* key) {
    DBusMessageIter entry, variant;
    dbus_bool_t yes = TRUE;
    dbus_message_iter_open_container(to, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &yes);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(to, &entry);
}
static void properties(DBusMessageIter* to) {
    DBusMessageIter all, entry, variant, data;
    dbus_message_iter_open_container(to, DBUS_TYPE_ARRAY, "{sv}", &all);
    text(&all, "PlaybackStatus", playing ? "Playing" : "Paused");
    text(&all, "Identity", "Phone");
    for (const char* can : {"CanPlay", "CanPause", "CanGoNext", "CanGoPrevious", "CanControl"}) flag(&all, can);
    const char* key = "Metadata";
    dbus_message_iter_open_container(&all, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a{sv}", &variant);
    dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "{sv}", &data);
    text(&data, "xesam:title", "電話の曲 " + std::to_string(song));
    text(&data, "xesam:album", "Test Album");
    dbus_message_iter_close_container(&variant, &data);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(&all, &entry);
    dbus_message_iter_close_container(to, &all);
}
static DBusHandlerResult asked(DBusConnection*, DBusMessage* m, void*) {
    if (dbus_message_get_type(m) != DBUS_MESSAGE_TYPE_METHOD_CALL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    const std::string method = dbus_message_get_member(m);
    if (method == "RequestConfirmation") {
        const char* path;
        dbus_uint32_t code = 0;
        dbus_message_get_args(m, nullptr, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_UINT32, &code, DBUS_TYPE_INVALID);
        std::printf("PHONE number %06u\n", code);
    } else {
        std::printf("PHONE asked %s\n", method.c_str());
    }
    if (method == "Play" || method == "Pause" || method == "PlayPause") { playing = method == "Play" || (method == "PlayPause" && !playing); announce = true; }
    if (method == "Next") { ++song; announce = true; }
    if (method == "Previous") { --song; announce = true; }
    DBusMessage* answer = dbus_message_new_method_return(m);
    dbus_connection_send(bus, answer, nullptr);
    dbus_message_unref(answer);
    return DBUS_HANDLER_RESULT_HANDLED;
}
static void turn(int ms) {
    dbus_connection_read_write(bus, ms);
    while (dbus_connection_dispatch(bus) == DBUS_DISPATCH_DATA_REMAINS) {}
}
// Goes on answering while it waits.
static DBusMessage* call(DBusMessage* m, int seconds = 5) {
    DBusPendingCall* waits = nullptr;
    dbus_connection_send_with_reply(bus, m, &waits, seconds * 1000);
    while (waits && !dbus_pending_call_get_completed(waits)) turn(20);
    DBusMessage* answer = dbus_pending_call_steal_reply(waits);
    if (dbus_message_get_type(answer) == DBUS_MESSAGE_TYPE_ERROR) {
        const char* why = "";
        dbus_message_get_args(answer, nullptr, DBUS_TYPE_STRING, &why, DBUS_TYPE_INVALID);
        std::printf("PHONE %s: %s %s\n", dbus_message_get_member(m), dbus_message_get_error_name(answer), why);
        return nullptr;
    }
    return answer;
}
static DBusMessage* method(const std::string& service, const std::string& path, const char* interface, const char* name) {
    return dbus_message_new_method_call(service.c_str(), path.c_str(), interface, name);
}
static void set(const std::string& path, const char* interface, const char* name) {
    DBusMessage* m = method("org.bluez", path, "org.freedesktop.DBus.Properties", "Set");
    dbus_message_append_args(m, DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
    DBusMessageIter all, variant;
    dbus_bool_t yes = TRUE;
    dbus_message_iter_init_append(m, &all);
    dbus_message_iter_open_container(&all, DBUS_TYPE_VARIANT, "b", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &yes);
    dbus_message_iter_close_container(&all, &variant);
    call(m);
}
static bool get(const std::string& service, const std::string& path, const char* interface, const char* name, void* value) {
    DBusMessage* m = method(service, path, "org.freedesktop.DBus.Properties", "Get");
    dbus_message_append_args(m, DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
    DBusMessage* answer = call(m);
    DBusMessageIter all, variant;
    if (!answer || !dbus_message_iter_init(answer, &all)) return false;
    dbus_message_iter_recurse(&all, &variant);
    dbus_message_iter_get_basic(&variant, value);
    return true;
}
static bool there(const std::string& service, const std::string& root, const std::string& path) {
    DBusMessage* m = method(service, root, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
    DBusMessage* answer = call(m);
    DBusMessageIter top, paths;
    if (!answer || !dbus_message_iter_init(answer, &top)) return false;
    for (dbus_message_iter_recurse(&top, &paths); dbus_message_iter_get_arg_type(&paths) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&paths)) {
        DBusMessageIter entry;
        const char* name;
        dbus_message_iter_recurse(&paths, &entry);
        dbus_message_iter_get_basic(&entry, &name);
        if (path == name) return true;
    }
    return false;
}
static void until(const char* what, const std::function<bool()>& check, int seconds) {
    const auto end = Clock::now() + std::chrono::seconds(seconds);
    while (!check()) {
        if (Clock::now() > end) fail(what);
        for (int i = 0; i < 10; ++i) turn(20);
    }
    std::printf("PHONE %s\n", what);
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc < 2) return 2;
    const std::string codec = argv[1], mine = "/org/bluez/hci1", alsa = "org.bluealsa.phone";
    const double clock = 1 + (argc > 2 ? std::atof(argv[2]) : 0) * 1e-6;
    bus = dbus_bus_get(DBUS_BUS_SYSTEM, nullptr);
    if (!bus) fail("no bus");
    static DBusObjectPathVTable table{};
    table.message_function = asked;
    dbus_connection_register_fallback(bus, "/phone", &table, nullptr);
    if (std::system(("bluealsa -B phone -i hci1 -p a2dp-source --a2dp-volume -c aac > /root/phone-bluealsa.txt 2>&1 &")) != 0) fail("bluealsa");
    until("has its own sound", [&] { return dbus_bus_name_has_owner(bus, alsa.c_str(), nullptr); }, 10);
    for (int i = 0; i < 50; ++i) turn(20);
    set(mine, "org.bluez.Adapter1", "Powered");
    DBusMessage* m = method("org.bluez", "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent");
    const char *agent = "/phone/agent", *ability = "DisplayYesNo", *player = "/phone/player";
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &agent, DBUS_TYPE_STRING, &ability, DBUS_TYPE_INVALID);
    if (!call(m)) fail("agent");
    m = method("org.bluez", mine, "org.bluez.Media1", "RegisterPlayer");
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &player, DBUS_TYPE_INVALID);
    DBusMessageIter all;
    dbus_message_iter_init_append(m, &all);
    properties(&all);
    if (!call(m)) fail("player");

    const char* address = nullptr;
    if (!get("org.bluez", "/org/bluez/hci0", "org.bluez.Adapter1", "Address", &address)) fail("address");
    std::string tail = address;
    for (auto& c : tail) if (c == ':') c = '_';
    const std::string device = mine + "/dev_" + tail;
    dbus_bool_t paired = FALSE;
    if (!there("org.bluez", "/", device)) {
        call(method("org.bluez", mine, "org.bluez.Adapter1", "StartDiscovery"));
        until("sees it", [&] { return there("org.bluez", "/", device); }, 40);
        call(method("org.bluez", mine, "org.bluez.Adapter1", "StopDiscovery"));
    }
    const char* name = "";
    get("org.bluez", device, "org.bluez.Device1", "Alias", &name);
    std::printf("PHONE its name is %s\n", name);
    get("org.bluez", device, "org.bluez.Device1", "Paired", &paired);
    if (!paired) {
        if (!call(method("org.bluez", device, "org.bluez.Device1", "Pair"), 60)) fail("not paired");
        std::printf("PHONE paired\n");
        set(device, "org.bluez.Device1", "Trusted");
    } else {
        std::printf("PHONE knows it already\n");
    }
    // Both ends are the same BlueZ here, and the first try after a new start of it sometimes fails at this end. A phone
    // tries again too.
    for (int tries = 1; !call(method("org.bluez", device, "org.bluez.Device1", "Connect"), 30); ++tries) {
        if (tries == 4) fail("not connected");
        std::printf("PHONE tries again\n");
        for (int i = 0; i < 100; ++i) turn(20);
    }
    const std::string pcm = "/org/bluealsa/hci1/dev_" + tail + "/a2dpsrc/sink";
    until("connected", [&] { return there(alsa, "/org/bluealsa", pcm); }, 20);
    const char* now = "";
    get(alsa, pcm, "org.bluealsa.PCM1", "Codec", &now);
    if (codec != now) {
        m = method(alsa, pcm, "org.bluealsa.PCM1", "SelectCodec");
        const char* want = codec.c_str();
        dbus_message_append_args(m, DBUS_TYPE_STRING, &want, DBUS_TYPE_INVALID);
        DBusMessageIter none;
        dbus_message_iter_init_append(m, &all);
        dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "{sv}", &none);
        dbus_message_iter_close_container(&all, &none);
        if (!call(m, 20)) fail("codec");
        for (int i = 0; i < 50; ++i) turn(20);
    }
    dbus_uint32_t rate = 0;
    get(alsa, pcm, "org.bluealsa.PCM1", "Codec", &now);
    get(alsa, pcm, "org.bluealsa.PCM1", "Sampling", &rate);
    int sound = -1, control = -1;
    DBusMessage* answer = call(method(alsa, pcm, "org.bluealsa.PCM1", "Open"), 20);
    if (!answer || !dbus_message_get_args(answer, nullptr, DBUS_TYPE_UNIX_FD, &sound, DBUS_TYPE_UNIX_FD, &control, DBUS_TYPE_INVALID)) fail("no sound");
    std::printf("PHONE sends %s %u Hz\n", now, rate);

    // The clock of the phone, a bit off if wanted. Its tone always has 1000 Hz by the phone's own clock.
    const double pi = std::acos(-1.0);
    auto begun = Clock::now();
    long long sent = 0;
    std::vector<std::int16_t> piece;
    double at = 0;
    for (;;) {
        turn(5);
        if (announce) {
            announce = false;
            DBusMessage* signal = dbus_message_new_signal("/phone/player", "org.freedesktop.DBus.Properties", "PropertiesChanged");
            const char* of = "org.mpris.MediaPlayer2.Player";
            dbus_message_append_args(signal, DBUS_TYPE_STRING, &of, DBUS_TYPE_INVALID);
            dbus_message_iter_init_append(signal, &all);
            properties(&all);
            DBusMessageIter none;
            dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "s", &none);
            dbus_message_iter_close_container(&all, &none);
            dbus_connection_send(bus, signal, nullptr);
            begun = Clock::now();
            sent = 0;
        }
        if (!playing) continue;
        const auto due = static_cast<long long>(std::chrono::duration<double>(Clock::now() - begun).count() * rate * clock) - sent;
        if (due < 1) continue;
        piece.clear();
        for (long long i = 0; i < std::min<long long>(due, rate / 10); ++i, ++at)
            for (const double hertz : {1000.0, 1500.0}) piece.push_back(static_cast<std::int16_t>(16000 * std::sin(2 * pi * hertz * at / rate)));
        sent += static_cast<long long>(piece.size() / 2);
        const auto bytes = piece.size() * 2;
        for (std::size_t done = 0; done < bytes;) {
            const auto wrote = write(sound, reinterpret_cast<const char*>(piece.data()) + done, bytes - done);
            if (wrote <= 0) { std::printf("PHONE the line is gone\n"); return 0; }
            done += static_cast<std::size_t>(wrote);
        }
    }
}
