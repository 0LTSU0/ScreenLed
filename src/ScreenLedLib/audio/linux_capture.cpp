#ifndef _WIN32

#include "linux_capture.h"

#include <pulse/pulseaudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
constexpr int kPreferredRate = 48000; // only a hint: PA_STREAM_FIX_RATE makes the server use the sink's own rate
constexpr int kChannels = 2;          // float32 stereo, which we downmix

// Latency we ask the server for. This is NOT only our own buffering: with
// PA_STREAM_ADJUST_LATENCY, PulseAudio lowers the latency of the *sink we monitor*
// to match, and PipeWire shrinks the quantum of the whole audio graph to it. 10 ms
// made slower machines underrun, which caused gaps and crackles in everything that
// was playing. 40 ms stays above PipeWire's default quantum (1024 @ 48 kHz = 21 ms)
// and gives PulseAudio's ALSA sink a reasonable wakeup margin.
// Lower = LEDs update more often; higher = safer on weak CPUs.
constexpr int kLatencyMs = 40;
} // namespace

// Locking rules (to stay deadlock-free):
//  * PulseAudio callbacks run on the library's own thread WITH the main-loop lock held.
//    They may take `mtx`, never the other way round.
//  * Our thread takes the main-loop lock only while NOT holding `mtx`.
struct LinuxCapture::Impl {
    pa_threaded_mainloop* ml = nullptr;
    pa_context* ctx = nullptr;
    pa_stream* stream = nullptr;
    bool started = false;

    std::atomic<int> ctxState{PA_CONTEXT_UNCONNECTED};
    std::atomic<int> streamState{PA_STREAM_UNCONNECTED};
    std::atomic<bool> serverInfoReady{false};
    std::atomic<bool> sinkChanged{false};
    std::atomic<bool> connected{false};
    std::atomic<int> rate{kPreferredRate}; // actual rate of the connected stream

    std::mutex mtx;
    std::condition_variable cv;
    std::string defaultSink;    // as last reported by the server
    std::string connectedSink;  // the sink our stream is currently monitoring
    std::deque<float> fifo;     // mono samples from the callback to read()

    SilenceClock silence;
    Clock::time_point nextConnectAttempt{};

    // ------------------------------------------------------------ callbacks
    static void onContextState(pa_context* c, void* ud)
    {
        static_cast<Impl*>(ud)->ctxState = pa_context_get_state(c);
    }

    static void onStreamState(pa_stream* s, void* ud)
    {
        static_cast<Impl*>(ud)->streamState = pa_stream_get_state(s);
    }

    static void onServerInfo(pa_context*, const pa_server_info* info, void* ud)
    {
        auto* self = static_cast<Impl*>(ud);
        if (info && info->default_sink_name) {
            std::lock_guard<std::mutex> lk(self->mtx);
            self->defaultSink = info->default_sink_name;
            if (self->connected && self->defaultSink != self->connectedSink)
                self->sinkChanged = true;
        }
        self->serverInfoReady = true;
    }

    static void onSubscribe(pa_context* c, pa_subscription_event_type_t type, uint32_t, void* ud)
    {
        if ((type & PA_SUBSCRIPTION_EVENT_FACILITY_MASK) == PA_SUBSCRIPTION_EVENT_SERVER) {
            if (pa_operation* op = pa_context_get_server_info(c, &Impl::onServerInfo, ud))
                pa_operation_unref(op);
        }
    }

    static void onStreamRead(pa_stream* s, size_t, void* ud)
    {
        auto* self = static_cast<Impl*>(ud);
        thread_local std::vector<float> tmp;

        const void* data = nullptr;
        size_t bytes = 0;
        bool gotAny = false;

        while (pa_stream_readable_size(s) > 0 && pa_stream_peek(s, &data, &bytes) == 0 && bytes > 0) {
            if (data) { // data == nullptr with bytes > 0 is a "hole": just drop it
                const size_t frames = bytes / (kChannels * sizeof(float));
                tmp.resize(frames * kChannels);
                std::memcpy(tmp.data(), data, frames * kChannels * sizeof(float));

                std::lock_guard<std::mutex> lk(self->mtx);
                for (size_t i = 0; i < frames; ++i)
                    self->fifo.push_back(0.5f * (tmp[i * 2] + tmp[i * 2 + 1]));
                // Keep at most ~1 s; if the consumer stalls we prefer fresh audio.
                while (self->fifo.size() > static_cast<size_t>(self->rate.load()))
                    self->fifo.pop_front();
                gotAny = true;
            }
            pa_stream_drop(s);
        }
        if (gotAny) self->cv.notify_one();
    }

    // ----------------------------------------------------------- lifecycle
    template <class Pred>
    static bool waitUntil(Pred pred, int ms)
    {
        const auto end = Clock::now() + std::chrono::milliseconds(ms);
        while (!pred()) {
            if (Clock::now() >= end) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    }

    bool start()
    {
        ml = pa_threaded_mainloop_new();
        if (!ml) return false;
        if (pa_threaded_mainloop_start(ml) < 0) {
            pa_threaded_mainloop_free(ml);
            ml = nullptr;
            return false;
        }
        silence.reset(rate);
        started = true;
        return true;
    }

    void teardown()
    {
        connected = false;
        if (!ml) return;
        pa_threaded_mainloop_lock(ml);
        if (stream) {
            pa_stream_set_read_callback(stream, nullptr, nullptr);
            pa_stream_set_state_callback(stream, nullptr, nullptr);
            pa_stream_disconnect(stream);
            pa_stream_unref(stream);
            stream = nullptr;
        }
        if (ctx) {
            pa_context_set_state_callback(ctx, nullptr, nullptr);
            pa_context_set_subscribe_callback(ctx, nullptr, nullptr);
            pa_context_disconnect(ctx);
            pa_context_unref(ctx);
            ctx = nullptr;
        }
        pa_threaded_mainloop_unlock(ml);

        std::lock_guard<std::mutex> lk(mtx);
        fifo.clear();
    }

    void stop()
    {
        teardown();
        if (ml) {
            pa_threaded_mainloop_stop(ml);
            pa_threaded_mainloop_free(ml);
            ml = nullptr;
        }
        started = false;
    }

    bool connect()
    {
        teardown();
        ctxState = PA_CONTEXT_UNCONNECTED;
        streamState = PA_STREAM_UNCONNECTED;
        serverInfoReady = false;
        sinkChanged = false;

        // 1) Context
        pa_threaded_mainloop_lock(ml);
        ctx = pa_context_new(pa_threaded_mainloop_get_api(ml), "led-audio-viz");
        if (!ctx) {
            pa_threaded_mainloop_unlock(ml);
            return false;
        }
        pa_context_set_state_callback(ctx, &Impl::onContextState, this);
        pa_context_set_subscribe_callback(ctx, &Impl::onSubscribe, this);
        const int rc = pa_context_connect(ctx, nullptr, PA_CONTEXT_NOFLAGS, nullptr);
        pa_threaded_mainloop_unlock(ml);
        if (rc < 0) {
            teardown();
            return false;
        }

        const bool ctxOk = waitUntil(
            [this] {
                const auto s = static_cast<pa_context_state_t>(ctxState.load());
                return s == PA_CONTEXT_READY || !PA_CONTEXT_IS_GOOD(s);
            },
            2000);
        if (!ctxOk || ctxState != PA_CONTEXT_READY) {
            teardown();
            return false;
        }

        // 2) Which sink is the default right now? Also subscribe to changes.
        pa_threaded_mainloop_lock(ml);
        if (pa_operation* op = pa_context_get_server_info(ctx, &Impl::onServerInfo, this))
            pa_operation_unref(op);
        if (pa_operation* op = pa_context_subscribe(ctx, PA_SUBSCRIPTION_MASK_SERVER, nullptr, nullptr))
            pa_operation_unref(op);
        pa_threaded_mainloop_unlock(ml);
        waitUntil([this] { return serverInfoReady.load(); }, 1000);

        std::string device;
        {
            std::lock_guard<std::mutex> lk(mtx);
            connectedSink = defaultSink;
            device = defaultSink.empty() ? std::string("@DEFAULT_MONITOR@")
                                         : defaultSink + ".monitor";
        }

        // 3) Record stream on that monitor source
        pa_sample_spec ss{};
        ss.format = PA_SAMPLE_FLOAT32LE;
        ss.rate = kPreferredRate;
        ss.channels = kChannels;

        pa_buffer_attr attr{};
        attr.maxlength = static_cast<uint32_t>(-1);
        attr.tlength = static_cast<uint32_t>(-1);
        attr.prebuf = static_cast<uint32_t>(-1);
        attr.minreq = static_cast<uint32_t>(-1);
        attr.fragsize = static_cast<uint32_t>(
            pa_usec_to_bytes(static_cast<pa_usec_t>(kLatencyMs) * PA_USEC_PER_MSEC, &ss));

        // FIX_RATE: take the monitor's native rate. Otherwise a sink running at
        // 44.1 kHz gets resampled to 48 kHz inside the server's realtime audio
        // thread, which is extra work in the exact place that must not be late.
        const auto flags = static_cast<pa_stream_flags_t>(
            PA_STREAM_ADJUST_LATENCY | PA_STREAM_DONT_MOVE | PA_STREAM_FIX_RATE);

        pa_threaded_mainloop_lock(ml);
        stream = pa_stream_new(ctx, "monitor", &ss, nullptr);
        int src = -1;
        if (stream) {
            pa_stream_set_state_callback(stream, &Impl::onStreamState, this);
            pa_stream_set_read_callback(stream, &Impl::onStreamRead, this);
            src = pa_stream_connect_record(stream, device.c_str(), &attr, flags);
        }
        pa_threaded_mainloop_unlock(ml);
        if (src < 0) {
            teardown();
            return false;
        }

        const bool streamOk = waitUntil(
            [this] {
                const auto s = static_cast<pa_stream_state_t>(streamState.load());
                return s == PA_STREAM_READY || !PA_STREAM_IS_GOOD(s);
            },
            2000);
        if (!streamOk || streamState != PA_STREAM_READY) {
            teardown();
            return false;
        }

        // With FIX_RATE the server picked the rate; the analyzer re-reads it via sampleRate().
        pa_threaded_mainloop_lock(ml);
        if (const pa_sample_spec* actual = pa_stream_get_sample_spec(stream))
            if (actual->rate > 0) rate = static_cast<int>(actual->rate);
        pa_threaded_mainloop_unlock(ml);

        silence.reset(rate);
        connected = true;
        return true;
    }

    bool healthy() const
    {
        return ctxState == PA_CONTEXT_READY && streamState == PA_STREAM_READY;
    }

    // ------------------------------------------------------------- reading
    int read(float* out, int maxFrames, int timeoutMs)
    {
        const auto now = Clock::now();

        if (connected && (sinkChanged || !healthy())) {
            teardown(); // default sink switched, or server went away
            nextConnectAttempt = now;
        }
        if (!connected && now >= nextConnectAttempt) {
            if (!connect()) nextConnectAttempt = Clock::now() + std::chrono::seconds(1);
        }

        if (connected) {
            std::unique_lock<std::mutex> lk(mtx);
            cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [this] { return !fifo.empty(); });
            if (!fifo.empty()) {
                const int n = static_cast<int>(std::min<size_t>(fifo.size(), static_cast<size_t>(maxFrames)));
                for (int i = 0; i < n; ++i) {
                    out[i] = fifo.front();
                    fifo.pop_front();
                }
                silence.realDataArrived();
                return n;
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeoutMs, 20)));
        }

        // Nothing recorded: nothing is playing, or the server/device is unavailable.
        return silence.take(out, maxFrames);
    }
};

LinuxCapture::LinuxCapture() : m_impl(std::make_unique<Impl>()) {}

LinuxCapture::~LinuxCapture()
{
    if (m_impl && m_impl->started) m_impl->stop();
}

bool LinuxCapture::start() { return m_impl->start(); }
void LinuxCapture::stop() { m_impl->stop(); }
int LinuxCapture::sampleRate() const { return m_impl->rate.load(); }
int LinuxCapture::read(float* out, int maxFrames, int timeoutMs)
{
    return m_impl->read(out, maxFrames, timeoutMs);
}

#endif // !_WIN32
