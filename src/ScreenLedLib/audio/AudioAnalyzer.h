#pragma once
#include "AudioCapture.h"
#include <memory>
#include <string>
#include <vector>
#include "../Commons.h"

// Owns capture, a worker thread, bass-onset detection and a whole-strip beat pulse.
// Use start(), stop(), and analyze() on one owner/UI thread.
class AudioAnalyzer {
public:
    struct Settings {
        float gain = 1.0f;              // Flash brightness, 0..1 (larger values saturate).
        float width = 1.25f;            // Legacy spatial setting; unused in beat mode.
        float attackSeconds = 0.025f;   // Legacy setting; beat flashes now attack immediately.
        float releaseSeconds = 0.140f;  // Exponential flash decay.
        float noiseFloorDb = -50.0f;    // Minimum bass RMS, relative to full scale.
        bool reverseStrip = false;     // Legacy spatial setting; unused in beat mode.
        float beatThreshold = 1.6f;     // Bass-power / recent average ratio. Lower = more sensitive.
        float minBeatInterval = 0.180f; // Seconds; suppresses multiple triggers per kick.
        rgbValue color{ 255, 100, 30 };    // One stable color for all 20 segments.
    };

    // Transfers ownership; nullptr is rejected. Does not start capture yet.
    explicit AudioAnalyzer(std::unique_ptr<AudioCapture> capture);
    ~AudioAnalyzer(); // Stops and joins capture automatically.
    AudioAnalyzer(const AudioAnalyzer&) = delete;
    AudioAnalyzer& operator=(const AudioAnalyzer&) = delete;

    void start(); // Asynchronous; idempotent while running. Restart clears old audio/error.
    void stop();  // Idempotent; joins the worker before returning.
    std::string error() const; // Thread-safe. Empty means no failure reported.

    // Call around 60 Hz. Elapsed time is measured internally.
    std::vector<rgbValue> analyze();
    std::vector<rgbValue> analyze(const Settings& settings);

    // Optional explicit timing, e.g. for a fixed-step application or tests.
    std::vector<rgbValue> analyze(float dtSeconds);
    std::vector<rgbValue> analyze(float dtSeconds, const Settings& settings);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
