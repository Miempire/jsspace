#pragma once

#include <complex>
#include <vector>

namespace stem {

class Fft
{
public:
    explicit Fft(int size);

    bool valid() const { return m_valid; }
    int size() const { return m_size; }

    void forward(const float *input, std::complex<float> *output) const;
    void inverse(const std::complex<float> *input, float *output) const;

private:
    void run(const std::complex<float> *input, std::complex<float> *output,
             bool inverse) const;
    void radix2(const std::complex<float> *input, std::complex<float> *output,
                bool inverse) const;

    int m_size = 1;
    int m_sub = 1;
    int m_radix = 1;
    bool m_valid = false;
    std::vector<int> m_bitrev;
    std::vector<std::complex<float>> m_twiddle;
    std::vector<std::complex<float>> m_combine;
};

}
