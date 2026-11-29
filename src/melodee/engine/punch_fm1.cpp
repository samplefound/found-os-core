// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Sample Found
// Ported from Sample Found's FM-1 punch-ins (~/_FM1/tools/punchin/dsp.js, GPL-3.0 there), under AGPL-3.0 here, 2026-11-29.
//
// Found OS 0.9.2 (Worn PK, 2026-11-29): Pad FX's punch-ins that come from the FM-1, as punches (punch.h): Spin, Tape
// stop, Pitch down and up, Echo, Bitcrush, Cassette and Delay's four characters, and the filters' three RESO settings.
// Written from the FM-1 audition's float code (dsp.js), not its firmware's fixed point: its 44.1 kHz frames are 44.1
// kHz frames here, stretched to the device's rate (dsp.h). Each runs inside Punch::process, one sample at a time, on
// its two-second history: Spin, Tape stop, the Pitches and Cassette read it as it records; Echo and Delay use it as
// their lines (Punch::writes_lines()). Where Found OS differs from the FM-1, and why:
//   - stereo: the FM-1 is mono until Spin; here Echo, Delay (but Ping-pong), Bitcrush and Cassette run on each side,
//     Spin and Ping-pong sum to mono first, as the FM-1's do.
//   - Spin's 8ths and turns run from the press (which waits for the next 16th while playing), not the bar line.
//   - Pitch is a bend of the sound (two taps from a 46 ms window, as Melodee's Upper), not each pad's Tune.
//   - Delay's TIME is its own knob (the MPC's 17), so a character brings its feedback and color, not its time.
//   - Delay's Lo-fi steps its repeats toward nothing (the FM-1 rounds to the nearest step), so its loop always loses.
//   - Cassette's WOBBLE (Found OS 0.9.3) scales its warble's depths from the FM-1's (33%) to three times them (100%),
//     and its delay sits only as far back as the swing needs, not the FM-1's fixed 512 frames.
//   - Echo and Delay, let go, ring on with their repeats, as the FM-1's do, and fall at least ring_floor_db a second:
//     a long Dub or Ping-pong would otherwise ring for half a minute, and the runaway stress test (tests/
//     runaway_tests.cpp) wants every punch quiet within five seconds of being let go after a minute of silence.
// Audio thread only, nothing allocated.
#include "melodee/engine/pad_fx_info.h"
#include "melodee/engine/punch.h"
#include <algorithm>
#include <cmath>

namespace melodee {
namespace {
constexpr double two_pi = 2 * 3.14159265358979323846;
using K = PunchKind;
// The filters' damping, 1 / Q: Soft (Q 1.2), Peaky (Q 3), Screaming (Q 8). dsp.js FILTER_K.
constexpr float reso[] {1 / 1.2f, 1 / 3.0f, 1 / 8.0f};
// Delay's characters: feedback each. dsp.js DELAY_KINDS (their times are the TIME knob's here).
constexpr float character_fb[] {0.6f, 0.78f, 0.6f, 0.55f};
// Cassette's warbles: wow Hz and depth in frames, flutter Hz and depth. dsp.js WARBLE.
constexpr float warble[3][4] {{0.6f, 410, 6, 27}, {1.1f, 450, 6, 20}, {0.6f, 150, 9, 35}};
// Bitcrush's grits: frames each sample is held, bits. dsp.js GRIT.
constexpr unsigned grit[3][2] {{2, 8}, {4, 6}, {8, 5}};
constexpr double echo_times[] {1.0 / 8, 3.0 / 16, 1.0 / 4};     // 1/8, 1/8D, 1/4 of a bar
constexpr double turns[] {1.0 / 4, 1.0 / 8, 1.0 / 16, 1.0 / 32, 1.0 / 64}; // Spin's TURN, of a bar
constexpr double lengths[] {0.25, 1, 2};                         // Tape stop's LENGTH and the sweeps' SWEEP, in bars
constexpr double overs[] {0, 1, 2, 4};                           // the Pitches' OVER, in bars
// Let go, Echo and Delay fall at least this fast (dB a second), on top of their own repeats' fall.
constexpr double ring_floor_db = 10;
float delay_soft_clip(float x) { return x >= 1 ? 2.0f / 3 : x <= -1 ? -2.0f / 3 : x - x * x * x / 3; } // dsp.js delaySoftClip
// Found OS 0.9.3 (Worn PK, 2026-11-29: Tape and Flutter "too subtle even at 100%"), Cassette's WOBBLE: the warble's
// depths times 3 x WOBBLE / 100, so 33% is the FM-1's (x 0.99), 67% (where it starts) twice them, 100% three times.
float wobble_of(int wobble) { return std::clamp(wobble, 0, 100) * 3.0f / 100; }
// The moving delay sits only as far back as its swing needs (the FM-1's sat 512 frames back whatever the warble): 1.1
// times the wow's and the flutter's depths, and 8 frames.
float cassette_base(float wow, float flutter) { return 1.1f * (wow + flutter) + 8; }
} // namespace

float punch_reso_k(unsigned choice) { return reso[std::min(choice, 2u)]; }
double punch_sweep_bars(unsigned choice) { return lengths[std::min(choice, 2u)]; }

void Punch::begin_fm1() {
    std::fill(std::begin(fm), std::end(fm), 0.0f);
    ear.fill(0); ear_at = 0; hold_n = 0; feed = 0;
    ringing = false; ring_gain = 1; ring_fall = 1; ring_quiet = 0;
    phase = phase2 = 0;
    const double s = per_frame.stretch, room = double(history - 8);
    switch (kind) {
    case K::PadEcho:
        ring_time = bar * echo_times[std::clamp<int>(param[0], 0, 2)];
        while (ring_time > room) ring_time /= 2; // a time longer than the line halves until it fits, as the FM-1's
        fresh = 0;                               // its lines start empty: nothing from before the press comes back
        break;
    case K::PadDelay:
        character = unsigned(std::clamp<int>(param[1], 0, 3));
        ring_time = std::max(64.0, bar * pad_fx_delay_times[std::clamp<int>(param[0], 0, 16)]);
        while ((character == 2 ? 2 : 1) * ring_time + 100 * s > room) ring_time /= 2;
        fresh = 0;
        break;
    case K::TapeStop: // slow at first, then faster: speed 1 - (t / T)^2, so the reader falls T / 3 behind at most
        ring_time = std::min(bar * lengths[std::clamp<int>(param[0], 0, 2)], 3 * (room - 64));
        break;
    case K::Cassette: { // a press starts on its warble's depths times WOBBLE's; a turn while held glides to the next
        const auto& w = warble[std::clamp<int>(param[0], 0, 2)];
        const float m = wobble_of(param[1]);
        fm[0] = w[1] * m; fm[1] = w[3] * m;
        break;
    }
    default: break;
    }
}

void Punch::stop_fm1() {
    // Echo, Delay and (Found OS 0.9.3) Reverb ring on: nothing more goes in (over 64 frames), the repeats or the wash go
    // round at their own feedback, and fall at least ring_floor_db a second however long their time, feedback or decay.
    ringing = true; ring_gain = 1; ring_quiet = 0;
    double own; // how fast it falls of its own, dB a second
    if (kind == K::PadReverb) { // its combs fall 60 dB in DECAY; counted a tenth slower than that, so the floor holds with room to spare
        own = 0.9 * 60.0 / (std::clamp<int>(param[0], 5, 60) / 10.0);
    } else {
        const double fb = kind == K::PadEcho ? param[1] / 100.0 : character_fb[character];
        const double round_trip = (kind == K::PadDelay && character == 2 ? 2 : 1) * ring_time / dsp::sample_rate();
        own = fb > 0 ? -20 * std::log10(fb) / std::max(round_trip, 1e-3) : 1e9;
    }
    const double extra = std::max(0.0, ring_floor_db - own);
    ring_fall = float(std::pow(10.0, -extra / 20 / dsp::sample_rate()));
}

// One frame of a ringing Echo, Delay or Reverb: the floor's fall, and its end once nothing goes in and what it gives
// (`heard`) has been under -120 dBFS for `quiet_after` frames (or the floor has taken it under -120 dB): what it wrote
// in the history then reads as silence for the next punch.
void Punch::ring_frame(float heard, double quiet_after) {
    if (!ringing) return;
    ring_gain *= ring_fall;
    ring_quiet = feed <= 0 && heard < 1e-6f ? ring_quiet + 1 : 0;
    if (ring_quiet > quiet_after || ring_gain < 1e-6f) { ringing = false; fresh = 0; }
}

void Punch::fm1(float dry_l, float dry_r, float& wet_l, float& wet_r, double since) {
    const double s = per_frame.stretch, fs = dsp::sample_rate();
    switch (kind) {
    case K::Spin: { // dsp.js repeat() and spinFrame()
        // The repeat: each 8th's first 1/64 as it comes, its end faded into the first of three more, 32-frame edges,
        // then the rest of the 8th as it comes, faded back in.
        const double every = bar / 8, n = std::clamp(bar / 64, 32 * s, 8192 * s), edge = 32 * s;
        const double into = std::fmod(since, every);
        float m = (dry_l + dry_r) * 0.5f;
        if (into < n) m *= float(std::min(1.0, (n - into) / edge));
        else if (into < 4 * n) {
            const double k = std::fmod(into - n, n), back = std::max(1.0, into - k); // the slice's frame k, caught `back` ago
            m = (read(left.get(), back) + read(right.get(), back)) * 0.5f * float(std::min({1.0, k / edge, (n - k) / edge}));
        } else if (into < 4 * n + edge) m *= float((into - 4 * n) / edge);
        // The turn: right, behind, left, once a TURN; behind dulled and 12 dB down, the far ear late.
        const double turn = bar * turns[std::clamp<int>(param[0], 0, 4)], th = two_pi * std::fmod(since, turn) / turn;
        const float x = float(std::sin(th)), behind = float((1 - std::cos(th)) / 2);
        fm[0] += dsp::step_per_frame(0.25f) * (m - fm[0]);
        m = (m + (fm[0] - m) * 0.7f * behind) * std::pow(10.0f, -12 * behind / 20);
        ear[ear_at] = m;
        const double far = 26 * s * std::min(1.0, turn / (bar / 16)); // no turn bends more than a 16th's
        auto heard = [&](double d) {
            const double at = double(ear_at) - d + double(ear.size());
            const unsigned i = unsigned(at);
            const float f = float(at - i), a = ear[i % ear.size()], b = ear[(i + 1) % ear.size()];
            return a + (b - a) * f;
        };
        const float pan = (x + 1) / 2, root2 = std::sqrt(2.0f);
        wet_l = root2 * std::cos(pan * dsp::pi / 2) * heard(x > 0 ? far * x : 0);
        wet_r = root2 * std::sin(pan * dsp::pi / 2) * heard(x < 0 ? -far * x : 0);
        ear_at = (ear_at + 1) % unsigned(ear.size());
        break;
    }
    case K::TapeStop: { // dsp.js bufferFrame 'tape': the tape slows to a halt over LENGTH, then silence while held
        const double len = ring_time, t = since;
        if (t >= len) { wet_l = wet_r = 0; break; }
        const double pos = t - t * t * t / (3 * len * len) - 4 * s;
        if (pos < 0) break; // its first frames as they come
        const double back = std::max(1.0, t - pos);
        const float g = float(std::min(1.0, (len - t) / (256 * s)));
        wet_l = read(left.get(), back) * g; wet_r = read(right.get(), back) * g;
        break;
    }
    case K::PitchDown: case K::PitchUp: { // HOW FAR semitones over OVER bars, then held there; the tempo kept
        const double over = bar * overs[std::clamp<int>(param[1], 0, 3)];
        const double semis = std::clamp<int>(param[0], 1, 12) * (over > 0 ? std::min(1.0, since / over) : 1.0);
        const double ratio = std::exp2((kind == K::PitchUp ? 1 : -1) * semis / 12);
        const double window = 2048 * s; // two taps half a window apart, each faded in and out (squared sines, summing to one)
        phase = std::fmod(phase + ratio - 1 + window, window);
        float sum_l = 0, sum_r = 0;
        for (double offset : {0.0, window / 2}) {
            const double q = std::fmod(phase + offset, window);
            float w = float(std::sin(3.14159265358979323846 * q / window));
            w *= w;
            const double back = window - q + 1;
            sum_l += read(left.get(), back) * w; sum_r += read(right.get(), back) * w;
        }
        wet_l = sum_l; wet_r = sum_r;
        break;
    }
    case K::PadEcho: { // dsp.js toneFrame's echo: SEND of the sound in, REPEATS fed back darker each time, 0.7 of it heard
        const float goal = held ? 1.0f : 0.0f, ramp = 1.0f / float(64 * s);
        feed = std::clamp(feed + std::clamp(goal - feed, -ramp, ramp), 0.0f, 1.0f);
        const float send = feed * param[2] / 100.0f, fb = param[1] / 100.0f, k = dsp::step_per_frame(0.35f);
        const float tl = read(left.get(), ring_time), tr = read(right.get(), ring_time);
        fm[0] += k * (tl - fm[0]); fm[1] += k * (tr - fm[1]);
        left[write] = dry_l * send + fm[0] * fb; right[write] = dry_r * send + fm[1] * fb;
        wet_l = dry_l + 0.7f * tl * ring_gain; wet_r = dry_r + 0.7f * tr * ring_gain;
        ring_frame(std::fabs(tl) + std::fabs(tr), ring_time + 64 * s);
        break;
    }
    case K::PadDelay: { // dsp.js delayFrame and delaySide: TIME's repeats colored by CHARACTER, both taken at the press
        const float goal = held ? 1.0f : 0.0f, ramp = 1.0f / float(64 * s);
        feed = std::clamp(feed + std::clamp(goal - feed, -ramp, ramp), 0.0f, 1.0f);
        const float send = feed * param[2] / 100.0f, fb = character_fb[character];
        const double d = ring_time;
        float out_l = 0, out_r = 0;
        if (character == 2) { // Ping-pong: the sum in; left hears it at TIME, right at twice, each pass darker
            const float x = (dry_l + dry_r) * 0.5f * send, tap = read(left.get(), d), far = read(left.get(), 2 * d);
            fm[0] += dsp::step_per_frame(0.45f) * (far - fm[0]);
            left[write] = right[write] = x + fb * fm[0];
            out_l = tap; out_r = far;
        } else {
            const double sec = since / fs;
            const double wob = character == 0 ? (80 * std::sin(two_pi * 0.8 * sec) + 8 * std::sin(two_pi * 6 * sec)) * s : 0;
            const bool step_now = character == 3 && dsp::every_model_frames(hold_n, 6, per_frame.ratio);
            float* lines[2] {left.get(), right.get()};
            const float in[2] {dry_l * send, dry_r * send};
            float out[2] {};
            for (unsigned side = 0; side < 2; ++side) {
                float& lp = fm[side * 3], &hp = fm[side * 3 + 1], &held_value = fm[side * 3 + 2];
                const float tap = read(lines[side], d + wob);
                float back;
                if (character == 0) { lp += dsp::step_per_frame(0.35f) * (delay_soft_clip(tap) - lp); back = lp; }          // Tape
                else if (character == 1) { lp += dsp::step_per_frame(0.25f) * (tap - lp); hp += dsp::step_per_frame(0.04f) * (lp - hp); back = lp - hp; } // Dub
                else { // Lo-fi: a phone's band, held every sixth 44.1 kHz frame, 32 levels (toward nothing, so the loop always
                       // loses: rounded to the nearest, as the FM-1's, a long TIME held a crumb at -27 dBFS for over a minute)
                    lp += dsp::step_per_frame(0.3f) * (tap - lp); hp += dsp::step_per_frame(0.07f) * (lp - hp);
                    if (step_now) held_value = std::trunc((lp - hp) * 16) / 16;
                    back = held_value;
                }
                lines[side][write] = in[side] + fb * back;
                out[side] = back;
            }
            if (character == 3) ++hold_n;
            out_l = out[0]; out_r = out[1];
        }
        wet_l = dry_l + 0.7f * out_l * ring_gain; wet_r = dry_r + 0.7f * out_r * ring_gain;
        ring_frame(std::fabs(out_l) + std::fabs(out_r), (character == 2 ? 2 : 1) * ring_time + 128 * s);
        break;
    }
    case K::Bitcrush: { // dsp.js toneFrame 'crush': held GRIT's frames, stepped to its bits (on the FM-1's scale)
        const auto& g = grit[std::clamp<int>(param[0], 0, 2)];
        const float q = 4.0f / float(1u << (g[1] - 1));
        if (dsp::every_model_frames(hold_n, g[0], per_frame.ratio)) { hold[0] = std::round(dry_l / q) * q; hold[1] = std::round(dry_r / q) * q; }
        ++hold_n;
        wet_l = hold[0]; wet_r = hold[1];
        break;
    }
    case K::Cassette: { // dsp.js toneFrame 'cassette': wow and flutter from a short moving delay, saturated, the top rolled off
        // Found OS 0.9.3: WOBBLE scales the wow's and the flutter's depths, and the delay sits as far back as they need;
        // both glide 1/16 of a frame a frame, so a turn of WARBLE or WOBBLE while held bends rather than jumps.
        const auto& w = warble[std::clamp<int>(param[0], 0, 2)];
        const float depth = std::clamp<int>(param[2], 0, 100) / 100.0f, glide = float(dsp::model_frames()) / 16, m = wobble_of(param[1]);
        fm[0] += std::clamp(w[1] * m - fm[0], -glide, glide); fm[1] += std::clamp(w[3] * m - fm[1], -glide, glide);
        phase += w[0] / fs; phase -= std::floor(phase);
        phase2 += w[2] / fs; phase2 -= std::floor(phase2);
        const double d = depth * (cassette_base(fm[0], fm[1]) + fm[0] * std::sin(two_pi * phase) + fm[1] * std::sin(two_pi * phase2)) * s;
        const float a = 1 - 0.42f * depth, k = dsp::step_per_frame(a);
        const float dry[2] {dry_l, dry_r};
        float* lines[2] {left.get(), right.get()};
        float out[2];
        for (unsigned side = 0; side < 2; ++side) {
            float x = d >= 1 ? read(lines[side], d) : dry[side] + (read(lines[side], 1) - dry[side]) * float(d);
            x += (std::tanh(5 * x) / 5 * 1.6f - x) * depth;
            fm[2 + side] += k * (x - fm[2 + side]);
            out[side] = fm[2 + side];
        }
        wet_l = out[0]; wet_r = out[1];
        break;
    }
    default: break;
    }
}

} // namespace melodee
