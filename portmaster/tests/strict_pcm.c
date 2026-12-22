/* Test-only ALSA device that plays in real time into a file and, like the sound router
 * of plumOS, takes being polled between a drop and the next prepare for a lost device.
 * With "mixer true" it takes only the rate and sizes of the mixer of ZyperOS, and with
 * "wide true" also S24_LE. Like the driver of the Allwinner A133 it sets its clock only for a
 * rate of another family: started before that after a sleep, it writes the file "fast". */
#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>
#include <stdint.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

struct strict {
    snd_pcm_ioplug_t io;
    FILE *file;
    uint64_t written, start;
    int running;
};

static uint64_t now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ull + t.tv_nsec;
}

static FILE *beside(const char *what, const char *mode) {
    char name[4096];
    snprintf(name, sizeof name, "%s.%s", getenv("STRICT_PCM_FILE"), what);
    return fopen(name, mode);
}

/* The file "clock" has the family that the driver set last, and an "x" after a sleep. */
static void set_clock(unsigned rate) {
    char last[16] = "";
    FILE *file = beside("clock", "r");
    if (file) {
        if (!fgets(last, sizeof last, file)) last[0] = 0;
        fclose(file);
    }
    if ((last[0] == '4') == (rate % 11025 == 0) && last[0]) return;
    if ((file = beside("clock", "w"))) {
        fputs(rate % 11025 == 0 ? "4" : "8", file);
        fclose(file);
    }
}

static void lose_clock(void) {
    char last[16] = "";
    FILE *file = beside("clock", "r");
    if (!file) return;
    if (!fgets(last, sizeof last, file)) last[0] = 0;
    fclose(file);
    if (last[0] && !last[1] && (file = beside("clock", "a"))) {
        fputs("x", file);
        fclose(file);
    }
}

static int start(snd_pcm_ioplug_t *io) {
    struct strict *s = io->private_data;
    char last[16] = "";
    FILE *file = beside("clock", "r");
    if (file) {
        if (fgets(last, sizeof last, file) && last[1] == 'x') {
            FILE *fast = beside("fast", "a");
            if (fast) fclose(fast);
        }
        fclose(file);
    }
    s->start = now();
    s->running = 1;
    return 0;
}

static int stop(snd_pcm_ioplug_t *io) {
    ((struct strict *)io->private_data)->running = 0;
    return 0;
}

static int prepare(snd_pcm_ioplug_t *io) {
    struct strict *s = io->private_data;
    char name[4096];
    FILE *rates;
    s->running = 0;
    s->written = 0;
    set_clock(io->rate);
    snprintf(name, sizeof name, "%s.rates", getenv("STRICT_PCM_FILE"));
    if ((rates = fopen(name, "a"))) {
        fprintf(rates, "%u\n", io->rate);
        fclose(rates);
    }
    return 0;
}

/* A file beside the output: "lost" fails the device that is open, as after a sleep, and "busy"
 * refuses to open, as when the sound server of the system holds the chip. */
static int there(const char *what) {
    char name[4096];
    snprintf(name, sizeof name, "%s.%s", getenv("STRICT_PCM_FILE"), what);
    return access(name, F_OK) == 0;
}

static snd_pcm_sframes_t pointer(snd_pcm_ioplug_t *io) {
    struct strict *s = io->private_data;
    uint64_t played = s->running ? (now() - s->start) * io->rate / 1000000000ull : 0;
    if (played > s->written) return -EPIPE;
    return played % io->buffer_size;
}

static snd_pcm_sframes_t transfer(snd_pcm_ioplug_t *io, const snd_pcm_channel_area_t *areas,
                                  snd_pcm_uframes_t offset, snd_pcm_uframes_t size) {
    struct strict *s = io->private_data;
    const char *data = (const char *)areas[0].addr + (areas[0].first + areas[0].step * offset) / 8;
    /* As on MustardOS after a sleep: "Streams pipe error". */
    if (there("lost")) {
        lose_clock();
        return -ESTRPIPE;
    }
    fwrite(data, areas[0].step / 8, size, s->file);
    fflush(s->file);
    s->written += size;
    return size;
}

static int revents(snd_pcm_ioplug_t *io, struct pollfd *pfd, unsigned n, unsigned short *events) {
    uint64_t ticks;
    (void)n;
    if (io->state == SND_PCM_STATE_SETUP) return -ENODEV;
    if (read(pfd[0].fd, &ticks, sizeof ticks) < 0) { }
    *events = snd_pcm_avail_update(io->pcm) > 0 ? POLLOUT : 0;
    return 0;
}

static int closing(snd_pcm_ioplug_t *io) {
    struct strict *s = io->private_data;
    close(io->poll_fd);
    fclose(s->file);
    free(s);
    return 0;
}

static const snd_pcm_ioplug_callback_t callbacks = {
    .start = start, .stop = stop, .pointer = pointer, .transfer = transfer,
    .close = closing, .prepare = prepare, .poll_revents = revents,
};

SND_PCM_PLUGIN_DEFINE_FUNC(strict) {
    static const unsigned access[] = {SND_PCM_ACCESS_RW_INTERLEAVED, SND_PCM_ACCESS_MMAP_INTERLEAVED}, format[] = {SND_PCM_FORMAT_S16_LE, SND_PCM_FORMAT_S24_LE};
    const struct itimerspec tick = {{0, 10000000}, {0, 10000000}};
    struct strict *s;
    int err, mixer = 0, wide = 0;
    snd_config_t *option;
    (void)root;
    if (there("busy")) return -EBUSY;
    s = calloc(1, sizeof *s);
    if (snd_config_search(conf, "mixer", &option) >= 0) mixer = snd_config_get_bool(option) > 0;
    if (snd_config_search(conf, "wide", &option) >= 0) wide = snd_config_get_bool(option) > 0;
    s->file = fopen(getenv("STRICT_PCM_FILE"), "ab");
    s->io.version = SND_PCM_IOPLUG_VERSION;
    s->io.name = "strict";
    s->io.callback = &callbacks;
    s->io.private_data = s;
    s->io.poll_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK);
    s->io.poll_events = POLLIN;
    timerfd_settime(s->io.poll_fd, 0, &tick, NULL);
    if ((err = snd_pcm_ioplug_create(&s->io, name, stream, mode)) < 0) return err;
    snd_pcm_ioplug_set_param_list(&s->io, SND_PCM_IOPLUG_HW_ACCESS, 2, access);
    snd_pcm_ioplug_set_param_list(&s->io, SND_PCM_IOPLUG_HW_FORMAT, wide ? 2 : 1, format);
    snd_pcm_ioplug_set_param_minmax(&s->io, SND_PCM_IOPLUG_HW_CHANNELS, 2, 2);
    snd_pcm_ioplug_set_param_minmax(&s->io, SND_PCM_IOPLUG_HW_RATE, mixer ? 48000 : 8000, mixer ? 48000 : 96000);
    snd_pcm_ioplug_set_param_minmax(&s->io, SND_PCM_IOPLUG_HW_PERIOD_BYTES, mixer ? 2048 : 256, mixer ? 2048 : 65536);
    snd_pcm_ioplug_set_param_minmax(&s->io, SND_PCM_IOPLUG_HW_BUFFER_BYTES, mixer ? 8192 : 1024, mixer ? 8192 : 262144);
    snd_pcm_ioplug_set_param_minmax(&s->io, SND_PCM_IOPLUG_HW_PERIODS, 2, 8);
    *pcmp = s->io.pcm;
    return 0;
}
SND_PCM_PLUGIN_SYMBOL(strict);
