#include "audio_analyzer.h"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kHannEnbw = 1.5;          // equivalent noise bandwidth of a Hann window, in bins
constexpr double kCrossoverHz = 350.0;     // below: long window (bass detail), above: short window (snappy)

std::size_t nextPow2(double v)
{
    std::size_t n = 256;
    while (static_cast<double>(n) < v) n <<= 1;
    return n;
}

double smoothstep(double e0, double e1, double x)
{
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

void hsvToRgb(double h, double s, double v, double& r, double& g, double& b)
{
    h = std::fmod(h, 360.0);
    if (h < 0) h += 360.0;
    const double c = v * s;
    const double x = c * (1.0 - std::fabs(std::fmod(h / 60.0, 2.0) - 1.0));
    const double m = v - c;
    double rr = 0, gg = 0, bb = 0;
    if (h < 60)       { rr = c; gg = x; }
    else if (h < 120) { rr = x; gg = c; }
    else if (h < 180) { gg = c; bb = x; }
    else if (h < 240) { gg = x; bb = c; }
    else if (h < 300) { rr = x; bb = c; }
    else              { rr = c; bb = x; }
    r = rr + m;
    g = gg + m;
    b = bb + m;
}

std::uint8_t toByte(double v)
{
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
}

} // namespace

// ---------------------------------------------------------------------------

AudioAnalyzer::AudioAnalyzer(std::unique_ptr<AudioCapture> capture, AnalyzerConfig cfg)
    : m_capture(std::move(capture)), m_cfg(cfg)
{
    m_readBuf.resize(2048);
    if (m_cfg.segments < 1) m_cfg.segments = 1;
}

AudioAnalyzer::~AudioAnalyzer() = default;

bool AudioAnalyzer::start()
{
    m_failed = false;
    if (!m_capture || !m_capture->start()) {
        m_failed = true;
        return false;
    }
    configure(m_capture->sampleRate());
    return true;
}

void AudioAnalyzer::stop()
{
    if (m_capture) m_capture->stop();
}

void AudioAnalyzer::configure(int sampleRate)
{
    m_sampleRate = std::max(8000, sampleRate);
    const double sr = m_sampleRate;
    m_hop = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(sr / m_cfg.fps)));
    m_pending = 0;

    // Two analysis resolutions: ~80 ms window for bass (a kick at 50 Hz needs fine bins),
    // ~20 ms window for everything above (so hi-hats and snares react immediately).
    m_res.clear();
    m_res.resize(2);
    const std::size_t sizes[2] = {nextPow2(sr * 0.080), nextPow2(sr * 0.020)};
    for (int i = 0; i < 2; ++i) {
        Resolution& r = m_res[i];
        r.n = sizes[i];
        r.binHz = sr / static_cast<double>(r.n);
        r.fft = std::make_unique<FFT>(r.n);
        r.window.resize(r.n);
        r.sumW = 0;
        for (std::size_t k = 0; k < r.n; ++k) {
            r.window[k] = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(k) / static_cast<double>(r.n));
            r.sumW += r.window[k];
        }
        r.power.assign(r.n / 2 + 1, 0.0);
        r.buf.assign(r.n, {});
    }

    m_ring.assign(m_res[0].n, 0.0f);
    m_ringPos = 0;

    // Log-spaced bands. In mirror mode we only compute half and reflect them around the middle.
    const int S = m_cfg.segments;
    const int nBands = m_cfg.mirror ? (S + 1) / 2 : S;
    const double fMin = m_cfg.minFreqHz;
    const double fMax = std::min(m_cfg.maxFreqHz, 0.45 * sr);

    m_bands.assign(nBands, {});
    m_centerHz.assign(nBands, 0.0);
    for (int b = 0; b < nBands; ++b) {
        const double f0 = fMin * std::pow(fMax / fMin, static_cast<double>(b) / nBands);
        const double f1 = fMin * std::pow(fMax / fMin, static_cast<double>(b + 1) / nBands);
        Band& band = m_bands[b];
        band.centerHz = std::sqrt(f0 * f1);
        band.res = band.centerHz < kCrossoverHz ? 0 : 1;
        band.loBin = f0 / m_res[band.res].binHz;
        band.hiBin = f1 / m_res[band.res].binHz;

        const double octAbove1k = std::max(0.0, std::log2(band.centerHz / 1000.0));
        band.tiltPower = std::pow(10.0, m_cfg.tiltDbPerOctave * octAbove1k / 10.0);

        const double t = (b + 0.5) / nBands;
        band.releaseMs = m_cfg.releaseLowMs + (m_cfg.releaseHighMs - m_cfg.releaseLowMs) * t;
        m_centerHz[b] = band.centerHz;
    }

    m_env.assign(nBands, 0.0);
    m_dbScratch.assign(nBands, -200.0);
    m_refDb = m_cfg.minRefDb;
}

void AudioAnalyzer::feed(const float* mono, std::size_t n)
{
    if (m_ring.empty()) return;
    const std::size_t R = m_ring.size();
    for (std::size_t i = 0; i < n; ++i) {
        m_ring[m_ringPos] = mono[i];
        if (++m_ringPos == R) m_ringPos = 0;
    }
    m_pending += n;
}

bool AudioAnalyzer::nextFrame(rgbAnalysisResult& out, std::chrono::milliseconds timeout)
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + timeout;

    for (;;) {
        if (frameReady()) {
            computeFrame(out);
            return true;
        }

        const auto now = Clock::now();
        if (now >= deadline) return false;
        const int waitMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());

        const int n = m_capture->read(m_readBuf.data(), static_cast<int>(m_readBuf.size()), waitMs);
        if (n < 0) {
            m_failed = true;
            return false;
        }
        if (m_capture->sampleRate() != m_sampleRate) configure(m_capture->sampleRate());
        if (n > 0) feed(m_readBuf.data(), static_cast<std::size_t>(n));
    }
}

void AudioAnalyzer::updateSpectrum(Resolution& r)
{
    const std::size_t R = m_ring.size();
    std::size_t idx = (m_ringPos + R - r.n) % R; // oldest sample of the window

    double mean = 0.0;
    for (std::size_t i = 0, j = idx; i < r.n; ++i) {
        mean += m_ring[j];
        if (++j == R) j = 0;
    }
    mean /= static_cast<double>(r.n);

    for (std::size_t i = 0; i < r.n; ++i) {
        r.buf[i] = (static_cast<double>(m_ring[idx]) - mean) * r.window[i];
        if (++idx == R) idx = 0;
    }
    r.fft->forward(r.buf.data());

    // Normalize so a full-scale sine sums to exactly 1.0 across its bins (= 0 dB).
    const double scale = 2.0 / r.sumW;
    for (std::size_t k = 0; k <= r.n / 2; ++k) {
        const double a = std::abs(r.buf[k]) * scale;
        r.power[k] = a * a / kHannEnbw;
    }
}

// Total power in [loBin, hiBin] of a spectrum, treating the bins as a piecewise-linear
// density. Works for bands narrower than one bin, which the lowest bands are.
double AudioAnalyzer::integrate(const Resolution& r, double loBin, double hiBin) const
{
    const double top = static_cast<double>(r.n / 2);
    loBin = std::max(loBin, 0.0);
    hiBin = std::min(hiBin, top);
    if (hiBin <= loBin) return 0.0;

    const int steps = std::clamp(static_cast<int>(std::ceil((hiBin - loBin) * 2.0)), 1, 256);
    const double dx = (hiBin - loBin) / steps;
    double sum = 0.0;
    for (int i = 0; i < steps; ++i) {
        const double x = loBin + (i + 0.5) * dx;
        const std::size_t k = static_cast<std::size_t>(x);
        const double frac = x - static_cast<double>(k);
        const std::size_t k1 = std::min<std::size_t>(k + 1, r.n / 2);
        sum += (r.power[k] * (1.0 - frac) + r.power[k1] * frac) * dx;
    }
    return sum;
}

rgbValue AudioAnalyzer::colorFor(int bandIndex, double level) const
{
    const int nB = static_cast<int>(m_bands.size());
    const double pos = nB > 1 ? static_cast<double>(bandIndex) / (nB - 1) : 0.0;
    const double hue = m_cfg.hueStartDeg + (m_cfg.hueEndDeg - m_cfg.hueStartDeg) * pos;

    const double value = std::pow(level, m_cfg.outputGamma) * m_cfg.maxBrightness;
    const double sat = 1.0 - m_cfg.peakDesaturation * smoothstep(0.75, 1.0, level);

    double r, g, b;
    hsvToRgb(hue, sat, value, r, g, b);

    rgbValue out;
    out.r = toByte(r);
    out.g = toByte(g);
    out.b = toByte(b);
    return out;
}

rgbValue AudioAnalyzer::colorFor(int bandIndex, double level, rgbValue segmentColor) const
{
    // Audio-dependent brightness.
    const double value =
        std::pow(level, m_cfg.outputGamma) * m_cfg.maxBrightness;

    // Peak desaturation.
    const double sat =
        1.0 - m_cfg.peakDesaturation * smoothstep(0.75, 1.0, level);

    // Desaturate toward white.
    const double peak = std::max({segmentColor.r, segmentColor.g, segmentColor.b});

    const double r = (peak + (segmentColor.r - peak) * sat) / 255.0 * value;
    const double g = (peak + (segmentColor.g - peak) * sat) / 255.0 * value;
    const double b = (peak + (segmentColor.b - peak) * sat) / 255.0 * value;

    rgbValue out;
    out.r = toByte(r);
    out.g = toByte(g);
    out.b = toByte(b);

    return out;
}

void AudioAnalyzer::computeFrame(rgbAnalysisResult& out)
{
    // If we fell behind, skip ahead rather than replaying old audio, but keep the
    // smoothing time constants honest by using the real elapsed time.
    std::size_t elapsed = m_hop;
    if (m_pending > 3 * m_hop) elapsed = m_pending;
    m_pending = m_pending >= elapsed ? m_pending - elapsed : 0;
    const double dt = std::clamp(static_cast<double>(elapsed) / m_sampleRate, 0.001, 0.25);

    for (Resolution& r : m_res) updateSpectrum(r);

    // Band power in dB (with the high-frequency tilt applied).
    const int nB = static_cast<int>(m_bands.size());
    double frameMaxDb = -200.0;
    for (int b = 0; b < nB; ++b) {
        const Band& band = m_bands[b];
        const double p = integrate(m_res[band.res], band.loBin, band.hiBin) * band.tiltPower;
        const double db = 10.0 * std::log10(p + 1e-12);
        m_dbScratch[b] = db;
        frameMaxDb = std::max(frameMaxDb, db);
    }

    // Automatic gain: the reference follows the loudest band up instantly and decays slowly,
    // never dropping below minRefDb so near-silence is not blown up into full brightness.
    m_refDb = std::max(m_refDb - m_cfg.agcReleaseDbPerSec * dt, frameMaxDb);
    m_refDb = std::max(m_refDb, m_cfg.minRefDb);

    // dB -> 0..1, then fast attack / slow release per band.
    const double floorDb = m_refDb - m_cfg.rangeDb;
    const double attackA = 1.0 - std::exp(-dt / (m_cfg.attackMs / 1000.0));
    for (int b = 0; b < nB; ++b) {
        const double target = std::clamp((m_dbScratch[b] - floorDb) / m_cfg.rangeDb, 0.0, 1.0);
        const double releaseA = 1.0 - std::exp(-dt / (m_bands[b].releaseMs / 1000.0));
        const double a = target > m_env[b] ? attackA : releaseA;
        m_env[b] += (target - m_env[b]) * a;
    }

    // Bands -> segments.
    const int S = m_cfg.segments;
    out.rgb_values.resize(S);
    std::lock_guard lock(m_colorLock);
    for (int i = 0; i < S; ++i) {
        const int band = m_cfg.mirror
                             ? static_cast<int>(std::floor(std::fabs(i - (S - 1) / 2.0)))
                             : i;
        
        if (m_cfg.useHueGradient || m_colorPalette.empty() || m_colorPalette.size() != S)
        {
            if (!m_cfg.useHueGradient)
            {
                std::cerr << "useHueGradient is true but m_colorPalette does not have expected content. Is empty: " << m_colorPalette.empty() << ". Falling back to gradient" << std::endl;
            }
            out.rgb_values[i] = colorFor(band, m_env[band]);
        } else {
            out.rgb_values[i] = colorFor(band, m_env[band], m_colorPalette.at(i));
        }
        
    }
    out.source_ss_timestamp = std::chrono::steady_clock::now();
}

void AudioAnalyzer::updateColorPalette(rgbAnalysisResult screenCapAnalRes)
{
    std::cout << "got color palette update" << std::endl;
    std::lock_guard lock(m_colorLock);
    m_colorPalette.clear();
    if (m_cfg.segments != screenCapAnalRes.rgb_values.size())
    {
        std::cerr << "audio analyzer config segments and screenCapAnalRes segments are different sizes. Cannot update color palette";
        return;
    }
    for (const auto& color : screenCapAnalRes.rgb_values)
    {
        // boost colors to max brightness
        auto maxChannel = std::max({color.r, color.g, color.b});
        auto boost = 255-maxChannel;
        rgbValue rgb;
        rgb.r = color.r + boost;
        rgb.g = color.g + boost;
        rgb.b = color.b + boost;
        m_colorPalette.push_back(rgb);
    }
}
