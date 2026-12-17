#include "output.hpp"

#include <pulse/pulseaudio.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <set>

using namespace std::chrono_literals;
namespace {
struct Query {
    pa_context* context = nullptr;
    std::string fallback;
    std::set<uint32_t> mpdSinks;
    std::set<std::string> mpdGain;
    OutputState result;
    bool streamLinked = false, done = false;
};
std::string volumeText(const pa_cvolume& volume) {
    if (!pa_cvolume_valid(&volume)) return {};
    const auto percent = [](pa_volume_t v) {
        return std::to_string((static_cast<unsigned long long>(v) * 100 + PA_VOLUME_NORM / 2) /
                              PA_VOLUME_NORM) + "%";
    };
    std::string text = percent(volume.values[0]);
    if (!std::all_of(volume.values + 1, volume.values + volume.channels,
                     [&](pa_volume_t v) { return v == volume.values[0]; }))
        for (unsigned i = 1; i < volume.channels; ++i)
            text += " / " + percent(volume.values[i]);
    return text;
}
void sinkInfo(pa_context*, const pa_sink_info* sink, int eol, void* data) {
    auto& q = *static_cast<Query*>(data);
    if (eol) { q.done = true; return; }
    if (!sink) return;
    const auto* name = sink->name;
    const auto* bus = pa_proplist_gets(sink->proplist, PA_PROP_DEVICE_BUS);
    const auto* port = sink->active_port ? sink->active_port->name : nullptr;
    if (bus && std::string(bus) == "usb" && sink->description) q.result.name = sink->description;
    else if (port && std::string(port) == "analog-output-headphones" &&
             sink->active_port->available == PA_PORT_AVAILABLE_YES)
        q.result.name = "有線ヘッドホン";
    else if (name && std::string(name).find("gkd-sound") != std::string::npos)
        q.result.name = "内蔵出力（端子不明）";
    else if (sink->description) q.result.name = sink->description;
    if (q.streamLinked && sink->state == PA_SINK_RUNNING && sink->sample_spec.rate > 0)
        q.result.rate = std::to_string(sink->sample_spec.rate) + " Hz";
    q.result.volume = volumeText(sink->volume);
    q.result.mute = sink->mute ? "ミュート" : "解除";
}
void queued(Query& q, pa_operation* operation) {
    if (operation) pa_operation_unref(operation);
    else q.done = true;
}
void streams(pa_context*, const pa_sink_input_info* input, int eol, void* data) {
    auto& q = *static_cast<Query*>(data);
    if (eol < 0) { q.done = true; return; }
    if (eol > 0) {
        if (q.mpdSinks.size() == 1) {
            q.streamLinked = true;
            if (q.mpdGain.size() == 1) q.result.streamGain = *q.mpdGain.begin();
            queued(q, pa_context_get_sink_info_by_index(q.context, *q.mpdSinks.begin(), sinkInfo, &q));
        } else if (q.mpdSinks.empty() && !q.fallback.empty()) {
            queued(q, pa_context_get_sink_info_by_name(q.context, q.fallback.c_str(), sinkInfo, &q));
        } else q.done = true;
        return;
    }
    if (!input || input->corked || !input->proplist) return;
    const auto* binary = pa_proplist_gets(input->proplist, PA_PROP_APPLICATION_PROCESS_BINARY);
    const auto* app = pa_proplist_gets(input->proplist, PA_PROP_APPLICATION_NAME);
    if ((binary && std::string(binary) == "mpd") ||
        (app && std::string(app) == "Music Player Daemon")) {
        q.mpdSinks.insert(input->sink);
        q.mpdGain.insert(input->mute ? "ミュート" : input->has_volume ? volumeText(input->volume) : "");
    }
}
void server(pa_context*, const pa_server_info* info, void* data) {
    auto& q = *static_cast<Query*>(data);
    if (!info) { q.done = true; return; }
    if (info->default_sink_name) q.fallback = info->default_sink_name;
    queued(q, pa_context_get_sink_input_info_list(q.context, streams, &q));
}
void ready(pa_context* context, void* data) {
    auto& q = *static_cast<Query*>(data);
    switch (pa_context_get_state(context)) {
    case PA_CONTEXT_READY: queued(q, pa_context_get_server_info(context, server, &q)); break;
    case PA_CONTEXT_FAILED:
    case PA_CONTEXT_TERMINATED: q.done = true; break;
    default: break;
    }
}
OutputState getPulse(const std::string& socket, const std::atomic<bool>& stopping) {
    if (socket.empty()) return {};
    Query q;
    std::unique_ptr<pa_mainloop, decltype(&pa_mainloop_free)> loop(pa_mainloop_new(), pa_mainloop_free);
    if (!loop) return {};
    std::unique_ptr<pa_context, decltype(&pa_context_unref)> context(
        pa_context_new(pa_mainloop_get_api(loop.get()), "gkd-dap-reader"), pa_context_unref);
    if (!context) return {};
    q.context = context.get();
    pa_context_set_state_callback(context.get(), ready, &q);
    if (pa_context_connect(context.get(), ("unix:" + socket).c_str(), PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0)
        return {};
    const auto until = std::chrono::steady_clock::now() + 450ms;
    while (!q.done && !stopping && std::chrono::steady_clock::now() < until) {
        if (pa_mainloop_iterate(loop.get(), 0, nullptr) < 0) break;
        if (!q.done) std::this_thread::sleep_for(5ms);
    }
    pa_context_set_state_callback(context.get(), nullptr, nullptr);
    pa_context_disconnect(context.get());
    return q.done ? q.result : OutputState{};
}
}
OutputReader::OutputReader(std::string pulse, std::string battery)
    : thread_(&OutputReader::run, this, std::move(pulse), std::move(battery)) {}
OutputReader::~OutputReader() {
    stopping_ = true;
    thread_.join();
}
bool OutputReader::read(unsigned& revision, OutputState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision == revision_) return false;
    revision = revision_;
    state = state_;
    return true;
}
void OutputReader::run(std::string pulse, std::string battery) {
    while (!stopping_) {
        auto current = getPulse(pulse, stopping_);
        std::ifstream file(battery);
        int capacity = -1;
        if (file >> capacity && capacity >= 0 && capacity <= 100)
            current.battery = std::to_string(capacity) + "%";
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!(current == state_)) {
                state_ = std::move(current);
                ++revision_;
            }
        }
        for (int i = 0; i < 20 && !stopping_; ++i) std::this_thread::sleep_for(100ms);
    }
}

