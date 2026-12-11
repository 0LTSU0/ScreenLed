#pragma once
// Delete this file if your project already defines rgbValue / rgbAnalysisResult.
// Assumption: rgbValue has 8-bit r, g, b members. If yours differs, the only
// place that needs adapting is AudioAnalyzer::computeFrame() (search "rgbValue").

#include <chrono>
#include <cstdint>
#include <vector>

struct rgbValue {
    std::uint8_t r{0};
    std::uint8_t g{0};
    std::uint8_t b{0};
};

struct rgbAnalysisResult {
    std::vector<rgbValue> rgb_values;
    std::chrono::steady_clock::time_point source_ss_timestamp{};
};
