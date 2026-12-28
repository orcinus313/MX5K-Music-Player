// Stands between the player and alsa-lib in the virtual machine and keeps each frame that the kernel has taken:
// /root/given-<n>-<rate>. The loopback card there loses its place when the machine stands still for a moment, so
// what comes out of it tells nothing certain.
#include <alsa/asoundlib.h>
#include <dlfcn.h>

#include <cstdio>
#include <string>

static FILE* file = nullptr;
static int number = 0;

template <class Function> static Function* real(const char* name) { return reinterpret_cast<Function*>(dlsym(RTLD_NEXT, name)); }

extern "C" int snd_pcm_hw_params_set_rate(snd_pcm_t* pcm, snd_pcm_hw_params_t* params, unsigned rate, int dir) {
    static const auto next = real<decltype(snd_pcm_hw_params_set_rate)>("snd_pcm_hw_params_set_rate");
    const int result = next(pcm, params, rate, dir);
    if (result == 0) {
        if (file) std::fclose(file);
        file = std::fopen(("/root/given-" + std::to_string(++number) + "-" + std::to_string(rate)).c_str(), "wb");
    }
    return result;
}
extern "C" snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t* pcm, const void* data, snd_pcm_uframes_t frames) {
    static const auto next = real<decltype(snd_pcm_writei)>("snd_pcm_writei");
    const auto taken = next(pcm, data, frames);
    if (taken > 0 && file) std::fwrite(data, 1, static_cast<std::size_t>(snd_pcm_frames_to_bytes(pcm, taken)), file);
    if (taken < 0) std::fprintf(stderr, "TAP %ld\n", static_cast<long>(taken));
    return taken;
}
extern "C" int snd_pcm_close(snd_pcm_t* pcm) {
    static const auto next = real<decltype(snd_pcm_close)>("snd_pcm_close");
    if (file) std::fflush(file);
    return next(pcm);
}
