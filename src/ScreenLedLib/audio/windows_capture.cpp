#ifdef _WIN32

#include "windows_capture.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "winmm.lib")
#endif

namespace {

using Clock = std::chrono::steady_clock;

template <class T>
void safeRelease(T*& p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

} // namespace

struct WindowsCapture::Impl {
    bool started = false;
    bool comInitialized = false;
    bool timerRaised = false;

    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* capture = nullptr;

    bool opened = false;
    std::wstring deviceId;

    int sampleRate = 48000;
    int channels = 2;
    int bitsPerSample = 32;
    int bytesPerSample = 4;
    bool isFloat = true;

    std::vector<float> backlog; // mono samples converted but not yet handed out
    size_t backlogPos = 0;

    SilenceClock silence;
    Clock::time_point nextOpenAttempt{};
    Clock::time_point nextDeviceCheck{};

    // ---------------------------------------------------------------- setup
    bool start()
    {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        // S_OK / S_FALSE: we must balance with CoUninitialize.
        // RPC_E_CHANGED_MODE: thread already runs COM in another mode; usable, but not ours to undo.
        comInitialized = SUCCEEDED(hr);
        if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return false;

        // Default timer resolution is ~15 ms, which would make our 2 ms polling sleeps jittery.
        timerRaised = (timeBeginPeriod(1) == TIMERR_NOERROR);

        silence.reset(sampleRate);
        started = true;
        return true;
    }

    void stop()
    {
        close();
        safeRelease(enumerator);
        if (timerRaised) {
            timeEndPeriod(1);
            timerRaised = false;
        }
        if (comInitialized) {
            CoUninitialize();
            comInitialized = false;
        }
        started = false;
    }

    // --------------------------------------------------------------- device
    void close()
    {
        if (client && opened) client->Stop();
        safeRelease(capture);
        safeRelease(client);
        safeRelease(device);
        opened = false;
        backlog.clear();
        backlogPos = 0;
    }

    std::wstring defaultDeviceId()
    {
        std::wstring id;
        if (!enumerator) return id;
        IMMDevice* dev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev) {
            LPWSTR raw = nullptr;
            if (SUCCEEDED(dev->GetId(&raw)) && raw) {
                id = raw;
                CoTaskMemFree(raw);
            }
            dev->Release();
        }
        return id;
    }

    bool open()
    {
        close();

        if (!enumerator) {
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                        __uuidof(IMMDeviceEnumerator),
                                        reinterpret_cast<void**>(&enumerator))))
                return false;
        }

        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) {
            close();
            return false;
        }

        LPWSTR rawId = nullptr;
        if (SUCCEEDED(device->GetId(&rawId)) && rawId) {
            deviceId = rawId;
            CoTaskMemFree(rawId);
        }

        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(&client)))) {
            close();
            return false;
        }

        WAVEFORMATEX* fmt = nullptr;
        if (FAILED(client->GetMixFormat(&fmt)) || !fmt) {
            close();
            return false;
        }

        channels = fmt->nChannels;
        sampleRate = static_cast<int>(fmt->nSamplesPerSec);
        bitsPerSample = fmt->wBitsPerSample;
        bytesPerSample = bitsPerSample / 8;

        // The shared-mode mix format is float32 on every current Windows, but handle PCM too.
        std::uint16_t tag = fmt->wFormatTag;
        if (tag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22)
            tag = static_cast<std::uint16_t>(
                reinterpret_cast<WAVEFORMATEXTENSIBLE*>(fmt)->SubFormat.Data1);
        isFloat = (tag == WAVE_FORMAT_IEEE_FLOAT);

        const bool supported =
            channels >= 1 &&
            ((isFloat && bitsPerSample == 32) ||
             (tag == WAVE_FORMAT_PCM && (bitsPerSample == 16 || bitsPerSample == 24 || bitsPerSample == 32)));

        HRESULT hr = E_FAIL;
        if (supported) {
            // 100 ms buffer, in 100 ns units. Loopback = capture what the device renders.
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                                    1000000, 0, fmt, nullptr);
        }
        CoTaskMemFree(fmt);
        if (FAILED(hr)) {
            close();
            return false;
        }

        if (FAILED(client->GetService(__uuidof(IAudioCaptureClient),
                                      reinterpret_cast<void**>(&capture))) ||
            FAILED(client->Start())) {
            close();
            return false;
        }

        opened = true;
        silence.reset(sampleRate);
        return true;
    }

    // ------------------------------------------------------------- reading
    float sampleAt(const BYTE* p) const
    {
        if (isFloat) {
            float f;
            std::memcpy(&f, p, sizeof(f));
            return f;
        }
        switch (bitsPerSample) {
        case 16: {
            std::int16_t v;
            std::memcpy(&v, p, sizeof(v));
            return static_cast<float>(v) / 32768.0f;
        }
        case 24: {
            std::int32_t v = (static_cast<std::int32_t>(p[0]) << 8) |
                             (static_cast<std::int32_t>(p[1]) << 16) |
                             (static_cast<std::int32_t>(p[2]) << 24);
            return static_cast<float>(v >> 8) / 8388608.0f;
        }
        default: {
            std::int32_t v;
            std::memcpy(&v, p, sizeof(v));
            return static_cast<float>(static_cast<double>(v) / 2147483648.0);
        }
        }
    }

    void appendPacket(const BYTE* data, UINT32 frames, DWORD flags)
    {
        const size_t old = backlog.size();
        backlog.resize(old + frames, 0.0f);
        if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) return;

        const float inv = 1.0f / static_cast<float>(channels);
        const size_t frameBytes = static_cast<size_t>(bytesPerSample) * channels;
        for (UINT32 f = 0; f < frames; ++f) {
            const BYTE* p = data + f * frameBytes;
            float sum = 0.0f;
            for (int c = 0; c < channels; ++c) sum += sampleAt(p + c * bytesPerSample);
            backlog[old + f] = sum * inv;
        }
    }

    // Returns false if the device was lost.
    bool pullPackets()
    {
        for (;;) {
            UINT32 packetFrames = 0;
            if (FAILED(capture->GetNextPacketSize(&packetFrames))) return false;
            if (packetFrames == 0) return true;

            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            const HRESULT hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) return true;
            if (FAILED(hr)) return false;

            appendPacket(data, frames, flags);
            capture->ReleaseBuffer(frames);
        }
    }

    int serveBacklog(float* out, int maxFrames)
    {
        const size_t avail = backlog.size() - backlogPos;
        if (avail == 0) return 0;
        const size_t n = std::min<size_t>(avail, static_cast<size_t>(maxFrames));
        std::memcpy(out, backlog.data() + backlogPos, n * sizeof(float));
        backlogPos += n;
        if (backlogPos == backlog.size()) {
            backlog.clear();
            backlogPos = 0;
        }
        silence.realDataArrived();
        return static_cast<int>(n);
    }

    int read(float* out, int maxFrames, int timeoutMs)
    {
        const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);

        for (;;) {
            const auto now = Clock::now();

            if (!opened) {
                if (now >= nextOpenAttempt && !open())
                    nextOpenAttempt = Clock::now() + std::chrono::seconds(1);
            } else if (now >= nextDeviceCheck) {
                nextDeviceCheck = now + std::chrono::seconds(1);
                const std::wstring current = defaultDeviceId();
                if (!current.empty() && current != deviceId) {
                    close(); // default output changed (headphones plugged in, etc.)
                    nextOpenAttempt = now;
                    continue;
                }
            }

            if (opened) {
                if (!pullPackets()) { // AUDCLNT_E_DEVICE_INVALIDATED and friends
                    close();
                    nextOpenAttempt = Clock::now() + std::chrono::milliseconds(200);
                } else if (const int n = serveBacklog(out, maxFrames); n > 0) {
                    return n;
                }
            }

            if (Clock::now() >= deadline) break;
            Sleep(2);
        }

        // No packets: either nothing is playing or there is no device. Both mean silence.
        return silence.take(out, maxFrames);
    }
};

WindowsCapture::WindowsCapture() : m_impl(std::make_unique<Impl>()) {}

WindowsCapture::~WindowsCapture()
{
    if (m_impl && m_impl->started) m_impl->stop();
}

bool WindowsCapture::start() { return m_impl->start(); }
void WindowsCapture::stop() { m_impl->stop(); }
int WindowsCapture::sampleRate() const { return m_impl->sampleRate; }
int WindowsCapture::read(float* out, int maxFrames, int timeoutMs)
{
    return m_impl->read(out, maxFrames, timeoutMs);
}

#endif // _WIN32
