#pragma once

#ifndef _WIN32

#include "audio_capture.h"

#include <memory>

// Records the monitor source of the default output sink ("what you hear") through
// the PulseAudio client API. PipeWire systems expose the same API via pipewire-pulse,
// so this works on both. Follows default-sink changes and reconnects if the server restarts.
class LinuxCapture : public AudioCapture {
public:
    LinuxCapture();
    ~LinuxCapture() override;

    bool start() override;
    void stop() override;
    int sampleRate() const override;
    int read(float* out, int maxFrames, int timeoutMs) override;

private:
    struct Impl;                    // keeps <pulse/pulseaudio.h> out of every includer
    std::unique_ptr<Impl> m_impl;
};

#endif // !_WIN32
