#include <algoflashboost.h>

#include <algorithm>
#include "Log.h"

AlgoFlashBoost::AlgoFlashBoost() 
{
	m_prevRgbVals.resize(NUM_LED_SEGMENTS);
	m_framesSinceFlash.assign(NUM_LED_SEGMENTS, 255); // 255 is large enough to not flash on first frame no matter what
};

void AlgoFlashBoost::analyzeColors(std::vector<rgbValue>& result, const ScreenCapConfig& conf, const RawPixelBuffer& pixelData)
{
    result.clear();
    result.assign(NUM_LED_SEGMENTS, rgbValue{});

    std::vector<rgbValue> rawMedians;
    switch(conf.c_algoFlashBoostConfig.c_colorMethod){
    case ColorMethod::Median:
        rawMedians = getRawMedian(pixelData, conf);
        break;
    case ColorMethod::Dominant:
        rawMedians = getRawDominant(pixelData, conf);
        break;
    default:
        LIB_ERROR() << "Unexpected ColorMethod in config. Cannot analyze";
        return;
    }

    if (rawMedians.size() != m_prevRgbVals.size())
    {
        LIB_WARN() << "WTF rawMedians size is different than m_prevRgbVals";
        result.assign(NUM_LED_SEGMENTS, rgbValue{});
        return;
    }

    for (int i = 0; i < rawMedians.size(); i++)
    {
        auto brightnessNow = getBrightness(rawMedians.at(i));
        auto brightnessBefore = getBrightness(m_prevRgbVals.at(i));
        if (brightnessNow - brightnessBefore > conf.c_algoFlashBoostConfig.c_flashTreshold)
        {
            LIB_DEBUG() << "flash on segment " << i;
            m_framesSinceFlash.at(i) = 0;   
        }
        else if (brightnessBefore - brightnessNow > conf.c_algoFlashBoostConfig.c_flashTreshold)
        {
            LIB_DEBUG() << "DEflash on segment" << i;
            m_framesSinceFlash.at(i) = 255; // no matter what 255 frames is large enough fake time for the calculator to choose the raw rgb value
        }
        result.at(i) = calcBrightnessForSegment(rawMedians.at(i), m_framesSinceFlash.at(i), conf);
        m_framesSinceFlash.at(i) += 1;
    }

    m_prevRgbVals = rawMedians;
}

int AlgoFlashBoost::medianOf(std::vector<int>& arr) {
    if (arr.empty()) return 0;

    std::sort(arr.begin(), arr.end());

    size_t n = arr.size();

    if (n % 2 == 1) {
        return arr[n / 2];
    }
    else {
        return (arr[n / 2 - 1] + arr[n / 2]) / 2;
    }
}

int AlgoFlashBoost::getBrightness(const rgbValue& rgb)
{
    return (rgb.r + rgb.g + rgb.b) / 3;
}

rgbValue AlgoFlashBoost::calcBrightnessForSegment(const rgbValue& medianRGB, int timeSinceFlash, const ScreenCapConfig& conf)
{
    int maxChannel = std::max({ medianRGB.r, medianRGB.g, medianRGB.b });
    if (maxChannel == 0)
    {
        return medianRGB;
    }
    
    double maxerscale = 255.0 / maxChannel;
    rgbValue maxBrightnessed;
    maxBrightnessed.r = std::max(static_cast<int>(medianRGB.r * maxerscale) - conf.c_algoFlashBoostConfig.c_dimmingSpeed * timeSinceFlash, medianRGB.r);
    maxBrightnessed.g = std::max(static_cast<int>(medianRGB.g * maxerscale) - conf.c_algoFlashBoostConfig.c_dimmingSpeed * timeSinceFlash, medianRGB.g);
    maxBrightnessed.b = std::max(static_cast<int>(medianRGB.b * maxerscale) - conf.c_algoFlashBoostConfig.c_dimmingSpeed * timeSinceFlash, medianRGB.b);

    return maxBrightnessed;
}

std::vector<rgbValue> AlgoFlashBoost::getRawMedian(const RawPixelBuffer& pixelData, const ScreenCapConfig& conf)
{
    auto res = std::vector<rgbValue>();
    res.assign(NUM_LED_SEGMENTS, rgbValue{});

    std::vector<std::vector<int>> reds(NUM_LED_SEGMENTS);
    std::vector<std::vector<int>> greens(NUM_LED_SEGMENTS);
    std::vector<std::vector<int>> blues(NUM_LED_SEGMENTS);

    int xPerSegment = pixelData.width / NUM_LED_SEGMENTS;
    int res_y = pixelData.height;

    int starty = 0;
    int endy = 0;
    switch (conf.c_analyzerScreenArea) {
    case activeScreenArea::FULL:
        starty = 0;
        endy = res_y;
        break;
    case activeScreenArea::CENTER_THIRD:
        starty = res_y / 3;
        endy = starty * 2;
        break;
    case activeScreenArea::AUTO:
        //TODO
        starty = 0;
        endy = res_y;
        break;
    }

    for (int y = starty; y < endy; y += 10) {
        for (int x = 0; x < pixelData.width; x += 4) {
            int currentSegment = std::min(x / xPerSegment, NUM_LED_SEGMENTS - 1);
            int r, g, b;
            pixelData.getPixel(x, y, r, g, b);
            reds[currentSegment].push_back(r);
            greens[currentSegment].push_back(g);
            blues[currentSegment].push_back(b);
        }
    }

    for (int i = 0; i < NUM_LED_SEGMENTS; ++i) {
        res[i].r = medianOf(reds[i]);
        res[i].g = medianOf(greens[i]);
        res[i].b = medianOf(blues[i]);
    }

    return res;
}

std::vector<rgbValue> AlgoFlashBoost::getRawDominant(
    const RawPixelBuffer& pixelData,
    const ScreenCapConfig& conf)
{
    std::vector<rgbValue> res(NUM_LED_SEGMENTS, rgbValue{});

    if (pixelData.width <= 0 || pixelData.height <= 0)
        return res;

    // 8 levels per channel = 512 color buckets per segment.
    // Each bucket spans 32 values per channel.
    constexpr int channelBits = 3;
    constexpr int shift = 8 - channelBits;
    constexpr int bucketCount = 1 << (3 * channelBits);

    struct Bucket {
        std::uint64_t count = 0;
        std::uint64_t sumR = 0;
        std::uint64_t sumG = 0;
        std::uint64_t sumB = 0;
    };

    std::vector<std::array<Bucket, bucketCount>> histograms(
        NUM_LED_SEGMENTS);

    int starty = 0;
    int endy = pixelData.height;

    switch (conf.c_analyzerScreenArea) {
    case activeScreenArea::FULL:
        break;

    case activeScreenArea::CENTER_THIRD:
        starty = pixelData.height / 3;
        endy = starty * 2;
        break;

    case activeScreenArea::AUTO:
        // TODO: automatic area detection.
        break;
    }

    // Keep your existing segment boundaries, guarding against division by zero.
    const int xPerSegment =
        std::max(1, pixelData.width / NUM_LED_SEGMENTS);

    for (int y = starty; y < endy; y += 10) {
        for (int x = 0; x < pixelData.width; x += 4) {
            const int segment =
                std::min(x / xPerSegment, NUM_LED_SEGMENTS - 1);

            int r, g, b;
            pixelData.getPixel(x, y, r, g, b);

            // Assumes getPixel() returns channels in [0, 255].
            const int index =
                ((r >> shift) << (2 * channelBits)) |
                ((g >> shift) << channelBits) |
                (b >> shift);

            auto& bucket = histograms[segment][index];
            ++bucket.count;
            bucket.sumR += r;
            bucket.sumG += g;
            bucket.sumB += b;
        }
    }

    for (int i = 0; i < NUM_LED_SEGMENTS; ++i) {
        const auto& histogram = histograms[i];

        const auto winner = std::max_element(
            histogram.begin(), histogram.end(),
            [](const Bucket& a, const Bucket& b) {
                return a.count < b.count;
            });

        if (winner->count == 0)
            continue;

        // Rounded average of the original colors in the winning bucket.
        res[i].r = static_cast<int>(
            (winner->sumR + winner->count / 2) / winner->count);
        res[i].g = static_cast<int>(
            (winner->sumG + winner->count / 2) / winner->count);
        res[i].b = static_cast<int>(
            (winner->sumB + winner->count / 2) / winner->count);
    }

    return res;
}
