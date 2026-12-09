#pragma once
#include "AudioCapture.h"
#include <string>
#include <utility>

// Captures a PulseAudio / pipewire-pulse playback monitor.
// Compile LinuxCapture.cpp on Linux only.
class LinuxCapture final : public AudioCapture {
public:
    // Empty selects @DEFAULT_MONITOR@. Otherwise supply a monitor source name.
    explicit LinuxCapture(std::string source = {}) : source_(std::move(source)) {}
    void run(const std::atomic<bool>& stopRequested,
             const SamplesCallback& onSamples) override;
private:
    std::string source_;
};
