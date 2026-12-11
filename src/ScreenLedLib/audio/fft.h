#pragma once

#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

// Minimal in-place radix-2 FFT. Size must be a power of two.
class FFT {
public:
    explicit FFT(std::size_t n) : m_n(n), m_rev(n), m_tw(n / 2)
    {
        std::size_t lg = 0;
        while ((std::size_t(1) << lg) < n) ++lg;
        for (std::size_t i = 0; i < n; ++i) {
            std::size_t r = 0;
            for (std::size_t b = 0; b < lg; ++b)
                if (i & (std::size_t(1) << b)) r |= std::size_t(1) << (lg - 1 - b);
            m_rev[i] = r;
        }
        constexpr double kPi = 3.14159265358979323846;
        for (std::size_t k = 0; k < n / 2; ++k)
            m_tw[k] = std::polar(1.0, -2.0 * kPi * static_cast<double>(k) / static_cast<double>(n));
    }

    std::size_t size() const { return m_n; }

    void forward(std::complex<double>* x) const
    {
        for (std::size_t i = 0; i < m_n; ++i)
            if (i < m_rev[i]) std::swap(x[i], x[m_rev[i]]);

        for (std::size_t len = 2; len <= m_n; len <<= 1) {
            const std::size_t half = len / 2;
            const std::size_t step = m_n / len;
            for (std::size_t i = 0; i < m_n; i += len) {
                for (std::size_t j = 0; j < half; ++j) {
                    const std::complex<double> w = m_tw[j * step];
                    const std::complex<double> u = x[i + j];
                    const std::complex<double> v = x[i + j + half] * w;
                    x[i + j] = u + v;
                    x[i + j + half] = u - v;
                }
            }
        }
    }

private:
    std::size_t m_n;
    std::vector<std::size_t> m_rev;
    std::vector<std::complex<double>> m_tw;
};
