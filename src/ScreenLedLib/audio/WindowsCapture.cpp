#include "WindowsCapture.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <chrono>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
    void check(HRESULT hr, const char* operation) {
        if (FAILED(hr)) {
            std::ostringstream s;
            s << operation << " failed: HRESULT 0x" << std::hex
                << static_cast<unsigned long>(hr);
            throw std::runtime_error(s.str());
        }
    }
    struct ComApartment {
        ComApartment() { check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "CoInitializeEx"); }
        ~ComApartment() { CoUninitialize(); }
    };
}

void WindowsCapture::run(const std::atomic<bool>& stopRequested, const SamplesCallback& onSamples) {
    ComApartment apartment;
    using Microsoft::WRL::ComPtr;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        IID_PPV_ARGS(enumerator.GetAddressOf())), "Create enumerator");
    check(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, device.GetAddressOf()),
        "Get default playback endpoint");
    check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(client.GetAddressOf())), "Activate audio client");

    // Ask the shared audio engine to convert its mix to float stereo at 48 kHz.
    // Do not reinterpret the endpoint's native mix format as float stereo.
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 2;
    format.nSamplesPerSec = AudioCapture::sampleRate;
    format.wBitsPerSample = 32;
    format.nBlockAlign = 2 * sizeof(float);
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
        | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, &format, nullptr),
        "Initialize stereo loopback"); // Requested buffer: 100 ms; poll every 5 ms.
    check(client->GetService(IID_PPV_ARGS(capture.GetAddressOf())), "Get capture service");
    check(client->Start(), "Start capture");
    struct StopClient {
        IAudioClient* p;
        ~StopClient() { p->Stop(); }
    } stopClient{ client.Get() };

    std::vector<float> copy;
    while (!stopRequested.load()) {
        UINT32 available = 0;
        check(capture->GetNextPacketSize(&available), "GetNextPacketSize");
        while (available && !stopRequested.load()) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD packetFlags = 0;
            check(capture->GetBuffer(&data, &frames, &packetFlags, nullptr, nullptr), "GetBuffer");
            // Release the WASAPI buffer before doing FFT work.
            struct ReleasePacket {
                IAudioCaptureClient* p;
                UINT32 frames;
                bool released = false;
                ~ReleasePacket() { if (!released) p->ReleaseBuffer(frames); }
            } packet{ capture.Get(), frames };
            const bool silent = (packetFlags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
            if (!silent) {
                copy.resize(std::size_t(frames) * 2);
                std::memcpy(copy.data(), data, copy.size() * sizeof(float));
            }
            const HRESULT released = capture->ReleaseBuffer(frames);
            packet.released = true;
            check(released, "ReleaseBuffer");
            onSamples(silent ? nullptr : copy.data(), frames);
            check(capture->GetNextPacketSize(&available), "GetNextPacketSize");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

