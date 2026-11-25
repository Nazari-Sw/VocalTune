#pragma once

// FFT radix-2 compleja e iterativa (in-place). Tamaño potencia de 2.

#include <cmath>
#include <complex>
#include <vector>

namespace pf
{
class FFT
{
public:
    explicit FFT (int sizeIn) : size (sizeIn), twiddles ((size_t) sizeIn / 2), bitrev ((size_t) sizeIn)
    {
        const double pi = 3.14159265358979323846;
        for (int i = 0; i < size / 2; ++i)
            twiddles[(size_t) i] = std::polar (1.0f, (float) (-2.0 * pi * i / size));

        int bits = 0;
        while ((1 << bits) < size) ++bits;
        for (int i = 0; i < size; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            bitrev[(size_t) i] = r;
        }
    }

    int getSize() const noexcept { return size; }

    void forward (std::complex<float>* data) const noexcept { transform (data, false); }

    /** Inversa, escalada por 1/N. */
    void inverse (std::complex<float>* data) const noexcept
    {
        transform (data, true);
        const float s = 1.0f / (float) size;
        for (int i = 0; i < size; ++i) data[i] *= s;
    }

private:
    void transform (std::complex<float>* data, bool inv) const noexcept
    {
        for (int i = 0; i < size; ++i)
            if (i < bitrev[(size_t) i]) std::swap (data[i], data[bitrev[(size_t) i]]);

        for (int len = 2; len <= size; len <<= 1)
        {
            const int half = len / 2, step = size / len;
            for (int i = 0; i < size; i += len)
                for (int j = 0; j < half; ++j)
                {
                    auto w = twiddles[(size_t) (j * step)];
                    if (inv) w = std::conj (w);
                    const auto u = data[i + j];
                    const auto v = data[i + j + half] * w;
                    data[i + j] = u + v;
                    data[i + j + half] = u - v;
                }
        }
    }

    int size;
    std::vector<std::complex<float>> twiddles;
    std::vector<int> bitrev;
};
} // namespace pf
