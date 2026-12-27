// Runs in the virtual machine. It stands for the parts of the device that are missing there.
#include <alsa/asoundlib.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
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
    return what == "control" ? control() : what == "volume" ? volume() : what == "record" ? record(argv[2]) : what == "jack" ? jack() : 2;
}
