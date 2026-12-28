// Runs in the virtual machine. It stands for the parts of the device that are missing there.
#include <alsa/asoundlib.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// A volume like that of the DAC. The loopback card has none.
int control() {
    snd_ctl_t* ctl;
    if (snd_ctl_open(&ctl, "hw:Loopback", 0) < 0) return 1;
    snd_ctl_elem_id_t* id;
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id, "Digital Playback Volume");
    const int made = snd_ctl_elem_add_integer(ctl, id, 2, 0, 255, 1);
    std::printf("control %s\n", snd_strerror(made));
    return made < 0;
}
int volume() {
    snd_ctl_t* ctl;
    if (snd_ctl_open(&ctl, "hw:Loopback", 0) < 0) return 1;
    snd_ctl_elem_value_t* value;
    snd_ctl_elem_value_alloca(&value);
    snd_ctl_elem_value_set_interface(value, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_value_set_name(value, "Digital Playback Volume");
    if (snd_ctl_elem_read(ctl, value) < 0) return 1;
    std::printf("VOLUME %ld %ld\n", snd_ctl_elem_value_get_integer(value, 0), snd_ctl_elem_value_get_integer(value, 1));
    return 0;
}
int playing() {
    std::ifstream file("/proc/asound/Loopback/pcm0p/sub0/hw_params");
    for (std::string row; std::getline(file, row);) if (row.rfind("rate:", 0) == 0) return std::atoi(row.c_str() + 5);
    return 0;
}
// The two numbers of the USB port of the device, on the card that stands for it.
constexpr const char* portCard = "hw:UAC2Gadget";
constexpr const char* rateName = "Capture Rate";
void number(snd_ctl_t* ctl, const char* name, long value) {
    snd_ctl_elem_value_t* v;
    snd_ctl_elem_value_alloca(&v);
    snd_ctl_elem_value_set_interface(v, SND_CTL_ELEM_IFACE_PCM);
    snd_ctl_elem_value_set_name(v, name);
    snd_ctl_elem_value_set_integer(v, 0, value);
    std::printf("%s %ld: %s\n", name, value, snd_strerror(snd_ctl_elem_write(ctl, v)));
}
int port() {
    snd_ctl_t* ctl;
    if (snd_ctl_open(&ctl, portCard, 0) < 0) return 1;
    for (const char* name : {rateName, "Capture Pitch 1000000"}) {
        snd_ctl_elem_id_t* id;
        snd_ctl_elem_id_alloca(&id);
        snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_PCM);
        snd_ctl_elem_id_set_name(id, name);
        std::printf("%s: %s\n", name, snd_strerror(snd_ctl_elem_add_integer(ctl, id, 1, 0, 2000000, 1)));
    }
    number(ctl, rateName, 0);
    number(ctl, "Capture Pitch 1000000", 1000000);
    return 0;
}
// The computer: sends a file of samples, with silence before and behind it.
int computer(const char* name, unsigned rate) {
    std::ifstream file(name, std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(file)), {});
    snd_ctl_t* ctl;
    snd_pcm_t* pcm;
    if (data.empty() || snd_ctl_open(&ctl, portCard, 0) < 0 || snd_pcm_open(&pcm, "hw:UAC2Gadget,1,0", SND_PCM_STREAM_PLAYBACK, 0) < 0 ||
        snd_pcm_set_params(pcm, SND_PCM_FORMAT_S32_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, rate, 0, 200000) < 0) return 1;
    data = std::string(rate * 8, 0) + data + std::string(rate * 4, 0);
    number(ctl, rateName, rate);
    for (std::size_t at = 0; at < data.size() / 8;) {
        const auto wrote = snd_pcm_writei(pcm, data.data() + at * 8, std::min<std::size_t>(rate / 50, data.size() / 8 - at));
        if (wrote < 0) { std::printf("computer: %s\n", snd_strerror(static_cast<int>(wrote))); snd_pcm_recover(pcm, static_cast<int>(wrote), 1); }
        else at += static_cast<std::size_t>(wrote);
    }
    snd_pcm_drain(pcm);
    number(ctl, rateName, 0);
    std::printf("sent\n");
    return 0;
}
// What a browser does with a song.
int send(const char* address, int port, const std::string& pin, const char* name, const std::string& path) {
    const auto ask = [&](const std::string& head, const std::string& body) {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(static_cast<unsigned short>(port));
        inet_pton(AF_INET, address, &to.sin_addr);
        std::string answer;
        if (connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof to) != 0) return answer;
        const auto all = head + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        for (std::size_t at = 0; at < all.size();) {
            const auto wrote = write(fd, all.data() + at, all.size() - at);
            if (wrote <= 0) break;
            at += static_cast<std::size_t>(wrote);
        }
        char part[4096];
        for (ssize_t got; (got = read(fd, part, sizeof part)) > 0;) answer.append(part, static_cast<std::size_t>(got));
        close(fd);
        return answer;
    };
    const auto login = ask("POST /login HTTP/1.1\r\n", pin);
    const auto token = login.substr(std::min(login.size(), login.find("\r\n\r\n") + 4));
    std::ifstream file(name, std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(file)), {});
    const auto answer = ask("PUT /upload?n=1&of=1&path=" + path + " HTTP/1.1\r\nX-Token: " + token + "\r\n", data);
    std::printf("%s\n", answer.substr(0, answer.find('\r')).c_str());
    return 0;
}
// Records what the player gives to its card, with the rate that the player has opened it with: <file>-<n>-<rate>.
int record(const std::string& name) {
    for (int n = 1;; ++n) {
        int rate = 0;
        while (!(rate = playing())) usleep(2000);
        snd_pcm_t* pcm = nullptr;
        if (snd_pcm_open(&pcm, "hw:Loopback,1,0", SND_PCM_STREAM_CAPTURE, 0) < 0 ||
            snd_pcm_set_params(pcm, SND_PCM_FORMAT_S32_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, static_cast<unsigned>(rate), 0, 500000) < 0 || snd_pcm_start(pcm) < 0) {
            if (pcm) snd_pcm_close(pcm);
            usleep(5000);
            --n;
            continue;
        }
        std::printf("recording %d with %d\n", n, rate);
        FILE* out = std::fopen((name + "-" + std::to_string(n) + "-" + std::to_string(rate)).c_str(), "wb");
        std::vector<int> data(static_cast<std::size_t>(rate) / 50 * 2);
        // What was played last arrives here a little later.
        for (int after = 0; after < 20; after += playing() != rate) {
            const auto got = snd_pcm_readi(pcm, data.data(), data.size() / 2);
            if (got == -EIO) continue;  // Nothing came for a while.
            if (got < 0) {
                std::printf("record: %s\n", snd_strerror(static_cast<int>(got)));
                if (snd_pcm_recover(pcm, static_cast<int>(got), 1) < 0 || snd_pcm_start(pcm) < 0) break;
                continue;
            }
            std::fwrite(data.data(), 8, static_cast<std::size_t>(got), out);
        }
        std::fclose(out);
        snd_pcm_close(pcm);
    }
}
// A jack, with headphones in it after the first signal and out again after the next one.
volatile sig_atomic_t in = 0;
int jack() {
    const int fd = open("/dev/uinput", O_WRONLY);
    uinput_setup setup{};
    std::strcpy(setup.name, "Test Jack");
    if (ioctl(fd, static_cast<int>(UI_SET_EVBIT), EV_SW) < 0 || ioctl(fd, static_cast<int>(UI_SET_SWBIT), SW_HEADPHONE_INSERT) < 0 ||
        ioctl(fd, static_cast<int>(UI_DEV_SETUP), &setup) < 0 || ioctl(fd, static_cast<int>(UI_DEV_CREATE)) < 0) return 1;
    std::signal(SIGUSR1, [](int) { in = !in; });
    for (;;) {
        pause();
        input_event events[2]{};
        events[0].type = EV_SW;
        events[0].code = SW_HEADPHONE_INSERT;
        events[0].value = in;
        if (write(fd, events, sizeof events) < 0) return 1;
    }
}
int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const std::string what = argc > 1 ? argv[1] : "";
    return what == "control" ? control() : what == "volume" ? volume() : what == "record" ? record(argv[2]) : what == "jack" ? jack() :
           what == "port" ? port() : what == "computer" ? computer(argv[2], static_cast<unsigned>(std::atoi(argv[3]))) :
           what == "send" ? send(argv[2], std::atoi(argv[3]), argv[4], argv[5], argv[6]) : 2;
}
