// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#include "melodee/engine/tuning_find.h"
#include "melodee/engine/dsp.h"
#include "melodee/engine/fft.h"
#include <algorithm>
#include <cmath>
#include <complex>

// Its tuning, as measured in Python on his SamplesToChop folder (2026-12-12, keyfind.py's tuning()): the sound read at
// 22.05 kHz in frames of 8192 a hop of 2048 apart under a Hann window; in each frame the spectrum's peaks between 100
// and 2000 Hz louder than a tenth of the frame's loudest there, each placed between its bins by a parabola through the
// log magnitudes; each peak's offset from the nearest equal-tempered semitone (A = 440 Hz) as an angle, and their mean
// weighted by magnitude round the circle (so -49 and +49 cents agree): its angle is the tuning, its length over the
// total weight how clear it is. His two files named 434 Hz and 447 Hz (23.8 cents flat and 27.3 sharp) read 23.8 flat
// and 22.3 sharp over their first minute, and the mockup's example 12.3 sharp, as the Python did.
namespace melodee {
namespace {

using Complex = std::complex<float>;
constexpr unsigned factor = 2;                                  // read at 22.05 kHz
constexpr float rate = dsp::model_rate / factor;
constexpr unsigned size = 8192, hop = 2048;
constexpr unsigned most_frames = unsigned(60 * dsp::model_rate); // the first minute
constexpr float low_hz = 100, high_hz = 2000;

// The sound low-passed under 10 kHz and kept every second frame (a windowed sinc of 31 taps): the peaks counted are
// all under 2 kHz, so a short filter is plenty.
std::vector<float> decimated(const std::vector<float>& mono) {
    constexpr int taps = 31, half = taps / 2;
    static const std::vector<float> kernel = [] {
        std::vector<float> k(taps);
        const double cut = 10000.0 / dsp::model_rate;
        double sum = 0;
        for (int n = 0; n < taps; ++n) {
            const double x = n - half, sinc = x == 0 ? 2 * cut : std::sin(2 * M_PI * cut * x) / (M_PI * x);
            const double hann = 0.5 - 0.5 * std::cos(2 * M_PI * (n + 1) / (taps + 1));
            k[size_t(n)] = float(sinc * hann);
            sum += sinc * hann;
        }
        for (auto& v : k) v = float(v / sum);
        return k;
    }();
    const size_t frames = std::min<size_t>(mono.size(), most_frames);
    std::vector<float> out(frames / factor);
    for (size_t m = 0; m < out.size(); ++m) {
        const long at = long(m * factor);
        float sum = 0;
        for (int k = 0; k < taps; ++k) {
            const long i = at + k - half;
            if (i >= 0 && i < long(frames)) sum += kernel[size_t(k)] * mono[size_t(i)];
        }
        out[m] = sum;
    }
    return out;
}

} // namespace

SampleTuning find_tuning(const std::vector<float>& model_mono) {
    SampleTuning out;
    std::vector<float> x = decimated(model_mono);
    if (x.empty()) return out;
    if (x.size() < size) x.resize(size, 0.0f); // a short sound: one frame, the rest silence
    static const std::vector<Complex> twiddle = [] {
        std::vector<Complex> t(size / 2);
        for (unsigned k = 0; k < size / 2; ++k) t[k] = std::polar(1.0f, float(-2 * M_PI * k / size));
        return t;
    }();
    static const std::vector<float> window = [] {
        std::vector<float> w(size);
        for (unsigned n = 0; n < size; ++n) w[n] = float(0.5 - 0.5 * std::cos(2 * M_PI * n / (size - 1)));
        return w;
    }();
    const unsigned first = unsigned(std::ceil(low_hz * size / rate)), last = unsigned(std::floor(high_hz * size / rate));
    std::vector<Complex> a(size);
    std::vector<float> mag(last + 2);
    double re = 0, im = 0, weight = 0;
    for (size_t at = 0; at + size <= x.size(); at += hop) {
        for (unsigned n = 0; n < size; ++n) a[n] = Complex(x[at + n] * window[n], 0.0f);
        fft(a, twiddle);
        for (unsigned k = first - 1; k <= last + 1 && k < mag.size(); ++k) mag[k] = std::abs(a[k]);
        float loudest = 0;
        for (unsigned k = first; k <= last; ++k) loudest = std::max(loudest, mag[k]);
        if (loudest <= 0) continue;
        for (unsigned k = first; k <= last; ++k) {
            const float m = mag[k], l = mag[k - 1], r = mag[k + 1];
            if (!(m > l && m > r && m > 0.1f * loudest)) continue;
            const double la = std::log(l + 1e-9), lb = std::log(m + 1e-9), lc = std::log(r + 1e-9);
            const double shift = 0.5 * (la - lc) / (la - 2 * lb + lc + 1e-12);
            const double hz = (k + shift) * rate / size;
            if (hz <= 0) continue;
            const double semis = 12 * std::log2(hz / 440.0), off = semis - std::round(semis);
            re += m * std::cos(2 * M_PI * off);
            im += m * std::sin(2 * M_PI * off);
            weight += m;
        }
    }
    if (weight <= 0) return out;
    out.cents = float(100 * std::atan2(im, re) / (2 * M_PI));
    out.clarity = float(std::hypot(re, im) / weight);
    out.known = out.clarity >= tuning_clear;
    return out;
}

} // namespace melodee
