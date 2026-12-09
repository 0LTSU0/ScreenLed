#pragma once

#ifdef _WIN32

#include "audio_capture.h"

#include <memory>

// WASAPI loopback capture of the default render device ("what you hear").
// Follows default-device changes and survives device removal.
class WindowsCapture : public AudioCapture {
public:
    WindowsCapture();
    ~WindowsCapture() override;

    bool start() override;
    void stop() override;
    int sampleRate() const override;
    int read(float* out, int maxFrames, int timeoutMs) override;

private:
    struct Impl;                    // keeps <windows.h> out of every includer
    std::unique_ptr<Impl> m_impl;
};

#endif // _WIN32
