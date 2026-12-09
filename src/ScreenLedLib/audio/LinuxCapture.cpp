#include "LinuxCapture.h"
#include <pulse/pulseaudio.h>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace {
struct PulseConnection {
    pa_mainloop* loop = nullptr;
    pa_context* context = nullptr;
    pa_stream* stream = nullptr;
    ~PulseConnection() {
        if (stream) { pa_stream_disconnect(stream); pa_stream_unref(stream); }
        if (context) { pa_context_disconnect(context); pa_context_unref(context); }
        if (loop) pa_mainloop_free(loop);
    }
};
}

void LinuxCapture::run(const std::atomic<bool>& stopRequested, const SamplesCallback& onSamples) {
    PulseConnection p;
    p.loop = pa_mainloop_new();
    if (!p.loop) throw std::runtime_error("pa_mainloop_new failed");
    p.context = pa_context_new(pa_mainloop_get_api(p.loop), "Stereo LEDs");
    if (!p.context) throw std::runtime_error("pa_context_new failed");
    auto fail = [&](const char* message) {
        throw std::runtime_error(std::string(message) + ": " + pa_strerror(pa_context_errno(p.context)));
    };
    if (pa_context_connect(p.context, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0)
        fail("Connect to PulseAudio / pipewire-pulse");

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool streamReady = false;
    while (!stopRequested.load()) {
        // Nonblocking iterations keep stop() responsive, including during silence.
        if (pa_mainloop_iterate(p.loop, 0, nullptr) < 0) fail("Pulse mainloop");
        const auto contextState = pa_context_get_state(p.context);
        if (!PA_CONTEXT_IS_GOOD(contextState)) fail("Pulse connection lost");
        if (contextState == PA_CONTEXT_READY && !p.stream) {
            const pa_sample_spec spec{PA_SAMPLE_FLOAT32NE, AudioCapture::sampleRate, 2};
            pa_channel_map map;
            pa_channel_map_init_stereo(&map);
            p.stream = pa_stream_new(p.context, "Playback monitor", &spec, &map);
            if (!p.stream) fail("Create monitor stream");
            pa_buffer_attr attr{};
            attr.maxlength = static_cast<uint32_t>(-1);
            attr.tlength = attr.prebuf = attr.minreq = static_cast<uint32_t>(-1);
            attr.fragsize = 512 * 2 * sizeof(float);
            const char* monitor = source_.empty() ? "@DEFAULT_MONITOR@" : source_.c_str();
            const auto flags = static_cast<pa_stream_flags_t>(PA_STREAM_ADJUST_LATENCY
                                                            | PA_STREAM_DONT_MOVE);
            if (pa_stream_connect_record(p.stream, monitor, &attr, flags) < 0)
                fail("Connect playback monitor");
        }
        if (p.stream) {
            const auto state = pa_stream_get_state(p.stream);
            if (!PA_STREAM_IS_GOOD(state)) fail("Monitor stream lost");
            if (state == PA_STREAM_READY) {
                streamReady = true;
                while (!stopRequested.load()) {
                    const void* data = nullptr;
                    std::size_t bytes = 0;
                    if (pa_stream_peek(p.stream, &data, &bytes) < 0) fail("Read monitor");
                    if (bytes == 0) break;
                    // Null data with nonzero bytes is a hole (silence).
                    if (bytes % (2 * sizeof(float)) != 0) {
                        pa_stream_drop(p.stream);
                        throw std::runtime_error("Monitor returned an incomplete stereo frame");
                    }
                    onSamples(static_cast<const float*>(data), bytes / (2 * sizeof(float)));
                    if (pa_stream_drop(p.stream) < 0) fail("Drop monitor packet");
                }
            }
        }
        if (!streamReady && std::chrono::steady_clock::now() > deadline)
            throw std::runtime_error("Timed out opening playback monitor");
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}
