#include "stem_dsp.h"

#include <algorithm>
#include <cmath>

namespace stem {
namespace {

bool isPowerOfTwo(int value)
{
    return value > 0 && (value & (value - 1)) == 0;
}

int log2Int(int value)
{
    int bits = 0;
    while ((1 << bits) < value) {
        ++bits;
    }
    return bits;
}

}

Fft::Fft(int size)
    : m_size(size > 0 ? size : 1)
{
    if (isPowerOfTwo(m_size)) {
        m_radix = 1;
        m_sub = m_size;
    } else if (m_size % 3 == 0 && isPowerOfTwo(m_size / 3)) {
        m_radix = 3;
        m_sub = m_size / 3;
    } else {
        m_valid = false;
        return;
    }

    const int bits = log2Int(m_sub);
    m_bitrev.resize(static_cast<size_t>(m_sub));
    for (int i = 0; i < m_sub; ++i) {
        int value = i;
        int reversed = 0;
        for (int b = 0; b < bits; ++b) {
            reversed = (reversed << 1) | (value & 1);
            value >>= 1;
        }
        m_bitrev[static_cast<size_t>(i)] = reversed;
    }

    const double subBase = -2.0 * 3.14159265358979323846 / m_sub;
    m_twiddle.resize(static_cast<size_t>(m_sub / 2));
    for (int k = 0; k < m_sub / 2; ++k) {
        m_twiddle[static_cast<size_t>(k)] =
            std::complex<float>(static_cast<float>(std::cos(subBase * k)),
                                static_cast<float>(std::sin(subBase * k)));
    }

    if (m_radix == 3) {
        const double base = -2.0 * 3.14159265358979323846 / m_size;
        m_combine.resize(static_cast<size_t>(m_size));
        for (int k = 0; k < m_size; ++k) {
            m_combine[static_cast<size_t>(k)] =
                std::complex<float>(static_cast<float>(std::cos(base * k)),
                                    static_cast<float>(std::sin(base * k)));
        }
    }
    m_valid = true;
}

void Fft::radix2(const std::complex<float> *input, std::complex<float> *output,
                 bool inverse) const
{
    const int n = m_sub;
    std::vector<std::complex<float>> data(input, input + n);
    for (int i = 0; i < n; ++i) {
        const int target = m_bitrev[static_cast<size_t>(i)];
        if (i < target) {
            std::swap(data[static_cast<size_t>(i)], data[static_cast<size_t>(target)]);
        }
    }
    for (int length = 2; length <= n; length <<= 1) {
        const int half = length / 2;
        const int stride = n / length;
        for (int start = 0; start < n; start += length) {
            for (int j = 0; j < half; ++j) {
                std::complex<float> w = m_twiddle[static_cast<size_t>(j) * stride];
                if (inverse) {
                    w = std::conj(w);
                }
                const std::complex<float> u = data[static_cast<size_t>(start + j)];
                const std::complex<float> v =
                    data[static_cast<size_t>(start + j + half)] * w;
                data[static_cast<size_t>(start + j)] = u + v;
                data[static_cast<size_t>(start + j + half)] = u - v;
            }
        }
    }
    std::copy(data.begin(), data.end(), output);
}

void Fft::run(const std::complex<float> *input, std::complex<float> *output,
              bool inverse) const
{
    if (m_radix == 1) {
        radix2(input, output, inverse);
        return;
    }

    std::vector<std::complex<float>> sub(static_cast<size_t>(m_sub));
    std::vector<std::complex<float>> subOut(static_cast<size_t>(m_sub));
    for (int k = 0; k < m_size; ++k) {
        output[k] = std::complex<float>(0.0f, 0.0f);
    }
    for (int branch = 0; branch < 3; ++branch) {
        for (int r = 0; r < m_sub; ++r) {
            sub[static_cast<size_t>(r)] =
                input[static_cast<size_t>(branch + r * 3)];
        }
        radix2(sub.data(), subOut.data(), inverse);
        for (int k = 0; k < m_size; ++k) {
            std::complex<float> w =
                m_combine[static_cast<size_t>((static_cast<long long>(branch) * k)
                                              % m_size)];
            if (inverse) {
                w = std::conj(w);
            }
            output[k] += w * subOut[static_cast<size_t>(k % m_sub)];
        }
    }
}

void Fft::forward(const float *input, std::complex<float> *output) const
{
    std::vector<std::complex<float>> data(static_cast<size_t>(m_size));
    for (int i = 0; i < m_size; ++i) {
        data[static_cast<size_t>(i)] = std::complex<float>(input[i], 0.0f);
    }
    run(data.data(), output, false);
}

void Fft::inverse(const std::complex<float> *input, float *output) const
{
    std::vector<std::complex<float>> result(static_cast<size_t>(m_size));
    run(input, result.data(), true);
    const float scale = 1.0f / static_cast<float>(m_size);
    for (int i = 0; i < m_size; ++i) {
        output[i] = result[static_cast<size_t>(i)].real() * scale;
    }
}

}
