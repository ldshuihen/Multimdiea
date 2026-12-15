#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

namespace mm::dsp {

/**
 * @brief Pure C++20 radix-2 Cooley-Tukey FFT processor for real-time audio spectrum analysis.
 */
class SimpleFFT {
public:
    explicit SimpleFFT(std::size_t fftSize = 2048)
        : m_size(fftSize), m_window(fftSize, 0.0f), m_buffer(fftSize) {
        // Ensure power-of-two size
        if (m_size == 0 || (m_size & (m_size - 1)) != 0) {
            std::size_t p = 1;
            while (p < m_size && p < (1u << 16)) {
                p <<= 1;
            }
            m_size = p;
            m_window.assign(m_size, 0.0f);
            m_buffer.resize(m_size);
        }
        const double denom = static_cast<double>(m_size > 1 ? m_size - 1 : 1);
        for (std::size_t i = 0; i < m_size; ++i) {
            m_window[i] = static_cast<float>(
                0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / denom)));
        }
    }

    [[nodiscard]] std::size_t size() const noexcept { return m_size; }

    /**
     * @brief Computes single-sided magnitude spectrum (size = fftSize / 2) normalized to [0, ~1].
     */
    void computeMagnitudeSpectrum(std::span<const float> inputSamples,
                                  std::vector<float>& outMagnitudes) {
        const std::size_t half = m_size / 2;
        outMagnitudes.resize(half);

        const std::size_t copyCount = std::min(inputSamples.size(), m_size);
        for (std::size_t i = 0; i < copyCount; ++i) {
            m_buffer[i] = std::complex<double>(
                static_cast<double>(inputSamples[i] * m_window[i]), 0.0);
        }
        for (std::size_t i = copyCount; i < m_size; ++i) {
            m_buffer[i] = std::complex<double>(0.0, 0.0);
        }

        transformInPlace(m_buffer);

        // Coherent gain of Hann window is 0.5, single-sided scaling adds another 2x -> 4 / N
        const double scale = 4.0 / static_cast<double>(m_size);
        outMagnitudes[0] = static_cast<float>(std::abs(m_buffer[0]) * (2.0 / static_cast<double>(m_size)));
        for (std::size_t k = 1; k < half; ++k) {
            outMagnitudes[k] = static_cast<float>(std::abs(m_buffer[k]) * scale);
        }
    }

    /**
     * @brief Maps linear FFT magnitudes into logarithmically spaced perceptual frequency bands in [0, 1].
     */
    void mapToLogBands(std::span<const float> magnitudes,
                       int sampleRate,
                       std::size_t numBands,
                       std::vector<float>& outBands,
                       float minDb = -72.0f,
                       float maxDb = -3.0f) const {
        outBands.assign(numBands, 0.0f);
        if (magnitudes.empty() || sampleRate <= 0 || numBands == 0) {
            return;
        }

        const double nyquist = static_cast<double>(sampleRate) * 0.5;
        const double fMin = 24.0;
        const double fMax = std::max(fMin * 2.0, std::min(20000.0, nyquist));
        const double binHz = static_cast<double>(sampleRate) / static_cast<double>(m_size);
        const std::size_t maxBin = magnitudes.size() - 1;

        for (std::size_t b = 0; b < numBands; ++b) {
            const double t0 = static_cast<double>(b) / static_cast<double>(numBands);
            const double t1 = static_cast<double>(b + 1) / static_cast<double>(numBands);
            const double freqLow = fMin * std::pow(fMax / fMin, t0);
            const double freqHigh = fMin * std::pow(fMax / fMin, t1);

            std::size_t binLow = static_cast<std::size_t>(std::floor(freqLow / binHz));
            std::size_t binHigh = static_cast<std::size_t>(std::ceil(freqHigh / binHz));
            binLow = std::clamp<std::size_t>(binLow, 1, maxBin);
            binHigh = std::clamp<std::size_t>(binHigh, binLow, maxBin);

            float peak = 0.0f;
            for (std::size_t k = binLow; k <= binHigh; ++k) {
                peak = std::max(peak, magnitudes[k]);
            }

            const float db = 20.0f * std::log10(std::max(peak, 1e-6f));
            const float norm = (db - minDb) / (maxDb - minDb);
            outBands[b] = std::clamp(norm, 0.0f, 1.0f);
        }
    }

private:
    static void transformInPlace(std::vector<std::complex<double>>& data) {
        const std::size_t n = data.size();
        // Bit-reversal permutation
        for (std::size_t i = 1, j = 0; i < n; ++i) {
            std::size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) {
                j ^= bit;
            }
            j ^= bit;
            if (i < j) {
                std::swap(data[i], data[j]);
            }
        }

        // Butterfly stages
        for (std::size_t len = 2; len <= n; len <<= 1) {
            const double angle = -2.0 * std::numbers::pi / static_cast<double>(len);
            const std::complex<double> wLen(std::cos(angle), std::sin(angle));
            const std::size_t halfLen = len >> 1;

            for (std::size_t i = 0; i < n; i += len) {
                std::complex<double> w(1.0, 0.0);
                for (std::size_t j = 0; j < halfLen; ++j) {
                    const std::complex<double> u = data[i + j];
                    const std::complex<double> v = data[i + j + halfLen] * w;
                    data[i + j] = u + v;
                    data[i + j + halfLen] = u - v;
                    w *= wLen;
                }
            }
        }
    }

    std::size_t m_size;
    std::vector<float> m_window;
    std::vector<std::complex<double>> m_buffer;
};

} // namespace mm::dsp
