#pragma once

#include <algorithm>
#include <chrono>

// Source of "what the PC is currently playing", already mixed down to mono.
//
// Contract shared by all backends:
//  * start() / read() / stop() are all called from the same thread (the worker).
//  * Backends are self-healing: if the output device disappears or the default
//    device changes, they reopen internally. While there is no device they
//    keep returning silence, so the visualizer fades to black instead of
//    freezing on the last colors.
//  * When nothing is playing, loopback APIs often deliver no data at all.
//    Backends therefore synthesize silence from the wall clock (SilenceClock),
//    which keeps the analyzer's frame pacing alive.
class AudioCapture {
public:
    virtual ~AudioCapture() = default;

    // Prepare the backend (COM init, main loop, ...). Device opening is lazy.
    virtual bool start() = 0;
    virtual void stop() = 0;

    // Current sample rate of the samples returned by read(). May change after
    // a device switch; the analyzer re-checks it on every read.
    virtual int sampleRate() const = 0;

    // Writes up to maxFrames mono float samples in [-1, 1] into `out`.
    // Waits at most timeoutMs. Returns the number of frames written (0 = nothing
    // available right now) or -1 on an unrecoverable error.
    virtual int read(float* out, int maxFrames, int timeoutMs) = 0;
};

// Produces zeros at real-time rate. Used when the device gives no data.
class SilenceClock {
public:
    using Clock = std::chrono::steady_clock;

    void reset(int sampleRate)
    {
        m_sampleRate = sampleRate;
        m_last = Clock::now();
    }

    void realDataArrived() { m_last = Clock::now(); }

    int take(float* out, int maxFrames)
    {
        const auto now = Clock::now();
        // Never owe more than a quarter second, so a long stall cannot turn
        // into a burst of silence later.
        const auto limit = now - std::chrono::milliseconds(250);
        if (m_last < limit) m_last = limit;

        const double secs = std::chrono::duration<double>(now - m_last).count();
        const int n = static_cast<int>(std::min<double>(secs * m_sampleRate, maxFrames));
        if (n <= 0) return 0;
        std::fill(out, out + n, 0.0f);
        m_last += std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(static_cast<double>(n) / m_sampleRate));
        return n;
    }

private:
    int m_sampleRate{48000};
    Clock::time_point m_last{Clock::now()};
};
