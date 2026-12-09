#pragma once
#include <atomic>
#include <cstddef>
#include <functional>

// Shared contract for the independent Windows/Linux capture implementations.
// A capture implementation is generic knows nothing about the analyzer.
class AudioCapture {
public:
    static constexpr int sampleRate = 48000;
    using SamplesCallback = std::function<void(const float*, std::size_t frames)>;
    virtual ~AudioCapture() = default;

    // Blocking capture loop, called on the analyzer's worker thread.
    // Deliver interleaved float stereo L,R,L,R,... at sampleRate Hz.
    // The pointer is valid during the callback only; nullptr means silent frames.
    // Invoke callbacks synchronously on this thread; none may outlive run().
    // Return promptly when stopRequested is true; throw on capture failure.
    // The same object can be run again after its previous run has returned.
    virtual void run(const std::atomic<bool>& stopRequested,
        const SamplesCallback& onSamples) = 0;
};
