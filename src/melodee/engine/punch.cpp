// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/engine/punch.h"
#include "melodee/engine/pad_fx_info.h"
#include <algorithm>
#include <cmath>

namespace melodee {

const char* punch_name(PunchKind kind) {
    static const char* names[] {"LOOP 4", "LOOP 8", "LOOP 16", "LOOP 32", "STUTTER", "REVERSE", "STOP", "HALF", "LOW", "HIGH",
                                "PHONE", "CRUSH", "ALIAS", "GATE", "ECHO", "WOBBLE",
                                "SWEEP DN", "SWEEP UP", "RING", "FLANGE", "DRIVE", "PAN", "TREMOLO", "DOWNER", "UPPER", "SCRATCH", "VINYL",
                                "HALF SPEED", "CHORUS", "FLANGER", "PHASER", "COMB", "LP FILTER", "HP FILTER", "BP FILTER", "RING MOD",
                                "LOFI", "COLOR", "GRANULATOR", "BEAT REPEAT", "REV STEPPER", "DELAY", "REVERB",
                                "BACKSPIN", "TRANCE GATE", "SHUFFLE", "PUMP",
                                "SPIN", "TAPE STOP", "PITCH DOWN", "PITCH UP", "ECHO", "BITCRUSH", "CASSETTE", "CHORUS", "PHASER", "LOFI", "DELAY",
                                "REVERB"};
    static_assert(sizeof(names) / sizeof(names[0]) == punch_count, "a name each");
    return names[unsigned(kind) % punch_count];
}
const char* punch_title(PunchKind kind) { // Found OS 0.9.2: the Loops as Pad FX's TIME bank names them
    static const char* names[] {"Loop 1/4", "Loop 1/8", "Loop 1/16", "Loop 32", "Stutter", "Reverse", "Stop", "Half", "Low", "High",
                                "Phone", "Crush", "Alias", "Gate", "Echo", "Wobble",
                                "Sweep down", "Sweep up", "Ring", "Flange", "Drive", "Pan", "Tremolo", "Downer", "Upper", "Scratch", "Vinyl",
                                "Half Speed", "Chorus", "Flanger", "Phaser", "Comb Filter", "LP Filter", "HP Filter", "BP Filter", "Ring Mod",
                                "LoFi", "Color", "Granulator", "Beat Repeat", "Rev Stepper", "Delay", "Reverb",
                                "Backspin", "Trance Gate", "Shuffle", "Pump",
                                "Spin", "Tape stop", "Pitch down", "Pitch up", "Echo", "Bitcrush", "Cassette", "Chorus", "Phaser", "LoFi", "Delay",
                                "Reverb"};
    static_assert(sizeof(names) / sizeof(names[0]) == punch_count, "a title each");
    return names[unsigned(kind) % punch_count];
}

void Punch::clear() {
    fresh = 0; // read() hears nothing older than this
    held = frozen = false; fading = 0;
    ringing = false; feed = 0;
}

// Found OS 0.9.2: K3 as the share heard, on a punch-in whose K3 is MIX (pad_fx_info.cpp); else all of it.
float Punch::mix_target() const {
    const auto& pi = pad_fx_of(kind).params[2];
    return pi.label && pi.label[0] == 'M' && pi.label[1] == 'I' && pi.label[2] == 'X' ? std::clamp<int>(param[2], 0, 100) / 100.0f : 1.0f;
}

void Punch::start(PunchKind k, float d, double bar_samples, double grid_samples, unsigned tail_mode, const int16_t* values) {
    if (!left) return;
    kind = k; depth = d; bar = std::max(256.0, bar_samples); grid = std::clamp(grid_samples, 64.0, bar);
    set_params(values);
    watch.reset(); // each press is watched afresh (Found OS 1.0.1)
    held = true; fading = 0; age = begun = 0; lag = 0; speed = 1;
    {
        auto& pf = per_frame;
        pf.stretch = dsp::device_frames(); pf.noise = dsp::noise_level(); pf.click = dsp::click_level(); pf.keep = dsp::model_frames();
        pf.dc = dsp::step_per_frame(0.002f); pf.rumble = dsp::step_per_frame(0.004f);
        pf.crackle = dsp::fall_per_frame(0.9f); pf.gate = dsp::step_per_frame(0.02f);
        pf.damp = dsp::fall_per_frame(0.4f); pf.damp_in = pf.damp == 0.4f ? 0.6f : 1 - pf.damp;
        pf.ratio = dsp::rate_ratio();
    }
    s1[0] = s1[1] = s2[0] = s2[1] = 0;
    mix_now = mix_target();
    ringing = false; feed = 0; ring_gain = 1; ring_fall = 1; ring_quiet = 0;
    switch (k) {
    case PunchKind::Loop4: loop = bar / 4; break;
    case PunchKind::Loop8: loop = bar / 8; break;
    case PunchKind::Loop16: loop = bar / 16; break;
    case PunchKind::Loop32: loop = bar / 32; break;
    case PunchKind::Stutter: loop = bar / (16u << std::clamp<int>(param[0], 0, 2)); break; // SIZE: 1/16, 1/32, 1/64
    case PunchKind::Reverse: loop = bar / (8u >> std::clamp<int>(param[0], 0, 2)); break;  // LENGTH: 1/8, 1/4, 1/2 bar
    case PunchKind::Shuffle: loop = bar / 2; break;
    default: loop = grid; break;
    }
    if (punch_is_mpc(k) || (k >= PunchKind::Backspin && k <= PunchKind::Pump) || pad_kind() || k == PunchKind::PadReverb) begin_mpc(); // may set its own loop
    if (fm1_kind()) begin_fm1();
    loop = std::clamp(loop, 64.0, double(history - 2));
    // A repeat's turn crossfades into what came a loop before the slice's start: the history must still hold it.
    seam = std::min(seam_frames(loop), double(history - 2) - loop);
    ease_in = std::max(1.0, seam_seconds * dsp::sample_rate());
    frozen = false; // a repeat first lets one slice through, then freezes the history on it
    relive = false;
    fade_step = tail_mode == 2 ? 1.0f / (1.5f * dsp::sample_rate()) : 1.0f / (0.06f * dsp::sample_rate());
    if (tail_mode == 0) fade_step = float(1.0 / ease_in); // cut: gone within seam_seconds, not at the next sample (a click)
}

void Punch::stop() {
    if (!held) return;
    held = false;
    if (rings()) { stop_fm1(); return; } // Found OS 0.9.2: Echo and Delay ring on, 0.9.3 Reverb too (punch_fm1.cpp)
    fading = 1;
}

void Punch::forwards(double since, float& wet_l, float& wet_r) const {
    double in = frozen ? std::fmod(since - loop, loop) : since, back = frozen ? loop - in : 0;
    if (frozen) { wet_l = read(left.get(), back); wet_r = read(right.get(), back); }
    if (seam < 1 || in < loop - seam) return;
    float g = float(std::min(1.0, (in - (loop - seam) + 1) / seam)); // all the way by the turn's last frame
    float pre_l = read(left.get(), back + loop), pre_r = read(right.get(), back + loop);
    wet_l += (pre_l - wet_l) * g; wet_r += (pre_r - wet_r) * g;
}

void Punch::backwards(double since, float& wet_l, float& wet_r) const {
    double after = since - loop, in = std::fmod(after, loop);
    wet_l = read(left.get(), in + 1); wet_r = read(right.get(), in + 1);
    if (seam >= 1) fade(wet_l, wet_r, std::min(1.0, std::min(after >= loop ? in + 1 : loop, loop - in) / seam));
}

float Punch::read(const float* line, double back) const {
    back = std::clamp(back, 1.0, double(history - 2));
    if (back > double(fresh)) return 0; // from before clear(): silence, as a wiped history was
    double at = double(write) + history - back;
    unsigned i = unsigned(at);
    float frac = float(at - i);
    unsigned a = i % history, b = (i + 1) % history;
    return line[a] + (line[b] - line[a]) * frac;
}

void Punch::process(float* l, float* r, unsigned frames) {
    if (!left) return;
    // Silent all block (neither held nor fading: nothing below moves `held`, `fading` or `begun` while it is): the
    // sound passes untouched and the history only records it, a block at a time instead of a frame at a time.
    const float mix_goal = mix_target();
    if ((held ? depth * mix_goal * float(std::min(1.0, double(begun + 1) / ease_in)) : ringing ? depth : fading * depth * mix_now) <= 0) {
        frozen = false;
        mix_now = mix_goal;
        for (unsigned f = 0; f < frames;) {
            unsigned n = std::min(frames - f, history - write);
            std::copy(l + f, l + f + n, left.get() + write);
            std::copy(r + f, r + f + n, right.get() + write);
            write = write + n >= history ? 0 : write + n;
            f += n;
        }
        fresh = unsigned(std::min<uint64_t>(history, uint64_t(fresh) + frames));
        return;
    }
    constexpr float two_pi = 2 * dsp::pi;
    const float mix_step = 1 - std::exp(-1 / (0.005f * dsp::sample_rate())); // K3's MIX glides over about 5 ms
    const bool guarded = runaway_guard_on.load(std::memory_order_relaxed);
    if (guarded && watch.wants_input()) watch.hear(l, r, frames, dsp::sample_rate());
    for (unsigned f = 0; f < frames; ++f) {
        float dry_l = l[f], dry_r = r[f];
        // Held, it comes in over seam_seconds (a filter or a crusher switched in at once would step); let go, it fades.
        mix_now = std::fabs(mix_goal - mix_now) < 1e-3f ? mix_goal : mix_now + (mix_goal - mix_now) * mix_step;
        float amount = held ? depth * mix_now * float(std::min(1.0, double(begun + 1) / ease_in)) : ringing ? depth : fading * depth * mix_now;
        if (amount <= 0 && frozen) frozen = false; // the release is over: the history runs again
        if (amount > 0 && repeats() && !frozen && double(age) >= loop) frozen = true; // the slice is in
        bool lines = own_lines() && amount > 0; // Reverb: the history is its lines meanwhile
        if (!frozen && !lines) { left[write] = dry_l; right[write] = dry_r; }
        if (amount > 0) {
            float wet_l = dry_l, wet_r = dry_r;
            double since = double(age), after = since - loop; // for repeats: time since the slice was taken
            auto replay = [&](double back) { wet_l = read(left.get(), back); wet_r = read(right.get(), back); };
            switch (kind) {
            // Repeats: the first slice plays as it comes; then the history is
            // frozen with `write` just past it, and the slice plays again. Each
            // time round, the slice's last `seam` frames crossfade into what
            // played a loop earlier, just before the slice began, so the jump back
            // to its start continues the sound instead of clicking.
            case PunchKind::Loop4: case PunchKind::Loop8: case PunchKind::Loop16: case PunchKind::Loop32:
                forwards(since, wet_l, wet_r);
                break;
            case PunchKind::Stutter: { // the slice, a gap (GAP of the slice: as long at 100%), the slice again: each edge faded
                if (!frozen) { if (seam >= 1 && since > loop - seam) fade(wet_l, wet_r, (loop - since) / seam); break; }
                const double gap = loop * std::clamp<int>(param[1], 0, 100) / 100.0;
                double in = std::fmod(after, loop + gap);
                if (in < gap) { wet_l = wet_r = 0; break; }
                double k = in - gap;
                replay(loop - k);
                if (seam >= 1) fade(wet_l, wet_r, std::min(1.0, std::min(k + 1, loop - k) / seam));
                break;
            }
            case PunchKind::Reverse: if (frozen) backwards(since, wet_l, wet_r); break; // the half bar, then backwards through it
            // Tape: the history runs, the read falls behind it by `lag`.
            case PunchKind::Stop: { // slows to a stop over four grid steps, then silence
                speed = std::max(0.0, 1 - since / (grid * 4));
                lag += 1 - speed;
                replay(lag + 1);
                float g = float(std::min(1.0, speed * 4));
                wet_l *= g; wet_r *= g;
                break;
            }
            case PunchKind::Half: case PunchKind::Downer: {
                double rate = kind == PunchKind::Half ? 0.5 : 0.5 + 0.5 * std::exp(-since / (grid * 2)); // Downer glides down an octave
                lag += 1 - rate;
                if (lag > history - 4) lag -= std::floor((history - 4) / loop) * loop; // too far behind: catch up a whole grid at a time
                replay(lag + 1);
                break;
            }
            case PunchKind::Upper: { // an octave up: two taps read twice as fast from a window behind, half a window
                double window = std::min(grid, 4096.0 * per_frame.stretch); // apart, each faded in and out (squared sines, summing to one)
                float sum_l = 0, sum_r = 0;
                for (double offset : {0.0, window / 2}) {
                    double ph = std::fmod(since + offset, window);
                    float w = float(std::sin(dsp::pi * ph / window));
                    w *= w;
                    sum_l += read(left.get(), window - ph + 1) * w; sum_r += read(right.get(), window - ph + 1) * w;
                }
                wet_l = sum_l; wet_r = sum_r;
                break;
            }
            case PunchKind::Scratch: { // back and forth over the last grid step
                lag = std::max(0.0, lag + 1 - (1 + 1.6 * std::sin(two_pi * since / grid)));
                lag = std::min(lag, double(history - 4));
                replay(lag + 1);
                break;
            }
            // Filters (a state-variable filter, its cutoff from the kind).
            case PunchKind::Low: case PunchKind::High: case PunchKind::Phone: case PunchKind::Wobble:
            case PunchKind::SweepDown: case PunchKind::SweepUp: {
                // Found OS 0.9.2: Low's CUTOFF and Phone's BAND (pad_fx_info.cpp's log scales), the sweeps' SWEEP (the six
                // octaves over a beat, a bar or two bars), RESO on Low and the sweeps (the FM-1's Q 1.2, 3 or 8).
                const double sweep = bar * punch_sweep_bars(unsigned(std::clamp<int>(param[0], 0, 2)));
                float hz = kind == PunchKind::Low ? pad_fx_hertz(kind, 0, param[0]) : kind == PunchKind::High ? 2500
                    : kind == PunchKind::Phone ? pad_fx_hertz(kind, 0, param[0])
                    : kind == PunchKind::Wobble ? 300 * std::exp2(3 * (0.5f + 0.5f * std::sin(two_pi * float(since / grid))))
                    : kind == PunchKind::SweepDown ? 12000 * std::exp2(-float(since / sweep) * 6) : 120 * std::exp2(float(since / sweep) * 6);
                const bool resonant = kind == PunchKind::Low || kind == PunchKind::SweepDown || kind == PunchKind::SweepUp;
                float g = std::tan(dsp::pi * std::clamp(hz, 30.0f, 18000.0f) / dsp::sample_rate());
                float k = kind == PunchKind::Phone ? 1.2f : resonant ? punch_reso_k(unsigned(std::clamp<int>(param[1], 0, 2))) : 0.7f;
                float* io[2] {&wet_l, &wet_r};
                for (unsigned side = 0; side < 2; ++side) {
                    float x = *io[side];
                    float hp = (x - (k + g) * s1[side] - s2[side]) / (1 + g * (g + k));
                    float bp = g * hp + s1[side], lp = g * bp + s2[side];
                    s1[side] = g * hp + bp; s2[side] = g * bp + lp;
                    *io[side] = kind == PunchKind::High || kind == PunchKind::SweepUp ? hp : kind == PunchKind::Phone ? bp * 2 : lp;
                }
                break;
            }
            case PunchKind::Crush:
                wet_l = std::round(dry_l * 8) / 8; wet_r = std::round(dry_r * 8) / 8;
                break;
            case PunchKind::Alias: // held every twelfth 44.1 kHz frame: 3.7 kHz
                if (dsp::every_model_frames(age, 12, per_frame.ratio)) { hold[0] = dry_l; hold[1] = dry_r; }
                wet_l = hold[0]; wet_r = hold[1];
                break;
            case PunchKind::Gate: { // open for the first half of each grid step, each edge faded (the first opening is the start's)
                double pos = std::fmod(since, grid), open = grid / 2, edge = std::max(1.0, std::min(ease_in, open / 4));
                double g = pos < open ? std::min(1.0, (open - pos) / edge) : 0.0;
                if (pos < open && since >= grid) g = std::min(g, (pos + 1) / edge);
                fade(wet_l, wet_r, g);
                break;
            }
            case PunchKind::Tremolo: { float a = 0.5f + 0.5f * std::cos(two_pi * float(since / grid)); wet_l *= a; wet_r *= a; break; }
            case PunchKind::Pan: { float a = std::sin(two_pi * float(since / (grid * 2))); wet_l *= 1 - std::max(0.0f, a); wet_r *= 1 + std::min(0.0f, a); break; }
            case PunchKind::Echo: { // two grid steps, fed back through the history
                double delay = std::min(grid * 2, double(history - 2));
                wet_l = dry_l + read(left.get(), delay) * 0.55f; wet_r = dry_r + read(right.get(), delay) * 0.55f;
                left[write] = wet_l; right[write] = wet_r;
                break;
            }
            case PunchKind::Ring: { float m = std::sin(two_pi * float(since) * 440 / dsp::sample_rate()); wet_l *= m; wet_r *= m; break; }
            case PunchKind::Flange: {
                double back = (44 + 120 * (0.5 + 0.5 * std::sin(two_pi * since / (bar / 2)))) * per_frame.stretch; // 1-3.7 ms
                wet_l = (dry_l + read(left.get(), back)) * 0.6f; wet_r = (dry_r + read(right.get(), back)) * 0.6f;
                break;
            }
            case PunchKind::Drive: { // DRIVE of gain into soft clipping, half of it back out (+12 dB: x 4, then half); TYPE
                // Tube is the MPC Color effect's Tube Amp at that drive: lopsided, its offset taken out
                const float g = std::pow(10.0f, std::clamp<int>(param[0], 0, 24) / 20.0f), back = 1 / std::sqrt(g);
                if (param[1] != 1) { wet_l = dsp::soft_clip(dry_l * g) * back; wet_r = dsp::soft_clip(dry_r * g) * back; break; }
                float* io[2] {&wet_l, &wet_r};
                for (unsigned side = 0; side < 2; ++side) {
                    float y = dsp::soft_clip(*io[side] * g * 0.625f + 0.2f) - dsp::soft_clip(0.2f);
                    s1[side] += (y - s1[side]) * per_frame.dc;
                    *io[side] = (y - s1[side]) * 1.2f * back;
                }
                break;
            }
            case PunchKind::Vinyl: {
                uint32_t h = uint32_t(age) * 2654435761u;
                // As many clicks a second, each heard as loud, at any rate.
                // Found OS 0.9.2: CRACKLE its level (100%: as it was), TOP where the top rolls off (3.5 kHz as it was).
                const float amount_of = std::clamp<int>(param[0], 0, 100) / 100.0f;
                float crackle = amount_of > 0 && (h >> 24) % 97 == 0 && dsp::kept(seed, per_frame.keep) ? 0.15f * amount_of * per_frame.click * ((h >> 8 & 1) ? 1 : -1) : 0;
                const float top = std::tan(dsp::pi * std::min(pad_fx_hertz(kind, 1, param[1]), 0.45f * dsp::sample_rate()) / dsp::sample_rate());
                float g = top / (1 + top);
                s1[0] += g * (dry_l - s1[0]); s1[1] += g * (dry_r - s1[1]);
                wet_l = s1[0] * 0.85f + crackle; wet_r = s1[1] * 0.85f + crackle;
                break;
            }
            default: // the MPC's Pad FX and Flex Beat's own (punch_mpc.cpp); the FM-1's punch-ins (punch_fm1.cpp)
                if (fm1_kind()) fm1(dry_l, dry_r, wet_l, wet_r, since);
                else mpc(dry_l, dry_r, wet_l, wet_r, since);
                break;
            }
            l[f] = dry_l + (wet_l - dry_l) * amount;
            r[f] = dry_r + (wet_r - dry_r) * amount;
            ++age; ++begun;
            if (!held) fading = std::max(0.0f, fading - fade_step);
        }
        if (!frozen && !lines) {
            if (++write >= history) write = 0;
            if (fresh < history) ++fresh;
        }
    }
    // The runaway guard (engine/runaway.h): ran away, the block is silence and the punch lets go at once, its
    // history forgotten (its lines with it); the next press starts it from silence.
    if (!guarded) return;
    const auto verdict = watch.check(l, r, frames, dsp::sample_rate(), gain_bound());
    if (verdict == RunawayWatch::Verdict::Calm) return;
    clear();
    if (verdict == RunawayWatch::Verdict::Tripped) runaway_log.note(site, watch.why_now(), uint8_t(kind));
}

float Punch::gain_bound() const {
    auto k_of = [&](unsigned n) { return 2 - 1.9f * std::clamp<int>(param[n], 0, 100) / 100.0f; }; // punch_mpc.cpp's resonance
    switch (kind) {
    case PunchKind::Low: case PunchKind::SweepDown: case PunchKind::SweepUp: return 1 / punch_reso_k(unsigned(std::clamp<int>(param[1], 0, 2)));
    case PunchKind::LpLfo: case PunchKind::HpLfo: return 1 / k_of(0);
    case PunchKind::BeatRepeat: return param[2] > 0 ? 1 / k_of(2) : 1.0f;
    default: return 1.0f;
    }
}

} // namespace melodee
