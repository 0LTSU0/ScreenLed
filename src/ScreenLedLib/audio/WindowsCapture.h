#pragma once
#include "AudioCapture.h"

// Captures the default multimedia playback endpoint using WASAPI loopback.
// Compile WindowsCapture.cpp on Windows only.
class WindowsCapture final : public AudioCapture {
public:
    void run(const std::atomic<bool>& stopRequested,
        const SamplesCallback& onSamples) override;
};
