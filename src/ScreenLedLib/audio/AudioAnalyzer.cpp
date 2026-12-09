#include "AudioAnalyzer.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {
    // Detect bass onsets at audio rate. Rendering only consumes latched events,
    // so short kicks are not lost between UI frames.
    class Processor {
    public:
        static constexpr int sampleRate = AudioCapture::sampleRate;
        static constexpr int fftSize = 2048;
        static constexpr int hopSize = 512;
        using Settings = AudioAnalyzer::Settings;

        Processor() {
            for (int i = 0; i < fftSize; ++i) {
                window_[i] = 0.5f - 0.5f * std::cos(2.0f * pi * i / fftSize);
                windowEnergy_ += window_[i] * window_[i];
            }
        }

        void pushStereo(const float* samples, std::size_t frames) {
            const auto now = Clock::now();
            if (frames && lastPacket_ != Clock::time_point{} &&
                now - lastPacket_ > std::chrono::milliseconds(150)) {
                // Some backends send no silent frames while idle. Start with fresh
                // history after such a gap, so resuming music can trigger immediately.
                write_ = filled_ = sinceAnalysis_ = 0;
                fastPower_ = slowPower_ = 0.0f;
                armed_ = true;
                framesSinceBeat_ = sampleRate;
            }
            if (frames) lastPacket_ = now;
            Settings settings;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                settings = settings_;
            }
            for (std::size_t i = 0; i < frames; ++i) {
                // Keep channels separate until energy calculation: opposite-phase
                // stereo must not cancel. Channel position no longer affects the LEDs.
                left_[write_] = clean(samples ? samples[2 * i] : 0.0f);
                right_[write_] = clean(samples ? samples[2 * i + 1] : 0.0f);
                write_ = (write_ + 1) % fftSize;
                filled_ = std::min(filled_ + 1, fftSize);
                ++framesSinceBeat_;
                if (++sinceAnalysis_ >= hopSize && filled_ == fftSize) {
                    sinceAnalysis_ = 0;
                    detectBeat(settings);
                }
            }
            if (frames) {
                std::lock_guard<std::mutex> lock(mutex_);
                latest_.serial = beatSerial_;
                latest_.ageSeconds = float(framesSinceBeat_) / sampleRate;
                latest_.received = Clock::now();
            }
        }

        std::vector<rgbValue> render(float dtSeconds, const Settings& settings) {
            BeatSnapshot beat;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                settings_ = settings; // Applied by capture starting with its next packet.
                beat = latest_;
            }
            const float dt = safe(dtSeconds, 0.0f, 0.0f, 60.0f);
            const float release = safe(settings.releaseSeconds, 0.14f, 0.02f, 2.0f);
            pulse_ *= std::exp(-dt / release);
            if (beat.serial != renderedSerial_) {
                renderedSerial_ = beat.serial;
                // Account for both audio remaining in the packet and UI delay.
                // Old onsets from a long queued packet must not cause a late flash.
                const float age = beat.ageSeconds +
                    std::chrono::duration<float>(Clock::now() - beat.received).count();
                if (age < 0.150f)
                    pulse_ = std::max(pulse_, std::exp(-std::max(age, 0.0f) / release));
            }
            const float level = std::clamp(pulse_ * safe(settings.gain, 1.0f, 0.0f, 4.0f), 0.0f, 1.0f);
            auto scale = [level](int channel) {
                return int(std::lround(std::clamp(channel, 0, 255) * level));
                };
            const rgbValue color{ scale(settings.color.r), scale(settings.color.g), scale(settings.color.b) };
            std::vector<rgbValue> res(NUM_LED_SEGMENTS, rgbValue{});
            std::fill(res.begin(), res.end(), color);
            return res;
        }

    private:
        using Clock = std::chrono::steady_clock;
        static constexpr float pi = 3.14159265358979323846f;
        struct BeatSnapshot {
            std::uint64_t serial = 0;
            float ageSeconds = 0.0f;
            Clock::time_point received{};
        };
        static float safe(float value, float fallback, float low, float high) {
            return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
        }
        static float clean(float x) { return safe(x, 0.0f, -1.0f, 1.0f); }

        // In-place radix-2 FFT: no external DSP dependency.
        static void fft(std::array<std::complex<float>, fftSize>& a) {
            for (int i = 1, j = 0; i < fftSize; ++i) {
                int bit = fftSize >> 1;
                for (; j & bit; bit >>= 1) j ^= bit;
                j ^= bit;
                if (i < j) std::swap(a[i], a[j]);
            }
            for (int len = 2; len <= fftSize; len <<= 1) {
                const auto step = std::polar(1.0f, -2.0f * pi / len);
                for (int i = 0; i < fftSize; i += len) {
                    std::complex<float> w(1, 0);
                    for (int j = 0; j < len / 2; ++j) {
                        const auto u = a[i + j];
                        const auto v = a[i + j + len / 2] * w;
                        a[i + j] = u + v;
                        a[i + j + len / 2] = u - v;
                        w *= step;
                    }
                }
            }
        }

        void detectBeat(const Settings& settings) {
            float bassPower = 0.0f;
            for (int ch = 0; ch < 2; ++ch) {
                const auto& input = ch == 0 ? left_ : right_;
                for (int i = 0; i < fftSize; ++i)
                    spectrum_[i] = input[(write_ + i) % fftSize] * window_[i];
                fft(spectrum_);
                // Average the two channels' one-sided powers, corrected for window energy.
                const float scale = 1.0f / (fftSize * windowEnergy_);
                for (int k = 1; k < fftSize / 2; ++k) {
                    const float hz = float(k * sampleRate) / fftSize;
                    if (hz >= 40.0f && hz <= 180.0f)
                        bassPower += std::norm(spectrum_[k]) * scale;
                }
            }

            constexpr float hopSeconds = float(hopSize) / sampleRate;
            const float previousFast = fastPower_;
            fastPower_ += (1.0f - std::exp(-hopSeconds / 0.015f)) * (bassPower - fastPower_);
            const float gate = std::pow(10.0f, safe(settings.noiseFloorDb, -50.0f, -100.0f, 0.0f) / 10.0f);
            const float threshold = safe(settings.beatThreshold, 1.6f, 1.05f, 10.0f);
            const float minimumGap = safe(settings.minBeatInterval, 0.18f, 0.06f, 2.0f);

            // Re-arm only after the onset has subsided, not just when a timer expires.
            if (fastPower_ < slowPower_ * 1.1f || fastPower_ < gate)
                armed_ = true;
            const bool rising = fastPower_ - previousFast > std::max(gate * 0.1f, fastPower_ * 0.06f);
            if (armed_ && rising && fastPower_ > gate &&
                fastPower_ > slowPower_ * threshold &&
                float(framesSinceBeat_) / sampleRate >= minimumGap) {
                ++beatSerial_;
                framesSinceBeat_ = 0;
                armed_ = false;
            }
            // Compare against the history BEFORE incorporating the current kick.
            slowPower_ += (1.0f - std::exp(-hopSeconds / 0.60f)) * (fastPower_ - slowPower_);
        }

        std::array<float, fftSize> left_{}, right_{}, window_{};
        std::array<std::complex<float>, fftSize> spectrum_{};
        int write_ = 0, filled_ = 0, sinceAnalysis_ = 0;
        float windowEnergy_ = 0.0f, fastPower_ = 0.0f, slowPower_ = 0.0f;
        bool armed_ = true;
        std::uint64_t framesSinceBeat_ = sampleRate, beatSerial_ = 0;
        Clock::time_point lastPacket_{};
        std::mutex mutex_;
        Settings settings_{};
        BeatSnapshot latest_{};
        // Render-thread-only state:
        std::uint64_t renderedSerial_ = 0;
        float pulse_ = 0.0f;
    };

} // namespace

struct AudioAnalyzer::Impl {
    using Clock = std::chrono::steady_clock;
    std::unique_ptr<AudioCapture> capture;
    std::unique_ptr<Processor> processor = std::make_unique<Processor>();
    std::atomic<bool> stopRequested{ false };
    std::atomic<bool> running{ false };
    mutable std::mutex errorMutex;
    std::string lastError;
    Clock::time_point lastRender = Clock::now();
    std::thread worker;

    explicit Impl(std::unique_ptr<AudioCapture> source) : capture(std::move(source)) {
        if (!capture) throw std::invalid_argument("AudioAnalyzer requires a capture instance");
    }
    ~Impl() { stop(); }

    void start() {
        if (running.load()) return;
        // A failed/finished worker must be joined before replacing its thread/state.
        if (worker.joinable()) worker.join();
        processor = std::make_unique<Processor>();
        {
            std::lock_guard<std::mutex> lock(errorMutex);
            lastError.clear();
        }
        stopRequested.store(false);
        lastRender = Clock::now();
        running.store(true);
        try {
            worker = std::thread([this] {
                try {
                    capture->run(stopRequested, [this](const float* data, std::size_t frames) {
                        processor->pushStereo(data, frames);
                        });
                }
                catch (const std::exception& e) {
                    std::lock_guard<std::mutex> lock(errorMutex);
                    lastError = e.what();
                }
                catch (...) {
                    std::lock_guard<std::mutex> lock(errorMutex);
                    lastError = "Unknown capture error";
                }
                running.store(false);
                });
        }
        catch (...) {
            running.store(false);
            throw;
        }
    }
    void stop() {
        stopRequested.store(true);
        if (worker.joinable()) worker.join();
    }
};

AudioAnalyzer::AudioAnalyzer(std::unique_ptr<AudioCapture> capture)
    : impl_(std::make_unique<Impl>(std::move(capture))) {
}
AudioAnalyzer::~AudioAnalyzer() = default;
void AudioAnalyzer::start() { impl_->start(); }
void AudioAnalyzer::stop() { impl_->stop(); }
std::string AudioAnalyzer::error() const {
    std::lock_guard<std::mutex> lock(impl_->errorMutex);
    return impl_->lastError;
}
std::vector<rgbValue> AudioAnalyzer::analyze() { return analyze(Settings{}); }
std::vector<rgbValue> AudioAnalyzer::analyze(const Settings& settings) {
    const auto now = Impl::Clock::now();
    const float dt = std::chrono::duration<float>(now - impl_->lastRender).count();
    impl_->lastRender = now;
    return impl_->processor->render(dt, settings);
}
std::vector<rgbValue> AudioAnalyzer::analyze(float dtSeconds) {
    return analyze(dtSeconds, Settings{});
}
std::vector<rgbValue> AudioAnalyzer::analyze(float dtSeconds, const Settings& settings) {
    impl_->lastRender = Impl::Clock::now();
    return impl_->processor->render(dtSeconds, settings);
}
