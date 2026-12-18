// Self-test for the analysis chain with synthetic audio (no sound card needed).
//
//   g++ -std=c++17 -O2 -I.. analyzer_test.cpp ../audio_analyzer.cpp -o analyzer_test
//   ./analyzer_test [timeline.csv]
//
// The optional CSV (one row per frame, 20 x r,g,b) can be turned into a picture to eyeball the result.

#include "audio_analyzer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr int kSr = 48000;
constexpr double kPi = 3.14159265358979323846;

int g_failures = 0;
void check(bool ok, const std::string& what)
{
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

double dbToAmp(double db) { return std::pow(10.0, db / 20.0); }

// ---- signal helpers -------------------------------------------------------
using Signal = std::vector<float>;

Signal sine(double hz, double ampDb, double seconds)
{
    Signal s(static_cast<size_t>(seconds * kSr));
    const double a = dbToAmp(ampDb);
    for (size_t i = 0; i < s.size(); ++i) s[i] = static_cast<float>(a * std::sin(2 * kPi * hz * i / kSr));
    return s;
}

// Paul Kellet's pink noise filter, scaled to the requested RMS.
Signal pinkNoise(double rmsDb, double seconds, unsigned seed = 1)
{
    std::mt19937 rng(seed);
    std::normal_distribution<double> nd(0.0, 1.0);
    Signal s(static_cast<size_t>(seconds * kSr));
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, sumSq = 0;
    for (auto& v : s) {
        const double w = nd(rng);
        b0 = 0.99886 * b0 + w * 0.0555179;
        b1 = 0.99332 * b1 + w * 0.0750759;
        b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856;
        b4 = 0.55000 * b4 + w * 0.5329522;
        b5 = -0.7616 * b5 - w * 0.0168980;
        const double p = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362;
        b6 = w * 0.115926;
        v = static_cast<float>(p);
        sumSq += p * p;
    }
    const double rms = std::sqrt(sumSq / s.size());
    const double g = dbToAmp(rmsDb) / rms;
    for (auto& v : s) v = static_cast<float>(v * g);
    return s;
}

void addInto(Signal& dst, const Signal& src, size_t offset = 0)
{
    if (dst.size() < offset + src.size()) dst.resize(offset + src.size(), 0.0f);
    for (size_t i = 0; i < src.size(); ++i) dst[offset + i] += src[i];
}

// Feeds a signal in 10 ms chunks and records every frame the analyzer produces.
struct Frame {
    std::vector<rgbValue> rgb;
    std::vector<double> levels;
};
std::vector<Frame> run(AudioAnalyzer& an, const Signal& sig)
{
    std::vector<Frame> frames;
    rgbAnalysisResult out;
    const size_t chunk = kSr / 100;
    for (size_t pos = 0; pos < sig.size(); pos += chunk) {
        an.feed(sig.data() + pos, std::min(chunk, sig.size() - pos));
        while (an.frameReady()) {
            an.computeFrame(out);
            frames.push_back({out.rgb_values, an.levels()});
        }
    }
    return frames;
}

std::unique_ptr<AudioAnalyzer> makeAnalyzer(AnalyzerConfig cfg = {})
{
    auto an = std::make_unique<AudioAnalyzer>(nullptr, cfg);
    an->configure(kSr);
    return an;
}

int argmax(const std::vector<double>& v) { return int(std::max_element(v.begin(), v.end()) - v.begin()); }

// Index of the band whose frequency range contains hz.
int bandContaining(const AnalyzerConfig& cfg, int nBands, double hz)
{
    const double fMax = std::min(cfg.maxFreqHz, 0.45 * kSr);
    for (int b = 0; b < nBands; ++b) {
        const double f0 = cfg.minFreqHz * std::pow(fMax / cfg.minFreqHz, double(b) / nBands);
        const double f1 = cfg.minFreqHz * std::pow(fMax / cfg.minFreqHz, double(b + 1) / nBands);
        if (hz >= f0 && hz < f1) return b;
    }
    return -1;
}

bool allBlack(const Frame& f)
{
    return std::all_of(f.rgb.begin(), f.rgb.end(), [](const rgbValue& c) { return c.r == 0 && c.g == 0 && c.b == 0; });
}

void printLevels(const char* label, const std::vector<double>& lv)
{
    std::printf("    %s:", label);
    for (double v : lv) std::printf(" %.2f", v);
    std::printf("\n");
}

// ---- mock capture for the nextFrame() path ---------------------------------
class MockCapture : public AudioCapture {
public:
    int rate = kSr;
    bool failAfter = false;
    int calls = 0;
    bool start() override { return true; }
    void stop() override {}
    int sampleRate() const override { return rate; }
    int read(float* out, int maxFrames, int) override
    {
        ++calls;
        if (failAfter && calls > 20) return -1;
        const int n = std::min(maxFrames, 480);
        for (int i = 0; i < n; ++i) out[i] = 0.5f * float(std::sin(2 * kPi * 1000.0 * (pos++) / rate));
        return n;
    }
private:
    long long pos = 0;
};

} // namespace

int main(int argc, char** argv)
{
    const AnalyzerConfig defaults;

    std::printf("1. Digital silence -> LEDs off\n");
    {
        auto an = makeAnalyzer();
        auto frames = run(*an, Signal(kSr, 0.0f));
        check(!frames.empty() && std::all_of(frames.begin(), frames.end(), allBlack), "all segments black");
        check(frames.size() >= 58 && frames.size() <= 61, "about 60 frames per second (got " + std::to_string(frames.size()) + ")");
        check(frames[0].rgb.size() == 20, "20 values per frame");
    }

    std::printf("2. Pure tones light the right segment\n");
    for (double hz : {60.0, 250.0, 1000.0, 4000.0, 12000.0}) {
        auto an = makeAnalyzer();
        auto frames = run(*an, sine(hz, -6.0, 1.5));
        const int expect = bandContaining(defaults, defaults.segments, hz);
        const int got = argmax(frames.back().levels);
        char msg[160];
        std::snprintf(msg, sizeof msg, "%5.0f Hz -> segment %2d (expected %2d)", hz, got, expect);
        check(std::abs(got - expect) <= 1, msg);
        if (hz == 1000.0) printLevels("levels", frames.back().levels);
    }

    std::printf("3. Quiet / noise floor stays dark\n");
    {
        auto an = makeAnalyzer();
        auto frames = run(*an, sine(1000.0, -80.0, 1.0));
        check(allBlack(frames.back()), "-80 dBFS tone is black");
        auto an2 = makeAnalyzer();
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> ud(-1.0f / 32768, 1.0f / 32768);
        Signal dither(kSr);
        for (auto& v : dither) v = ud(rng);
        auto f2 = run(*an2, dither);
        check(allBlack(f2.back()), "1-LSB dither noise is black");
    }

    std::printf("4. Pink noise (-18 dBFS RMS) gives a spread across the whole strip\n");
    {
        auto an = makeAnalyzer();
        auto frames = run(*an, pinkNoise(-18.0, 4.0));
        // average of the last 2 seconds
        std::vector<double> avg(20, 0.0);
        for (size_t i = frames.size() - 120; i < frames.size(); ++i)
            for (int b = 0; b < 20; ++b) avg[b] += frames[i].levels[b] / 120.0;
        printLevels("avg levels", avg);
        const double lo = *std::min_element(avg.begin(), avg.end());
        const double hi = *std::max_element(avg.begin(), avg.end());
        check(lo > 0.25 && hi <= 1.0, "every segment visibly active (min " + std::to_string(lo).substr(0, 4) + ", max " + std::to_string(hi).substr(0, 4) + ")");
    }

    std::printf("5. Volume drop: display dims first, then AGC brings it back\n");
    {
        auto an = makeAnalyzer();
        Signal s = sine(1000.0, -6.0, 3.0);
        addInto(s, sine(1000.0, -26.0, 14.0), s.size());
        auto frames = run(*an, s);
        const int b = bandContaining(defaults, 20, 1000.0);
        const double before = frames[170].levels[b];
        const double justAfter = frames[3 * 60 + 15].levels[b];
        const double later = frames[3 * 60 + 12 * 60].levels[b];
        std::printf("    level at 1 kHz: before drop %.2f, 250 ms after %.2f, 12 s after %.2f\n", before, justAfter, later);
        check(justAfter < before - 0.2, "drops when the music gets quieter");
        check(later > justAfter + 0.15, "recovers as the AGC re-adapts");
    }

    std::printf("6. Kick drum response (60 Hz thump every 500 ms over a quiet bed)\n");
    {
        auto an = makeAnalyzer();
        Signal s = pinkNoise(-40.0, 4.0);
        for (int k = 0; k < 8; ++k) {
            Signal kick(static_cast<size_t>(0.4 * kSr));
            for (size_t i = 0; i < kick.size(); ++i) {
                const double t = double(i) / kSr;
                const double f = 50.0 + 70.0 * std::exp(-t / 0.03);
                kick[i] = float(0.8 * std::exp(-t / 0.08) * std::sin(2 * kPi * f * t));
            }
            addInto(s, kick, static_cast<size_t>(k * 0.5 * kSr));
        }
        auto frames = run(*an, s);
        const int b = bandContaining(defaults, 20, 70.0);
        // look at the 4th kick (t = 1.5 s = frame 90)
        std::printf("    band %d (~70 Hz) around the 4th kick, per frame:", b);
        int onset = -1, peakFrame = -1;
        double peak = 0;
        for (int f = 84; f < 120; ++f) {
            std::printf(" %.2f", frames[f].levels[b]);
            if (frames[f].levels[b] > peak) { peak = frames[f].levels[b]; peakFrame = f; }
            if (onset < 0 && frames[f].levels[b] > 0.5) onset = f;
        }
        std::printf("\n");
        const double msToHalf = (onset - 90) * 1000.0 / 60.0;
        std::printf("    kick at frame 90; crosses 0.5 at +%.0f ms, peaks %.2f at +%.0f ms\n", msToHalf, peak, (peakFrame - 90) * 1000.0 / 60.0);
        check(peak > 0.85, "kick drives the bass segments near full");
        check(msToHalf <= 70.0, "bass reacts within ~70 ms of the hit");
        check(frames[90 + 28].levels[b] < 0.5 * peak, "and has mostly faded 470 ms later (before the next kick)");
    }

    std::printf("7. Mirror mode is symmetric, bass in the middle\n");
    {
        AnalyzerConfig cfg;
        cfg.mirror = true;
        auto an = makeAnalyzer(cfg);
        auto frames = run(*an, pinkNoise(-18.0, 2.0));
        const auto& rgb = frames.back().rgb;
        bool sym = true;
        for (int i = 0; i < 20; ++i)
            sym &= rgb[i].r == rgb[19 - i].r && rgb[i].g == rgb[19 - i].g && rgb[i].b == rgb[19 - i].b;
        check(sym && rgb.size() == 20, "segment i equals segment 19-i");
        auto an2 = makeAnalyzer(cfg);
        auto f2 = run(*an2, sine(60.0, -6.0, 1.5));
        check(f2.back().levels.size() == 10, "10 bands computed for 20 segments");
        const int centerBand = 0;
        check(argmax(f2.back().levels) <= centerBand + 1, "60 Hz lights the middle");
    }

    std::printf("8. nextFrame() with a capture backend\n");
    {
        auto mock = std::make_unique<MockCapture>();
        MockCapture* m = mock.get();
        AudioAnalyzer an(std::move(mock));
        check(an.start(), "start() succeeds");
        rgbAnalysisResult out;
        int got = 0;
        for (int i = 0; i < 40; ++i) got += an.nextFrame(out, std::chrono::milliseconds(50)) ? 1 : 0;
        check(got == 40 && out.rgb_values.size() == 20, "40 frames delivered, 20 segments each");
        check(out.source_ss_timestamp.time_since_epoch().count() != 0, "timestamp set");
        m->rate = 44100; // device switch to another sample rate
        bool ok = true;
        for (int i = 0; i < 10; ++i) ok &= an.nextFrame(out, std::chrono::milliseconds(50));
        check(ok, "survives a sample-rate change");
        m->failAfter = true;
        bool failed = false;
        for (int i = 0; i < 50 && !failed; ++i) { an.nextFrame(out, std::chrono::milliseconds(50)); failed = an.failed(); }
        check(failed, "reports capture failure");
    }

    // ---- "music" for eyeballing -------------------------------------------
    std::printf("9. Synthetic track for the timeline picture\n");
    {
        const double secs = 8.0;
        Signal s(static_cast<size_t>(secs * kSr), 0.0f);
        std::mt19937 rng(3);
        std::normal_distribution<double> nd(0.0, 1.0);
        for (int beat = 0; beat < int(secs * 2); ++beat) {              // 120 BPM, quarter notes
            const size_t t0 = static_cast<size_t>(beat * 0.5 * kSr);
            Signal kick(static_cast<size_t>(0.35 * kSr));
            for (size_t i = 0; i < kick.size(); ++i) {
                const double t = double(i) / kSr;
                kick[i] = float(0.8 * std::exp(-t / 0.08) * std::sin(2 * kPi * (50.0 + 70.0 * std::exp(-t / 0.03)) * t));
            }
            addInto(s, kick, t0);
            if (beat % 2 == 1) {                                          // snare on 2 and 4
                Signal sn(static_cast<size_t>(0.25 * kSr));
                double lp = 0;
                for (size_t i = 0; i < sn.size(); ++i) {
                    const double t = double(i) / kSr;
                    lp += 0.45 * (nd(rng) - lp);
                    sn[i] = float(std::exp(-t / 0.09) * (0.3 * lp * 1.8 + 0.25 * std::sin(2 * kPi * 190.0 * t)));
                }
                addInto(s, sn, t0);
            }
        }
        for (int e = 0; e < int(secs * 4); ++e) {                         // hi-hats on 1/8 notes
            Signal hat(static_cast<size_t>(0.06 * kSr));
            double prev = 0, prev2 = 0;
            for (size_t i = 0; i < hat.size(); ++i) {
                const double w = nd(rng);
                const double hp = w - 2 * prev + prev2;                     // crude high-pass
                prev2 = prev; prev = w;
                hat[i] = float(0.05 * hp * std::exp(-(double(i) / kSr) / 0.015) * (e % 2 ? 0.6 : 1.0));
            }
            addInto(s, hat, static_cast<size_t>(e * 0.25 * kSr));
        }
        const double bassNotes[4] = {55.0, 55.0, 65.4, 49.0};              // sustained bass line
        const double leadNotes[8] = {880, 1046.5, 1318.5, 1046.5, 987.8, 1174.7, 1568, 1174.7};
        for (size_t i = 0; i < s.size(); ++i) {
            const double t = double(i) / kSr;
            s[i] += float(0.18 * std::sin(2 * kPi * bassNotes[int(t / 2.0) % 4] * t));
            const double lt = std::fmod(t, 0.5);
            s[i] += float(0.07 * std::exp(-lt / 0.25) * std::sin(2 * kPi * leadNotes[int(t / 0.5) % 8] * t));
            for (double f : {220.0, 261.6, 329.6}) s[i] += float(0.03 * std::sin(2 * kPi * f * t));
        }
        float peak = 0;
        for (float v : s) peak = std::max(peak, std::fabs(v));
        for (auto& v : s) v *= 0.9f / peak;

        auto an = makeAnalyzer();
        auto frames = run(*an, s);
        std::printf("    %zu frames; AGC reference at end %.1f dB\n", frames.size(), an->agcReferenceDb());
        check(!frames.empty(), "produced frames");
        if (argc > 1) {
            std::ofstream csv(argv[1]);
            for (const auto& f : frames) {
                for (size_t i = 0; i < f.rgb.size(); ++i)
                    csv << int(f.rgb[i].r) << ',' << int(f.rgb[i].g) << ',' << int(f.rgb[i].b) << (i + 1 < f.rgb.size() ? "," : "");
                csv << '\n';
            }
            std::printf("    timeline written to %s\n", argv[1]);
        }
    }

    std::printf("\n%s (%d failure%s)\n", g_failures ? "SOME CHECKS FAILED" : "ALL CHECKS PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
