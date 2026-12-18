// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
#include "melodee/engine/chord_find.h"
#include "melodee/engine/fft.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>

// The settings are the ones measured on 2026-12-13 (Essentia 2.1b6's HPCP, ChordsDetection and Key, as chordvote.py and
// sections.py ran them; their weights read off that build by feeding it single peaks, not from its code):
//  - frames of 4096 at 44.1 kHz, 2048 apart, under a 3-term Blackman-Harris window (its sidelobes 62 dB down);
//  - each frame's 60 loudest spectral peaks between 40 Hz and 5 kHz, placed between bins by a parabola;
//  - a 36-bin profile (a third of a semitone a bin, bin 0 on A at the sample's tuning): a peak adds its magnitude squared
//    to the bins within half a semitone of it, by cos(pi * semitones off), and to the pitch classes of the notes it may
//    be a harmonic of (it as harmonic 1 to 9), each by the square of that pitch class's summed weight, harmonic h
//    weighing 1 / max(1, 12 log2(h) / 24); peaks under 500 Hz and over it make two profiles, each scaled to a top of 1,
//    added, and scaled again;
//  - a chord a frame: the profiles of the frames within a second either side averaged and scaled to a top of 1, then
//    matched to the major and minor triads (1 on its three notes, falling in straight lines to 0 a semitone off on the
//    side of the next note) by Pearson correlation at each of the 36 shifts; the best's root the shift's semitone, a tie
//    between major and minor going to minor.
namespace melodee {
namespace {

using Complex = std::complex<float>;
constexpr float rate = 44100;
constexpr unsigned bins = 36, peaks_most = 60;
constexpr float low_hz = 40, high_hz = 5000, split_hz = 500;
constexpr unsigned window_frames = unsigned(2.0 * rate / chord_hop) - 1; // 42: two seconds of labels

// Each harmonic's pitch class below the peak, in semitones (0 .. 12), and its weight, those a pitch class shares added.
struct Harmonic { float semitones; float weight; };
const std::vector<Harmonic>& harmonics() {
    static const std::vector<Harmonic> table = [] {
        std::vector<Harmonic> t;
        for (int h = 1; h <= 9; ++h) {
            double s = 12.0 * std::log2(double(h));
            const float weight = float(1.0 / std::max(1.0, s / 24.0));
            while (s >= 12.0 - 1e-5) s -= 12.0;
            auto same = std::find_if(t.begin(), t.end(), [&](const Harmonic& o) { return std::fabs(o.semitones - float(s)) < 1e-4f; });
            if (same != t.end()) same->weight += weight;
            else t.push_back({float(s), weight});
        }
        return t;
    }();
    return table;
}

// The triad profiles, 36 bins, root on bin 0.
struct Profile { std::array<float, bins> v; float mean, spread; };
Profile triad(bool minor) {
    std::array<float, 12> twelve {};
    twelve[0] = 1; twelve[minor ? 3 : 4] = 1; twelve[7] = 1;
    Profile p {};
    for (unsigned i = 0; i < 12; ++i) {
        const float next = twelve[(i + 1) % 12], step = (twelve[i] - next) / 3.0f;
        for (unsigned j = 0; j < 3; ++j) p.v[i * 3 + j] = twelve[i] - float(j) * step;
    }
    p.mean = std::accumulate(p.v.begin(), p.v.end(), 0.0f) / bins;
    double sum = 0;
    for (float x : p.v) sum += double(x - p.mean) * double(x - p.mean);
    p.spread = float(std::sqrt(sum));
    return p;
}

void scale_to_top(std::array<float, bins>& v) {
    const float top = *std::max_element(v.begin(), v.end());
    if (top > 0) for (auto& x : v) x /= top;
}

// The chord of one averaged profile, or chord_none when it is empty.
int8_t chord_of(const std::array<float, bins>& pcp) {
    static const Profile major = triad(false), minor = triad(true);
    const float mean = std::accumulate(pcp.begin(), pcp.end(), 0.0f) / bins;
    double sum = 0;
    for (float x : pcp) sum += double(x - mean) * double(x - mean);
    const double spread = std::sqrt(sum);
    if (spread <= 1e-9) return chord_none;
    double best_major = -2, best_minor = -2;
    unsigned at_major = 0, at_minor = 0;
    for (unsigned shift = 0; shift < bins; ++shift) {
        double rm = 0, rn = 0;
        for (unsigned i = 0; i < bins; ++i) {
            const unsigned k = (i + bins - shift) % bins;
            const double d = pcp[i] - mean;
            rm += d * (major.v[k] - major.mean);
            rn += d * (minor.v[k] - minor.mean);
        }
        rm /= spread * major.spread; rn /= spread * minor.spread;
        if (rm > best_major) { best_major = rm; at_major = shift; }
        if (rn > best_minor) { best_minor = rn; at_minor = shift; }
    }
    const bool is_minor = best_minor >= best_major;
    const unsigned from_a = (is_minor ? at_minor : at_major) / 3; // bin 0 is A
    return int8_t((from_a + 9) % 12 + (is_minor ? 12 : 0));
}

} // namespace

ChordFrames find_chords(const std::vector<float>& mono, float cents, unsigned most_seconds) {
    ChordFrames out;
    out.read = true;
    const size_t frames = std::min<size_t>(mono.size(), size_t(most_seconds) * size_t(rate));
    if (frames < chord_frame) return out;
    static const std::vector<Complex> twiddle = [] {
        std::vector<Complex> t(chord_frame / 2);
        for (unsigned k = 0; k < chord_frame / 2; ++k) t[k] = std::polar(1.0f, float(-2 * M_PI * k / chord_frame));
        return t;
    }();
    static const std::vector<float> window = [] {
        std::vector<float> w(chord_frame);
        for (unsigned n = 0; n < chord_frame; ++n) {
            const double x = 2 * M_PI * n / (chord_frame - 1);
            w[n] = float(0.44959 - 0.49364 * std::cos(x) + 0.05677 * std::cos(2 * x));
        }
        return w;
    }();
    const double reference = 440.0 * std::pow(2.0, double(cents) / 1200.0);
    const unsigned first = unsigned(std::ceil(low_hz * chord_frame / rate)), last = unsigned(std::floor(high_hz * chord_frame / rate));
    const auto& table = harmonics();
    std::vector<Complex> a(chord_frame);
    std::vector<float> mag(last + 2);
    struct Peak { float hz, mag; };
    std::vector<Peak> found;
    const size_t count = (frames - chord_frame) / chord_hop + 1;
    std::vector<std::array<float, bins>> profiles(count);
    for (size_t f = 0; f < count; ++f) {
        const size_t at = f * chord_hop;
        for (unsigned n = 0; n < chord_frame; ++n) a[n] = Complex(mono[at + n] * window[n], 0.0f);
        fft(a, twiddle);
        for (unsigned k = first - 1; k <= last + 1 && k < mag.size(); ++k) mag[k] = std::abs(a[k]);
        found.clear();
        for (unsigned k = first; k <= last; ++k) {
            const float m = mag[k], l = mag[k - 1], r = mag[k + 1];
            if (!(m > l && m >= r && m > 0)) continue;
            const float curve = l - 2 * m + r, shift = curve < 0 ? 0.5f * (l - r) / curve : 0.0f;
            found.push_back({(float(k) + shift) * rate / chord_frame, m - 0.25f * (l - r) * shift});
        }
        if (found.size() > peaks_most) {
            std::nth_element(found.begin(), found.begin() + peaks_most, found.end(), [](const Peak& x, const Peak& y) { return x.mag > y.mag; });
            found.resize(peaks_most);
        }
        std::array<float, bins> low {}, high {};
        for (const auto& p : found) {
            if (p.hz < low_hz || p.hz > high_hz) continue;
            auto& into = p.hz < split_hz ? low : high;
            const double at_bin = bins * std::log2(p.hz / reference); // bins above A
            const double power = double(p.mag) * double(p.mag);
            for (const auto& h : table) {
                const double center = at_bin - h.semitones * 3.0;
                const int left = int(std::ceil(center - 1.5)), right = int(std::floor(center + 1.5));
                for (int i = left; i <= right; ++i) {
                    const double off = std::fabs(center - i) / 3.0; // semitones
                    if (off >= 0.5) continue;
                    into[size_t(((i % int(bins)) + int(bins)) % int(bins))] += float(std::cos(M_PI * off) * power * h.weight * h.weight);
                }
            }
        }
        scale_to_top(low); scale_to_top(high);
        for (unsigned i = 0; i < bins; ++i) profiles[f][i] = low[i] + high[i];
        scale_to_top(profiles[f]);
    }
    // Each label from the frames within a second either side, kept as a running sum.
    out.label.resize(count, chord_none);
    std::array<double, bins> sum {};
    size_t from = 0, to = 0;
    for (size_t f = 0; f < count; ++f) {
        const size_t want_from = f >= window_frames / 2 ? f - window_frames / 2 : 0, want_to = std::min(count, f + window_frames / 2);
        for (; to < want_to; ++to) for (unsigned i = 0; i < bins; ++i) sum[i] += profiles[to][i];
        for (; from < want_from; ++from) for (unsigned i = 0; i < bins; ++i) sum[i] -= profiles[from][i];
        std::array<float, bins> mean {};
        for (unsigned i = 0; i < bins; ++i) mean[i] = float(std::max(0.0, sum[i]));
        scale_to_top(mean);
        out.label[f] = chord_of(mean);
    }
    return out;
}

bool chord_fits(int key, int chord) {
    if (key < 0 || chord < 0) return false;
    const unsigned tonic = unsigned(key) % 12, root = unsigned(chord) % 12, step = (root + 12 - tonic) % 12;
    const bool minor_key = key >= 12, minor_chord = chord >= 12;
    if (!minor_key) {
        switch (step) {
        case 0: case 5: case 7: return !minor_chord;
        case 2: case 4: case 9: return minor_chord;
        default: return false;
        }
    }
    switch (step) {
    case 0: case 5: return minor_chord;
    case 7: return true; // v, and V as players use it
    case 3: case 8: case 10: return !minor_chord;
    default: return false;
    }
}

std::vector<ChordRun> chord_runs(const ChordFrames& chords, uint32_t from, uint32_t to) {
    std::vector<ChordRun> runs;
    for (size_t n = 0; n < chords.label.size(); ++n) {
        const uint64_t center = uint64_t(n) * chord_hop + chord_frame / 2;
        if (center < from || (to && center >= to)) continue;
        const int8_t l = chords.label[n];
        if (!runs.empty() && runs.back().chord == l) runs.back().frames += chord_hop;
        else runs.push_back({l, chord_hop});
    }
    // Runs under half a second, and silence, dropped; the same chord either side of one joined.
    const uint32_t least = uint32_t(0.5 * rate);
    std::vector<ChordRun> kept;
    for (const auto& r : runs) {
        if (r.chord == chord_none || r.frames < least) continue;
        if (!kept.empty() && kept.back().chord == r.chord) kept.back().frames += r.frames;
        else kept.push_back(r);
    }
    return kept;
}

HeardKeys heard_keys(const ChordFrames& chords, uint32_t from, uint32_t to) {
    HeardKeys out;
    const auto runs = chord_runs(chords, from, to);
    out.chords = uint16_t(std::min<size_t>(runs.size(), UINT16_MAX));
    if (runs.empty()) return out;
    struct Score { uint16_t fit; uint64_t frames; int key; };
    std::vector<Score> scores;
    for (int key = 0; key < 24; ++key) {
        Score s {0, 0, key};
        for (const auto& r : runs) if (chord_fits(key, r.chord)) { ++s.fit; s.frames += r.frames; }
        scores.push_back(s);
    }
    // Most chords first; level, the more time in fitting chords; level again, the order made (C major first).
    std::stable_sort(scores.begin(), scores.end(), [](const Score& a, const Score& b) { return a.fit != b.fit ? a.fit > b.fit : a.frames > b.frames; });
    auto family = [](int key) { return key < 12 ? key : (key + 3) % 12; }; // the major key with the same notes
    std::array<int, 2> families {{-1, -1}};
    unsigned shown = 0;
    for (const auto& s : scores) {
        if (shown == 2) break;
        const int f = family(s.key);
        if (f == families[0]) continue;
        families[shown] = f;
        out.option[shown++] = {int8_t(s.key), s.fit};
    }
    return out;
}

} // namespace melodee
