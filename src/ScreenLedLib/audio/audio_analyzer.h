#pragma once

#include "audio_capture.h"
#include "Commons.h"

#include <chrono>
#include <complex>
#include <cstddef>
#include <memory>
#include <vector>
#include <mutex>

#include "fft.h" 

// All the knobs that decide how the strip looks. Defaults are tuned for music.
struct AnalyzerConfig {
    int    segments = 20;          // number of rgbValues per frame
    double fps = 60.0;             // analysis frames per second
    bool   mirror = true;         // true: bass in the middle, treble at both ends
    bool   useHueGradient = false; // true: output colors are hue gradiant purple->red. false: use colors from display capture

    // Frequency mapping
    double minFreqHz = 35.0;
    double maxFreqHz = 16000.0;
    double tiltDbPerOctave = 3.0;  // lift above 1 kHz; music rolls off ~4 dB/oct up there

    // Level mapping (dB, relative to a full-scale sine = 0 dB)
    double rangeDb = 40.0;         // how far below the loudest band still shows up
    double minRefDb = -30.0;       // AGC floor: audio quieter than this is shown dim, not boosted
    double agcReleaseDbPerSec = 2.5;

    // Motion
    double attackMs = 8.0;         // rises almost instantly so kicks hit
    double releaseLowMs = 170.0;   // bass falls slowly...
    double releaseHighMs = 70.0;   // ...treble falls fast

    // Color
    double hueStartDeg = 0.0;      // lowest band: red
    double hueEndDeg = 270.0;      // highest band: violet
    double outputGamma = 2.0;      // LEDs are linear, eyes are not
    double peakDesaturation = 0.35;// loudest moments push toward white
    double maxBrightness = 1.0;    // global dimmer, 0..1
};

// Pulls audio from an AudioCapture and turns it into one rgbValue per segment.
class AudioAnalyzer {
public:
    explicit AudioAnalyzer(std::unique_ptr<AudioCapture> capture, AnalyzerConfig cfg = {});
    ~AudioAnalyzer();

    // Call from the thread that will call nextFrame().
    bool start();
    void stop();
    bool failed() const { return m_failed; }
    void updateColorPalette(rgbAnalysisResult screenCapAnalRes);

    // Blocks up to `timeout` for the next frame (~60/s). Returns false on timeout/failure.
    bool nextFrame(rgbAnalysisResult& out, std::chrono::milliseconds timeout);

    // --- Lower level API (also what the tests drive directly) ---
    void configure(int sampleRate);                    // (re)build tables, reset state
    void feed(const float* mono, std::size_t n);       // append samples
    bool frameReady() const { return m_pending >= m_hop; }
    void computeFrame(rgbAnalysisResult& out);         // consumes one hop of samples

    // Smoothed 0..1 level per frequency band after the last computeFrame().
    const std::vector<double>& levels() const { return m_env; }
    double agcReferenceDb() const { return m_refDb; }
    const std::vector<double>& bandCenters() const { return m_centerHz; }

private:
    struct Resolution {
        std::size_t n = 0;
        double binHz = 0;
        double sumW = 0;
        std::vector<double> window;
        std::vector<double> power;                      // n/2 + 1 bins, 1.0 = full-scale sine
        std::vector<std::complex<double>> buf;
        std::unique_ptr<FFT> fft;
    };
    struct Band {
        int res = 0;               // index into m_res
        double loBin = 0, hiBin = 0;
        double centerHz = 0;
        double tiltPower = 1;      // linear power multiplier
        double releaseMs = 100;
    };

    void updateSpectrum(Resolution& r);
    double integrate(const Resolution& r, double loBin, double hiBin) const;
    rgbValue colorFor(int bandIndex, double level) const;
    rgbValue colorFor(int bandIndex, double level,  rgbValue segmentColor) const;
    std::vector<rgbValue> m_colorPalette;

    std::unique_ptr<AudioCapture> m_capture;
    AnalyzerConfig m_cfg;

    int m_sampleRate = 0;
    std::size_t m_hop = 800;
    std::size_t m_pending = 0;
    bool m_failed = false;

    std::vector<Resolution> m_res;      // [0] long window for bass, [1] short window for the rest
    std::vector<Band> m_bands;
    std::vector<double> m_centerHz;
    std::vector<float> m_ring;          // last max(window) samples, circular
    std::size_t m_ringPos = 0;
    std::vector<float> m_readBuf;
    mutable std::mutex m_colorLock;

    std::vector<double> m_env;          // smoothed level per band
    std::vector<double> m_dbScratch;
    double m_refDb = -30.0;
};
